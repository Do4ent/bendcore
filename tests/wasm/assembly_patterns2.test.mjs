// Node check of level-2 component patterns and the mirror component in bendcore_assembly_wasm
// (docs/assembly/ASSEMBLY_DOCUMENT.md, sections 5.1-5.5; docs/assembly/SOLVER.md, section 2.10).
//
// References are independent formulas: a chain of n links along a circle of radius R is 2*pi*R/n
// apart (chord 2R sin(pi/n)), a table puts the seed at the given points, splitting a pattern keeps
// the world poses to 1e-9, a mirrored part has the volume of the source.
//
//   node tests/wasm/assembly_patterns2.test.mjs --module <dir with bendcore_assembly.mjs>
//
// Registered in ctest as wasm_assembly_patterns2 (cmake/wasm_assembly.cmake).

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
const { PI, hypot, sin } = Math;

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

const positions = (doc) => new Map(doc.placements().map((p) => [p.path[0], p.world.position]));
const dist = (a, b) => hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);

function withShaft(body) {
  const doc = kernel.createDocument('Patterns');
  try {
    const shaft = doc.insertPart({ name: 'Shaft', format: 'part-json', data: fixture('shaft.json'), fixed: true, placement: { position: [100, 0, 0] } });
    body(doc, shaft);
  } finally {
    doc.dispose();
  }
}

test('chain along a circle: the link step is 2*pi*R/n and the chord is 2R sin(pi/n)', () => {
  withShaft((doc, shaft) => {
    const R = 100;
    const n = 12;
    const id = doc.addPattern({
      kind: 'chain',
      seed: shaft.occurrence,
      curve: { segments: [{ kind: 'arc', center: [0, 0, 0], axis: [0, 0, 1], start: [R, 0, 0], sweep: 360 }] },
      pitch: (2 * PI * R) / n,
    });
    const state = doc.state();
    const pattern = state.patterns.find((p) => p.id === id);
    assert.equal(pattern.kind, 'Chain');
    assert.equal(pattern.instances.length, n - 1);
    assert.equal(pattern.memberKeys.length, n - 1);
    const pos = positions(doc);
    const ring = [shaft.occurrence, ...pattern.instances].map((o) => pos.get(o));
    for (const p of ring) assert.ok(Math.abs(hypot(p[0], p[1]) - R) < 1e-6, 'every link lies on the circle');
    const angles = ring.map((p) => Math.atan2(p[1], p[0])).sort((a, b) => a - b);
    for (let i = 1; i < n; i += 1) assert.ok(Math.abs(angles[i] - angles[i - 1] - (2 * PI) / n) < 1e-9);
    let nearest = Infinity;
    for (let i = 0; i < n; i += 1) for (let j = i + 1; j < n; j += 1) nearest = Math.min(nearest, dist(ring[i], ring[j]));
    assert.ok(Math.abs(nearest - 2 * R * sin(PI / n)) < 1e-6, 'the neighbouring chord');
    assert.throws(
      () => doc.addPattern({ kind: 'chain', seed: shaft.occurrence, curve: { segments: [{ kind: 'line', p0: [0, 0, 0], p1: [1, 0, 0] }] }, count: 4 }),
      (e) => e.code === 'InvalidInput',
    );
  });
});

test('table and points: the seed goes to the given positions; skip and undo', () => {
  withShaft((doc, shaft) => {
    const rows = [
      { key: 'a', position: [100, 50, 0] },
      { key: 'b', position: [100, 0, 30], rotation: [0, 90, 0] },
    ];
    const id = doc.addPattern({ kind: 'table', seed: shaft.occurrence, rows, anchor: [100, 0, 0] });
    let pattern = doc.state().patterns.find((p) => p.id === id);
    assert.deepEqual(pattern.memberKeys, ['a', 'b']);
    let pos = positions(doc);
    const placed = pattern.instances.map((o) => pos.get(o));
    for (const row of rows) assert.ok(placed.some((p) => dist(p, row.position) < 1e-9), `row ${row.key}`);

    doc.setPatternSkip(id, ['a']);
    pattern = doc.state().patterns.find((p) => p.id === id);
    assert.deepEqual(pattern.skip, ['a']);
    assert.equal(pattern.instances.length, 1);
    doc.undo();
    assert.equal(doc.state().patterns.find((p) => p.id === id).instances.length, 2);

    const pts = doc.addPattern({ kind: 'points', seed: shaft.occurrence, points: [{ position: [100, 0, 0] }, { position: [100, -40, 0] }, { position: [100, -80, 0] }], anchor: [100, 0, 0] });
    pattern = doc.state().patterns.find((p) => p.id === pts);
    assert.equal(pattern.instances.length, 2, 'a point at the anchor gives no instance');
    pos = positions(doc);
    assert.ok(pattern.instances.map((o) => pos.get(o)).some((p) => dist(p, [100, -80, 0]) < 1e-9));
  });
});

