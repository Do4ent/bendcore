// Node check of the mate references, automatic mates and mate folders of the part and assembly
// WebAssembly modules (plan A1b; docs/assembly/ASSEMBLY_DOCUMENT.md, section 17;
// docs/modeling/PART_DOCUMENT.md, "Ссылки сопряжений"). Independent references: the housing block
// has a through bore of radius 10 on the axis x = 40, y = 30 (tests/assembly-fixtures/make_parts.mjs)
// and the shaft is a cylinder of radius 10 on its own Z axis; after the mate by the references
// "axis" the two axes coincide (1e-9) and the degrees of freedom equal those of the same mate made
// by hand (2: slide and turn). The edge of the bore gives a concentric mate with the bore axis.
//
//   node tests/wasm/mate_references.test.mjs --modeling <dir with bendcore_modeling.mjs> \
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

const modelingDir = argument('modeling', argument('module', path.join(repo, 'build-wasm-all/wasm_modeling')));
const assemblyDir = argument('assembly', path.join(repo, 'build-wasm-all/wasm_assembly'));
const fixture = (name) => fs.readFileSync(path.join(repo, 'tests/assembly-fixtures', name), 'utf8');
const near = (a, b, tol = 1e-6) => Math.abs(a - b) <= tol;

async function load(dir, glueName, apiName, loader) {
  const glue = await import(pathToFileURL(path.join(dir, glueName)).href);
  const api = await import(pathToFileURL(path.join(dir, apiName)).href);
  return { api, instance: await api[loader](glue.default) };
}

let modeling;
let assembly;

before(async () => {
  ({ instance: modeling } = await load(modelingDir, 'bendcore_modeling.mjs', 'bendcore_modeling_api.mjs', 'loadModeling'));
  ({ instance: assembly } = await load(assemblyDir, 'bendcore_assembly.mjs', 'bendcore_assembly_api.mjs', 'loadAssembly'));
});

after(() => {
  assert.equal(modeling.info().liveDocuments, 0, 'every part document created by the tests is disposed');
  assert.equal(assembly.info().liveDocuments, 0, 'every assembly document created by the tests is disposed');
});

function withDoc(make, body) {
  const doc = make();
  try {
    return body(doc);
  } finally {
    doc.dispose();
  }
}

// Index of the face / edge of the part at `pathIds` whose entity satisfies pred; exactly one.
function elementWhere(doc, pathIds, kind, pred, what) {
  const state = doc.state();
  const occ = state.occurrences.find((o) => o.id === pathIds[0]);
  const def = state.definitions.find((d) => d.id === occ.definition);
  const found = [];
  for (let i = 0; i < (kind === 'face' ? def.faces : def.edges); ++i) {
    const e = doc.element({ path: pathIds, kind, index: i });
    if (e.entity && pred(e.entity, e)) found.push(i);
  }
  assert.equal(found.length, 1, `${what}: ${found.length} elements match`);
  return found[0];
}

const isCylinder = (r) => (e) => e.type === 'cylinder' && near(e.radius, r, 1e-6);
const isTopPlane = (z) => (e) => e.type === 'plane' && near(e.direction[2], 1, 1e-9) && near(e.point[2], z, 1e-6);

// Indices of the bore and the top face of the housing and of the shaft side in the part documents,
// found once in a scratch assembly (the part and assembly indices are the same).
function indices() {
  return withDoc(
    () => assembly.createDocument('Scratch'),
    (doc) => {
      const block = doc.insertPart({ name: 'Housing', format: 'part-json', data: fixture('block.json'), fixed: true });
      const shaft = doc.insertPart({ name: 'Shaft', format: 'part-json', data: fixture('shaft.json') });
      return {
        bore: elementWhere(doc, [block.occurrence], 'face', isCylinder(10), 'bore'),
        top: elementWhere(doc, [block.occurrence], 'face', isTopPlane(20), 'housing top'),
        side: elementWhere(doc, [shaft.occurrence], 'face', isCylinder(10), 'shaft side'),
      };
    },
  );
}

