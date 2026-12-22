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
