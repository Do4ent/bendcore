// Node check of the component operations of bendcore_assembly_wasm (docs/assembly/ASSEMBLY_DOCUMENT.md,
// section 19; plan A4b): forming and dissolving a subassembly keep the world poses to 1e-9 and the
// degrees of freedom, a component moves between levels of the tree, a copy with mates gives the DOF of
// the manual mates, a 90 degree rotation about the axis of a point triple is the analytic matrix,
// alignment by faces adds no mate; undo and errors.
//
//   node tests/wasm/assembly_component_ops.test.mjs --module <dir with bendcore_assembly.mjs>
//
// Registered in ctest as wasm_assembly_component_ops (cmake/wasm_assembly.cmake).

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
const near = (a, b, tol = 1e-6) => Math.abs(a - b) <= tol;

let api;
let kernel;

before(async () => {
  const glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_assembly.mjs')).href);
  api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_assembly_api.mjs')).href);
  kernel = await api.loadAssembly(glue.default);
});

after(() => {
  assert.equal(kernel.info().liveDocuments, 0, 'every document created by the tests is disposed');
});

function faceWhere(doc, pathIds, pred, what) {
  const state = doc.state();
  let occ = null;
  let list = state.occurrences;
  for (const id of pathIds) {
    occ = list.find((o) => o.id === id);
    list = occ?.children ?? [];
  }
  const def = state.definitions.find((d) => d.id === occ.definition);
  const found = [];
  for (let i = 0; i < def.faces; ++i) {
    const e = doc.element({ path: pathIds, kind: 'face', index: i });
    if (e.entity && pred(e.entity)) found.push(i);
  }
  assert.equal(found.length, 1, `${what}: ${found.length} faces match`);
  return { path: pathIds, kind: 'face', index: found[0] };
}
const isCylinder = (r) => (e) => e.type === 'cylinder' && near(e.radius, r, 1e-6);
const isPlaneOn = (axis, sign, level) => (e) =>
  e.type === 'plane' && near(e.direction[axis], sign, 1e-9) && (level === undefined || near(e.point[axis], level, 1e-6));

// Housing (fixed) with a Ø20 bore at (40, 30) and a shaft Ø20 standing in it on the top face.
function build(name) {
  const doc = kernel.createDocument(name);
  const block = doc.insertPart({ name: 'Housing', format: 'part-json', data: fixture('block.json'), fixed: true });
  const shaft = doc.insertPart({ name: 'Shaft', format: 'part-json', data: fixture('shaft.json'), placement: { position: [40, 30, 20] } });
  return { doc, block: block.occurrence, shaft: shaft.occurrence };
}

// Mates of a shaft in the bore of the housing; `origin` is the world position of the shaft base.
function shaftMates(doc, shaftPath, blockPath, origin) {
  const side = faceWhere(doc, shaftPath, isCylinder(10), 'shaft side');
  const bore = faceWhere(doc, blockPath, isCylinder(10), 'bore');
  const base = faceWhere(
    doc,
    shaftPath,
    (e) => e.type === 'plane' && Math.hypot(e.point[0] - origin[0], e.point[1] - origin[1], e.point[2] - origin[2]) < 1e-6,
    'shaft base',
  );
  const top = faceWhere(doc, blockPath, isPlaneOn(2, 1, 20), 'housing top');
  return [
    { type: 'concentric', a: side, b: bore },
    { type: 'coincident', a: base, b: top, alignment: 'anti-aligned' },
  ];
}
const SEAT = [40, 30, 20];

const poses = (doc) => new Map(doc.placements().map((p) => [p.path.join('/'), p.world]));
function samePose(a, b, tol, what) {
  for (let i = 0; i < 3; ++i) assert.ok(near(a.position[i], b.position[i], tol), `${what}: position[${i}] ${a.position[i]} vs ${b.position[i]}`);
  // Quaternions q and -q are the same rotation.
  const dot = a.rotation.reduce((s, x, i) => s + x * b.rotation[i], 0);
  assert.ok(near(Math.abs(dot), 1, tol), `${what}: rotation`);
}