// A part document of the fixture with the given references: [{ name, kind, index, use? }].
function withReferences(file, refs) {
  const doc = modeling.loadDocument(fixture(file)).document;
  try {
    for (const r of refs) doc.addMateReference(r);
    return doc.save();
  } finally {
    doc.dispose();
  }
}

// Distance between two lines given as { point, direction } and the sine of their angle.
function lineGap(a, b) {
  const cross = (u, v) => [u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]];
  const norm = (v) => Math.hypot(...v);
  const d = [b.point[0] - a.point[0], b.point[1] - a.point[1], b.point[2] - a.point[2]];
  return Math.max(norm(cross(a.direction, b.direction)), norm(cross(d, a.direction)));
}

describe('mate references of the part', () => {
  test('add, list, edit, remove, undo, file version 27, errors', () => {
    const idx = indices();
    const doc = modeling.loadDocument(fixture('block.json')).document;
    try {
      assert.deepEqual(doc.mateReferences(), []);
      assert.ok(JSON.parse(doc.save()).version < 27, 'no references: an older file version');
      const id = doc.addMateReference({ name: ' ось ', kind: 'face', index: idx.bore });
      assert.equal(id, 'MateRef001');
      const seat = doc.addMateReference({ name: 'посадка', kind: 'face', index: idx.top });
      let list = doc.mateReferences();
      assert.deepEqual(list.map((r) => [r.name, r.use, r.kind, r.dangling, r.index]), [
        ['ось', 'auto', 'face', false, idx.bore],
        ['посадка', 'auto', 'face', false, idx.top],
      ]);
      assert.throws(() => doc.addMateReference({ name: 'ОСЬ', kind: 'face', index: idx.top }), (e) => e.code === 'InvalidInput');
      assert.throws(() => doc.addMateReference({ name: '', kind: 'face', index: idx.top }), (e) => e.code === 'InvalidInput');
      assert.throws(() => doc.addMateReference({ name: 'x', kind: 'face', index: 99999 }), (e) => e.code === 'InvalidInput');
      assert.throws(() => doc.addMateReference({ name: 'x', kind: 'face', index: idx.top, use: 'axis' }), (e) => e.code === 'InvalidInput');
      doc.editMateReference(seat, { name: 'торец' });
      assert.equal(doc.mateReferences()[1].name, 'торец');
      doc.editMateReference(id, { use: 'axis' });
      assert.equal(doc.mateReferences()[0].use, 'axis');
      assert.throws(() => doc.editMateReference('nope', { name: 'y' }), (e) => e.code === 'InvalidInput');
      const json = JSON.parse(doc.save());
      assert.equal(json.version, 27);
      assert.deepEqual(json.mateReferences.map((r) => [r.name, r.use]), [['ось', 'axis'], ['торец', 'auto']]);
      const again = modeling.loadDocument(doc.save()).document;
      assert.deepEqual(again.mateReferences().map((r) => r.name), ['ось', 'торец']);
      again.dispose();
      doc.removeMateReference(seat);
      assert.equal(doc.mateReferences().length, 1);
      doc.undo();
      assert.equal(doc.mateReferences().length, 2);
      doc.undo();
      doc.undo();
      doc.undo();
      doc.undo();
      assert.deepEqual(doc.mateReferences(), []);
    } finally {
      doc.dispose();
    }
  });
});

