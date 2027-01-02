// Node check of the motion study in bendcore_assembly_wasm (docs/assembly/MOTION.md, plan C2): motors on a
// mate with the three laws, the study on a copy of the document (arrays of samples), the analytic velocity of
// a linear drive, the collision report "time - pair", the trajectory as a sketch curve, the keyframe
// animation, and the document format v19 (round trip, undo, rejection of bad input).
// Parts: tests/assembly-fixtures/block.json (80 x 60 x 20). B is mated on the top and the front of A and slides
// along X; the Distance mate between their side faces (gap 20 at the start) is driven by a linear motor.
//
//   node tests/wasm/assembly_motion.test.mjs --module <dir with bendcore_assembly.mjs>
//
// Registered in ctest as wasm_assembly_motion (cmake/wasm_assembly.cmake).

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

// Block A fixed at the origin, block B at x = 100 sliding along X (two coincident mates), the Distance mate
// between the right face of A (x = 80) and the left face of B (x = 100): the gap of 20 mm.
function slider(doc) {
  const a = doc.insertPart({ name: 'A', format: 'part-json', data: fixture('block.json'), placement: { position: [0, 0, 0] }, fixed: true }).occurrence;
  const b = doc.insertPart({ name: 'B', format: 'part-json', data: fixture('block.json'), placement: { position: [100, 0, 0] } }).occurrence;
  doc.addMate({ type: 'coincident', a: planeFace(doc, b, 2, 1, 20), b: planeFace(doc, a, 2, 1, 20), alignment: 'aligned' });
  doc.addMate({ type: 'coincident', a: planeFace(doc, b, 1, -1, 0), b: planeFace(doc, a, 1, -1, 0), alignment: 'aligned' });
  const gap = doc.addMate({ type: 'distance', a: planeFace(doc, b, 0, -1, 100), b: planeFace(doc, a, 0, 1, 80), value: 20 });
  return { a, b, gap };
}

function withDoc(name, body) {
  const doc = assembly.createDocument(name);
  try {
    return body(doc);
  } finally {
    doc.dispose();
  }
}

const bx = (doc, id) => doc.state().occurrences.find((o) => o.id === id).placement.position[0];

test('a linear motor: laws, the study on a copy, velocity and acceleration of a point', () => {
  withDoc('Linear', (doc) => {
    const { b, gap } = slider(doc);
    close(doc.measureMate(gap).value, 20, 1e-6, 'measured gap');
    assert.equal(doc.measureMate(gap).kind, 'linear');
    // A constant speed of -4 mm/s from the current gap: B approaches A (and stays clear for 5 s).
    const motor = doc.addMotor({ mate: gap, name: 'Slide', law: { kind: 'constant', start: 20, speed: -3 } });
    doc.setMotionStudy({ duration: 5, steps: 10, probes: [{ name: 'Corner', path: [b], point: [0, 0, 0] }] });
    const s = doc.state();
    assert.equal(s.motors.length, 1);
    assert.equal(s.motors[0].kind, 'linear');
    assert.equal(s.motionStudy.probes[0].id, 'Probe001');
    const before = bx(doc, b);
    const run = doc.runMotion({ derivatives: true, collisions: false, recordPoses: true });
    assert.equal(run.completed, true, run.failure);
    assert.equal(run.times.length, 11);
    assert.equal(run.motors[0], motor);
    // B's origin: x = 100 - 3 t (the gap shrinks by 3 mm each second), the velocity is -3, the acceleration 0.
    for (let i = 0; i < run.times.length; ++i) {
      const t = run.times[i];
      close(run.motorValues[i], 20 - 3 * t, 1e-9, `motor value at ${t}`);
      close(run.probePositions[i * 3], 100 - 3 * t, 1e-6, `x at ${t}`);
      close(run.probeVelocities[i * 3], -3, 1e-5, `vx at ${t}`);
      close(run.probeAccelerations[i * 3], 0, 1e-3, `ax at ${t}`);
      assert.equal(run.derivativesOk[i], 1);
      assert.equal(run.dof[i], 0, 'a driven mate leaves no freedom');
    }
    // The pose of B in the arrays is the world pose: the last sample x = 85.
    const q = run.parts.findIndex((p) => p.length === 1 && p[0] === b);
    assert.ok(q >= 0);
    close(run.poses[(run.times.length - 1) * run.parts.length * 7 + q * 7], 85, 1e-6, 'pose of B at the end');
    assert.equal(bx(doc, b), before, 'the study does not change the document');
    assert.deepEqual(run.collisions, []);
    // A table law with a smooth interpolation reaches its values; an expression of $t does too.
    doc.editMotor(motor, { law: { kind: 'table', table: [[0, 20], [2, 30], [5, 20]], smooth: true } });
    const table = doc.runMotion({ derivatives: false, collisions: false });
    close(table.motorValues[4], 30, 1e-9, 'table value at t = 2');
    close(table.motorValues[10], 20, 1e-9, 'table value at t = 5');
    doc.editMotor(motor, { law: { kind: 'expression', expression: '20 + 10 * sin(90 * $t / 5)' } });
    const expr = doc.runMotion({ derivatives: false, collisions: false });
    close(expr.motorValues[10], 30, 1e-9, 'expression at t = 5');
    close(expr.motorValues[5], 20 + 10 * Math.sin(Math.PI / 4), 1e-9, 'expression at t = 2.5');
    assert.throws(() => doc.editMotor(motor, { law: { kind: 'expression', expression: '20 + q' } }), (e) => e.code === 'InvalidInput');
    assert.throws(() => doc.editMotor(motor, { law: { kind: 'table', table: [[0, 1], [0, 2]] } }), (e) => e.code === 'InvalidInput');
  });
});

