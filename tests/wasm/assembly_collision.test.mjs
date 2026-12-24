// Node check of the collision detection while dragging and of the physical movement in
// bendcore_assembly_wasm (docs/assembly/COLLISION.md): the stop at the contact at the analytic distance,
// the highlight mode, the pushing of a movable component (the move minus the gap), settings in the
// document (format v16) and their undo, the static check of the colliding pairs.
// The dragged point is the origin of the plate: a free body pulled by another point turns as well as moves (the
// solver's minimal-norm step), and here only the translation is under test.
// Parts: tests/assembly-fixtures/block.json (80 x 60 x 20, bore D20, two holes D11) and plate.json
// (100 x 60 x 20, two holes D11): their outer faces are planes, so the gaps are differences of the
// coordinates written out here.
//
//   node tests/wasm/assembly_collision.test.mjs --module <dir with bendcore_assembly.mjs>
//
// Registered in ctest as wasm_assembly_collision (cmake/wasm_assembly.cmake).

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

const moduleDir = argument('module', path.join(repo, 'build-wasm/wasm_assembly'));
const fixture = (name) => fs.readFileSync(path.join(repo, 'tests/assembly-fixtures', name), 'utf8');

function close(actual, expected, tol, what) {
  assert.ok(Math.abs(actual - expected) <= tol, `${what}: ${actual} vs ${expected} (tolerance ${tol})`);
}

let api;
let assembly;

before(async () => {
  const glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_assembly.mjs')).href);
  api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_assembly_api.mjs')).href);
  assembly = await api.loadAssembly(glue.default);
});

after(() => {
  assert.equal(assembly.info().liveDocuments, 0, 'every document created by the tests is disposed');
});

function withDoc(name, body) {
  const doc = assembly.createDocument(name);
  try {
    return body(doc);
  } finally {
    doc.dispose();
  }
}

const x = (doc, id) => doc.state().occurrences.find((o) => o.id === id).placement.position[0];

// The plate is 100 wide (x from -100 - gap to -gap), the block 80 wide (x from 0 to 80); both z 0..20, y 0..60.
function scene(doc, { gap, blockFixed = true, plateFixed = false }) {
  const block = doc.insertPart({ name: 'Block', format: 'part-json', data: fixture('block.json'), placement: { position: [0, 0, 0] }, fixed: blockFixed });
  const plate = doc.insertPart({ name: 'Plate', format: 'part-json', data: fixture('plate.json'), placement: { position: [-100 - gap, 0, 0] }, fixed: plateFixed });
  return { block: block.occurrence, plate: plate.occurrence };
}

test('settings: default off, set, round trip through the file, undo', () => {
  withDoc('Settings', (doc) => {
    assert.deepEqual(doc.state().collision, { mode: 'off', physical: false, sound: true });
    doc.setCollision({ mode: 'stop', physical: true, sound: false });
    assert.deepEqual(doc.state().collision, { mode: 'stop', physical: true, sound: false });
    const file = JSON.parse(doc.save());
    assert.ok(file.version >= 16, 'format version 16 or newer');
    assert.deepEqual(file.collision, { mode: 'stop', physical: true, sound: false });
    const { document: copy } = assembly.loadDocument(doc.save());
    try {
      assert.deepEqual(copy.state().collision, { mode: 'stop', physical: true, sound: false });
    } finally {
      copy.dispose();
    }
    doc.undo();
    assert.deepEqual(doc.state().collision, { mode: 'off', physical: false, sound: true });
    assert.equal(JSON.parse(doc.save()).collision, undefined, 'the default is not written');
    assert.throws(() => doc.setCollision({ mode: 'bounce' }), (e) => e.code === 'InvalidInput');
  });
});

test('stop at the contact: the plate stops at the gap (analytic), the pair is reported', () => {
  withDoc('Stop', (doc) => {
    const { block, plate } = scene(doc, { gap: 12 });
    doc.setCollision({ mode: 'stop' });
    doc.dragBegin(plate, [-112, 0, 0]);
    const r = doc.dragMove([-112 + 30, 0, 0]);
    assert.equal(r.collision.blocked, true);
    close(r.collision.fraction, 12 / 30, 1e-5, 'fraction = gap / move');
    assert.equal(r.collision.contacts.length, 1);
    assert.deepEqual([r.collision.contacts[0].nameA, r.collision.contacts[0].nameB].sort(), ['Block', 'Plate']);
    close(r.grabbed[0], -112 + 12, 1e-5, 'grabbed point (the plate origin) at the contact');
    doc.dragEnd();
    close(x(doc, plate), -100 - 12 + 12, 1e-5, 'plate at the contact: its right face on x = 0');
    close(x(doc, block), 0, 1e-12, 'fixed block');
    // A move shorter than the gap is not limited.
    doc.dragBegin(plate, [-100, 0, 0]);
    const free = doc.dragMove([-105, 0, 0]);
    assert.equal(free.collision.blocked, false);
    assert.equal(free.collision.contacts.length, 0);
    close(free.collision.fraction, 1, 1e-12, 'whole move accepted');
    doc.dragEnd();
    close(x(doc, plate), -100 - 5, 1e-6, 'plate moved by the whole step');
  });
});