describe('insertion with mate references', () => {
  test('the shaft with the reference "ось" goes to the bore with the same reference', () => {
    const idx = indices();
    const housing = withReferences('block.json', [{ name: 'ось', kind: 'face', index: idx.bore }]);
    const shaftText = withReferences('shaft.json', [{ name: 'Ось', kind: 'face', index: idx.side }]);
    withDoc(
      () => assembly.createDocument('Refs'),
      (doc) => {
        const block = doc.insertPart({ name: 'Housing', format: 'part-json', data: housing, fixed: true });
        const state0 = doc.state();
        assert.deepEqual(state0.definitions.find((d) => d.id === block.definition).mateReferences, [
          { name: 'ось', kind: 'face', index: idx.bore, use: 'auto' },
        ]);
        const shaft = doc.insertPart({
          name: 'Shaft',
          format: 'part-json',
          data: shaftText,
          placement: { position: [120, -40, 35], axis: [1, 1, 0], angle: 30 },
          matchReferences: true,
        });
        assert.equal(shaft.referenceMates.mates.length, 1);
        assert.deepEqual(shaft.referenceMates.skipped, []);
        assert.equal(shaft.referenceMates.totalDof, 2, 'slide and turn, as the concentric mate by hand');
        const bore = doc.element({ path: [block.occurrence], kind: 'face', index: idx.bore }).entity;
        const side = doc.element({ path: [shaft.occurrence], kind: 'face', index: idx.side }).entity;
        // The world entities: the element() entity is in the part frame, so transform by the placement.
        const state = doc.state();
        assert.equal(state.mates.length, 1);
        assert.equal(state.mates[0].type, 'concentric');
        assert.equal(state.mates[0].name, 'Ось');
        const placement = state.occurrences.find((o) => o.id === shaft.occurrence).placement;
        const m = placement.matrix;
        const world = (e) => ({
          point: [0, 1, 2].map((r) => m[r] * e.point[0] + m[4 + r] * e.point[1] + m[8 + r] * e.point[2] + m[12 + r]),
          direction: [0, 1, 2].map((r) => m[r] * e.direction[0] + m[4 + r] * e.direction[1] + m[8 + r] * e.direction[2]),
        });
        assert.ok(lineGap(bore, world(side)) < 1e-9, `axes coincide: gap ${lineGap(bore, world(side))}`);
        // Same by hand in another document: the same degrees of freedom.
        withDoc(
          () => assembly.createDocument('Manual'),
          (manual) => {
            const b = manual.insertPart({ name: 'Housing', format: 'part-json', data: fixture('block.json'), fixed: true });
            const s = manual.insertPart({ name: 'Shaft', format: 'part-json', data: fixture('shaft.json') });
            manual.addMate({
              type: 'concentric',
              a: { path: [s.occurrence], kind: 'face', index: idx.side },
              b: { path: [b.occurrence], kind: 'face', index: idx.bore },
            });
            assert.equal(manual.state().solve.totalDof, state.solve.totalDof);
          },
        );
        // One undo step takes the component and its mates away.
        doc.undo();
        assert.equal(doc.state().occurrences.length, 1);
        assert.equal(doc.state().mates.length, 0);
        doc.redo();
        assert.equal(doc.state().mates.length, 1);
        // A second shaft finds the only bore already mated: skipped with the reason.
        const second = doc.insertOccurrence({ definition: shaft.definition, placement: { position: [300, 0, 0] }, matchReferences: true });
        assert.equal(second.referenceMates.mates.length, 0);
        assert.equal(second.referenceMates.skipped[0].name, 'Ось');
        // The file keeps the references of the definitions.
        const saved = JSON.parse(doc.save());
        assert.ok(saved.definitions.some((d) => (d.mateReferences ?? []).length === 1));
        assert.equal(saved.version >= 13, true);
      },
    );
  });

  test('a mate by the reference name; unknown name is an error', () => {
    const idx = indices();
    const housing = withReferences('block.json', [{ name: 'ось', kind: 'face', index: idx.bore }]);
    const shaftText = withReferences('shaft.json', [{ name: 'ось', kind: 'face', index: idx.side }]);
    withDoc(
      () => assembly.createDocument('ByName'),
      (doc) => {
        const block = doc.insertPart({ name: 'Housing', format: 'part-json', data: housing, fixed: true });
        const shaft = doc.insertPart({ name: 'Shaft', format: 'part-json', data: shaftText, placement: { position: [10, 10, 10] } });
        const id = doc.addMate({ type: 'concentric', a: { path: [shaft.occurrence], reference: 'ОСЬ' }, b: { path: [block.occurrence], reference: 'ось' } });
        const info = doc.state().mates.find((m) => m.id === id);
        assert.equal(info.a.index, idx.side);
        assert.equal(info.b.index, idx.bore);
        assert.throws(
          () => doc.addMate({ type: 'concentric', a: { path: [shaft.occurrence], reference: 'нет' }, b: { path: [block.occurrence], reference: 'ось' } }),
          (e) => e.code === 'InvalidInput',
        );
      },
    );
  });
});