test('form and dissolve a subassembly keep the world poses to 1e-9 and the DOF; undo and redo', () => {
  const { doc, block, shaft } = build('Form');
  try {
    for (const m of shaftMates(doc, [shaft], [block], SEAT)) doc.addMate(m);
    const dof = doc.solve().totalDof;
    assert.equal(dof, 1, 'the shaft turns about its axis');
    const before = poses(doc);

    const formed = doc.formSubassembly({ components: [[block], [shaft]], name: 'Node', flexible: true });
    assert.equal(formed.flexible, true);
    assert.equal(formed.internalMates.length, 2);
    assert.equal(formed.externalMates.length, 0);
    assert.equal(doc.state().occurrences.length, 1);
    assert.equal(doc.solve().totalDof, dof);
    const inside = poses(doc);
    samePose(inside.get(`${formed.occurrence}/${block}`), before.get(`${block}`), 1e-9, 'housing');
    samePose(inside.get(`${formed.occurrence}/${shaft}`), before.get(`${shaft}`), 1e-9, 'shaft');

    const dissolved = doc.dissolveSubassembly([formed.occurrence]);
    assert.equal(dissolved.copied, false);
    assert.equal(dissolved.occurrences.length, 2);
    assert.equal(doc.state().mates.length, 2);
    assert.equal(doc.solve().totalDof, dof);
    const after = poses(doc);
    samePose(after.get(`${block}`), before.get(`${block}`), 1e-9, 'housing after');
    samePose(after.get(`${shaft}`), before.get(`${shaft}`), 1e-9, 'shaft after');

    // An explicit solve is a history step as well: undo until the structure changes back.
    const undoTo = (count, what) => {
      for (let i = 0; i < 4 && doc.state().occurrences.length !== count; i += 1) doc.undo();
      assert.equal(doc.state().occurrences.length, count, what);
    };
    undoTo(1, 'undo of the dissolve restores the subassembly');
    undoTo(2, 'undo of the form restores the top level');
    for (let i = 0; i < 4 && doc.state().occurrences.length !== 1; i += 1) doc.redo();
    assert.equal(doc.state().occurrences.length, 1);
    assert.throws(() => doc.formSubassembly({ components: [] }), (e) => e.code === 'InvalidInput');
    assert.throws(() => doc.dissolveSubassembly([shaft]), (e) => e.code === 'InvalidInput', 'a missing occurrence');
  } finally {
    doc.dispose();
  }
});

test('a component moves between levels of the tree and keeps its world pose and the mates', () => {
  const { doc, block, shaft } = build('Levels');
  try {
    for (const m of shaftMates(doc, [shaft], [block], SEAT)) doc.addMate(m);
    const before = poses(doc);
    const formed = doc.formSubassembly({ components: [[shaft]], name: 'Shaft node', flexible: true });
    const node = formed.occurrence;
    assert.equal(formed.externalMates.length, 2);
    // The housing joins the flexible subassembly: its mates with the shaft are rewritten.
    const into = doc.moveToParent({ source: [block], parent: [node] });
    assert.deepEqual(into.path, [node, block]);
    assert.equal(into.dropped.length, 0);
    assert.equal(into.rewritten.length, 2);
    samePose(poses(doc).get(`${node}/${block}`), before.get(`${block}`), 1e-9, 'housing in the node');
    assert.equal(doc.solve().totalDof, 1);
    const out = doc.moveToParent({ source: [node, block], parent: [] });
    assert.deepEqual(out.path, [block]);
    samePose(poses(doc).get(`${block}`), before.get(`${block}`), 1e-9, 'housing back');
    assert.equal(doc.solve().totalDof, 1);
    assert.throws(() => doc.moveToParent({ source: [block], parent: [] }), (e) => e.code === 'InvalidInput');
    assert.throws(() => doc.moveToParent({ source: [node], parent: [node] }), (e) => e.code === 'InvalidInput');
  } finally {
    doc.dispose();
  }
});

