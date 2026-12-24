// Node check of the dimension chains in bendcore_assembly_wasm (stage E3; docs/assembly/TOLERANCE_CHAINS.md).
// Frame with a pocket of 100 mm, sleeve 30 and gear 60 stacked against the left wall: the closing gap is 10.
// Independent reference: the hand calculation with tolerances +0.2/0, 0/-0.1 and 0/-0.15.
//
//   node tests/wasm/assembly_tolerance_chains.test.mjs --module <dir with bendcore_assembly.mjs>

import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { after, before, test } from 'node:test';
import { fileURLToPath, pathToFileURL } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const repo = path.resolve(here, '../..');

function argument(name, fallback) {
  const i = process.argv.indexOf(`--${name}`);
  return i >= 0 && i + 1 < process.argv.length ? path.resolve(process.argv[i + 1]) : fallback;
}

const moduleDir = argument('module', path.join(repo, 'build-wasm-all/wasm_assembly'));
const fixture = (name) => fs.readFileSync(path.join(repo, 'tests/assembly-fixtures', name), 'utf8');
const near = (a, b, tol = 1e-9) => assert.ok(Math.abs(a - b) <= tol, `${a} vs ${b}`);

let assembly;

before(async () => {
  const glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_assembly.mjs')).href);
  const api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_assembly_api.mjs')).href);
  assembly = await api.loadAssembly(glue.default);
});

after(() => {
  assert.equal(assembly.info().liveDocuments, 0, 'every document created by the tests is disposed');
});

// Planar face of an occurrence with the outward normal (nx, 0, 0) at x.
function face(doc, occurrence, x, nx) {
  for (let index = 0; index < 64; ++index) {
    let e;
    try {
      e = doc.element({ path: [occurrence], kind: 'face', index }).entity;
    } catch {
      break;
    }
    if (e?.type === 'plane' && Math.abs(e.direction[0] - nx) < 1e-9 && Math.abs(e.point[0] - x) < 1e-7) {
      return { path: [occurrence], kind: 'face', index };
    }
  }
  throw new Error(`no face x=${x} n=${nx}`);
}

function scene(doc) {
  const insert = (file, name, position) =>
    doc.insertPart({ name, format: 'part-json', data: fixture(file), placement: { position } }).occurrence;
  const frame = insert('chain_frame.json', 'Frame', [0, 0, 0]);
  const sleeve = insert('chain_sleeve.json', 'Sleeve', [0, 10, 0]);
  const gear = insert('chain_gear.json', 'Gear', [30, 10, 0]);
  doc.setOccurrence(frame, { fixed: true });
  doc.addMate({ type: 'coincident', a: face(doc, frame, 0, 1), b: face(doc, sleeve, 0, -1) });
  doc.addMate({ type: 'coincident', a: face(doc, sleeve, 30, 1), b: face(doc, gear, 30, -1) });
  return { frame, sleeve, gear };
}

test('three-link chain: construction, both methods, dimension tolerances, export and undo', () => {
  const doc = assembly.createDocument('Chain');
  try {
    const { frame, gear } = scene(doc);
    const a = face(doc, gear, 90, 1);
    const b = face(doc, frame, 100, -1);
    const built = doc.buildChain({ a, b });
    assert.equal(built.chain.links.length, 5);
    assert.deepEqual(built.chain.links.map((l) => l.kind), ['part', 'mate', 'part', 'mate', 'part']);
    assert.equal(built.chain.links[0].dimension, 'Body/length');
    assert.equal(built.evaluation.ok, false);
    assert.equal(built.evaluation.problems.filter((p) => p.code === 'noTolerance').length, 3);

    const { id } = doc.addChain(built.chain);
    const chain = doc.chains().chains[0].chain;
    const limits = (upper, lower) => ({ kind: 'limits', upper, lower });
    chain.links[0].tolerance = limits(0, -0.15);
    chain.links[2].tolerance = limits(0, -0.1);
    chain.links[4].tolerance = limits(0.2, 0);
    chain.required = { upper: 0.35, lower: 0.1 };
    doc.editChain(id, chain);
    const { evaluation: e } = doc.chains().chains[0];
    assert.equal(e.ok, true);
    near(e.nominal, 10, 1e-7);
    near(e.maxMin.upper, 0.45);
    near(e.maxMin.lower, 0);
    const t = Math.sqrt(0.2 ** 2 + 0.1 ** 2 + 0.15 ** 2);
    near(e.probabilistic.tolerance, t);
    near(e.probabilistic.middle, 0.225);
    near(e.outPercent, 0.535, 0.01);
    assert.deepEqual(e.links.map((l) => l.direction), [-1, 1, -1, 1, 1]);
    near(e.links[4].shareProbabilistic, (100 * 0.04) / 0.0725, 1e-9);

    // The tolerances of the part dimensions are remembered for a new chain.
    assert.deepEqual(doc.buildChain({ a, b }).chain.links[0].tolerance, limits(0, -0.15));

    const csv = doc.chainReport({ id, format: 'csv', russian: true }).text;
    assert.ok(csv.includes('"+0,4500"'));
    assert.ok(doc.chainReport({ id, format: 'svg', russian: true }).text.includes('<svg'));
    assert.ok(doc.chainReport({ id, format: 'dxf' }).text.includes('LWPOLYLINE'));

    const saved = doc.save();
    assert.ok(JSON.parse(saved).version >= 30);
    doc.undo();
    assert.equal(doc.chains().chains[0].evaluation.ok, false);
    doc.redo();
    assert.equal(doc.chains().chains[0].evaluation.ok, true);
    doc.removeChain(id);
    assert.equal(doc.chains().chains.length, 0);
  } finally {
    doc.dispose();
  }
});
