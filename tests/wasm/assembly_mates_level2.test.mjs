// Node check of the level-2 mates of bendcore_assembly_wasm (docs/assembly/SOLVER.md, section 5;
// plan A1a): limit distance with the active set (drag past the limit stops at the boundary),
// symmetry, width (centre and fraction), oriented angle with a reference direction (flip),
// rotation lock of a concentric mate, the file round trip (format version 6), undo and errors.
// References are independent: hand formulas from the world coordinates of the faces.
//
//   node tests/wasm/assembly_mates_level2.test.mjs --module <dir with bendcore_assembly.mjs>
//
// Registered in ctest as wasm_assembly_mates_level2 (cmake/wasm_assembly.cmake).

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

const moduleDir = argument('module', path.join(repo, 'build-wasm/wasm_assembly'));
const fixture = (name) => fs.readFileSync(path.join(repo, 'tests/assembly-fixtures', name), 'utf8');

const near = (a, b, tol = 1e-6) => Math.abs(a - b) <= tol;
function close(actual, expected, tol, what) {
  assert.ok(Math.abs(actual - expected) <= tol, `${what}: ${actual} vs ${expected} (tolerance ${tol})`);
}
function vecClose(a, b, tol, what) {
  for (let i = 0; i < 3; ++i) close(a[i], b[i], tol, `${what}[${i}]`);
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

function withDoc(make, body) {
  const doc = make();
  try {
    return body(doc);
  } finally {
    doc.dispose();
  }
}

// Face of the part at `pathIds` whose world entity satisfies pred; exactly one must match.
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
// Plane perpendicular to world axis `axis` (0, 1, 2) with the outward normal sign `sign`; at `level` when given.
const isPlaneOn = (axis, sign, level) => (e) =>
  e.type === 'plane' && near(e.direction[axis], sign, 1e-9) && (level === undefined || near(e.point[axis], level, 1e-6));

function occurrence(doc, id) {
  return doc.state().occurrences.find((o) => o.id === id);
}
const zAngle = (p) => 2 * Math.atan2(p.rotation[2], p.rotation[3]);
const wrap = (a) => Math.atan2(Math.sin(a), Math.cos(a));
const deg = (r) => (r * 180) / Math.PI;
const mateInfo = (doc, id) => doc.state().mates.find((m) => m.id === id);

// Housing (fixed) and a shaft on its bore axis (concentric): the shaft slides and turns.
function shaftInBore(doc) {
  const block = doc.insertPart({ name: 'Housing', format: 'part-json', data: fixture('block.json'), fixed: true });
  const shaft = doc.insertPart({
    name: 'Shaft',
    format: 'part-json',
    data: fixture('shaft.json'),
    placement: { position: [120, -40, 35], axis: [1, 1, 0], angle: 30 },
  });
  const bore = faceWhere(doc, [block.occurrence], isCylinder(10), 'bore');
  const top = faceWhere(doc, [block.occurrence], isPlaneOn(2, 1, 20), 'housing top');
  const shaftSide = faceWhere(doc, [shaft.occurrence], isCylinder(10), 'shaft side');
  const origin = occurrence(doc, shaft.occurrence).placement.position;
  const shaftEnd = faceWhere(
    doc,
    [shaft.occurrence],
    (e) => e.type === 'plane' && Math.hypot(e.point[0] - origin[0], e.point[1] - origin[1], e.point[2] - origin[2]) < 1e-6,
    'shaft end',
  );
  return { block, shaft, bore, top, shaftSide, shaftEnd };
}

describe('limit distance (active set)', () => {
  test('dragging past a limit stops at the boundary; inside the range it follows the cursor', () =>
    withDoc(
      () => assembly.createDocument('Limit'),
      (doc) => {
        const p = shaftInBore(doc);
        doc.addMate({ type: 'concentric', a: p.shaftSide, b: p.bore });
        assert.equal(doc.state().solve.totalDof, 2, 'concentric: slide and turn');
        // The end face of the shaft stays 5..25 mm above the housing top (z = 20): 25 ≤ z ≤ 45.
        const limit = doc.addMate({ type: 'limit-distance', a: p.shaftEnd, b: p.top, value: 5, max: 25 });
        let info = mateInfo(doc, limit);
        assert.equal(info.type, 'limit-distance');
        assert.equal(info.value, 5);
        assert.equal(info.max, 25);
        const z0 = occurrence(doc, p.shaft.occurrence).placement.position[2];
        assert.ok(z0 >= 25 - 1e-7 && z0 <= 45 + 1e-7, `the start position respects the limit, z = ${z0}`);
        vecClose(occurrence(doc, p.shaft.occurrence).placement.position.slice(0, 2).concat([0]), [40, 30, 0], 1e-7, 'on the bore axis');

        const grab = occurrence(doc, p.shaft.occurrence).placement.position;
        doc.dragBegin(p.shaft.occurrence, grab);
        // Past the maximum: the end face stops 25 mm above the housing top (z = 45).
        let moved = doc.dragMove([40, 30, 500]);
        assert.equal(moved.solve.success, true);
        close(moved.placement.position[2], 45, 1e-6, 'upper limit: z = 20 + 25');
        const sub = moved.solve.subsystems.find((s) => s.mates.includes(limit));
        assert.equal(sub.limits.find((l) => l.mate === limit).state, 'max');
        close(sub.limits.find((l) => l.mate === limit).measure, 25, 1e-6, 'measured gap at the maximum');
        assert.equal(sub.dof, 1, 'at the limit only the turn is left');
        // Past the minimum: z = 20 + 5.
        moved = doc.dragMove([40, 30, -500]);
        close(moved.placement.position[2], 25, 1e-6, 'lower limit: z = 20 + 5');
        assert.equal(moved.solve.subsystems.find((s) => s.mates.includes(limit)).limits[0].state, 'min');
        // Back inside the range: the limit is released and the shaft follows the cursor.
        moved = doc.dragMove([40, 30, 33]);
        close(moved.placement.position[2], 33, 1e-5, 'inside the range the cursor wins');
        assert.equal(moved.solve.subsystems.find((s) => s.mates.includes(limit)).limits[0].state, 'inactive');
        assert.equal(moved.solve.subsystems.find((s) => s.mates.includes(limit)).dof, 2);
        doc.dragMove([40, 30, 500]);
        doc.dragEnd();
        info = mateInfo(doc, limit);
        assert.equal(info.limit.state, 'max');
        close(info.limit.measure, 25, 1e-6, 'mate info: measured gap');
        close(occurrence(doc, p.shaft.occurrence).placement.position[2], 45, 1e-6, 'committed at the boundary');

        // Undo of the drag returns the start position; redo the boundary one.
        doc.undo();
        close(occurrence(doc, p.shaft.occurrence).placement.position[2], z0, 1e-9, 'undo restores z');
        doc.redo();
        close(occurrence(doc, p.shaft.occurrence).placement.position[2], 45, 1e-6, 'redo');

        // Editing the bounds re-solves: the maximum 15 pulls the shaft down to z = 35.
        doc.editMate(limit, { type: 'limit-distance', a: p.shaftEnd, b: p.top, value: 5, max: 15 });
        close(occurrence(doc, p.shaft.occurrence).placement.position[2], 35, 1e-6, 'edited bound');
      },
    ));

  test('limit-angle on a hinge: the turn stops at the bound angle', () =>
    withDoc(
      () => assembly.createDocument('LimitAngle'),
      (doc) => {
        const block = doc.insertPart({ name: 'Housing', format: 'part-json', data: fixture('block.json'), fixed: true });
        const plate = doc.insertPart({
          name: 'Plate',
          format: 'part-json',
          data: fixture('plate.json'),
          placement: { position: [300, 0, 0] },
        });
        const bore = faceWhere(doc, [block.occurrence], isCylinder(10), 'bore');
        const blockTop = faceWhere(doc, [block.occurrence], isPlaneOn(2, 1, 20), 'housing top');
        const blockSide = faceWhere(doc, [block.occurrence], isPlaneOn(0, 1), 'housing +x side');
        const plateBottom = faceWhere(doc, [plate.occurrence], isPlaneOn(2, -1, 0), 'plate bottom');
        const plateSide = faceWhere(doc, [plate.occurrence], isPlaneOn(0, 1), 'plate +x side');
        // One of the two holes of the plate on the bore axis, the plate on the housing top: a hinge.
        const holes = [];
        const def = doc.state().definitions.find((d) => d.id === occurrence(doc, plate.occurrence).definition);
        for (let i = 0; i < def.faces; ++i) {
          const e = doc.element({ path: [plate.occurrence], kind: 'face', index: i });
          if (e.entity && isCylinder(5.5)(e.entity)) holes.push({ i, x: e.entity.point[0] });
        }
        assert.equal(holes.length, 2, 'two holes');
        holes.sort((u, v) => u.x - v.x);
        const hole = { path: [plate.occurrence], kind: 'face', index: holes[0].i };
        doc.addMate({ type: 'concentric', a: hole, b: bore });
        doc.addMate({ type: 'coincident', a: plateBottom, b: blockTop });
        assert.equal(doc.state().solve.totalDof, 1, 'hinge');
        // The angle between the side normals stays in 20..70 degrees.
        const limit = doc.addMate({ type: 'limit-angle', a: plateSide, b: blockSide, value: 20, max: 70 });
        assert.equal(mateInfo(doc, limit).max, 70);
        const centre = [40, 30, 20];
        const yaw0 = zAngle(occurrence(doc, plate.occurrence).placement);
        const radius = 40;
        const ring = (angle) => [centre[0] + radius * Math.cos(angle), centre[1] + radius * Math.sin(angle), centre[2]];
        doc.dragBegin(plate.occurrence, ring(yaw0));
        const rad = (d) => (d * Math.PI) / 180;
        let moved = doc.dragMove(ring(rad(120)));
        close(deg(wrap(zAngle(moved.placement))), 70, 1e-5, 'turn stops at 70 degrees');
        const sub = moved.solve.subsystems.find((s) => s.mates.includes(limit));
        assert.equal(sub.limits[0].state, 'max');
        close(sub.limits[0].measure, rad(70), 1e-6, 'measure in radians');
        assert.equal(sub.dof, 0, 'at the bound the hinge is locked');
        moved = doc.dragMove(ring(rad(5)));
        close(deg(wrap(zAngle(moved.placement))), 20, 1e-5, 'turn stops at 20 degrees');
        assert.equal(moved.solve.subsystems.find((s) => s.mates.includes(limit)).limits[0].state, 'min');
        moved = doc.dragMove(ring(rad(45)));
        close(deg(wrap(zAngle(moved.placement))), 45, 1e-3, 'inside the range the cursor wins');
        assert.equal(moved.solve.subsystems.find((s) => s.mates.includes(limit)).limits[0].state, 'inactive');
        doc.dragEnd();
        const info = mateInfo(doc, limit);
        assert.equal(info.limit.state, 'inactive');
        close(info.limit.measure, 45, 1e-3, 'mate info: angle in degrees');
      },
    ));
});

describe('symmetry', () => {
  test('a shaft is the mirror image of another across a housing face', () =>
    withDoc(
      () => assembly.createDocument('Symmetric'),
      (doc) => {
        const block = doc.insertPart({ name: 'Housing', format: 'part-json', data: fixture('block.json'), fixed: true });
        const left = doc.insertPart({
          name: 'Left',
          format: 'part-json',
          data: fixture('shaft.json'),
          placement: { position: [20, 15, 0] },
          fixed: true,
        });
        const right = doc.insertPart({
          name: 'Right',
          format: 'part-json',
          data: fixture('shaft.json'),
          placement: { position: [150, -30, 10], axis: [1, 0, 0], angle: 5 },
        });
        const mirror = faceWhere(doc, [block.occurrence], isPlaneOn(0, 1), 'housing +x face');
        const planeX = doc.element(mirror).entity.point[0];
        const sideLeft = faceWhere(doc, [left.occurrence], isCylinder(10), 'left side');
        const sideRight = faceWhere(doc, [right.occurrence], isCylinder(10), 'right side');
        const id = doc.addMate({ type: 'symmetric', a: sideLeft, b: sideRight, extra: [mirror], alignment: 'aligned' });
        const info = mateInfo(doc, id);
        assert.equal(info.extra.length, 1);
        assert.equal(info.status, 'solved');
        // Axis of the left shaft x = 20, y = 15 → mirror image across x = planeX: x = 2·planeX − 20, y = 15.
        const p = occurrence(doc, right.occurrence).placement.position;
        close(p[0], 2 * planeX - 20, 1e-6, 'mirrored x');
        close(p[1], 15, 1e-6, 'y on the mirrored axis');
        close(doc.element(sideRight).entity.direction[2] ** 2, 1, 1e-9, 'axis stays vertical (z is in the mirror plane)');
        assert.equal(doc.state().solve.totalDof, 2, 'slide along the axis and turn about it');
        doc.undo();
        assert.equal(doc.state().mates.length, 0);
        doc.redo();
        assert.equal(doc.state().mates.length, 1);
      },
    ));
});

describe('width', () => {
  test('the plate is centred on the housing, or placed at a fraction', () =>
    withDoc(
      () => assembly.createDocument('Width'),
      (doc) => {
        const block = doc.insertPart({ name: 'Housing', format: 'part-json', data: fixture('block.json'), fixed: true });
        const plate = doc.insertPart({
          name: 'Plate',
          format: 'part-json',
          data: fixture('plate.json'),
          placement: { position: [200, 10, 50] },
        });
        const a1 = faceWhere(doc, [block.occurrence], isPlaneOn(0, 1), 'housing +x');
        const a2 = faceWhere(doc, [block.occurrence], isPlaneOn(0, -1), 'housing -x');
        const b1 = faceWhere(doc, [plate.occurrence], isPlaneOn(0, -1), 'plate -x');
        const b2 = faceWhere(doc, [plate.occurrence], isPlaneOn(0, 1), 'plate +x');
        const xa1 = doc.element(a1).entity.point[0];
        const xa2 = doc.element(a2).entity.point[0];
        const spec = { type: 'width', a: a1, b: b1, extra: [a2, b2], value: 0.5 };
        const id = doc.addMate(spec);
        const mid = () => (doc.element(b1).entity.point[0] + doc.element(b2).entity.point[0]) / 2;
        close(mid(), (xa1 + xa2) / 2, 1e-6, 'centre of the plate faces = centre of the housing faces');
        assert.equal(doc.state().solve.totalDof, 3);
        // The share is counted from the face of the first plane of the pair a: 0.25 of the way to a2.
        doc.editMate(id, { ...spec, value: 0.25 });
        close(mid(), xa1 + 0.25 * (xa2 - xa1), 1e-6, 'fraction 0.25');
        // Faces of a pair on different occurrences are rejected, the document stays unchanged.
        const depth = doc.state().history.depth;
        assert.throws(() => doc.addMate({ ...spec, extra: [b2, b2] }), (e) => e.code === 'InvalidInput');
        assert.throws(() => doc.addMate({ ...spec, extra: [a2] }), (e) => e.code === 'InvalidInput');
        assert.equal(doc.state().history.depth, depth);
      },
    ));
});

describe('oriented angle', () => {
  test('a reference direction gives the signed rotation; flip reverses it', () =>
    withDoc(
      () => assembly.createDocument('Oriented'),
      (doc) => {
        const block = doc.insertPart({ name: 'Housing', format: 'part-json', data: fixture('block.json'), fixed: true });
        const plate = doc.insertPart({
          name: 'Plate',
          format: 'part-json',
          data: fixture('plate.json'),
          placement: { position: [150, 0, 40] },
        });
        const blockTop = faceWhere(doc, [block.occurrence], isPlaneOn(2, 1, 20), 'housing top');
        const blockSide = faceWhere(doc, [block.occurrence], isPlaneOn(0, 1), 'housing +x side');
        const plateBottom = faceWhere(doc, [plate.occurrence], isPlaneOn(2, -1, 0), 'plate bottom');
        const plateSide = faceWhere(doc, [plate.occurrence], isPlaneOn(0, 1), 'plate +x side');
        doc.addMate({ type: 'coincident', a: plateBottom, b: blockTop });
        assert.equal(doc.state().solve.totalDof, 3, 'plate on a plane: two slides and a turn');
        const spec = { type: 'angle', a: blockSide, b: plateSide, extra: [blockTop], value: 30, alignment: 'aligned' };
        const id = doc.addMate(spec);
        close(deg(wrap(zAngle(occurrence(doc, plate.occurrence).placement))), 30, 1e-6, '+30 degrees about the reference');
        assert.equal(doc.state().solve.totalDof, 2);
        doc.editMate(id, { ...spec, alignment: 'anti-aligned' });
        close(deg(wrap(zAngle(occurrence(doc, plate.occurrence).placement))), -30, 1e-6, 'flipped: -30 degrees');
        assert.equal(mateInfo(doc, id).extra.length, 1);
        // Without the reference the angle is unsigned: either side satisfies it.
        doc.editMate(id, { type: 'angle', a: blockSide, b: plateSide, value: 30 });
        close(Math.abs(deg(wrap(zAngle(occurrence(doc, plate.occurrence).placement)))), 30, 1e-6, 'unsigned angle');
        assert.equal(mateInfo(doc, id).extra.length, 0);
      },
    ));
});

describe('rotation lock of a concentric mate', () => {
  test('removes the turn: 2 DOF → 1 DOF', () =>
    withDoc(
      () => assembly.createDocument('Lock'),
      (doc) => {
        const p = shaftInBore(doc);
        const id = doc.addMate({ type: 'concentric', a: p.shaftSide, b: p.bore });
        assert.equal(doc.state().solve.totalDof, 2);
        const before = zAngle(occurrence(doc, p.shaft.occurrence).placement);
        doc.editMate(id, { type: 'concentric', a: p.shaftSide, b: p.bore, lockRotation: true });
        assert.equal(mateInfo(doc, id).lockRotation, true);
        assert.equal(doc.state().solve.totalDof, 1, 'only the slide is left');
        // A drag tries to turn the shaft about its axis: the angle does not change.
        const origin = occurrence(doc, p.shaft.occurrence).placement.position;
        doc.dragBegin(p.shaft.occurrence, [origin[0] + 10, origin[1], origin[2] + 30]);
        const moved = doc.dragMove([origin[0], origin[1] + 10, origin[2] + 30]);
        close(wrap(zAngle(moved.placement) - before), 0, 1e-6, 'the rotation is locked');
        doc.dragCancel();
      },
    ));
});

describe('file format version 6', () => {
  test('level-2 mates survive save and load', () =>
    withDoc(
      () => assembly.createDocument('Roundtrip'),
      (doc) => {
        const p = shaftInBore(doc);
        doc.addMate({ type: 'concentric', a: p.shaftSide, b: p.bore, lockRotation: true });
        const limit = doc.addMate({ type: 'limit-distance', a: p.shaftEnd, b: p.top, value: 5, max: 25 });
        const saved = doc.save();
        assert.equal(JSON.parse(saved).version, 6);
        const { document: copy, report } = assembly.loadDocument(saved);
        try {
          assert.equal(report.migrated, false);
          assert.equal(report.fileVersion, 6);
          const mates = copy.state().mates;
          assert.equal(mates.length, 2);
          assert.equal(mates[0].lockRotation, true);
          const lim = mates.find((m) => m.id === limit);
          assert.equal(lim.type, 'limit-distance');
          assert.equal(lim.value, 5);
          assert.equal(lim.max, 25);
          vecClose(
            occurrence(copy, p.shaft.occurrence).placement.position,
            occurrence(doc, p.shaft.occurrence).placement.position,
            1e-7,
            'same placement after loading',
          );
        } finally {
          copy.dispose();
        }
      },
    ));

  test('diagnosed errors', () =>
    withDoc(
      () => assembly.createDocument('Errors'),
      (doc) => {
        const p = shaftInBore(doc);
        const depth = doc.state().history.depth;
        assert.throws(() => doc.addMate({ type: 'limit-distance', a: p.shaftEnd, b: p.top, value: 25, max: 5 }), (e) => e.code === 'InvalidInput');
        assert.throws(() => doc.addMate({ type: 'symmetric', a: p.shaftSide, b: p.bore }), (e) => e.code === 'InvalidInput');
        assert.throws(() => doc.addMate({ type: 'limit-angle', a: p.shaftEnd, b: p.top, value: 10, max: 400 }), (e) => e.code === 'InvalidInput');
        assert.throws(() => doc.addMate({ type: 'concentric', a: p.shaftSide, b: p.bore, extra: [p.top] }), (e) => e.code === 'InvalidInput');
        assert.equal(doc.state().history.depth, depth, 'a rejected mate is not a history step');
      },
    ));
});
