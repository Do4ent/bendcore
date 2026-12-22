// Node check of the part in the context of the assembly (stage B1a; docs/assembly/IN_CONTEXT.md).
// Independent references: a block 12 x 10 built from the top face of the housing (z = 20) up to the underside
// of a plate at z = Z has the volume 12 * 10 * (Z - 20); after the plate moves by D and the assembly is rebuilt
// the volume is 120 * (Z - 20 + D). A frozen link does not follow the plate, a broken one keeps the last geometry.
//
//   node tests/wasm/in_context.test.mjs --modeling <dir with bendcore_modeling.mjs> \
//        --assembly <dir with bendcore_assembly.mjs>

import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { after, before, describe, test } from 'node:test';
import { fileURLToPath, pathToFileURL } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const repo = path.resolve(here, '../..');

function argument(name, fallback) {
  const i = process.argv.indexOf(`--${name}`);
  return i >= 0 && i + 1 < process.argv.length ? path.resolve(process.argv[i + 1]) : fallback;
}

const assemblyDir = argument('assembly', path.join(repo, 'build-wasm-all/wasm_assembly'));
const fixture = (name) => fs.readFileSync(path.join(repo, 'tests/assembly-fixtures', name), 'utf8');
const near = (a, b, tol = 1e-6) => Math.abs(a - b) <= tol;

let assembly;

before(async () => {
  const glue = await import(pathToFileURL(path.join(assemblyDir, 'bendcore_assembly.mjs')).href);
  const api = await import(pathToFileURL(path.join(assemblyDir, 'bendcore_assembly_api.mjs')).href);
  assembly = await api.loadAssembly(glue.default);
});

after(() => {
  assert.equal(assembly.info().liveDocuments, 0, 'every assembly document created by the tests is disposed');
});

function withDoc(body) {
  const doc = assembly.createDocument('InContext');
  try {
    return body(doc);
  } finally {
    doc.dispose();
  }
}

function elementWhere(doc, occurrence, kind, pred, what) {
  const state = doc.state();
  const occ = state.occurrences.find((o) => o.id === occurrence);
  const def = state.definitions.find((d) => d.id === occ.definition);
  const found = [];
  for (let i = 0; i < (kind === 'face' ? def.faces : def.edges); ++i) {
    const e = doc.element({ path: [occurrence], kind, index: i });
    if (e.entity && pred(e.entity)) found.push(i);
  }
  assert.equal(found.length, 1, `${what}: ${found.length} elements match`);
  return found[0];
}

const planeFacing = (z, dir) => (e) => e.type === 'plane' && near(e.direction[2], dir, 1e-9) && near(e.point[2], z, 1e-6);

const CEILING = 50;

// Housing (fixed, top at z = 20) and a plate whose underside is at z = CEILING.
function scene(doc) {
  const housing = doc.insertPart({ name: 'Housing', format: 'part-json', data: fixture('block.json'), fixed: true });
  const plate = doc.insertPart({
    name: 'Plate',
    format: 'part-json',
    data: fixture('plate.json'),
    placement: { position: [0, 0, CEILING] },
  });
  return {
    housing: housing.occurrence,
    plate: plate.occurrence,
    top: elementWhere(doc, housing.occurrence, 'face', planeFacing(20, 1), 'housing top'),
    underside: elementWhere(doc, plate.occurrence, 'face', planeFacing(CEILING, -1), 'plate underside'),
  };
}

function contextVolume(doc, occurrence) {
  const state = doc.contextOpen(occurrence);
  const volume = state.context.volume;
  doc.contextClose(false);
  return volume;
}

function createBlock(doc, s) {
  return doc.createPartInContext({
    name: 'Block',
    face: { path: [s.housing], kind: 'face', index: s.top },
    profile: 'rectangle',
    width: 12,
    height: 10,
    upTo: { path: [s.plate], kind: 'face', index: s.underside },
  });
}

