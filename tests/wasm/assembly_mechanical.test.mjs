// Node check of the mechanical mates of bendcore_assembly_wasm (docs/assembly/SOLVER.md, section 2.2;
// plan A2): screw (displacement per turn, both hands, 101 drag points), rack and pinion (s = r*theta),
// hinge with angle limits, linear coupling, cam (point on a face), path (point on a circle edge),
// the file round trip (format version 11), undo and errors.
// References are independent: hand formulas from the world coordinates of the dragged parts.
//
//   node tests/wasm/assembly_mechanical.test.mjs --module <dir with bendcore_assembly.mjs>
//
// Registered in ctest as wasm_assembly_mechanical (cmake/wasm_assembly.cmake).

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


// Housing (fixed) with a bore on the vertical axis x = 40, y = 30 and a free shaft above it.
function housing(doc) {
  const block = doc.insertPart({ name: 'Housing', format: 'part-json', data: fixture('block.json'), fixed: true });
  const bore = faceWhere(doc, [block.occurrence], isCylinder(10), 'bore');
  const top = faceWhere(doc, [block.occurrence], isPlaneOn(2, 1, 20), 'housing top');
  return { block, bore, top };
}
function shaftAt(doc, name, position, placement = {}) {
  const shaft = doc.insertPart({ name, format: 'part-json', data: fixture('shaft.json'), placement: { position, ...placement } });
  // A vertex of the shaft (the seam point of its end circle): the point follower of cam and path.
  const end = { path: [shaft.occurrence], kind: 'vertex', index: 0 };
  return { shaft, end, side: faceWhere(doc, [shaft.occurrence], isCylinder(10), `${name} side`) };
}
const vertexPoint = (doc, s) => doc.element(s.end).entity.point;
const pos = (doc, id) => occurrence(doc, id).placement.position;

describe('screw', () => {
  for (const left of [false, true]) {
    test(`${left ? 'left' : 'right'}-handed: the shaft turns 2*pi per pitch along the bore (101 points, 2 turns)`, () =>
      withDoc(
        () => assembly.createDocument('Screw'),
        (doc) => {
          const h = housing(doc);
          const s = shaftAt(doc, 'Screw', [40, 30, 35]);
          const pitch = 4;
          const id = doc.addMate({ type: 'screw', a: s.side, b: h.bore, value: pitch, leftHanded: left });
          const info = mateInfo(doc, id);
          assert.equal(info.type, 'screw');
          assert.equal(info.value, pitch);
          assert.equal(!!info.leftHanded, left);
          assert.equal(doc.state().solve.totalDof, 1, 'one DOF: the helical motion');
          const z0 = pos(doc, s.shaft.occurrence)[2];
          const a0 = zAngle(occurrence(doc, s.shaft.occurrence).placement);
          const grab = pos(doc, s.shaft.occurrence);
          doc.dragBegin(s.shaft.occurrence, grab);
          const sign = left ? -1 : 1;
          for (let k = 0; k <= 100; ++k) {
            // Up to 2 turns of 4 mm, but never exactly half a pitch away from a lattice point.
            const dz = (k / 100) * 2 * pitch * 0.999;
            const moved = doc.dragMove([grab[0], grab[1], z0 + dz]);
            assert.equal(moved.solve.success, true, `point ${k}`);
            close(moved.placement.position[2] - z0, dz, 1e-4, `axial displacement, point ${k}`);
            close(wrap(zAngle(moved.placement) - a0 - sign * (2 * Math.PI * dz) / pitch), 0, 1e-4, `turn angle, point ${k}`);
          }
          doc.dragCancel();
        },
      ));
  }

  test('undo and redo of the mate, save and load keep the pitch and the hand', () =>
    withDoc(
      () => assembly.createDocument('ScrewIO'),
      (doc) => {
        const h = housing(doc);
        const s = shaftAt(doc, 'Screw', [40, 30, 35]);
        const id = doc.addMate({ type: 'screw', a: s.side, b: h.bore, value: 3, leftHanded: true });
        const saved = doc.save();
        assert.ok(JSON.parse(saved).version >= 11);
        const { document: copy, report } = assembly.loadDocument(saved);
        try {
          assert.equal(report.migrated, false);
          const m = copy.state().mates.find((x) => x.id === id);
          assert.equal(m.type, 'screw');
          assert.equal(m.value, 3);
          assert.equal(m.leftHanded, true);
        } finally {
          copy.dispose();
        }
        doc.undo();
        assert.equal(doc.state().mates.length, 0);
        doc.redo();
        assert.equal(mateInfo(doc, id).type, 'screw');
        assert.throws(() => doc.addMate({ type: 'screw', a: s.side, b: h.bore, value: 0 }), (e) => e.code === 'InvalidInput');
      },
    ));
});