describe('automatic mates under the cursor', () => {
  test('the edge of the bore gives a concentric mate with the bore axis; preview and apply', () => {
    const idx = indices();
    withDoc(
      () => assembly.createDocument('Auto'),
      (doc) => {
        const block = doc.insertPart({ name: 'Housing', format: 'part-json', data: fixture('block.json'), fixed: true });
        const shaft = doc.insertPart({
          name: 'Shaft',
          format: 'part-json',
          data: fixture('shaft.json'),
          placement: { position: [120, -40, 35], axis: [0, 1, 0], angle: 20 },
        });
        // Circular edges of the bore: the one of the top face (z = 20).
        const def = doc.state().definitions.find((d) => d.id === block.definition);
        let edge = -1;
        for (let i = 0; i < def.edges; ++i) {
          const e = doc.element({ path: [block.occurrence], kind: 'edge', index: i });
          if (e.entity && e.entity.type === 'axis' && /circle/i.test(e.geometry) && near(e.entity.point[2], 20) && near(e.entity.point[0], 40) && near(e.entity.point[1], 30)) edge = i;
        }
        assert.ok(edge >= 0, 'the circular edge of the bore on the top face');
        const moving = { path: [shaft.occurrence], kind: 'face', index: idx.side };
        const target = { path: [block.occurrence], kind: 'edge', index: edge };
        const sug = doc.suggestMates({ a: moving, b: target });
        assert.equal(sug.kind, 'concentric');
        assert.equal(sug.classB, 'circle-edge');
        assert.ok(near(sug.radiusB, 10, 1e-9), `radius ${sug.radiusB}`);
        assert.equal(sug.mates.length, 1);
        assert.equal(sug.mates[0].type, 'concentric');
        const before = JSON.stringify(doc.state().occurrences);
        const preview = doc.previewMates({ occurrence: shaft.occurrence, mates: sug.mates });
        assert.equal(preview.success, true);
        assert.ok(near(preview.placement.position[0], 40, 1e-6) && near(preview.placement.position[1], 30, 1e-6), 'the shaft goes to the bore axis');
        assert.equal(JSON.stringify(doc.state().occurrences), before, 'the preview changes nothing');
        const ids = doc.applyMates({ occurrence: shaft.occurrence, mates: sug.mates });
        assert.equal(ids.length, 1);
        const placed = doc.state().occurrences.find((o) => o.id === shaft.occurrence).placement;
        assert.ok(near(placed.position[0], 40, 1e-6) && near(placed.position[1], 30, 1e-6));
        assert.equal(doc.state().solve.totalDof, 2);
        doc.undo();
        assert.equal(doc.state().mates.length, 0);
        assert.equal(JSON.stringify(doc.state().occurrences), before, 'undo restores the placement');
        // Planes: the shaft end face on the housing top is a coincident mate.
        const shaftEnd = elementWhere(doc, [shaft.occurrence], 'face', (e) => e.type === 'plane' && near(e.direction[2], -1, 1e-9), 'shaft end');
        const planes = doc.suggestMates({ a: { path: [shaft.occurrence], kind: 'face', index: shaftEnd }, b: { path: [block.occurrence], kind: 'face', index: idx.top } });
        assert.equal(planes.kind, 'coincident');
        assert.throws(() => doc.suggestMates({ a: moving, b: { path: [block.occurrence], kind: 'face', index: 99999 } }), (e) => e.code === 'InvalidInput');
      },
    );
  });
});

