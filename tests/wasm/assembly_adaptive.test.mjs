// Node check of the adaptive parts and the dependency cycles of bendcore_assembly_wasm (plan B1b;
// docs/assembly/IN_CONTEXT.md, sections 9 and 10). Independent references: a round rod of diameter 8 stands on the
// top face of the housing (z = 20) and is mated to the underside of a fixed plate at z = Z; the length L of the rod is
// adaptive, so after the solve L = Z - 20 and the volume is pi 4^2 (Z - 20); the plate moves up by D and the rebuild
// gives pi 16 (Z - 20 + D). A cycle between two parts is refused with the names of the parts in the message, an
// unsaved part document travels in the assembly file (version 21).
//
//   node tests/wasm/assembly_adaptive.test.mjs --module <dir with bendcore_assembly.mjs>
//
// Registered in ctest as wasm_assembly_adaptive (cmake/wasm_assembly.cmake).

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

const moduleDir = argument('module', path.join(repo, 'build-wasm-all/wasm_assembly'));
const fixture = (name) => fs.readFileSync(path.join(repo, 'tests/assembly-fixtures', name), 'utf8');
const near = (a, b, tol = 1e-6) => Math.abs(a - b) <= tol;

let kernel;

before(async () => {
  const glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_assembly.mjs')).href);
  const api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_assembly_api.mjs')).href);
  kernel = await api.loadAssembly(glue.default);
});

after(() => {
  assert.equal(kernel.info().liveDocuments, 0, 'every document created by the tests is disposed');
});

function withDoc(body) {
  const doc = kernel.createDocument('Adaptive');
  try {
    return body(doc);
  } finally {
    doc.dispose();
  }
}

function elementWhere(doc, occurrence, pred, what) {
  const state = doc.state();
  const occ = state.occurrences.find((o) => o.id === occurrence);
  const def = state.definitions.find((d) => d.id === occ.definition);
  const found = [];
  for (let i = 0; i < def.faces; ++i) {
    const e = doc.element({ path: [occurrence], kind: 'face', index: i });
    if (e.entity && pred(e.entity)) found.push(i);
  }
  assert.equal(found.length, 1, `${what}: ${found.length} elements match`);
  return found[0];
}

const planeFacing = (z, dir) => (e) => e.type === 'plane' && near(e.direction[2], dir, 1e-9) && near(e.point[2], z, 1e-6);

const CEILING = 50;
const R = 4;

function contextVolume(doc, occurrence) {
  const volume = doc.contextOpen(occurrence).context.volume;
  doc.contextClose(false);
  return volume;
}

// Housing (fixed, top z = 20), a fixed plate (underside z = CEILING) and a rod of diameter 8 on the housing whose length
// is the adaptive variable L (initially 10), mated to the plate underside.
function scene(doc) {
  const housing = doc.insertPart({ name: 'Housing', format: 'part-json', data: fixture('block.json'), fixed: true });
  const plate = doc.insertPart({
    name: 'Plate',
    format: 'part-json',
    data: fixture('plate.json'),
    placement: { position: [0, 0, CEILING] },
    fixed: true,
  });
  const top = elementWhere(doc, housing.occurrence, planeFacing(20, 1), 'housing top');
  const made = doc.createPartInContext({
    name: 'Rod',
    face: { path: [housing.occurrence], kind: 'face', index: top },
    profile: 'circle',
    width: 2 * R,
    distance: 10,
  });
  doc.contextOpen(made.occurrence);
  doc.contextVariable('L', '10');
  doc.contextEditFeature(made.extrude, { parameters: { distance: 'L' } });
  const marked = doc.contextAdaptive('L', true, { min: 1, max: 500 });
  assert.equal(marked.context.variables.find((v) => v.name === 'L').adaptive, true);
  doc.contextClose(true);
  const rodTop = elementWhere(doc, made.occurrence, planeFacing(30, 1), 'rod top');
  const underside = elementWhere(doc, plate.occurrence, planeFacing(CEILING, -1), 'plate underside');
  doc.addMate({
    type: 'coincident',
    a: { path: [made.occurrence], kind: 'face', index: rodTop },
    b: { path: [plate.occurrence], kind: 'face', index: underside },
    alignment: 'anti-aligned',
  });
  return { housing: housing.occurrence, plate: plate.occurrence, top, rod: made.occurrence, rodDef: made.definition };
}