describe('rack and pinion', () => {
  test('the pinion turns by s / r while the rack is dragged (101 points)', () =>
    withDoc(
      () => assembly.createDocument('Rack'),
      (doc) => {
        const h = housing(doc);
        const pinion = shaftAt(doc, 'Pinion', [40, 30, 35]);
        doc.addMate({ type: 'concentric', a: pinion.side, b: h.bore });
        const rack = shaftAt(doc, 'Rack', [100, 0, 100], { axis: [1, 0, 0], angle: 90 });
        const r = 10;
        // The rack is guided: its axis stays parallel to the housing edge along y (otherwise the
        // solver may satisfy the law by turning the rack, which the mate does not forbid).
        doc.addMate({ type: 'parallel', a: rack.side, b: { path: [h.block.occurrence], kind: 'edge', index: 5 } });
        const id = doc.addMate({ type: 'rack-pinion', a: pinion.side, b: rack.side, alignment: 'aligned' });
        assert.equal(mateInfo(doc, id).type, 'rack-pinion');
        const a0 = zAngle(occurrence(doc, pinion.shaft.occurrence).placement);
        const p0 = pos(doc, rack.shaft.occurrence);
        doc.dragBegin(rack.shaft.occurrence, p0);
        for (let k = 0; k <= 100; ++k) {
          const s = (k / 100) * 20;
          const moved = doc.dragMove([p0[0], p0[1] + s, p0[2]]);
          assert.equal(moved.solve.success, true, `point ${k}`);
          const pinionNow = occurrence(doc, pinion.shaft.occurrence).placement;
          // Rack axis is -y: moving the rack +y shortens s = d_b.(pa - pb) by... the law is |dtheta| = s / r.
          close(Math.abs(wrap(zAngle(pinionNow) - a0)), s / r, 2e-3, `pinion angle, point ${k}`);
        }
        doc.dragCancel();
      },
    ));
});

describe('hinge', () => {
  test('the angle stops at the limits; without limits it turns freely', () =>
    withDoc(
      () => assembly.createDocument('Hinge'),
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
        const plateBottom = faceWhere(doc, [plate.occurrence], isPlaneOn(2, -1), 'plate bottom');
        const holes = [];
        const def = doc.state().definitions.find((d) => d.id === occurrence(doc, plate.occurrence).definition);
        for (let i = 0; i < def.faces; ++i) {
          const e = doc.element({ path: [plate.occurrence], kind: 'face', index: i });
          if (e.entity && isCylinder(5.5)(e.entity)) holes.push({ i, x: e.entity.point[0] });
        }
        holes.sort((u, v) => u.x - v.x);
        const hole = { path: [plate.occurrence], kind: 'face', index: holes[0].i };
        const id = doc.addMate({ type: 'hinge', a: hole, b: bore, extra: [plateBottom, blockTop] });
        assert.equal(mateInfo(doc, id).type, 'hinge');
        assert.equal(doc.state().solve.totalDof, 1, 'a hinge leaves one turn');
        const a0 = zAngle(occurrence(doc, plate.occurrence).placement);
        // Limits -30..60 degrees about the current angle (editing re-captures the zero angle).
        doc.editMate(id, { type: 'hinge', a: hole, b: bore, extra: [plateBottom, blockTop], value: -30, max: 60 });
        const centre = [40, 30];
        const p = pos(doc, plate.occurrence);
        const lever = [p[0] - centre[0], p[1] - centre[1]];
        const radius = Math.hypot(lever[0], lever[1]);
        assert.ok(radius > 5, 'the grab point is off the axis');
        const turned = (angle) => {
          const c = Math.cos(angle), s = Math.sin(angle);
          return [centre[0] + c * lever[0] - s * lever[1], centre[1] + s * lever[0] + c * lever[1], p[2]];
        };
        doc.dragBegin(plate.occurrence, p);
        const up = doc.dragMove(turned((100 * Math.PI) / 180));
        const down = doc.dragMove(turned((-100 * Math.PI) / 180));
        const mid = doc.dragMove(turned((20 * Math.PI) / 180));
        doc.dragCancel();
        close(deg(wrap(zAngle(up.placement) - a0)), 60, 1e-3, 'upper limit');
        close(deg(wrap(zAngle(down.placement) - a0)), -30, 1e-3, 'lower limit');
        close(deg(wrap(zAngle(mid.placement) - a0)), 20, 1e-3, 'inside the range');
        const sub = (r) => r.solve.subsystems.find((x) => x.mates.includes(id));
        assert.equal(sub(up).limits.find((l) => l.mate === id).state, 'max');
        assert.equal(sub(down).limits.find((l) => l.mate === id).state, 'min');
        assert.equal(sub(mid).limits.find((l) => l.mate === id).state, 'inactive');
        const info = mateInfo(doc, id);
        close(info.value, -30, 1e-9, 'lower limit in the mate info');
        close(info.max, 60, 1e-9, 'upper limit in the mate info');
      },
    ));
});