test('highlight: the move is not limited and the colliding pair is reported; off: nothing is reported', () => {
  withDoc('Highlight', (doc) => {
    const { plate } = scene(doc, { gap: 12 });
    doc.setCollision({ mode: 'highlight' });
    doc.dragBegin(plate, [-112, 0, 0]);
    const r = doc.dragMove([-112 + 30, 0, 0]);
    assert.equal(r.collision.blocked, false);
    assert.equal(r.collision.contacts.length, 1);
    close(r.grabbed[0], -112 + 30, 1e-6, 'the move is not limited');
    doc.dragEnd();
    close(x(doc, plate), -112 + 30, 1e-6, 'plate in the block');
    doc.setCollision({ mode: 'off' });
    doc.dragBegin(plate, [-82, 0, 0]);
    const none = doc.dragMove([-87, 0, 0]);
    assert.equal(none.collision, null, 'no detection when off');
    doc.dragCancel();
  });
});

test('pushing: the dragged plate moves the free block by the move minus the gap', () => {
  withDoc('Push', (doc) => {
    const { block, plate } = scene(doc, { gap: 12, blockFixed: false });
    doc.setCollision({ mode: 'off', physical: true });
    doc.dragBegin(plate, [-112, 0, 0]);
    const r = doc.dragMove([-112 + 30, 0, 0]);
    assert.equal(r.collision.blocked, false);
    assert.deepEqual(r.collision.pushed, [block]);
    doc.dragEnd();
    close(x(doc, plate), -112 + 30, 1e-5, 'plate by the whole move');
    close(x(doc, block), 30 - 12, 2e-5, 'block by move - gap');
    doc.undo();
    close(x(doc, block), 0, 1e-12, 'one undo restores the block');
    close(x(doc, plate), -112, 1e-12, 'and the plate');
  });
});

test('pushing against a fixed block stops the move at the gap', () => {
  withDoc('Blocked', (doc) => {
    const { plate } = scene(doc, { gap: 12, blockFixed: true });
    doc.setCollision({ mode: 'off', physical: true });
    doc.dragBegin(plate, [-112, 0, 0]);
    const r = doc.dragMove([-112 + 30, 0, 0]);
    assert.equal(r.collision.blocked, true);
    assert.deepEqual(r.collision.pushed, []);
    close(r.collision.fraction, 12 / 30, 1e-5, 'stopped at the gap');
    doc.dragEnd();
    close(x(doc, plate), -100, 1e-5, 'plate at the contact');
  });
});

test('collisions(): the pairs that collide now and none for a clearance', () => {
  withDoc('Static', (doc) => {
    const { plate } = scene(doc, { gap: -10 }); // plate overlaps the block by 10 in x
    const r = doc.collisions();
    assert.equal(r.parts, 2);
    assert.equal(r.contacts.length, 1);
    assert.equal(r.contacts[0].containment, false);
    doc.setOccurrence(plate, { placement: { position: [-100 - 12, 0, 0] } });
    assert.equal(doc.collisions().contacts.length, 0, 'a gap of 12 mm');
    assert.equal(doc.collisions({ clearance: 15 }).contacts.length, 1, 'closer than the clearance of 15 mm');
    assert.equal(doc.collisions({ clearance: 5 }).contacts.length, 0);
  });
});

// Face of the part with a plane entity: normal n (unit axis) through the coordinate c along it.
function planeFace(doc, occ, axis, sign, c) {
  const def = doc.state().definitions.find((d) => d.id === doc.state().occurrences.find((o) => o.id === occ).definition);
  const found = [];
  for (let i = 0; i < def.faces; ++i) {
    const e = doc.element({ path: [occ], kind: 'face', index: i }).entity;
    if (e && e.type === 'plane' && Math.abs(e.direction[axis] - sign) < 1e-9 && Math.abs(e.point[axis] - c) < 1e-6) found.push(i);
  }
  assert.equal(found.length, 1, `plane face axis ${axis} sign ${sign} at ${c}: ${found.length} faces`);
  return { path: [occ], kind: 'face', index: found[0] };
}

test('stop at the contact of a block mated to the other one (one degree of freedom, along X)', () => {
  withDoc('Mated', (doc) => {
    const a = doc.insertPart({ name: 'A', format: 'part-json', data: fixture('block.json'), placement: { position: [0, 0, 0] }, fixed: true }).occurrence;
    const b = doc.insertPart({ name: 'B', format: 'part-json', data: fixture('block.json'), placement: { position: [100, 0, 0] } }).occurrence;
    doc.addMate({ type: 'coincident', a: planeFace(doc, b, 2, 1, 20), b: planeFace(doc, a, 2, 1, 20), alignment: 'aligned' });
    doc.addMate({ type: 'coincident', a: planeFace(doc, b, 1, -1, 0), b: planeFace(doc, a, 1, -1, 0), alignment: 'aligned' });
    assert.equal(doc.state().occurrences.find((o) => o.id === b).dof, 1);
    doc.setCollision({ mode: 'stop' });
    doc.dragBegin(b, [108, 8, 20]);
    const t0 = Date.now();
    const r = doc.dragMove([58, 8, 20]);
    const ms = Date.now() - t0;
    assert.equal(r.collision.blocked, true);
    close(r.grabbed[0], 88, 1e-4, 'grabbed point after the stop: the gap of 20 mm is used');
    close(r.collision.fraction, 20 / 50, 1e-5, 'fraction');
    doc.dragEnd();
    close(x(doc, b), 80, 1e-4, 'B touches A');
    console.log(`# mated stop step: ${ms} ms`);
  });
});