describe('part in the context of the assembly', () => {
  test('a new part up to the face of another component follows it after the rebuild', () => {
    withDoc((doc) => {
      const s = scene(doc);
      const made = createBlock(doc, s);
      assert.equal(made.state.history.undoLabel, 'New part in context');
      const L0 = CEILING - 20;
      assert.ok(near(contextVolume(doc, made.occurrence), 120 * L0, 1e-6), 'volume 12 * 10 * L0');
      const block = made.state.occurrences.find((o) => o.id === made.occurrence);
      assert.equal(block.fixed, true, 'the new part is fixed in place');

      const delta = 12;
      doc.setOccurrence(s.plate, { placement: { position: [0, 0, CEILING + delta] } });
      const stale = doc.externalLinks().filter((l) => l.state === 'stale');
      assert.equal(stale.length, 1, 'the link to the plate is stale before the rebuild');
      assert.ok(near(contextVolume(doc, made.occurrence), 120 * L0, 1e-6), 'nothing changes by itself');

      const rebuilt = doc.rebuildInContext();
      assert.deepEqual(rebuilt.rebuilt, [made.definition]);
      assert.ok(near(contextVolume(doc, made.occurrence), 120 * (L0 + delta), 1e-6), 'length L0 + delta');
      assert.ok(doc.externalLinks().every((l) => l.state === 'current'));

      doc.undo();
      assert.ok(near(contextVolume(doc, made.occurrence), 120 * L0, 1e-6), 'undo returns the old length');
      doc.redo();
      assert.ok(near(contextVolume(doc, made.occurrence), 120 * (L0 + delta), 1e-6));
    });
  });

  test('frozen link keeps the geometry, broken link keeps the last one', () => {
    withDoc((doc) => {
      const s = scene(doc);
      const made = createBlock(doc, s);
      const L0 = CEILING - 20;
      doc.contextOpen(made.occurrence);
      doc.contextLink(made.upToReference, 'freeze');
      doc.contextClose(true);
      doc.setOccurrence(s.plate, { placement: { position: [0, 0, CEILING + 30] } });
      assert.ok(doc.externalLinks().some((l) => l.reference === made.upToReference && l.state === 'frozen'));
      doc.rebuildInContext();
      assert.ok(near(contextVolume(doc, made.occurrence), 120 * L0, 1e-9), 'the frozen link does not follow');

      doc.contextOpen(made.occurrence);
      doc.contextLink(made.upToReference, 'unfreeze');
      doc.contextClose(true);
      doc.rebuildInContext();
      assert.ok(near(contextVolume(doc, made.occurrence), 120 * (L0 + 30), 1e-6), 'unfrozen: follows again');

      const kept = contextVolume(doc, made.occurrence);
      doc.contextOpen(made.occurrence);
      doc.contextLink(made.upToReference, 'lock');
      assert.throws(() => doc.contextLink(made.upToReference, 'break'), 'a locked link cannot be broken');
      doc.contextLink(made.upToReference, 'unlock');
      const broken = doc.contextLink(made.upToReference, 'break');
      assert.ok(broken.context.links.find((l) => l.reference === made.upToReference).broken);
      doc.contextClose(true);
      doc.setOccurrence(s.plate, { placement: { position: [0, 0, CEILING + 80] } });
      doc.rebuildInContext();
      assert.ok(near(contextVolume(doc, made.occurrence), kept, 1e-9), 'the broken link keeps the last geometry');
    });
  });

  test('edit in context: active part, undo inside the part, close without commit', () => {
    withDoc((doc) => {
      const s = scene(doc);
      const made = createBlock(doc, s);
      const depth = doc.state().history.depth;
      const open = doc.contextOpen(made.occurrence);
      assert.equal(open.context.occurrence, made.occurrence);
      assert.ok(open.context.features.some((f) => f.type === 'Extrude'));
      assert.equal(open.context.links.length, 2);
      assert.throws(() => doc.createPartInContext({ face: { path: [s.housing], kind: 'face', index: s.top } }), (e) => e.code === 'InvalidInput');
      const edited = doc.contextEditFeature(made.extrude, { options: { extent: 'blind' }, parameters: { distance: '7' } });
      assert.ok(near(edited.context.volume, 120 * 7, 1e-6), 'blind length 7');
      assert.equal(edited.context.canUndo, true);
      const undone = doc.contextUndo();
      assert.ok(near(undone.context.volume, 120 * (CEILING - 20), 1e-6));
      doc.contextClose(false);
      assert.equal(doc.state().history.depth, depth, 'closing without commit adds no history step');
      assert.equal(doc.state().context, null);
    });
  });

  test('file version 17 keeps the part document and the links', () => {
    withDoc((doc) => {
      const s = scene(doc);
      const made = createBlock(doc, s);
      const text = doc.save();
      assert.ok(JSON.parse(text).version >= 17);
      assert.ok(JSON.parse(text).definitions.some((d) => typeof d.partDocument === 'string'));
      const again = assembly.loadDocument(text).document;
      try {
        assert.equal(again.externalLinks().length, 2);
        assert.ok(near(contextVolume(again, made.occurrence), 120 * (CEILING - 20), 1e-6));
      } finally {
        again.dispose();
      }
    });
  });
});