describe('adaptive parts', () => {
  test('the rod takes the length of the gap, follows the plate, and undo returns the old length', () => {
    withDoc((doc) => {
      const s = scene(doc);
      const def = doc.state().definitions.find((d) => d.id === s.rodDef);
      assert.deepEqual(def.adaptive.map((a) => a.variable), ['L']);
      assert.ok(near(contextVolume(doc, s.rod), Math.PI * R * R * 10, 1e-4), 'volume before the solve');

      const solved = doc.solveAdaptive();
      assert.equal(solved.converged, true);
      assert.ok(solved.residualNorm < 1e-7);
      assert.ok(Array.isArray(solved.warnings), 'warnings of the adaptive solve');
      console.log(`# warnings: ${JSON.stringify(solved.warnings)}`);
      assert.ok(near(solved.parameters[0].value, CEILING - 20, 1e-6), 'L = gap');
      assert.ok(near(contextVolume(doc, s.rod), Math.PI * R * R * (CEILING - 20), 1e-3), 'volume pi r^2 d');
      assert.equal(doc.state().definitions.find((d) => d.id === s.rodDef).adaptive[0].value.toFixed(6), '30.000000');

      doc.setOccurrence(s.plate, { placement: { position: [0, 0, CEILING + 9] } });
      const rebuilt = doc.rebuildInContext();
      assert.equal(rebuilt.adaptive.length, 1);
      assert.ok(near(rebuilt.adaptive[0].value, CEILING - 20 + 9, 1e-6), 'the plate moved up by 9');
      assert.ok(near(contextVolume(doc, s.rod), Math.PI * R * R * (CEILING - 20 + 9), 1e-3));
      assert.equal(doc.state().dependencyCycle, null);

      doc.undo();
      assert.ok(near(contextVolume(doc, s.rod), Math.PI * R * R * (CEILING - 20), 1e-3), 'undo returns the previous length');
    });
  });

  test('the bounds keep the value and the solve reports that it did not converge', () => {
    withDoc((doc) => {
      const s = scene(doc);
      doc.contextOpen(s.rod);
      doc.contextAdaptive('L', true, { min: 1, max: 25 });
      doc.contextClose(true);
      const solved = doc.solveAdaptive();
      assert.equal(solved.converged, false);
      assert.equal(solved.parameters[0].atBound, true);
      assert.ok(near(solved.parameters[0].value, 25, 1e-9));
    });
  });

  test('adaptive flag: bad variable and bad bounds are refused', () => {
    withDoc((doc) => {
      const s = scene(doc);
      doc.contextOpen(s.rod);
      assert.throws(() => doc.contextAdaptive('Nope', true), (e) => e.code === 'InvalidInput');
      assert.throws(() => doc.contextAdaptive('L', true, { min: 10, max: 5 }), (e) => e.code === 'InvalidInput');
      doc.contextClose(false);
    });
  });

  test('file version 21 keeps the adaptive mark and the value', () => {
    withDoc((doc) => {
      const s = scene(doc);
      doc.solveAdaptive();
      const text = doc.save();
      assert.ok(JSON.parse(text).version >= 21);
      const again = kernel.loadDocument(text).document;
      try {
        const def = again.state().definitions.find((d) => d.name === 'Rod');
        assert.deepEqual(def.adaptive.map((a) => [a.variable, a.min, a.max]), [['L', 1, 500]]);
        assert.ok(near(def.adaptive[0].value, CEILING - 20, 1e-6));
        assert.ok(near(contextVolume(again, s.rod), Math.PI * R * R * (CEILING - 20), 1e-3));
      } finally {
        again.dispose();
      }
    });
  });
});

describe('dependency cycles', () => {
  test('a neighbour of an adaptive part cannot take geometry from it; the message names the parts', () => {
    withDoc((doc) => {
      const s = scene(doc);
      // The plate is mated to the rod, and the rod adapts to the plate: the plate may not build on the rod.
      doc.contextOpen(s.plate);
      const rodTop = elementWhere(doc, s.rod, planeFacing(30, 1), 'rod top');
      assert.throws(
        () => doc.contextAddLink({ source: [s.rod], kind: 'face', elements: [{ index: rodTop }] }),
        (e) => /dependency cycle/.test(e.message) && /adapts its parameter 'L'/.test(e.message) && /Rod/.test(e.message),
      );
      doc.contextClose(false);
    });
  });
});