// Rotates v by the inverse of the quaternion q = [x, y, z, w].
function rotateByInverse(q, v) {
  const [qx, qy, qz, qw] = [-q[0], -q[1], -q[2], q[3]];
  const t = [2 * (qy * v[2] - qz * v[1]), 2 * (qz * v[0] - qx * v[2]), 2 * (qx * v[1] - qy * v[0])];
  return [
    v[0] + qw * t[0] + (qy * t[2] - qz * t[1]),
    v[1] + qw * t[1] + (qz * t[0] - qx * t[2]),
    v[2] + qw * t[2] + (qx * t[1] - qy * t[0]),
  ];
}

test('pushing a block that is mated to the pusher: the pusher is not pulled back (one step history)', () => {
  withDoc('MatedPush', (doc) => {
    const a = doc.insertPart({ name: 'A', format: 'part-json', data: fixture('block.json'), placement: { position: [0, 0, 0] } }).occurrence;
    const b = doc.insertPart({ name: 'B', format: 'part-json', data: fixture('block.json'), placement: { position: [100, 0, 0] } }).occurrence;
    doc.setOccurrence(a, { fixed: false });
    doc.addMate({ type: 'coincident', a: planeFace(doc, b, 2, 1, 20), b: planeFace(doc, a, 2, 1, 20), alignment: 'aligned' });
    doc.addMate({ type: 'coincident', a: planeFace(doc, b, 1, -1, 0), b: planeFace(doc, a, 1, -1, 0), alignment: 'aligned' });
    doc.setCollision({ physical: true });
    doc.dragBegin(b, [108, 8, 20]);
    const r = doc.dragMove([58, 8, 20]);
    assert.equal(r.collision.blocked, false);
    assert.deepEqual(r.collision.pushed, [a]);
    close(r.grabbed[0], 58, 1e-4, 'the grabbed point reaches the target');
    doc.dragEnd();
    // Both blocks are free and mated to each other, so the solver turns the pair a little as a whole: the
    // reference is the position of B in the frame of A (touching: 80 along the shared x axis, nothing across).
    const pa = doc.state().occurrences.find((o) => o.id === a).placement;
    const pb = doc.state().occurrences.find((o) => o.id === b).placement;
    const rel = rotateByInverse(pa.rotation, pb.position.map((v, i) => v - pa.position[i]));
    close(rel[0], 80, 1e-3, 'B touches the end face of A');
    close(rel[1], 0, 1e-3, 'and does not move sideways');
    close(rel[2], 0, 1e-3, 'nor up');
    assert.equal(doc.collisions().contacts.length, 0, 'no collision remains');
    doc.undo();
    close(x(doc, a), 0, 1e-9, 'one undo step restores A');
    close(x(doc, b), 100, 1e-9, 'and B');
  });
});

// shaft.json is a cylinder r 10 x 60, block.json has a bore r 10 at (40, 30) and is 20 thick: an exact fit.
function fit(doc, radius) {
  doc.insertPart({ name: 'Block', format: 'part-json', data: fixture('block.json'), placement: { position: [0, 0, 0] }, fixed: true });
  const data = JSON.parse(fixture('shaft.json'));
  data.features[0].sketch.constraints.find((c) => c.type === 'radius').value = String(radius);
  return doc.insertPart({ name: 'Shaft', format: 'part-json', data: JSON.stringify(data), placement: { position: [40, 30, -10] } }).occurrence;
}

test('a shaft in a bore: an exact fit and 0.005 of clearance are free, 0.005 of interference is reported with its volume', () => {
  for (const radius of [10, 9.995]) {
    withDoc('Fit', (doc) => {
      fit(doc, radius);
      assert.equal(doc.collisions().contacts.length, 0, `radius ${radius}`);
    });
  }
  withDoc('Tight', (doc) => {
    fit(doc, 10.005);
    const contacts = doc.collisions().contacts;
    assert.equal(contacts.length, 1);
    close(contacts[0].volume, Math.PI * (10.005 ** 2 - 100) * 20, 1e-3, 'common volume pi/4 (D^2 - d^2) h');
    assert.equal(contacts[0].note, '');
  });
  withDoc('Loose tolerance', (doc) => {
    fit(doc, 10.005);
    assert.equal(doc.collisions({ volumeTolerance: 100, contactTolerance: 0.1 }).contacts.length, 0, 'tolerances above the overlap');
  });
});