test('a copy with mates gives the DOF of the manual mates; pending mates take new references', () => {
  const { doc, block, shaft } = build('Copy');
  const manual = build('Manual');
  try {
    for (const m of shaftMates(doc, [shaft], [block], SEAT)) doc.addMate(m);
    for (const m of shaftMates(manual.doc, [manual.shaft], [manual.block], SEAT)) manual.doc.addMate(m);
    // Manual reference: a second shaft with the same mates.
    const second = manual.doc.insertPart({ name: 'Shaft', format: 'part-json', data: fixture('shaft.json'), placement: { position: [40, 30, 20] } });
    for (const m of shaftMates(manual.doc, [second.occurrence], [manual.block], SEAT)) manual.doc.addMate(m);
    const manualDof = manual.doc.solve().totalDof;

    const report = doc.copyComponents({ components: [[shaft]], step: { position: [0, 0, 0] }, count: 1 });
    assert.equal(report.copies.length, 1);
    assert.equal(report.mates.length, 0);
    assert.equal(report.pending.length, 2);
    for (const p of report.pending) {
      assert.equal(p.freeSides.length, 1);
      assert.equal(p.copy, 1);
      const spec = p.spec;
      const side = p.freeSides[0] === 0 ? 'a' : 'b';
      assert.deepEqual(spec[side].path, [block], 'the free side keeps the old reference as a hint');
      doc.addMate(spec);
    }
    assert.equal(doc.solve().totalDof, manualDof);
    assert.equal(doc.state().mates.length, manual.doc.state().mates.length);

    // Same external references on request: no pending mates.
    const kept = doc.copyComponents({ components: [[shaft]], keepExternalReferences: true });
    assert.equal(kept.pending.length, 0);
    assert.equal(kept.mates.length, 2);
    doc.undo();
    assert.equal(doc.state().mates.length, manual.doc.state().mates.length);
    assert.throws(() => doc.copyComponents({ components: [[shaft]], count: 0 }), (e) => e.code === 'InvalidInput');
  } finally {
    manual.doc.dispose();
    doc.dispose();
  }
});

test('free movement: a 90 degree rotation about the axis of a point triple is the analytic matrix', () => {
  const doc = kernel.createDocument('Move');
  try {
    const part = doc.insertPart({ name: 'Shaft', format: 'part-json', data: fixture('shaft.json'), placement: { position: [0, 0, 0] } });
    // Points (0,0,0), (1,0,0), (0,1,0): the axis passes through (1,0,0) along (p1-p2)x(p3-p2) = (0,0,-1).
    const r = doc.moveComponents({ components: [[part.occurrence]], kind: 'rotate', points: [[0, 0, 0], [1, 0, 0], [0, 1, 0]], angle: 90 });
    // Column-major 4x4: R = [[0,1,0],[-1,0,0],[0,0,1]], translation (1,1,0).
    const want = [0, -1, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 1, 1, 0, 1];
    for (let i = 0; i < 16; ++i) assert.ok(near(r.delta.matrix[i], want[i], 1e-12), `delta[${i}]`);
    const world = poses(doc).get(`${part.occurrence}`);
    for (let i = 0; i < 16; ++i) assert.ok(near(world.matrix[i], want[i], 1e-12), `world[${i}]`);

    // Translation along an axis with a snap step; rotation with a snap angle.
    doc.moveComponents({ components: [[part.occurrence]], kind: 'translate', axis: 'x', distance: 37.4, snap: 5 });
    assert.ok(near(poses(doc).get(`${part.occurrence}`).position[0], 1 + 35, 1e-9));
    doc.moveComponents({ components: [[part.occurrence]], kind: 'translate', delta: [0, 0, 10] });
    assert.ok(near(poses(doc).get(`${part.occurrence}`).position[2], 10, 1e-9));

    // Triple alignment: the triple (0,0,0),(1,0,0),(0,1,0) goes to (5,5,5),(5,6,5),(4,5,5): 90 degrees about Z plus a shift.
    const tri = doc.moveComponents({ components: [[part.occurrence]], kind: 'triples', from: [[0, 0, 0], [1, 0, 0], [0, 1, 0]], to: [[5, 5, 5], [5, 6, 5], [4, 5, 5]] });
    const m = tri.delta.matrix;
    const apply = (p) => [0, 1, 2].map((i) => m[i] * p[0] + m[4 + i] * p[1] + m[8 + i] * p[2] + m[12 + i]);
    for (const [from, to] of [[[1, 0, 0], [5, 6, 5]], [[0, 1, 0], [4, 5, 5]], [[0, 0, 1], [5, 5, 6]]])
      apply(from).forEach((x, i) => assert.ok(near(x, to[i], 1e-9)));

    assert.throws(
      () => doc.moveComponents({ components: [[part.occurrence]], kind: 'rotate', points: [[0, 0, 0], [1, 0, 0], [2, 0, 0]], angle: 90 }),
      (e) => e.code === 'InvalidInput',
    );
    assert.throws(() => doc.moveComponents({ components: [[part.occurrence]], kind: 'spin' }), (e) => e.code === 'InvalidInput');
    doc.undo();
    doc.undo();
    doc.undo();
    assert.ok(near(poses(doc).get(`${part.occurrence}`).position[0], 1, 1e-9), 'undo restores the pose before the translation');
  } finally {
    doc.dispose();
  }
});