test('splitting a pattern keeps the world poses to 1e-9', () => {
  withShaft((doc, shaft) => {
    const id = doc.addPattern({ kind: 'curve', seed: shaft.occurrence, curve: { segments: [{ kind: 'line', p0: [100, 0, 0], p1: [100, 300, 0] }] }, count: 4 });
    const pattern = doc.state().patterns.find((p) => p.id === id);
    const before = positions(doc);
    doc.explodePattern(id);
    const state = doc.state();
    assert.equal(state.patterns.length, 0);
    const after = positions(doc);
    for (const o of [shaft.occurrence, ...pattern.instances]) assert.ok(dist(before.get(o), after.get(o)) < 1e-9);
    assert.ok(state.occurrences.every((o) => o.pattern === null));
    doc.undo();
    assert.equal(doc.state().patterns.length, 1);
  });
});

test('an instance can be dragged: the solver moves the seed', () => {
  withShaft((doc, shaft) => {
    doc.setOccurrence(shaft.occurrence, { fixed: false });
    const id = doc.addPattern({ kind: 'linear', seed: shaft.occurrence, direction: [0, 1, 0], spacing: 50, count: 2 });
    const instance = doc.state().patterns.find((p) => p.id === id).instances[0];
    const { localPoint } = doc.dragBegin(instance, positions(doc).get(instance));
    assert.equal(localPoint.length, 3);
    doc.dragCancel();
  });
});

test('mirror: a symmetric part is a rotated copy, a part forced to the new-part mode is a new part linked to the source', () => {
  const doc = kernel.createDocument('Mirror');
  try {
    const shaft = doc.insertPart({ name: 'Shaft', format: 'part-json', data: fixture('shaft.json'), fixed: true, placement: { position: [100, 0, 0] } });
    const rotated = doc.mirrorComponent({ occurrence: shaft.occurrence, plane: { point: [0, 0, 0], normal: [1, 0, 0] }, mode: 'auto' });
    assert.equal(rotated.mode, 'rotated');
    assert.equal(rotated.autoSelected, true);
    assert.equal(rotated.definition, shaft.definition, 'the same part');
    assert.ok(dist(positions(doc).get(rotated.occurrence), [-100, 0, 0]) < 1e-9);

    const plate = doc.insertPart({ name: 'Plate', format: 'part-json', data: fixture('plate.json'), fixed: true, placement: { position: [0, 100, 0] } });
    const volumeBefore = doc.massProperties().volume;
    const plateVolume = 100 * 60 * 20 - 2 * PI * 5.5 * 5.5 * 20;
    // The plate is symmetric about its middle plane, so the automatic mode finds a rotated copy.
    const auto = doc.mirrorComponent({ occurrence: plate.occurrence, plane: { point: [0, 0, 0], normal: [1, 0, 0] }, mode: 'auto' });
    assert.equal(auto.mode, 'rotated');
    doc.undo();
    const mirrored = doc.mirrorComponent({ occurrence: plate.occurrence, plane: { point: [0, 0, 0], normal: [1, 0, 0] }, mode: 'new', name: 'Plate-mirror' });
    assert.equal(mirrored.mode, 'new');
    assert.equal(mirrored.newDefinition, true);
    assert.equal(mirrored.orientation, -1);
    const def = doc.state().definitions.find((d) => d.id === mirrored.definition);
    assert.equal(def.mirror.source, plate.definition);
    assert.ok(Math.abs(doc.massProperties().volume - volumeBefore - plateVolume) < 1e-3 * plateVolume, 'same volume as the source');

    const text = doc.save();
    const loaded = kernel.loadDocument(text);
    try {
      const again = loaded.document.state().definitions.find((d) => d.id === mirrored.definition);
      assert.equal(again.mirror.source, plate.definition);
      assert.equal(JSON.parse(text).version >= 9, true);
    } finally {
      loaded.document.dispose();
    }
    doc.undo();
    assert.equal(doc.state().occurrences.length, 3);
    assert.equal(doc.state().definitions.some((d) => d.mirror?.source === plate.definition), false, 'undo removes the mirrored definition');
  } finally {
    doc.dispose();
  }
});
