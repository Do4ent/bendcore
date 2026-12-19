// Node check of flexible subassemblies in bendcore_assembly_wasm
// (docs/assembly/ASSEMBLY_DOCUMENT.md, section 16; docs/assembly/SOLVER.md, section 3.1).
//
// Reference unit: a housing 80 × 60 × 20 with a bore Ø20 at (40, 30) and a shaft Ø20 × 60
// (tests/assembly-fixtures), joined by the mate "shaft concentric with the bore" written into the
// subassembly document. The unit stands on a fixed ground block (the same housing part):
//  - housing bottom coincident with the ground top, housing left and front faces at the
//    signed distances -dx and -dy (along the shared outward normals) from the ground faces → the housing stands at
//    (dx, dy, 20);
//  - the shaft base plane at the signed distance d from the housing top (z = 40) → the shaft
//    origin is (dx + 40, dy + 30, 40 + d).
// The law is checked at 24 points (dx, dy, d change at every point) against these formulas and
// against a flat assembly of the same parts and mates, and for the unit inserted twice in
// different positions: save, load, bit-exact positions. Also: the Rigid/Flexible switch with
// undo/redo, setComponent, dragging a part of the unit, exploded nested steps.
//
//   node tests/wasm/assembly_flexible.test.mjs --module <dir with bendcore_assembly.mjs>
//
// Registered in ctest as wasm_assembly_flexible (cmake/wasm_assembly.cmake).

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

function findOccurrence(list, id) {
  for (const o of list) {
    if (o.id === id) return o;
    const c = findOccurrence(o.children ?? [], id);
    if (c) return c;
  }
  return null;
}
const occurrence = (doc, id) => findOccurrence(doc.state().occurrences, id);