describe('mate folders and mates of a component', () => {
  test('folders: add, rename, move, suppress, remove, undo, file; retarget; matesOf', () => {
    const idx = indices();
    withDoc(
      () => assembly.createDocument('Folders'),
      (doc) => {
        const block = doc.insertPart({ name: 'Housing', format: 'part-json', data: fixture('block.json'), fixed: true });
        const shaft = doc.insertPart({ name: 'Shaft', format: 'part-json', data: fixture('shaft.json'), placement: { position: [20, 20, 40] } });
        const bore = { path: [block.occurrence], kind: 'face', index: idx.bore };
        const side = { path: [shaft.occurrence], kind: 'face', index: idx.side };
        const m1 = doc.addMate({ type: 'concentric', a: side, b: bore });
        const shaftEnd = elementWhere(doc, [shaft.occurrence], 'face', (e) => e.type === 'plane' && near(e.direction[2], -1, 1e-9), 'shaft end');
        const m2 = doc.addMate({ type: 'coincident', a: { path: [shaft.occurrence], kind: 'face', index: shaftEnd }, b: { path: [block.occurrence], kind: 'face', index: idx.top } });
        assert.deepEqual(doc.matesOf(shaft.occurrence).sort(), [m1, m2].sort());
        assert.deepEqual(doc.matesOf(block.occurrence).sort(), [m1, m2].sort());
        const folder = doc.addMateFolder({ name: 'Вал', mates: [m1] });
        doc.moveMateToFolder(m2, folder);
        assert.deepEqual(doc.state().mateFolders, [{ id: folder, name: 'Вал', mates: [m1, m2] }]);
        assert.throws(() => doc.addMateFolder({ name: ' ' }), (e) => e.code === 'InvalidInput');
        assert.throws(() => doc.addMateFolder({ name: 'x', mates: [9999] }), (e) => e.code === 'InvalidInput');
        doc.renameMateFolder(folder, 'Вал и торец');
        doc.setMateFolderSuppressed(folder, true);
        assert.ok(doc.state().mates.every((m) => m.suppressed));
        doc.setMateFolderSuppressed(folder, false);
        assert.ok(doc.state().mates.every((m) => !m.suppressed));
        // The file keeps the folders.
        const text = doc.save();
        assert.equal(JSON.parse(text).mateFolders[0].name, 'Вал и торец');
        // Mates leave a folder and the folder goes; undo brings it back.
        doc.moveMateToFolder(m2, null);
        assert.deepEqual(doc.state().mateFolders[0].mates, [m1]);
        doc.removeMateFolder(folder);
        assert.deepEqual(doc.state().mateFolders, []);
        assert.equal(doc.state().mates.length, 2);
        doc.undo();
        assert.equal(doc.state().mateFolders.length, 1);
        // Removing a mate takes it out of the folder.
        doc.removeMate(m1);
        assert.deepEqual(doc.state().mateFolders[0].mates, []);
        // Retarget: the second side of m2 moves to the bore plane of the housing (top) — same element,
        // then an unknown element is an error and the mate is kept.
        doc.retargetMate(m2, 1, { path: [block.occurrence], kind: 'face', index: idx.top });
        assert.throws(() => doc.retargetMate(m2, 1, { path: [block.occurrence], kind: 'face', index: 99999 }), (e) => e.code === 'InvalidInput');
        assert.throws(() => doc.retargetMate(m2, 7, bore), (e) => e.code === 'InvalidInput');
        assert.equal(doc.state().mates.find((m) => m.id === m2).b.index, idx.top);
      },
    );
  });
});
