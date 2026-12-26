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

// ---- stage F10: planar and angular chains, the inverse problem

// Side face of a shaft (cylinder, axis along its local Z).
function sideFace(doc, occurrence) {
  for (let index = 0; index < 16; ++index) {
    const e = doc.element({ path: [occurrence], kind: 'face', index }).entity;
    if (e?.type === 'cylinder') return { path: [occurrence], kind: 'face', index };
  }
  throw new Error('no cylindrical face');
}

test('planar chain of three shafts: xi, angular tolerance, inverse problem, format and undo', () => {
  const doc = assembly.createDocument('Planar');
  try {
    const shaft = (x, y) => doc.insertPart({ name: 'Shaft', format: 'part-json', data: fixture('shaft.json'), placement: { position: [x, y, 0] } }).occurrence;
    const o0 = shaft(0, 0);
    const o1 = shaft(40, 0);
    const o2 = shaft(40, 30);
    const [r0, r1, r2] = [o0, o1, o2].map((o) => sideFace(doc, o));
    // Automatic construction is for linear chains only.
    assert.throws(() => doc.buildChain({ a: r0, b: r2, type: 'planar' }), /only for linear chains/);
    const limits = (upper, lower) => ({ kind: 'limits', upper, lower });
    const link = (from, to, tolerance) => ({ ...doc.manualChainLink({ from, to }).link, tolerance });
    const { id } = doc.addChain({
      a: r0,
      b: r2,
      risk: 3,
      type: 'planar',
      required: { upper: 0.1, lower: -0.1 },
      links: [link(r0, r1, limits(0.05, -0.05)), link(r1, r2, limits(0.1, -0.1))],
    });
    const { chain, evaluation: e } = doc.chains().chains[0];
    assert.equal(chain.type, 'planar');
    assert.equal(e.ok, true, JSON.stringify(e.problems));
    assert.equal(e.unit, 'mm');
    near(e.nominal, 50, 1e-9);
    near(e.links[0].coefficient, 0.8, 1e-12);
    near(e.links[1].coefficient, 0.6, 1e-12);
    near(e.maxMin.tolerance, 0.2, 1e-12);
    near(e.probabilistic.tolerance, Math.sqrt(0.08 ** 2 + 0.12 ** 2), 1e-12);

    // The angular tolerance of the second link is a term of its own: 30 sin(53.1301 deg) * 0.2 deg.
    chain.links[1].angle = limits(0.1, -0.1);
    doc.editChain(id, chain);
    const withAngle = doc.chains().chains[0].evaluation;
    assert.equal(withAngle.angleTerms.length, 1);
    near(withAngle.angleTerms[0].tolerance, 24 * 0.2 * (Math.PI / 180), 1e-9);
    near(withAngle.maxMin.tolerance, 0.2 + 24 * 0.2 * (Math.PI / 180), 1e-9);
    delete chain.links[1].angle;
    doc.editChain(id, chain);

    // Inverse problem: nothing is written, the proposal is applied by editChain.
    const before = JSON.stringify(doc.chains());
    const d = doc.chainDistribute({ id, method: 'maxMin', rule: 'sameGrade', fields: { 1: 'H', 2: 'h' } });
    assert.equal(JSON.stringify(doc.chains()), before);
    assert.equal(d.grade, 10); // 0.8 * IT10(40) + 0.6 * IT10(30) = 80 + 50.4 um <= 200 um; IT11 gives 206 um
    near(d.achieved, 0.1304, 1e-9);
    near(d.reserve, 0.0696, 1e-9);
    assert.deepEqual(d.links.map((l) => l.class), ['H10', 'h10']);
    near(d.links[0].upper, 0.1, 1e-9);
    near(d.links[1].lower, -0.084, 1e-9);
    const equal = doc.chainDistribute({ id, rule: 'equal', fixed: [2] });
    near(equal.links[0].tolerance, (0.2 - 0.6 * 0.2) / 0.8, 1e-9);
    assert.equal(equal.links[1].fixed, true);
    chain.links[0].tolerance = { kind: 'class', class: d.links[0].class };
    chain.links[1].tolerance = { kind: 'class', class: d.links[1].class };
    doc.editChain(id, chain);
    const applied = doc.chains().chains[0].evaluation;
    assert.equal(applied.ok, true);
    assert.ok(applied.maxMin.tolerance <= 0.2 + 1e-9);
    near(applied.maxMin.tolerance, d.achieved, 1e-9);
    assert.throws(() => doc.chainDistribute({ id, rule: 'sameGrade', requiredT: 0.0001 }), /smallest reachable/);

    // An edit without "type" keeps the type of the stored chain.
    const untyped = { ...chain };
    delete untyped.type;
    doc.editChain(id, untyped);
    assert.equal(doc.chains().chains[0].chain.type, 'planar');

    // Planar reports have the columns xi and Unit; format v39+ and undo.
    assert.ok(doc.chainReport({ id, format: 'csv' }).text.includes(',xi,Unit,'));
    const saved = doc.save();
    assert.ok(JSON.parse(saved).version >= 39);
    assert.equal(JSON.parse(saved).toleranceChains[0].type, 'planar');
    doc.undo();
    assert.equal(doc.chains().chains[0].evaluation.maxMin.tolerance > 0.2, false);
  } finally {
    doc.dispose();
  }
});

test('angular chain of three shafts turned about Y: 30 + 45 = 75 degrees', () => {
  const doc = assembly.createDocument('Angular');
  try {
    const shaft = (angle) =>
      doc.insertPart({ name: 'Shaft', format: 'part-json', data: fixture('shaft.json'), placement: { position: [0, 0, 0], axis: [0, 1, 0], angle } }).occurrence;
    const [r0, r1, r2] = [shaft(0), shaft(30), shaft(75)].map((o) => sideFace(doc, o));
    const limits = (upper, lower) => ({ kind: 'limits', upper, lower });
    const link = (from, to, tolerance) => ({ ...doc.manualChainLink({ from, to }).link, tolerance });
    doc.addChain({ a: r0, b: r2, risk: 3, type: 'angular', links: [link(r0, r1, limits(0.1, -0.1)), link(r1, r2, limits(0.2, -0.2))] });
    const { evaluation: e } = doc.chains().chains[0];
    assert.equal(e.ok, true, JSON.stringify(e.problems));
    assert.equal(e.unit, 'deg');
    near(e.nominal, 75, 1e-7);
    near(e.links[0].nominal, 30, 1e-7);
    near(e.maxMin.upper, 0.3, 1e-9);
    near(e.probabilistic.tolerance, 0.4472, 1e-4);
    assert.throws(() => doc.chainDistribute({ id: 'Chain001', rule: 'equal', requiredT: 0.1 }), /linear and planar/);
  } finally {
    doc.dispose();
  }
});