describe('linear coupling', () => {
  test('the second part moves by k times the displacement of the first', () =>
    withDoc(
      () => assembly.createDocument('Coupling'),
      (doc) => {
        const h = housing(doc);
        const shaft = shaftAt(doc, 'Shaft', [40, 30, 35]);
        doc.addMate({ type: 'concentric', a: shaft.side, b: h.bore });
        const rack = shaftAt(doc, 'Rack', [100, 0, 100], { axis: [1, 0, 0], angle: 90 });
        const k = 0.5;
        const id = doc.addMate({ type: 'linear-coupling', a: rack.side, b: shaft.side, value: k });
        assert.equal(mateInfo(doc, id).value, k);
        const z0 = pos(doc, shaft.shaft.occurrence)[2];
        const p0 = pos(doc, rack.shaft.occurrence);
        doc.dragBegin(rack.shaft.occurrence, p0);
        for (let i = 0; i <= 100; ++i) {
          const s = (i / 100) * 20;
          const moved = doc.dragMove([p0[0], p0[1] + s, p0[2]]);
          assert.equal(moved.solve.success, true, `point ${i}`);
          // The rack axis points along -y: moving the rack by +s along y is a displacement -s along its axis.
          close(pos(doc, shaft.shaft.occurrence)[2] - z0, -k * s, 2e-3, `coupled displacement, point ${i}`);
        }
        doc.dragCancel();
        assert.throws(() => doc.addMate({ type: 'linear-coupling', a: rack.side, b: shaft.side, value: 0 }), (e) => e.code === 'InvalidInput');
      },
    ));
});

describe('guide mates', () => {
  test('cam: a point follower stays on the face', () =>
    withDoc(
      () => assembly.createDocument('Cam'),
      (doc) => {
        const h = housing(doc);
        const s = shaftAt(doc, 'Follower', [60, 10, 70]);
        const follower = s.end;
        doc.addMate({ type: 'cam', a: follower, b: h.top });
        const p = vertexPoint(doc, s);
        close(p[2], 20, 1e-6, 'the follower point lies on the cam face z = 20');
      },
    ));

  test('path: a point follower stays on the circle edge', () =>
    withDoc(
      () => assembly.createDocument('Path'),
      (doc) => {
        const h = housing(doc);
        const s = shaftAt(doc, 'Follower', [60, 10, 70]);
        const state = doc.state();
        const def = state.definitions.find((d) => d.id === occurrence(doc, h.block.occurrence).definition);
        const circles = [];
        for (let i = 0; i < def.edges; ++i) {
          const e = doc.element({ path: [h.block.occurrence], kind: 'edge', index: i });
          if (e.geometry === 'Circle' && e.entity && near(e.entity.point[0], 40, 1e-6) && near(e.entity.point[1], 30, 1e-6) && near(e.entity.point[2], 20, 1e-6)) circles.push(i);
        }
        assert.ok(circles.length >= 1, 'the bore circle edge at the housing top');
        const edge = { path: [h.block.occurrence], kind: 'edge', index: circles[0] };
        doc.addMate({ type: 'path', a: s.end, b: edge });
        const p = vertexPoint(doc, s);
        close(p[2], 20, 1e-6, 'on the plane of the circle');
        close(Math.hypot(p[0] - 40, p[1] - 30), 10, 1e-6, 'on the circle of radius 10');
        doc.undo();
        assert.equal(doc.state().mates.length, 0);
        // An edge chain needs edges: a face as the guide is diagnosed.
        assert.throws(() => doc.addMate({ type: 'path', a: s.end, b: h.top }), (e) => e.code === 'InvalidInput');
      },
    ));
});

describe('diagnosed errors', () => {
  test('rejected mates are not history steps', () =>
    withDoc(
      () => assembly.createDocument('Errors'),
      (doc) => {
        const h = housing(doc);
        const s = shaftAt(doc, 'Shaft', [40, 30, 35]);
        const depth = doc.state().history.depth;
        assert.throws(() => doc.addMate({ type: 'hinge', a: s.side, b: h.bore }), (e) => e.code === 'InvalidInput');
        assert.throws(() => doc.addMate({ type: 'universal', a: s.side, b: h.bore }), (e) => e.code === 'InvalidInput');
        assert.throws(() => doc.addMate({ type: 'cam', a: s.end, b: h.top, extra: [{ path: [h.block.occurrence], kind: 'edge', index: 5 }] }), (e) => e.code === 'InvalidInput');
        assert.equal(doc.state().history.depth, depth);
      },
    ));
});