test('the collision report along the motion: the contact at the analytic time, the pair', () => {
  withDoc('Collisions', (doc) => {
    const { gap } = slider(doc);
    doc.addMotor({ mate: gap, law: { kind: 'constant', start: 20, speed: -5 } });
    doc.setMotionStudy({ duration: 8, steps: 16 });
    const run = doc.runMotion({ derivatives: false, collisions: true });
    assert.equal(run.completed, true, run.failure);
    assert.equal(run.collisions.length, 1);
    const e = run.collisions[0];
    assert.deepEqual([e.nameA, e.nameB].sort(), ['A', 'B']);
    // The gap of 20 mm closes at 5 mm/s: the blocks meet at t = 4 s (the faces touch, then overlap).
    close(e.start, 4, 1e-3, 'start of the collision');
    assert.equal(e.open, true);
    assert.equal(e.atStart, false);
  });
});

test('document: motors, study and animation in the file (format v19), undo, rejected input', () => {
  withDoc('Format', (doc) => {
    const { a, b, gap } = slider(doc);
    const motor = doc.addMotor({ mate: gap, law: { kind: 'constant', start: 20, speed: 1 } });
    doc.setMotionStudy({ duration: 3, steps: 6, probes: [{ name: 'P', path: [b], point: [1, 2, 3] }] });
    doc.setAnimation({
      fps: 24,
      keyframes: [
        { time: 0, label: 'Start', ease: 'smooth', placements: [{ occurrence: b, placement: { position: [100, 0, 0], rotation: [0, 0, 0, 1] } }], visibility: [{ occurrence: a, visible: true }], camera: { position: [0, -300, 100], target: [40, 30, 10] }, explode: { view: -1, progress: 0 } },
        { time: 2, placements: [{ occurrence: b, placement: { position: [180, 0, 0], rotation: [0, 0, 0, 1] } }], visibility: [{ occurrence: a, visible: false }], camera: { position: [200, -300, 100], target: [40, 30, 10] }, explode: { view: -1, progress: 1 } },
      ],
    });
    const file = JSON.parse(doc.save());
    assert.ok(file.version >= 19, 'format version 19 or newer');
    assert.equal(file.motors.length, 1);
    assert.equal(file.motionStudy.probes.length, 1);
    assert.equal(file.animation.keyframes.length, 2);
    const { document: copy } = assembly.loadDocument(doc.save());
    try {
      assert.deepEqual(copy.state().motors, doc.state().motors);
      assert.deepEqual(copy.state().motionStudy, doc.state().motionStudy);
      assert.deepEqual(copy.state().animation, doc.state().animation);
    } finally {
      copy.dispose();
    }
    // The animation between the keys (the ease of the first key is smooth: the midpoint is the same).
    const frames = doc.sampleAnimation([0, 1, 2, 5, 0.5]);
    assert.equal(frames.length, 5);
    const posB = (f) => f.placements.find((p) => p.occurrence === b).placement.position[0];
    close(posB(frames[0]), 100, 1e-9, 'x at 0');
    close(posB(frames[1]), 140, 1e-9, 'x at 1 (smooth ease: the midpoint)');
    close(posB(frames[3]), 180, 1e-9, 'x after the last key');
    // Smooth ease 3u^2 - 2u^3 at u = 0.25: 0.15625 of the 80 mm.
    close(posB(frames[4]), 100 + 80 * 0.15625, 1e-9, 'x at 0.5 (smooth)');
    assert.equal(frames[0].camera.position[0], 0);
    close(frames[1].camera.position[0], 100, 1e-9, 'camera at 1');
    close(frames[1].explode.progress, 0.5, 1e-9, 'explode at 1');
    // Bad input is refused with a code, nothing changes.
    assert.throws(() => doc.addMotor({ mate: 99999, law: { kind: 'constant' } }), (e) => e.code === 'InvalidInput' || e.code === 'NotFound');
    assert.throws(() => doc.setMotionStudy({ duration: -1 }), (e) => e.code === 'InvalidInput');
    assert.throws(() => doc.setAnimation({ keyframes: [{ time: 1 }, { time: 1 }] }), (e) => e.code === 'InvalidInput');
    assert.throws(() => doc.setMotionStudy({ probes: [{ path: [987654], point: [0, 0, 0] }] }), (e) => e.code === 'InvalidInput' || e.code === 'NotFound');
    // Removing the mate removes its motor; undo restores both.
    doc.removeMotor(motor);
    assert.equal(doc.state().motors.length, 0);
    doc.undo();
    assert.equal(doc.state().motors.length, 1);
    doc.removeMate(gap);
    assert.equal(doc.state().motors.length, 0, 'a motor of a removed mate is removed');
    doc.undo();
    assert.equal(doc.state().motors.length, 1);
  });
});