test('alignment by faces moves the component and adds no mate', () => {
  const { doc, block } = build('Align');
  try {
    const free = doc.insertPart({ name: 'Free shaft', format: 'part-json', data: fixture('shaft.json'), placement: { position: [200, 90, 50], axis: [1, 1, 0], angle: 30 } });
    const mates = doc.state().mates.length;
    const specs = shaftMates(doc, [free.occurrence], [block], [200, 90, 50]);
    const { placement } = doc.alignComponent({ occurrence: free.occurrence, mates: specs });
    assert.equal(doc.state().mates.length, mates, 'no mate is added');
    assert.ok(near(placement.position[0], 40, 1e-6) && near(placement.position[1], 30, 1e-6) && near(placement.position[2], 20, 1e-6));
    const axisZ = [0, 1, 2].map((i) => placement.matrix[8 + i]);
    assert.ok(near(axisZ[2], 1, 1e-6), 'the shaft axis is the bore axis');
    assert.throws(() => doc.alignComponent({ occurrence: free.occurrence, mates: [] }), (e) => e.code === 'InvalidInput');
  } finally {
    doc.dispose();
  }
});

// v34: the positions of the inactive configurations survive restructuring. The shaft stands at
// x = 40 (base), 90 (01), 160 (02) before and after forming and dissolving a flexible subassembly.
test('positions of inactive configurations follow the component; a rigid parent names what it cannot keep', () => {
  const { doc, shaft, block } = build('Configured');
  try {
    doc.setConfigurationTable({ columns: [], rows: [{ designation: '01', name: '', cells: [] }, { designation: '02', name: '', cells: [] }], active: '' });
    for (const [name, dx] of [['01', 50], ['02', 70]]) {
      doc.activateConfiguration(name);
      doc.moveComponents({ components: [[shaft]], kind: 'translate', delta: [dx, 0, 0], solve: false });
    }
    doc.activateConfiguration('');
    const x = (path, name) => {
      doc.activateConfiguration(name);
      return poses(doc).get(path.join('/')).position[0];
    };
    const expectX = (path, what) => {
      for (const [name, want] of [['01', 90], ['02', 160], ['', 40]]) assert.ok(near(x(path, name), want, 1e-9), `${what} ${name}`);
    };
    expectX([shaft], 'before');
    const formed = doc.formSubassembly({ components: [[shaft]], name: 'Node', flexible: true });
    assert.deepEqual(formed.lostConfigurations, []);
    expectX([formed.occurrence, shaft], 'flexible');
    const definitions = doc.state().definitions.length;
    const dissolved = doc.dissolveSubassembly([formed.occurrence]);
    assert.deepEqual(dissolved.lostConfigurations, []);
    assert.equal(doc.state().definitions.length, definitions - 1, 'no empty definition is left');
    expectX([shaft], 'dissolved');
    doc.setOccurrence(block, { fixed: false });
    const rigid = doc.formSubassembly({ components: [[block]], name: 'Rigid', flexible: false });
    const moved = doc.moveToParent({ source: [shaft], parent: [rigid.occurrence] });
    assert.deepEqual(moved.lostConfigurations, ['01', '02']);
  } finally {
    doc.dispose();
  }
});