// Face of the part at `pathIds` whose world entity satisfies pred; exactly one must match.
function faceWhere(doc, pathIds, pred, what) {
  const state = doc.state();
  const occ = findOccurrence(state.occurrences, pathIds[pathIds.length - 1]);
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
// Plane with the normal (nx, ny, nz) through a point whose coordinate along that normal is c.
const isPlane = (nx, ny, nz, c) => (e) =>
  e.type === 'plane' &&
  near(e.direction[0], nx, 1e-9) &&
  near(e.direction[1], ny, 1e-9) &&
  near(e.direction[2], nz, 1e-9) &&
  near(e.point[0] * nx + e.point[1] * ny + e.point[2] * nz, c, 1e-6);

// Position of a part by the path [occurrence, ...part] in the world: the flexible parts are
// read from the components of the occurrence (the occurrence stays at the identity).
function partPosition(doc, top, part) {
  const o = occurrence(doc, top);
  const c = o.components.find((x) => x.path[x.path.length - 1] === part);
  assert.ok(c, `component ${part} of occurrence ${top}`);
  return c.placement.position;
}
const childId = (doc, top, name) => {
  const c = occurrence(doc, top).children.find((x) => x.name === name);
  assert.ok(c, `child ${name}`);
  return c.id;
};

let unitCache = null;
const unitSource = () =>
  (unitCache ??= withDoc(
  () => assembly.createDocument('Housing with shaft'),
  (doc) => {
    // The housing is fixed while the shaft is brought into the bore: the saved positions are exact
    // (the housing at the origin, its faces on the coordinate planes); then it is released.
    const housing = doc.insertPart({ name: 'Housing', format: 'part-json', data: fixture('block.json'), fixed: true });
    const shaft = doc.insertPart({ name: 'Shaft', format: 'part-json', data: fixture('shaft.json') });
    const bore = faceWhere(doc, [housing.occurrence], isCylinder(10), 'bore');
    const side = faceWhere(doc, [shaft.occurrence], isCylinder(10), 'shaft side');
    doc.addMate({ type: 'concentric', a: side, b: bore });
    doc.setOccurrence(housing.occurrence, { fixed: false });
    return doc.save();
  },
));

// The law of the reference mechanism: dx, dy, d at every point.
const ALIGN = 'aligned';
const points = Array.from({ length: 24 }, (_, k) => ({
  dx: 10 + 3.5 * k,
  dy: 60 - 2.25 * k,
  d: 6 + 0.5 * k,
}));

const expectedHousing = (p) => [p.dx, p.dy, 20];
const expectedShaft = (p) => [p.dx + 40, p.dy + 30, 40 + p.d];

describe('flexible unit in an outer mechanism', () => {
  // Ground block fixed at the origin, the unit on it. flexible: unit as a subassembly of
  // parts (variables of the top-level solver) or rigid (one body); flat: parts at top level.
  function buildUnit(doc, ground, top, housing, shaft, beforeMates = () => {}) {
    const gTop = faceWhere(doc, [ground], isPlane(0, 0, 1, 20), 'ground top');
    const gLeft = faceWhere(doc, [ground], isPlane(-1, 0, 0, 0), 'ground left');
    const gFront = faceWhere(doc, [ground], isPlane(0, -1, 0, 0), 'ground front');
    const hBottom = faceWhere(doc, housing, isPlane(0, 0, -1, 0), 'housing bottom');
    const hLeft = faceWhere(doc, housing, isPlane(-1, 0, 0, 0), 'housing left');
    const hFront = faceWhere(doc, housing, isPlane(0, -1, 0, 0), 'housing front');
    const hTop = faceWhere(doc, housing, isPlane(0, 0, 1, 20), 'housing top');
    const sBase = faceWhere(doc, shaft, isPlane(0, 0, -1, 0), 'shaft base');
    // The faces are read at the saved positions; the mode switch moves the free parts a little.
    beforeMates();
    const ids = {
      bottom: doc.addMate({ type: 'coincident', a: hBottom, b: gTop }),
      left: doc.addMate({ type: 'distance', a: hLeft, b: gLeft, value: -points[0].dx, alignment: ALIGN }),
      front: doc.addMate({ type: 'distance', a: hFront, b: gFront, value: -points[0].dy, alignment: ALIGN }),
      base: doc.addMate({ type: 'distance', a: sBase, b: hTop, value: points[0].d }),
    };
    return { ids, top };
  }

  function drive(doc, ids, k, refs) {
    const p = points[k];
    doc.editMate(ids.left, { ...refs.left, value: -p.dx });
    doc.editMate(ids.front, { ...refs.front, value: -p.dy });
    doc.editMate(ids.base, { ...refs.base, value: p.d });
  }

  function mateRefs(doc) {
    const mates = doc.state().mates;
    const by = (id) => {
      const m = mates.find((x) => x.id === id);
      return { type: m.type, a: m.a, b: m.b, alignment: m.alignment };
    };
    return by;
  }

  test('the law of motion equals the flat assembly and the analytic formulas at 24 points', () => {
    assembly.registerSource('unit.json', unitSource());
    withDoc(
      () => assembly.createDocument('Flexible'),
      (flex) =>
        withDoc(
          () => assembly.createDocument('Flat'),
          (flat) => {
            const ground = flex.insertPart({ name: 'Ground', format: 'part-json', data: fixture('block.json'), fixed: true });
            const unit = flex.insertSubassembly({ source: 'unit.json' });
            const hId = childId(flex, unit.occurrence, 'Housing');
            const sId = childId(flex, unit.occurrence, 'Shaft');
            const flexIds = buildUnit(flex, ground.occurrence, unit.occurrence, [unit.occurrence, hId], [unit.occurrence, sId], () => {
              flex.setOccurrence(unit.occurrence, { flexible: true });
              const state0 = occurrence(flex, unit.occurrence);
              assert.equal(state0.flexible, true);
              assert.equal(state0.components.length, 2);
            }).ids;

            const g2 = flat.insertPart({ name: 'Ground', format: 'part-json', data: fixture('block.json'), fixed: true });
            const h2 = flat.insertPart({ name: 'Housing', format: 'part-json', data: fixture('block.json') });
            const s2 = flat.insertPart({ name: 'Shaft', format: 'part-json', data: fixture('shaft.json') });
            const bore = faceWhere(flat, [h2.occurrence], isCylinder(10), 'bore');
            const side = faceWhere(flat, [s2.occurrence], isCylinder(10), 'shaft side');
            const flatIds = buildUnit(flat, g2.occurrence, null, [h2.occurrence], [s2.occurrence], () =>
              flat.addMate({ type: 'concentric', a: side, b: bore }),
            ).ids;

            const flexRefs = mateRefs(flex);
            const flatRefs = mateRefs(flat);
            const refsOf = (by, ids) => ({ left: by(ids.left), front: by(ids.front), base: by(ids.base) });
            for (let k = 0; k < points.length; ++k) {
              drive(flex, flexIds, k, refsOf(flexRefs, flexIds));
              drive(flat, flatIds, k, refsOf(flatRefs, flatIds));
              const sf = flex.state();
              const sl = flat.state();
              assert.equal(sf.solve.success, true, `flexible solves at point ${k}: ${JSON.stringify(sf.solve)} ${JSON.stringify(sf.mates.map((m) => [m.type, m.status, m.message]))}`);
              assert.equal(sl.solve.success, true, `flat solves at point ${k}`);
              // The shaft turns freely about its axis: one DOF, in both models.
              assert.equal(sf.solve.totalDof, 1, `flexible DOF at point ${k}`);
              assert.equal(sl.solve.totalDof, 1, `flat DOF at point ${k}`);
              const p = points[k];
              vecClose(partPosition(flex, unit.occurrence, hId), expectedHousing(p), 1e-6, `housing at ${k}`);
              vecClose(partPosition(flex, unit.occurrence, sId), expectedShaft(p), 1e-6, `shaft at ${k}`);
              vecClose(occurrence(flat, h2.occurrence).placement.position, expectedHousing(p), 1e-6, `flat housing at ${k}`);
              vecClose(occurrence(flat, s2.occurrence).placement.position, expectedShaft(p), 1e-6, `flat shaft at ${k}`);
              vecClose(partPosition(flex, unit.occurrence, hId), occurrence(flat, h2.occurrence).placement.position, 1e-8, `flex = flat housing ${k}`);
              vecClose(partPosition(flex, unit.occurrence, sId), occurrence(flat, s2.occurrence).placement.position, 1e-8, `flex = flat shaft ${k}`);
            }
          },
        ),
    );
  });

  test('Rigid/Flexible switch: the unit as one body, undo and redo', () => {
    assembly.registerSource('unit.json', unitSource());
    withDoc(
      () => assembly.createDocument('Switch'),
      (doc) => {
        const unit = doc.insertSubassembly({ source: 'unit.json', fixed: false });
        assert.equal(occurrence(doc, unit.occurrence).flexible ?? false, false);
        const rigidDof = doc.state().solve.totalDof;
        assert.equal(rigidDof, 6, 'a free rigid unit: 6 DOF');
        doc.setOccurrence(unit.occurrence, { flexible: true });
        const flexible = doc.state();
        assert.equal(occurrence(doc, unit.occurrence).flexible, true);
        // Housing 6 + shaft 6 minus the concentric mate of the unit: the same count as in a flat
        // assembly of the two parts with the same mate (computed below), more than the rigid 6.
        const flatDof = withDoc(
          () => assembly.createDocument('Flat unit'),
          (flat) => {
            const h = flat.insertPart({ name: 'Housing', format: 'part-json', data: fixture('block.json'), fixed: true });
            const sh = flat.insertPart({ name: 'Shaft', format: 'part-json', data: fixture('shaft.json') });
            flat.addMate({
              type: 'concentric',
              a: faceWhere(flat, [sh.occurrence], isCylinder(10), 'shaft side'),
              b: faceWhere(flat, [h.occurrence], isCylinder(10), 'bore'),
            });
            flat.setOccurrence(h.occurrence, { fixed: false });
            return flat.state().solve.totalDof;
          },
        );
        assert.equal(flexible.solve.totalDof, flatDof, 'flexible unit: parts are variables, the mate of the definition holds');
        assert.ok(flatDof > 6 && flatDof <= 8, `flat DOF ${flatDof}`);
        doc.undo();
        assert.equal(occurrence(doc, unit.occurrence).flexible ?? false, false);
        assert.equal(doc.state().solve.totalDof, 6);
        doc.redo();
        assert.equal(occurrence(doc, unit.occurrence).flexible, true);
        assert.equal(doc.state().solve.totalDof, flatDof);
        doc.setOccurrence(unit.occurrence, { flexible: false });
        assert.equal(doc.state().solve.totalDof, 6);
      },
    );
  });

  test('two occurrences in different positions: save and load bit for bit', () => {
    assembly.registerSource('unit.json', unitSource());
    const poseKey = (doc, ids) =>
      ids.map((id) =>
        occurrence(doc, id).components.map((c) => ({ p: c.placement.position, r: c.placement.rotation })),
      );
    withDoc(
      () => assembly.createDocument('Two instances'),
      (doc) => {
        const ground = doc.insertPart({ name: 'Ground', format: 'part-json', data: fixture('block.json'), fixed: true });
        const a = doc.insertSubassembly({ source: 'unit.json', name: 'Unit A' });
        const b = doc.insertOccurrence({ definition: a.definition, name: 'Unit B' });
        const gTop = faceWhere(doc, [ground.occurrence], isPlane(0, 0, 1, 20), 'ground top');
        const bottoms = [a.occurrence, b].map((top) =>
          faceWhere(doc, [top, childId(doc, top, 'Housing')], isPlane(0, 0, -1, 0), 'housing bottom'),
        );
        doc.setOccurrence(a.occurrence, { flexible: true });
        doc.setOccurrence(b, { flexible: true });
        for (const bottom of bottoms) doc.addMate({ type: 'coincident', a: bottom, b: gTop });
        const hA = childId(doc, a.occurrence, 'Housing');
        const hB = childId(doc, b, 'Housing');
        const sA = childId(doc, a.occurrence, 'Shaft');
        // Different positions of the two instances: the placements are stored per occurrence.
        doc.setComponent([a.occurrence, hA], { placement: { position: [5, 7, 20], axis: [0, 0, 1], angle: 0 } });
        doc.setComponent([b, hB], { placement: { position: [100, 20, 20], axis: [0, 0, 1], angle: 90 } });
        const pa = partPosition(doc, a.occurrence, hA);
        const pb = partPosition(doc, b, hB);
        assert.ok(Math.hypot(pa[0] - pb[0], pa[1] - pb[1]) > 50, 'instances stand apart');
        assert.notDeepEqual(
          occurrence(doc, a.occurrence).components.map((c) => c.placement.position),
          occurrence(doc, b).components.map((c) => c.placement.position),
        );
        const before = poseKey(doc, [a.occurrence, b]);
        const text = doc.save();
        const json = JSON.parse(text);
        assert.equal(json.version, 7);
        assert.equal(json.occurrences.filter((o) => o.flexible).length, 2);
        const loaded = assembly.loadDocument(text);
        try {
          const after = poseKey(loaded.document, [a.occurrence, b]);
          // Bit for bit: strict equality of the doubles, not a tolerance.
          assert.deepEqual(after, before);
          const again = loaded.document.save();
          assert.equal(JSON.parse(again).version, 7);
          assert.deepEqual(poseKey(loaded.document, [a.occurrence, b]), before);
          assert.ok(occurrence(loaded.document, a.occurrence).flexible && occurrence(loaded.document, b).flexible);
          // The ids of the parts of an external subassembly are allocated again on load: the second
          // instance keeps its own housing position, found by the part name.
          const hLoaded = childId(loaded.document, b, 'Housing');
          assert.deepEqual(partPosition(loaded.document, b, hLoaded), pb);
        } finally {
          loaded.document.dispose();
        }
        // The first unit's shaft is still in its bore on the axis of the housing.
        const s = partPosition(doc, a.occurrence, sA);
        const bore = faceWhere(doc, [a.occurrence, hA], isCylinder(10), 'bore of the first unit').index;
        const axis = doc.element({ path: [a.occurrence, hA], kind: 'face', index: bore }).entity;
        const v = s.map((x, k) => x - axis.point[k]);
        const d = axis.direction;
        const cross = [v[1] * d[2] - v[2] * d[1], v[2] * d[0] - v[0] * d[2], v[0] * d[1] - v[1] * d[0]];
        close(Math.hypot(...cross), 0, 1e-5, 'shaft origin on the bore axis');
      },
    );
  });

  test('definition mates of an embedded definition and dragging a part', () => {
    assembly.registerSource('unit.json', unitSource());
    withDoc(
      () => assembly.createDocument('Drag'),
      (doc) => {
        const unit = doc.insertSubassembly({ source: 'unit.json' });
        doc.setOccurrence(unit.occurrence, { flexible: true });
        const state = doc.state();
        assert.ok(Array.isArray(state.definitionMates), 'definition mates are listed');
        const external = state.definitionMates.filter((m) => m.definition === unit.definition);
        assert.equal(external.length, 1, 'the concentric mate of the unit document');
        assert.equal(external[0].type, 'concentric');
        // A rigid mate with a flexible occurrence is refused.
        const hId = childId(doc, unit.occurrence, 'Housing');
        const sId = childId(doc, unit.occurrence, 'Shaft');
        assert.throws(() => doc.addMate({ type: 'rigid', a: { path: [unit.occurrence] }, b: { path: [unit.occurrence, hId] } }), /flexible/);
        // Fix the housing; the shaft is dragged about the bore axis: the definition mate holds.
        doc.setComponent([unit.occurrence, hId], { fixed: true });
        const axisBefore = partPosition(doc, unit.occurrence, sId);
        const shaftPos = occurrence(doc, unit.occurrence).components.find((c) => c.path[1] === sId).placement.position;
        doc.dragBeginComponent([unit.occurrence, sId], [shaftPos[0] + 10, shaftPos[1], shaftPos[2] + 30]);
        const report = doc.dragMove([shaftPos[0], shaftPos[1] + 10, shaftPos[2] + 30]);
        assert.equal(report.solve.success, true);
        doc.dragEnd();
        const axisAfter = partPosition(doc, unit.occurrence, sId);
        // The housing is fixed: the bore axis is at its origin + (40, 30); the shaft stays on it.
        const housing = partPosition(doc, unit.occurrence, hId);
        close(axisAfter[0], housing[0] + 40, 1e-5, 'shaft stays on the bore axis, x');
        close(axisAfter[1], housing[1] + 30, 1e-5, 'shaft stays on the bore axis, y');
        assert.ok(axisBefore.length === 3);
        assert.throws(() => doc.dragBegin(unit.occurrence, [0, 0, 0]), /flexible|part/i);
        doc.undo();
      },
    );
  });

  test('the exploded view moves nested occurrences of rigid and flexible units', () => {
    assembly.registerSource('unit.json', unitSource());
    for (const flexible of [false, true]) {
      withDoc(
        () => assembly.createDocument('Explode'),
        (doc) => {
          const unit = doc.insertSubassembly({ source: 'unit.json', fixed: true });
          if (flexible) doc.setOccurrence(unit.occurrence, { flexible: true });
          const sId = childId(doc, unit.occurrence, 'Shaft');
          const hId = childId(doc, unit.occurrence, 'Housing');
          const index = doc.addExplodedView({
            name: 'Shaft out',
            steps: [{ nested: [[unit.occurrence, sId]], direction: [0, 0, 1], distance: 50 }],
          });
          const at = (progress) => {
            const list = doc.placements({ view: index, progress });
            const find = (id) => list.find((p) => p.path.length === 2 && p.path[1] === id);
            return { shaft: find(sId).world, housing: find(hId).world };
          };
          const base = at(0);
          for (const progress of [0, 0.5, 1]) {
            const now = at(progress);
            vecClose(now.shaft.position, [base.shaft.position[0], base.shaft.position[1], base.shaft.position[2] + 50 * progress], 1e-9, `shaft at ${progress}`);
            vecClose(now.housing.position, base.housing.position, 1e-12, `housing stays at ${progress}`);
          }
          const view = doc.state().explodedViews[index];
          assert.deepEqual(view.steps[0].nested, [[unit.occurrence, sId]]);
          // The view survives save and load.
          const loaded = assembly.loadDocument(doc.save());
          try {
            // Ids of an external subassembly are allocated again on load: compare by name.
            const lu = loaded.document.state().occurrences[0];
            const ls = lu.children.find((c) => c.name === 'Shaft').id;
            assert.deepEqual(loaded.document.state().explodedViews[0].steps[0].nested, [[lu.id, ls]]);
          } finally {
            loaded.document.dispose();
          }
          // A path to a missing occurrence is an error.
          assert.throws(() =>
            doc.addExplodedView({ name: 'Bad', steps: [{ nested: [[unit.occurrence, 999999]], direction: [0, 0, 1], distance: 1 }] }),
          );
        },
      );
    }
  });
});