test('a trajectory as a sketch curve: a closed circle, an open arc; the plane frame', () => {
  const circle = [];
  for (let k = 0; k <= 72; ++k) circle.push([30 * Math.cos((k * 5 * Math.PI) / 180), 30 * Math.sin((k * 5 * Math.PI) / 180), 7]);
  const ring = assembly.traceSketch({ points: circle, origin: [0, 0, 7], tolerance: 0.15 });
  assert.equal(ring.closed, true);
  assert.ok(ring.points.length < circle.length, 'the points are reduced');
  close(ring.planeDeviation, 0, 1e-9, 'the circle lies in the plane');
  close(ring.length, 2 * Math.PI * 30, 0.5, 'length of the polyline');
  assert.equal(ring.sketch.geometry.length, 2, 'two splines make a closed loop');
  assert.ok(ring.sketch.geometry.every((g) => g.type === 'interpolated-spline' && g.construction === false));
  assert.ok(ring.sketch.points.every((p) => p.fixed === true && typeof p.x === 'string'));
  const arc = assembly.traceSketch({ points: circle.slice(0, 19).flat(), origin: [0, 0, 7] });
  assert.equal(arc.closed, false);
  assert.equal(arc.sketch.geometry.length, 1);
  assert.equal(arc.sketch.geometry[0].construction, true, 'an open curve is a guide, not a profile');
  assert.throws(() => assembly.traceSketch({ points: [[0, 0, 0]] }), (e) => e.code === 'InvalidInput');
});
