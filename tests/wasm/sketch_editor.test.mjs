// Node check of the sketch editor API of bendcore_modeling_wasm (docs/ui/SKETCH_EDITOR.md):
// definition diagnostics and reference dimensions of the sketch node (sketchResult) and the
// editor calls solveSketch / editSketch on reference sketches with known answers:
//   - rectangle 60 x 40 with a fixed corner: fully defined, dof 0, corners at the analytic positions;
//   - the same without the width: dof 1, exactly the entities that depend on the width are free;
//   - a second width 50: both widths conflicting; a second width 60: redundant;
//   - a reference diagonal: measured sqrt(60^2 + 40^2), the sketch stays fully defined;
//   - rectangle with a circle inside: two regions, areas, material selection, selectors;
//   - dragging a free corner, writing the solution back into the data;
//   - fillet, chamfer, trim, mirror, linear pattern of the editing tools, against analytic areas
//     and the volume of the extruded document;
//   - the editor solve and the document agree (definition, dof, dimension values, areas).
//
//   node tests/wasm/sketch_editor.test.mjs --module <dir with bendcore_modeling.mjs>
//
// Registered in ctest as wasm_sketch_editor (cmake/wasm_modeling.cmake).

import assert from 'node:assert/strict';
import path from 'node:path';
import { after, before, describe, test } from 'node:test';
import { fileURLToPath, pathToFileURL } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const repo = path.resolve(here, '../..');

function argument(name, fallback) {
  const i = process.argv.indexOf(`--${name}`);
  return i >= 0 && i + 1 < process.argv.length ? path.resolve(process.argv[i + 1]) : fallback;
}

const moduleDir = argument('module', path.join(repo, 'build-wasm-modeling/wasm_modeling'));
const { PI } = Math;

const close = (a, b, tol, what) => assert.ok(Math.abs(a - b) <= tol, `${what}: ${a} vs ${b}`);

let api;
let modeling;

before(async () => {
  const glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_modeling.mjs')).href);
  api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_modeling_api.mjs')).href);
  modeling = await api.loadModeling(glue.default);
});

after(() => {
  assert.equal(modeling.info().liveDocuments, 0, 'every document created by the tests is disposed');
});

/** Rectangle 60 x 40 (corner (0,0) fixed): points 0..3, lines 1..4 (bottom, right, top, left),
 *  constraints 1..4 horizontal/vertical, 5 width (p0-p1), 6 height (p1-p2). */
const rectangle = () => modeling.sketchTemplate({ profiles: [{ kind: 'rectangle', x: 0, y: 0, width: 60, height: 40 }] });

function withSketch(sketch, body, options = { plane: 'XY' }) {
  const doc = modeling.createDocument();
  try {
    doc.addFeature({ type: 'Sketch', id: 'S', options, sketch });
    doc.rebuild();
    body(doc);
  } finally {
    doc.dispose();
  }
}

describe('sketch node diagnostics (sketchResult)', () => {
  test('fully defined rectangle: definition, point and entity definition, dimension values', () => {
    withSketch(rectangle(), (doc) => {
      const r = doc.feature('S').sketchResult;
      assert.equal(r.definition, 'fully-defined');
      assert.equal(r.dof, 0);
      assert.deepEqual(r.redundant, []);
      assert.deepEqual(r.pointDefined, [true, true, true, true]);
      assert.deepEqual(r.entityDefined, [true, true, true, true]);
      assert.deepEqual(r.constraintValues.slice(4), [60, 40]);
      assert.deepEqual(r.placement.normal, [0, 0, 1]);
    });
  });

  test('without the width: under-defined, the width-dependent entities are free', () => {
    const s = rectangle();
    s.constraints.splice(4, 1);
    withSketch(s, (doc) => {
      const r = doc.feature('S').sketchResult;
      assert.equal(r.definition, 'under-defined');
      assert.equal(r.dof, 1);
      // p0 fixed, p3 = (0, 40) by vertical + horizontal + height; p1, p2 slide along x.
      assert.deepEqual(r.pointDefined, [true, false, false, true]);
      assert.deepEqual(r.entityDefined, [false, false, false, true]);
    });
  });

  test('redundant width (same value): over-defined with the redundant numbers, node warning', () => {
    const s = rectangle();
    s.constraints.push({ type: 'distance', a: 0, b: 1, c: -1, value: '60' });
    withSketch(s, (doc) => {
      const f = doc.feature('S');
      assert.equal(f.state, 'warning');
      assert.equal(f.sketchResult.definition, 'over-defined');
      assert.ok(f.sketchResult.redundant.length >= 1);
      assert.ok(f.sketchResult.redundant.every((k) => [5, 7].includes(k)), `redundant ${f.sketchResult.redundant}`);
    });
  });

  test('reference diagonal: measured, not driving', () => {
    const s = rectangle();
    s.constraints.push({ type: 'distance', a: 0, b: 2, c: -1, value: '0', driven: true });
    withSketch(s, (doc) => {
      const r = doc.feature('S').sketchResult;
      assert.equal(r.definition, 'fully-defined');
      assert.equal(r.dof, 0);
      close(r.constraintValues[6], Math.hypot(60, 40), 1e-9, 'reference diagonal');
      assert.equal(doc.feature('S').sketch.constraints[6].driven, true);
    });
  });
});

describe('solveSketch', () => {
  test('agrees with the sketch node: positions, definition, dimension values', () => {
    withSketch(rectangle(), (doc) => {
      const sol = doc.solveSketch('S', doc.feature('S').sketch);
      const node = doc.feature('S').sketchResult;
      assert.equal(sol.converged, true);
      assert.equal(sol.definition, node.definition);
      assert.equal(sol.dof, node.dof);
      assert.deepEqual(sol.constraintValues, node.constraintValues);
      const expected = [[0, 0], [60, 0], [60, 40], [0, 40]];
      sol.points.forEach((p, k) => {
        close(p.x, expected[k][0], 1e-9, `x of point ${k}`);
        close(p.y, expected[k][1], 1e-9, `y of point ${k}`);
        assert.equal(p.defined, true);
      });
      assert.equal(sol.points[0].fixed, true);
      assert.equal(sol.curves.length, 4);
      const bottom = sol.curves[0];
      assert.equal(bottom.type, 'line');
      assert.deepEqual(Array.from(bottom.polyline).map((v) => Math.round(v * 1e9) / 1e9), [0, 0, 60, 0]);
      assert.deepEqual(bottom.midpoint.map((v) => Math.round(v * 1e9) / 1e9), [30, 0]);
      // One region, selected (material), area 2400 = the face area of the document.
      assert.equal(sol.profile.regions.length, 1);
      close(sol.profile.regions[0].area, 2400, 1e-6, 'region area');
      close(doc.properties('sketch:S').area, sol.profile.regions[0].area, 1e-6, 'document region area');
      assert.equal(sol.profile.regions[0].selected, true);
      assert.ok(sol.profile.regions[0].indices.length >= 6, 'region is triangulated');
      // The free corners of the template start 1 mm off; the solved data has them in place.
      assert.equal(Number(sol.sketch.points[2].x), 60);
      assert.equal(Number(sol.sketch.points[2].y), 40);
      assert.equal(sol.sketch.points[0].x, '0');
    });
  });

  test('conflicting width: both numbers, the node fails with the same numbers', () => {
    const s = rectangle();
    s.constraints.push({ type: 'distance', a: 0, b: 1, c: -1, value: '50' });
    withSketch(s, (doc) => {
      const sol = doc.solveSketch('S', s);
      assert.equal(sol.definition, 'over-defined');
      assert.deepEqual([...sol.conflicting].sort(), [5, 7]);
      assert.equal(sol.profile, null);
      const f = doc.feature('S');
      assert.equal(f.state, 'error');
      assert.match(f.messages.join(' '), /conflict.*#5.*#7|conflict.*#7.*#5/);
    });
  });

  test('dragging a free corner moves the width, a fixed corner cannot be dragged', () => {
    const s = rectangle();
    s.constraints.splice(4, 1);
    withSketch(s, (doc) => {
      const sol = doc.solveSketch('S', s, { drag: { point: 1, x: 75, y: 3 } });
      assert.equal(sol.converged, true);
      close(sol.points[1].x, 75, 1e-6, 'dragged corner x');
      close(sol.points[1].y, 0, 1e-9, 'dragged corner stays on the horizontal bottom');
      close(sol.points[2].x, 75, 1e-6, 'opposite corner follows');
      close(sol.points[0].x, 0, 1e-12, 'fixed corner');
      assert.equal(sol.dof, 1, 'diagnostics without the drag constraint');
      close(Number(sol.sketch.points[1].x), 75, 1e-6, 'written back');
      close(sol.profile.regions[0].area, 75 * 40, 1e-4, 'area after the drag');
      assert.throws(
        () => doc.solveSketch('S', s, { drag: { point: 0, x: 5, y: 5 } }),
        (e) => e.code === 'InvalidInput' && /fixed/.test(e.detail),
      );
    });
  });

  test('rectangle with a circle inside: two regions, hole, selection by selector entity', () => {
    const s = modeling.sketchTemplate({
      profiles: [
        { kind: 'rectangle', x: 0, y: 0, width: 60, height: 40 },
        { kind: 'circle', cx: 30, cy: 20, radius: 8 },
      ],
    });
    withSketch(s, (doc) => {
      const sol = doc.solveSketch('S', s);
      assert.equal(sol.definition, 'fully-defined');
      const regions = sol.profile.regions;
      assert.equal(regions.length, 2);
      const outer = regions.find((r) => r.depth === 0);
      const inner = regions.find((r) => r.depth === 1);
      close(outer.area, 2400 - PI * 64, 1e-6, 'plate with a hole');
      close(inner.area, PI * 64, 1e-6, 'disc');
      assert.equal(outer.selected, true);
      assert.equal(inner.selected, false);
      assert.deepEqual(inner.entities, [5]);
      assert.equal(inner.selector, 5);
      assert.equal(outer.holes.length, 1);
      // The circle curve: centre and radius from the kernel, polyline on the circle.
      const circle = sol.curves[4];
      assert.deepEqual(circle.center, [30, 20]);
      close(circle.radius, 8, 1e-9, 'circle radius');
      assert.equal(circle.midpoint, null);
      for (let i = 0; i < circle.polyline.length; i += 2) {
        close(Math.hypot(circle.polyline[i] - 30, circle.polyline[i + 1] - 20), 8, 1e-9, 'polyline on circle');
      }
      // Selecting the disc only.
      const picked = { ...s, regions: [inner.selector] };
      const sol2 = doc.solveSketch('S', picked);
      assert.deepEqual(sol2.profile.regions.map((r) => r.selected), regions.map((r) => r === inner));
    });
  });

  test('open profile and intersections', () => {
    const s = {
      points: [
        { x: '0', y: '0', fixed: false },
        { x: '10', y: '10', fixed: false },
        { x: '0', y: '10', fixed: false },
        { x: '10', y: '0', fixed: false },
      ],
      geometry: [
        { type: 'line', start: 0, end: 1 },
        { type: 'line', start: 2, end: 3 },
      ],
      constraints: [],
      regions: [],
    };
    withSketch(s, (doc) => {
      assert.equal(doc.feature('S').state, 'error', 'the node cannot build an open profile');
      const sol = doc.solveSketch('S', s);
      assert.equal(sol.definition, 'under-defined');
      assert.equal(sol.dof, 8);
      assert.equal(sol.intersections.length, 1);
      close(sol.intersections[0].x, 5, 1e-9, 'intersection x');
      close(sol.intersections[0].y, 5, 1e-9, 'intersection y');
      assert.ok(sol.profile.issues.some((i) => i.kind === 'open-contour' || /open/i.test(i.kind)), JSON.stringify(sol.profile.issues));
      assert.deepEqual(sol.profile.regions, []);
    });
  });

  test('placement on XZ with an offset, before and after the node builds', () => {
    const plain = (v) => v.map((c) => c + 0);  // -0 -> 0
    const open = { points: [{ x: '0', y: '0' }, { x: '5', y: '0' }], geometry: [{ type: 'line', start: 0, end: 1 }], constraints: [], regions: [] };
    const doc = modeling.createDocument();
    try {
      doc.addFeature({ type: 'Sketch', id: 'S', options: { plane: 'XZ' }, parameters: { offset: 7 }, sketch: open });
      doc.rebuild();
      // Open profile: the node is an error, the editor places the base plane itself.
      assert.equal(doc.feature('S').state, 'error');
      const sol = doc.solveSketch('S', open);
      assert.deepEqual(plain(sol.placement.normal), [0, -1, 0]);
      assert.deepEqual(plain(sol.placement.xDirection), [1, 0, 0]);
      assert.deepEqual(plain(sol.placement.yDirection), [0, 0, 1]);
      assert.deepEqual(plain(sol.placement.origin), [0, -7, 0], 'offset along the normal');
      // Built node: the same frame from its result.
      doc.editFeature('S', { sketch: rectangle() });
      doc.rebuild();
      assert.equal(doc.feature('S').state, 'ok');
      assert.deepEqual(doc.feature('S').sketchResult.placement, sol.placement);
      assert.deepEqual(doc.solveSketch('S', rectangle()).placement, sol.placement);
    } finally {
      doc.dispose();
    }
  });

  test('errors: bad operand, unknown feature, not a sketch', () => {
    withSketch(rectangle(), (doc) => {
      const bad = rectangle();
      bad.constraints.push({ type: 'radius', a: 1, b: -1, c: -1, value: '3' });
      assert.throws(() => doc.solveSketch('S', bad), (e) => e.code === 'InvalidInput' && /constraint 7.*not a circle/.test(e.detail));
      const negative = rectangle();
      negative.constraints[4].value = '-5';
      assert.throws(() => doc.solveSketch('S', negative), (e) => e.code === 'InvalidInput' && /positive/.test(e.detail));
      assert.throws(() => doc.solveSketch('Nope', bad), (e) => e.code === 'InvalidInput' && /Nope/.test(e.detail));
      doc.addFeature({ type: 'Extrude', id: 'E', parameters: { distance: 5 }, links: { sketch: 'S' } });
      doc.rebuild();
      assert.throws(() => doc.solveSketch('E', bad), (e) => e.code === 'InvalidInput' && /not a sketch/.test(e.detail));
      assert.throws(() => doc.editSketch('S', rectangle(), { name: 'warp' }), (e) => e.code === 'InvalidInput' && /unknown tool/.test(e.detail));
    });
  });

  test('variables in sketch expressions are evaluated in the document', () => {
    const s = modeling.sketchTemplate({ profiles: [{ kind: 'rectangle', x: 0, y: 0, width: 'W', height: 'W / 2' }] });
    const doc = modeling.createDocument();
    try {
      doc.setVariable('W', '50');
      doc.addFeature({ type: 'Sketch', id: 'S', options: { plane: 'XY' }, sketch: s });
      doc.rebuild();
      const sol = doc.solveSketch('S', s);
      close(sol.points[2].x, 50, 1e-9, 'W');
      close(sol.points[2].y, 25, 1e-9, 'W / 2');
      assert.equal(sol.sketch.constraints[4].value, 'W', 'expressions are kept');
    } finally {
      doc.dispose();
    }
  });
});

describe('editSketch', () => {
  test('fillet of four corners: fully defined, area, extruded volume follows the width', () => {
    const r = 5;
    withSketch(rectangle(), (doc) => {
      let s = doc.solveSketch('S', rectangle()).sketch;
      // Corners (bottom, right), (right, top), (top, left), (left, bottom); entity ids stay 1..4.
      for (const [a, b] of [[1, 2], [2, 3], [3, 4], [4, 1]]) {
        const out = doc.editSketch('S', s, { name: 'fillet', a, b, radius: r });
        assert.equal(out.created.length, 1, 'one arc per corner');
        s = out.sketch;
      }
      assert.equal(s.geometry.filter((g) => g.type === 'arc').length, 4);
      const sol = doc.solveSketch('S', s);
      assert.equal(sol.definition, 'fully-defined');
      assert.equal(sol.dof, 0);
      const area = 60 * 40 - (4 - PI) * r * r;
      close(sol.profile.regions[0].area, area, 1e-6, 'rounded rectangle area');
      doc.editFeature('S', { sketch: sol.sketch });
      doc.addFeature({ type: 'Extrude', id: 'E', parameters: { distance: 10 }, links: { sketch: 'S' } });
      doc.rebuild();
      close(doc.properties('final').volume, area * 10, 1e-6 * area * 10, 'extruded volume');
      // Width 60 -> 80: the fillets follow (the corner stays a virtual sharp on both lines).
      const wider = structuredClone(sol.sketch);
      wider.constraints[4].value = '80';
      doc.editFeature('S', { sketch: wider });
      doc.rebuild();
      const area80 = 80 * 40 - (4 - PI) * r * r;
      close(doc.properties('final').volume, area80 * 10, 1e-6 * area80 * 10, 'volume after the width change');
    });
  });

  test('chamfer, trim, mirror, linear pattern', () => {
    withSketch(rectangle(), (doc) => {
      const s0 = doc.solveSketch('S', rectangle()).sketch;
      // Chamfer 6 x 4 at the corner (bottom, right): area loses 12.
      const ch = doc.editSketch('S', s0, { name: 'chamfer', a: 1, b: 2, d1: 6, d2: 4 });
      const solCh = doc.solveSketch('S', ch.sketch);
      close(solCh.profile.regions[0].area, 2400 - 12, 1e-6, 'chamfered area');
      assert.equal(solCh.definition, 'fully-defined');

      // Trim: a vertical construction-free line x = 20 across the rectangle, trimmed above y = 40.
      const t = structuredClone(s0);
      t.points.push({ x: '20', y: '-10', fixed: false }, { x: '20', y: '50', fixed: false });
      t.geometry.push({ type: 'line', start: 4, end: 5 });
      const trimmed = doc.editSketch('S', t, { name: 'trim', entity: 5, pick: [20, 48] });
      const line = trimmed.sketch.geometry[4];
      const solT = doc.solveSketch('S', trimmed.sketch);
      const ends = [solT.points[line.start], solT.points[line.end]].map((p) => p.y).sort((a, b) => a - b);
      close(ends[0], -10, 1e-9, 'kept end');
      close(ends[1], 40, 1e-9, 'trimmed at the top side');
      assert.ok(trimmed.constraints.length >= 1, 'point-on constraint at the cut');

      // Mirror the bottom line about the left side (x = 0): copy from (0,0) to (-60,0).
      const mir = doc.editSketch('S', s0, { name: 'mirror', entities: [1], axis: 4 });
      assert.equal(mir.created.length, 1);
      const solM = doc.solveSketch('S', mir.sketch);
      const copy = solM.curves[mir.created[0] - 1].polyline;
      const xs = [copy[0], copy[2]].sort((a, b) => a - b);
      close(xs[0], -60, 1e-9, 'mirrored end');
      close(xs[1], 0, 1e-9, 'end on the axis');

      // Linear pattern of a circle: 3 copies in total, step (20, 0), equal radii.
      const c = structuredClone(s0);
      c.points.push({ x: '10', y: '10', fixed: true });
      c.geometry.push({ type: 'circle', center: 4, radius: '3' });
      const pat = doc.editSketch('S', c, { name: 'linear-pattern', entities: [5], step: [20, 0], count: 3 });
      assert.equal(pat.created.length, 2);
      const solP = doc.solveSketch('S', pat.sketch);
      const centers = pat.created.map((id) => solP.curves[id - 1].center[0]).sort((a, b) => a - b);
      close(centers[0], 30, 1e-9, 'second copy');
      close(centers[1], 50, 1e-9, 'third copy');
    });
  });
});

describe('editSketch: offset; projectToSketch', () => {
  test('rounded offset of the rectangle: one dimension, ring area by the formula, the node follows', () => {
    withSketch(rectangle(), (doc) => {
      const s0 = doc.solveSketch('S', rectangle()).sketch;
      // The rectangle runs counter-clockwise: a negative distance is outward.
      const out = doc.editSketch('S', s0, { name: 'offset', chain: [1, 2, 3, 4], distance: -5, corners: 'round' });
      assert.equal(out.created.length, 8, '4 lines and 4 corner arcs');
      assert.ok(out.dimension > 0);
      const dim = out.sketch.constraints[out.dimension - 1];
      assert.equal(dim.type, 'offset-distance');
      assert.equal(dim.c, -1);
      const followers = out.sketch.constraints.filter((c) => c.type === 'offset-distance' && c.c === out.dimension);
      assert.equal(out.sketch.constraints.filter((c) => c.type === 'offset-distance' && c.c < 1).length, 1, 'one offset dimension');
      const sol = doc.solveSketch('S', out.sketch);
      assert.equal(sol.definition, 'fully-defined', JSON.stringify(sol.redundant));
      const ring = (w, h, d) => 2 * d * (w + h) + PI * d * d;
      // Regions: the ring (outer contour, depth 0) and the rectangle inside it (depth 1).
      const outer = (p) => p.regions.find((r) => r.depth === 0);
      close(outer(sol.profile).area, ring(60, 40, 5), 1e-6, 'ring area');
      for (const c of followers) close(sol.constraintValues[out.sketch.constraints.indexOf(c)], 5, 1e-12, 'follower value');
      // Dimension 5 -> 8 in the node; the region and the extrusion follow.
      const s8 = structuredClone(sol.sketch);
      s8.constraints[out.dimension - 1].value = '8';
      const sol8 = doc.solveSketch('S', s8);
      close(outer(sol8.profile).area, ring(60, 40, 8), 1e-6, 'ring area for 8');
      doc.editFeature('S', { sketch: sol8.sketch });
      doc.rebuild();
      assert.equal(doc.feature('S').state, 'ok', doc.feature('S').messages.join('; '));
      assert.equal(doc.feature('S').sketchResult.definition, 'fully-defined');
    });
  });

  test('circle offset to both sides: radii r ± d from one dimension', () => {
    const s = { points: [{ x: '0', y: '0', fixed: true }], geometry: [{ type: 'circle', center: 0, radius: '12' }], constraints: [{ type: 'radius', a: 1, b: -1, c: -1, value: '12' }], regions: [] };
    withSketch(s, (doc) => {
      const out = doc.editSketch('S', s, { name: 'offset', chain: [1], distance: 2, bothSides: true });
      assert.equal(out.created.length, 2);
      const sol = doc.solveSketch('S', out.sketch);
      assert.equal(sol.definition, 'fully-defined');
      const radii = out.created.map((id) => sol.curves[id - 1].radius).sort((a, b) => a - b);
      close(radii[0], 10, 1e-9, 'inner');
      close(radii[1], 14, 1e-9, 'outer');
      // Lengths 2π(r ± d).
      const len = (id) => {
        const p = sol.curves[id - 1].polyline;
        return sol.curves[id - 1].radius * 2 * PI + 0 * p.length;
      };
      close(len(out.created[0]) + len(out.created[1]), 2 * PI * 24, 1e-9, 'lengths');
    });
  });

  test('projected face edges follow the model', () => {
    const doc = modeling.createDocument();
    try {
      doc.setVariable('L', '60');
      doc.addFeature({ type: 'Box', id: 'B', parameters: { length: 'L', width: '40', height: '10' } });
      doc.addFeature({ type: 'Sketch', id: 'P', options: { plane: 'XY' }, parameters: { offset: '10' }, sketch: { points: [], geometry: [], constraints: [], regions: [] } });
      doc.rebuild();
      // The top face of the box in the body the sketch sees.
      const mesh = doc.tessellate('before:P');
      let top = -1;
      for (let s = 0; s + 2 < mesh.faceSpans.length; s += 3) {
        const [face, first, count] = [mesh.faceSpans[s], mesh.faceSpans[s + 1], mesh.faceSpans[s + 2]];
        let allTop = true;
        for (let i = first; i < first + count; ++i) if (Math.abs(mesh.positions[mesh.indices[i] * 3 + 2] - 10) > 1e-6) allTop = false;
        if (allTop) top = face;
      }
      assert.ok(top >= 0, 'top face found');
      const empty = { points: [], geometry: [], constraints: [], regions: [] };
      const out = doc.projectToSketch('P', empty, [{ kind: 'face', index: top }]);
      assert.deepEqual(out.created, [1, 2, 3, 4]);
      assert.equal(out.references, 4);
      assert.ok(out.sketch.geometry.every((g) => g.type === 'line' && g.projection >= 0));
      assert.equal(doc.feature('P').references.projected.length, 4);
      // A vertical edge projects to a point: skipped.
      let vertical = -1;
      for (const e of mesh.edges) {
        const p = e.points;
        if (Math.abs(p[0] - p[p.length - 3]) < 1e-6 && Math.abs(p[1] - p[p.length - 2]) < 1e-6) vertical = e.edgeIndex;
      }
      const skip = doc.projectToSketch('P', out.sketch, [{ kind: 'edge', index: vertical }]);
      assert.deepEqual(skip.created, []);
      assert.deepEqual(skip.skipped, [vertical]);
      // Again the same face: the references are reused.
      assert.equal(doc.projectToSketch('P', empty, [{ kind: 'face', index: top }]).references, 4);
      const sol = doc.solveSketch('P', out.sketch);
      assert.equal(sol.definition, 'fully-defined');
      close(sol.profile.regions[0].area, 2400, 1e-6, 'projected rectangle');
      doc.editFeature('P', { sketch: out.sketch });
      doc.addFeature({ type: 'Extrude', id: 'E', parameters: { distance: 5 }, links: { sketch: 'P' } });
      doc.rebuild();
      close(doc.properties('final').volume, 60 * 40 * 15, 1e-6, 'box + extruded projection');
      // The box grows: the projection follows.
      doc.setVariable('L', '80');
      doc.rebuild();
      assert.equal(doc.feature('P').state, 'ok', doc.feature('P').messages.join('; '));
      close(doc.properties('final').volume, 80 * 40 * 15, 1e-6, 'after L = 80');
      const again = doc.solveSketch('P', doc.feature('P').sketch);
      close(again.profile.regions[0].area, 80 * 40, 1e-6, 'editor sees the new projection');
    } finally {
      doc.dispose();
    }
  });
});

describe('editSketch: move, copy, rotate, scale (docs/modeling/SKETCH_TRANSFORM.md)', () => {
  const all = [1, 2, 3, 4];
  const pointsOf = (doc, sketch) => doc.solveSketch('S', sketch).points.map((p) => [p.x, p.y]);
  const near = (p, x, y, what) => {
    close(p[0], x, 1e-7, `${what}.x`);
    close(p[1], y, 1e-7, `${what}.y`);
  };

  test('move keeps every relation: the fixed corner takes the new place, the sketch stays fully defined', () => {
    withSketch(rectangle(), (doc) => {
      const s0 = doc.solveSketch('S', rectangle()).sketch;
      const out = doc.editSketch('S', s0, { name: 'move', entities: all, vector: [15, -7] });
      assert.equal(out.droppedConstraints, 0);
      assert.equal(out.sketch.constraints.length, s0.constraints.length);
      assert.equal(out.sketch.points[0].x, '15');
      assert.equal(out.sketch.points[0].y, '-7');
      const sol = doc.solveSketch('S', out.sketch);
      assert.equal(sol.definition, 'fully-defined');
      close(sol.profile.regions[0].area, 2400, 1e-6, 'area');
      const p = pointsOf(doc, out.sketch);
      near(p[0], 15, -7, 'p0');
      near(p[1], 75, -7, 'p1');
      near(p[2], 75, 33, 'p2');
      near(p[3], 15, 33, 'p3');
    });
  });

  test('move without relations drops every constraint of the entities', () => {
    withSketch(rectangle(), (doc) => {
      const s0 = doc.solveSketch('S', rectangle()).sketch;
      const out = doc.editSketch('S', s0, { name: 'move', entities: all, vector: [15, -7], keepRelations: false });
      assert.equal(out.droppedConstraints, 6);
      assert.equal(out.sketch.constraints.length, 0);
      const sol = doc.solveSketch('S', out.sketch);
      assert.notEqual(sol.definition, 'fully-defined');
      close(sol.profile.regions[0].area, 2400, 1e-6, 'area');
      near(pointsOf(doc, out.sketch)[2], 75, 33, 'p2');
    });
  });

  test('rotate by 90 degrees swaps horizontal and vertical; by 30 degrees they are dropped', () => {
    withSketch(rectangle(), (doc) => {
      const s0 = doc.solveSketch('S', rectangle()).sketch;
      const q = doc.editSketch('S', s0, { name: 'rotate', entities: all, center: [0, 0], angle: 90 });
      assert.equal(q.droppedConstraints, 0);
      const types = q.sketch.constraints.map((c) => c.type).sort();
      assert.deepEqual(types, [...s0.constraints.map((c) => c.type)].sort());
      const solQ = doc.solveSketch('S', q.sketch);
      assert.equal(solQ.definition, 'fully-defined');
      const p = pointsOf(doc, q.sketch);
      near(p[1], 0, 60, 'p1');
      near(p[2], -40, 60, 'p2');
      near(p[3], -40, 0, 'p3');

      const t = doc.editSketch('S', s0, { name: 'rotate', entities: all, center: [0, 0], angle: 30 });
      assert.equal(t.droppedConstraints, 4);
      const c = Math.cos(PI / 6);
      const sn = Math.sin(PI / 6);
      const r = pointsOf(doc, t.sketch);
      near(r[1], 60 * c, 60 * sn, 'p1');
      near(r[2], 60 * c - 40 * sn, 60 * sn + 40 * c, 'p2');
      close(doc.solveSketch('S', t.sketch).profile.regions[0].area, 2400, 1e-6, 'area');
    });
  });

  test('scale multiplies the dimensions (numbers and expressions) and the area by k squared', () => {
    const sketch = rectangle();
    sketch.constraints[4].value = '30+30';
    withSketch(sketch, (doc) => {
      const s0 = doc.solveSketch('S', sketch).sketch;
      const out = doc.editSketch('S', s0, { name: 'scale', entities: all, center: [0, 0], factor: 1.5 });
      assert.equal(out.droppedConstraints, 0);
      assert.equal(out.sketch.constraints[4].value, '(30+30)*1.5');
      assert.equal(out.sketch.constraints[5].value, '60');
      const sol = doc.solveSketch('S', out.sketch);
      assert.equal(sol.definition, 'fully-defined');
      close(sol.profile.regions[0].area, 2400 * 2.25, 1e-6, 'area');
      near(pointsOf(doc, out.sketch)[2], 90, 60, 'p2');
    });
  });

  test('scale of a circle about a base point: centre and radius by the formula', () => {
    const sketch = rectangle();
    sketch.points.push({ x: '50', y: '10', fixed: false });
    sketch.geometry.push({ type: 'circle', center: 4, radius: '5' });
    sketch.constraints.push({ type: 'radius', a: 5, b: -1, c: -1, value: '5' });
    withSketch(sketch, (doc) => {
      const s0 = doc.solveSketch('S', sketch).sketch;
      const out = doc.editSketch('S', s0, { name: 'scale', entities: [5], center: [10, 10], factor: 1.5 });
      const sol = doc.solveSketch('S', out.sketch);
      near([sol.points[4].x, sol.points[4].y], 70, 10, 'centre');
      close(sol.curves[4].radius, 7.5, 1e-9, 'radius');
      assert.equal(out.sketch.constraints[6].value, '7.5');
    });
  });

  test('copies: free, translated by k times the vector; with relations they repeat the dimension', () => {
    const sketch = rectangle();
    sketch.points.push({ x: '10', y: '5', fixed: true });
    sketch.geometry.push({ type: 'circle', center: 4, radius: '5' });
    sketch.constraints.push({ type: 'radius', a: 5, b: -1, c: -1, value: '5' });
    withSketch(sketch, (doc) => {
      const s0 = doc.solveSketch('S', sketch).sketch;
      const free = doc.editSketch('S', s0, { name: 'copy', entities: [5], vector: [30, 0], count: 3 });
      assert.equal(free.created.length, 3);
      assert.equal(free.constraints.length, 0);
      const sol = doc.solveSketch('S', free.sketch);
      const centres = free.created.map((id) => sol.curves[id - 1].center[0]);
      centres.forEach((x, k) => close(x, 10 + 30 * (k + 1), 1e-9, `copy ${k + 1}`));
      sol.curves.slice(4).forEach((c) => close(c.radius, 5, 1e-9, 'radius'));

      const kept = doc.editSketch('S', s0, { name: 'copy', entities: [5], vector: [30, 0], count: 2, keepRelations: true });
      assert.equal(kept.constraints.length, 2);
      assert.equal(kept.sketch.constraints.filter((c) => c.type === 'radius').length, 3);

      const rotated = doc.editSketch('S', s0, { name: 'rotate', entities: [5], center: [0, 0], angle: 90, copy: true });
      const solR = doc.solveSketch('S', rotated.sketch);
      near(solR.curves[rotated.created[0] - 1].center, -5, 10, 'rotated copy');
      near([solR.points[4].x, solR.points[4].y], 10, 5, 'the original stays');
    });
  });

  test('errors: nothing to transform, degenerate parameters, entities that cannot be transformed', () => {
    withSketch(rectangle(), (doc) => {
      const s0 = doc.solveSketch('S', rectangle()).sketch;
      const fails = (tool, re) => assert.throws(() => doc.editSketch('S', s0, tool), (e) => re.test(e.detail), JSON.stringify(tool));
      const failedResult = (tool, re) => {
        try {
          doc.editSketch('S', s0, tool);
        } catch (e) {
          assert.match(e.detail ?? e.message, re);
          return;
        }
        assert.fail(`${JSON.stringify(tool)} must fail`);
      };
      failedResult({ name: 'move', entities: all, vector: [0, 0] }, /zero vector/);
      failedResult({ name: 'scale', entities: all, center: [0, 0], factor: 1 }, /factor is 1/);
      failedResult({ name: 'scale', entities: all, center: [0, 0], factor: -1 }, /positive/);
      failedResult({ name: 'rotate', entities: all, center: [0, 0], angle: 360 }, /full turn/);
      fails({ name: 'move', entities: [], vector: [1, 0] }, /empty/);
      fails({ name: 'move', entities: [9], vector: [1, 0] }, /no sketch entity 9/);
      failedResult({ name: 'copy', entities: all, vector: [1, 0], count: 0 }, /1 \.\. 500/);
    });
  });
});

describe('editSketch: split, stretch (docs/modeling/SKETCH_EDIT_TOOLS.md)', () => {
  const failed = (doc, sketch, tool, re) => {
    try {
      doc.editSketch('S', sketch, tool);
    } catch (e) {
      assert.match(e.detail ?? e.message, re, JSON.stringify(tool));
      return;
    }
    assert.fail(`${JSON.stringify(tool)} must fail`);
  };
  const area = (doc, sketch) => doc.solveSketch('S', sketch).profile.regions[0].area;
  const extruded = new WeakSet();
  const extrudedVolume = (doc, sketch, distance) => {
    doc.editFeature('S', { sketch });
    if (!extruded.has(doc)) {
      doc.addFeature({ type: 'Extrude', id: 'E', parameters: { distance }, links: { sketch: 'S' } });
      extruded.add(doc);
    }
    doc.rebuild();
    return doc.properties('final').volume;
  };
  // Length of the sampled curve (exact for lines, a lower bound within the sampling tolerance for arcs).
  const sampledLength = (c) => {
    let sum = 0;
    for (let i = 2; i < c.polyline.length; i += 2) sum += Math.hypot(c.polyline[i] - c.polyline[i - 2], c.polyline[i + 1] - c.polyline[i - 1]);
    return sum;
  };
  const circleSketch = () => ({
    points: [{ x: '0', y: '0', fixed: true }],
    geometry: [{ type: 'circle', center: 0, radius: '10' }],
    constraints: [{ type: 'radius', a: 1, b: -1, c: -1, value: '10' }],
    regions: [],
  });

  test('split a rectangle side: five curves, area unchanged, free division point, then the width follows', () => {
    withSketch(rectangle(), (doc) => {
      const s0 = doc.solveSketch('S', rectangle()).sketch;
      const out = doc.editSketch('S', s0, { name: 'split', entity: 3, picks: [[45, 41]] });
      assert.equal(out.sketch.geometry.length, 5);
      assert.equal(out.created.length, 1);
      assert.deepEqual(out.modified, [3]);
      assert.equal(out.points.length, 1);
      const sol = doc.solveSketch('S', out.sketch);
      assert.equal(sol.dof, 1, 'the division point slides along the side');
      close(area(doc, out.sketch), 2400, 1e-6, 'area');
      const wider = structuredClone(out.sketch);
      wider.constraints[4].value = '80';
      close(area(doc, wider), 3200, 1e-6, 'area after the width change');
      close(extrudedVolume(doc, wider, 10), 32000, 1e-3, 'extruded volume');
    });
  });

  test('split with a dimension: pieces 15 and 45 (width 60) become 15 and 65 at width 80, degrees of freedom unchanged', () => {
    withSketch(rectangle(), (doc) => {
      const s0 = doc.solveSketch('S', rectangle()).sketch;
      const out = doc.editSketch('S', s0, { name: 'split', entity: 3, picks: [[45, 40]], dimension: true });
      assert.ok(out.dimension > 0);
      assert.equal(doc.solveSketch('S', out.sketch).dof, 0);
      const wider = structuredClone(out.sketch);
      wider.constraints[4].value = '80';
      const sol = doc.solveSketch('S', wider);
      assert.equal(sol.definition, 'fully-defined');
      const q = sol.points[out.points[0]];
      close(q.x, 65, 1e-7, 'division point x = 80 - 15');
      close(q.y, 40, 1e-7, 'division point y');
      close(sol.profile.regions[0].area, 3200, 1e-6, 'area');
      close(sampledLength(sol.curves.find((c) => c.entity === 3)), 15, 1e-7, 'first piece of the top');
      close(sampledLength(sol.curves.find((c) => c.entity === out.created[0])), 65, 1e-7, 'second piece of the top');
    });
  });

  test('split a circle at two points: arcs of 90 and 270 degrees, the radius still drives them', () => {
    const sketch = circleSketch();
    withSketch(sketch, (doc) => {
      const s0 = doc.solveSketch('S', sketch).sketch;
      const out = doc.editSketch('S', s0, { name: 'split', entity: 1, picks: [[30, 0], [0, 25]] });
      assert.equal(out.created.length, 2);
      assert.deepEqual(out.removed, [1]);
      assert.equal(out.sketch.geometry.filter((g) => g.type === 'arc').length, 2);
      assert.equal(out.sketch.geometry.filter((g) => g.type === 'circle').length, 0);
      const sol = doc.solveSketch('S', out.sketch);
      const lengths = sol.curves.map(sampledLength).sort((a, b) => a - b);
      close(lengths[0], 5 * PI, 5 * PI * 2e-3, 'arc of 90 degrees');
      close(lengths[1], 15 * PI, 15 * PI * 2e-3, 'arc of 270 degrees');
      close(area(doc, out.sketch), 100 * PI, 1e-6, 'area');
      close(extrudedVolume(doc, out.sketch, 10), 1000 * PI, 1e-6 * 1000 * PI, 'volume');
      const bigger = structuredClone(out.sketch);
      const radius = bigger.constraints.find((c) => c.type === 'radius');
      assert.ok(radius, 'the radius dimension moved to the first arc');
      radius.value = '15';
      close(extrudedVolume(doc, bigger, 10), 2250 * PI, 1e-6 * 2250 * PI, 'volume at radius 15');
    });
  });

  test('split errors: a point at an end, a wrong number of points, a missing entity, a spline through points', () => {
    withSketch(rectangle(), (doc) => {
      const s0 = doc.solveSketch('S', rectangle()).sketch;
      failed(doc, s0, { name: 'split', entity: 3, picks: [[60, 40]] }, /at an end/);
      failed(doc, s0, { name: 'split', entity: 3, picks: [[20, 40], [30, 40]] }, /one point/);
      failed(doc, s0, { name: 'split', entity: 3, picks: [[80, 40]] }, /outside/);
      failed(doc, s0, { name: 'split', entity: 9, picks: [[1, 1]] }, /no sketch entity 9/);
      failed(doc, s0, { name: 'split', entity: 3, picks: [] }, /one point/);
    });
    const spline = {
      points: [{ x: '0', y: '0', fixed: true }, { x: '20', y: '15' }, { x: '40', y: '-5' }, { x: '60', y: '10' }],
      geometry: [{ type: 'interpolated-spline', poles: [0, 1, 2, 3], tangents: [] }],
      constraints: [],
      regions: [],
    };
    withSketch(spline, (doc) => {
      const s0 = doc.solveSketch('S', spline).sketch;
      failed(doc, s0, { name: 'split', entity: 1, picks: [[30, 5]] }, /spline through points/);
      failed(doc, s0, { name: 'stretch', points: [1], vector: [1, 0] }, /spline through points/);
    });
  });

  test('stretch the right side of the rectangle: 70 x 40, the width follows, still fully defined', () => {
    withSketch(rectangle(), (doc) => {
      const s0 = doc.solveSketch('S', rectangle()).sketch;
      const out = doc.editSketch('S', s0, { name: 'stretch', points: [1, 2], vector: [10, 0] });
      assert.equal(out.droppedConstraints, 0);
      assert.equal(out.sketch.constraints[4].value, '70');
      assert.equal(out.sketch.constraints[5].value, '40');
      const sol = doc.solveSketch('S', out.sketch);
      assert.equal(sol.definition, 'fully-defined');
      close(sol.profile.regions[0].area, 70 * 40, 1e-6, 'area');
      close(extrudedVolume(doc, out.sketch, 5), 70 * 40 * 5, 1e-3, 'volume');
      const taller = structuredClone(out.sketch);
      taller.constraints[5].value = '30';
      close(area(doc, taller), 70 * 30, 1e-6, 'area after the height change');
    });
  });

  test('stretch keeps the expressions of dimensions that follow variables', () => {
    const sketch = rectangle();
    sketch.constraints[4].value = 'W';
    const doc = modeling.createDocument();
    try {
      doc.setVariable('W', '60');
      doc.addFeature({ type: 'Sketch', id: 'S', options: { plane: 'XY' }, sketch });
      doc.rebuild();
      const s0 = doc.solveSketch('S', sketch).sketch;
      const out = doc.editSketch('S', s0, { name: 'stretch', points: [1, 2], vector: [10, 0] });
      assert.equal(out.sketch.constraints[4].value, '(W)+10');
      doc.setVariable('W', '100');
      doc.rebuild();
      close(area(doc, out.sketch), 110 * 40, 1e-6, 'area follows the variable');
    } finally {
      doc.dispose();
    }
  });

  test('stretch of every vertex is a move; without relations the constraints of the points are dropped', () => {
    withSketch(rectangle(), (doc) => {
      const s0 = doc.solveSketch('S', rectangle()).sketch;
      const moved = doc.editSketch('S', s0, { name: 'stretch', points: [0, 1, 2, 3], vector: [7, -3] });
      assert.equal(moved.droppedConstraints, 0);
      assert.equal(moved.sketch.constraints.length, s0.constraints.length);
      assert.equal(moved.sketch.constraints[4].value, '60');
      assert.equal(moved.sketch.points[0].x, '7');
      assert.equal(moved.sketch.points[0].y, '-3');
      close(area(doc, moved.sketch), 2400, 1e-6, 'area');
      const free = doc.editSketch('S', s0, { name: 'stretch', points: [1, 2], vector: [10, 0], keepRelations: false });
      assert.equal(free.droppedConstraints, 5);
      assert.equal(free.sketch.constraints.length, 1);
      close(area(doc, free.sketch), 70 * 40, 1e-6, 'area');
    });
  });

  test('stretch errors: a relation that would break, no points, unknown point, zero vector', () => {
    withSketch(rectangle(), (doc) => {
      const s0 = doc.solveSketch('S', rectangle()).sketch;
      failed(doc, s0, { name: 'stretch', points: [1], vector: [0, 5] }, /horizontal.*without relations/);
      failed(doc, s0, { name: 'stretch', points: [], vector: [1, 0] }, /must not be empty/);
      failed(doc, s0, { name: 'stretch', points: [9], vector: [1, 0] }, /no sketch point 9/);
      failed(doc, s0, { name: 'stretch', points: [1, 2], vector: [0, 0] }, /zero vector/);
    });
  });
});

describe('editSketch: merge-points (docs/modeling/SKETCH_EDIT_TOOLS.md)', () => {
  const failed = (doc, sketch, tool, re) => {
    try {
      doc.editSketch('S', sketch, tool);
    } catch (e) {
      assert.match(e.detail ?? e.message, re, JSON.stringify(tool));
      return;
    }
    assert.fail(`${JSON.stringify(tool)} must fail`);
  };
  // Rectangle 60 x 40 whose left side ends in the extra point 4 at (0.02, 40.01) instead of the corner 3 (0, 40):
  // the contour is open by a gap of sqrt(0.02^2 + 0.01^2).
  const gapped = () => {
    const s = rectangle();
    s.points.push({ x: '0.02', y: '40.01', fixed: false });
    const left = s.geometry[3];
    if (left.start === 3) left.start = 4;
    else left.end = 4;
    for (const c of s.constraints) {
      if (c.type === 'vertical' && ((c.a === 3 && c.b === 0) || (c.a === 0 && c.b === 3))) {
        if (c.a === 3) c.a = 4;
        else c.b = 4;
      }
    }
    return s;
  };
  const opens = (doc, sketch) => doc.solveSketch('S', sketch).profile.issues.filter((i) => i.kind === 'open-contour' || i.kind === 'OpenContour').length;

  test('the gap in a corner: the contour is open, after the merge the region is 60 x 40 and it extrudes', () => {
    withSketch(gapped(), (doc) => {
      const s0 = doc.solveSketch('S', gapped()).sketch;
      assert.equal(doc.solveSketch('S', s0).profile.regions.length, 0, 'open contour: no region');
      assert.ok(doc.solveSketch('S', s0).profile.issues.length > 0);
      const out = doc.editSketch('S', s0, { name: 'merge-points', points: [3, 4] });
      assert.equal(out.constraints.length, 1);
      const added = out.sketch.constraints[out.constraints[0] - 1];
      assert.equal(added.type, 'coincident');
      assert.deepEqual([added.a, added.b].sort(), [3, 4]);
      const sol = doc.solveSketch('S', out.sketch);
      assert.equal(sol.definition, 'fully-defined');
      assert.equal(sol.profile.issues.length, 0);
      close(sol.profile.regions[0].area, 2400, 1e-6, 'area');
      assert.equal(out.sketch.points[4].x, '0');
      assert.equal(out.sketch.points[4].y, '40');
      // The dependent operation follows a size change: width 60 -> 80, 80 x 40 x 5 = 16000.
      doc.editFeature('S', { sketch: out.sketch });
      doc.addFeature({ type: 'Extrude', id: 'E', parameters: { distance: 5 }, links: { sketch: 'S' } });
      doc.rebuild();
      close(doc.properties('final').volume, 2400 * 5, 1e-3, 'volume');
      const wider = structuredClone(out.sketch);
      wider.constraints[4].value = '80';
      doc.editFeature('S', { sketch: wider });
      doc.rebuild();
      close(doc.properties('final').volume, 3200 * 5, 1e-3, 'volume after the width change');
    });
  });

  test('merge-points errors: count, unknown point, two ends of one curve, already coincident, conflicting constraints', () => {
    withSketch(gapped(), (doc) => {
      const s0 = doc.solveSketch('S', gapped()).sketch;
      failed(doc, s0, { name: 'merge-points', points: [3] }, /exactly two/);
      failed(doc, s0, { name: 'merge-points', points: [3, 9] }, /no sketch point 9/);
      failed(doc, s0, { name: 'merge-points', points: [3, 3] }, /two different points/);
      failed(doc, s0, { name: 'merge-points', points: [0, 1] }, /one curve/);
      failed(doc, s0, { name: 'merge-points', points: [1, 4] }, /conflict/);
      const out = doc.editSketch('S', s0, { name: 'merge-points', points: [3, 4] });
      failed(doc, out.sketch, { name: 'merge-points', points: [4, 3] }, /already coincident/);
    });
  });
});

describe('editSketch: repair-sketch (docs/modeling/SKETCH_EDIT_TOOLS.md, E4.5)', () => {
  const failed = (doc, sketch, tool, re) => {
    try {
      doc.editSketch('S', sketch, tool);
    } catch (e) {
      assert.match(e.detail ?? e.message, re, JSON.stringify(tool));
      return;
    }
    assert.fail(`${JSON.stringify(tool)} must fail`);
  };
  // Rectangle 60 x 40 whose left side ends in the extra point 4 at (0.02, 40.01) instead of the corner 3 (0, 40).
  const gapped = (gapY = 0.01) => {
    const s = rectangle();
    s.points.push({ x: '0.02', y: String(40 + gapY), fixed: false });
    const left = s.geometry[3];
    if (left.start === 3) left.start = 4;
    else left.end = 4;
    for (const c of s.constraints) {
      if (c.type === 'vertical' && ((c.a === 3 && c.b === 0) || (c.a === 0 && c.b === 3))) {
        if (c.a === 3) c.a = 4;
        else c.b = 4;
      }
    }
    return s;
  };
  // A stray line of zero length (points 5, 6) and a copy of the bottom side on points of its own (7, 8).
  const damaged = () => {
    const s = gapped();
    s.points.push({ x: '10', y: '10', fixed: false }, { x: '10', y: '10', fixed: false });
    s.geometry.push({ type: 'line', start: 5, end: 6 });
    s.points.push({ x: '0', y: '0', fixed: false }, { x: '60', y: '0', fixed: false });
    s.geometry.push({ type: 'line', start: 7, end: 8 });
    return s;
  };

  test('degenerate line, duplicate side and a gap: repaired, the region is 60 x 40 and follows the width', () => {
    withSketch(damaged(), (doc) => {
      const s0 = doc.solveSketch('S', damaged()).sketch;
      const before = doc.solveSketch('S', s0);
      assert.equal(before.profile.regions.length, 0, 'the open contour has no region');
      const out = doc.editSketch('S', s0, { name: 'repair-sketch' });
      assert.equal(out.repair.degenerate, 1);
      assert.equal(out.repair.merged, 1);
      assert.equal(out.repair.closed, 1);
      assert.deepEqual(out.repair.remaining, []);
      assert.deepEqual(out.repair.notes, []);
      assert.equal(out.removed.length, 2);
      assert.equal(out.sketch.geometry.length, 4, 'the stray line and the copy are gone');
      assert.equal(out.sketch.points.length, 5, 'their points are gone, the gap point stays (joined to the corner)');
      const sol = doc.solveSketch('S', out.sketch);
      assert.equal(sol.profile.issues.length, 0);
      close(sol.profile.regions[0].area, 2400, 1e-6, 'area 60 * 40');
      doc.editFeature('S', { sketch: out.sketch });
      doc.addFeature({ type: 'Extrude', id: 'E', parameters: { distance: 5 }, links: { sketch: 'S' } });
      doc.rebuild();
      close(doc.properties('final').volume, 2400 * 5, 1e-3, 'volume 60 * 40 * 5');
      const wider = structuredClone(out.sketch);
      const width = wider.constraints.find((c) => c.type === 'distance' && String(c.value) === '60');
      assert.ok(width, 'the width dimension survived the repair');
      width.value = '80';
      doc.editFeature('S', { sketch: wider });
      doc.rebuild();
      close(doc.properties('final').volume, 3200 * 5, 1e-3, 'volume after the width change, 80 * 40 * 5');
    });
  });

  test('a gap beyond the tolerance is reported with its place; options switch the steps off', () => {
    const wide = gapped(1.98); // free ends (0, 40) and (0.02, 41.98): about 1.98 apart
    withSketch(wide, (doc) => {
      const s0 = doc.solveSketch('S', wide).sketch;
      const out = doc.editSketch('S', s0, { name: 'repair-sketch', tolerance: 0.1 });
      assert.equal(out.repair.closed, 0);
      close(out.repair.tolerance, 0.1, 1e-12, 'tolerance');
      assert.equal(out.repair.remaining.length > 0, true);
      const open = out.repair.remaining.find((i) => i.kind === 'open contour');
      assert.ok(open, JSON.stringify(out.repair.remaining));
      assert.ok(Number.isFinite(open.x) && Number.isFinite(open.y));
      assert.ok(open.entities.length > 0);
      const off = doc.editSketch('S', doc.solveSketch('S', gapped()).sketch, { name: 'repair-sketch', closeGaps: false });
      assert.equal(off.repair.closed, 0);
      assert.ok(off.repair.remaining.length > 0);
    });
  });

  test('default tolerance is 1e-3 of the sketch size; a clean sketch changes nothing', () => {
    withSketch(rectangle(), (doc) => {
      const s0 = doc.solveSketch('S', rectangle()).sketch;
      const out = doc.editSketch('S', s0, { name: 'repair-sketch' });
      close(out.repair.tolerance, 0.06, 1e-12, 'default tolerance 1e-3 * 60');
      assert.deepEqual([out.repair.degenerate, out.repair.merged, out.repair.closed], [0, 0, 0]);
      assert.deepEqual(out.removed, []);
      assert.deepEqual(out.sketch.geometry, s0.geometry);
      assert.equal(out.sketch.constraints.length, s0.constraints.length);
    });
  });

  test('errors: tolerance out of range, constraints that disagree after the gap is closed', () => {
    withSketch(gapped(), (doc) => {
      const s0 = doc.solveSketch('S', gapped()).sketch;
      failed(doc, s0, { name: 'repair-sketch', tolerance: 5 }, /tolerance must be between/);
      failed(doc, s0, { name: 'repair-sketch', tolerance: -1 }, /tolerance must be between/);
      // Point 4 is held at its distance from the origin, the corner 3 at another one: the merge cannot satisfy both.
      const held = structuredClone(s0);
      held.constraints.push({ type: 'distance', a: 0, b: 3, value: '40' }, { type: 'distance', a: 0, b: 4, value: '40.01' });
      const solved = doc.solveSketch('S', held);
      assert.equal(solved.conflicting.length, 0, 'the sketch itself is consistent before the repair');
      failed(doc, solved.sketch, { name: 'repair-sketch' }, /remaining constraints conflict/);
    });
  });
});

describe('editSketch: equation-curve (docs/modeling/SKETCH_EQUATION_CURVE.md, E5a, E5b)', () => {
  const empty = () => ({ points: [], geometry: [], constraints: [], regions: [] });
  const failed = (doc, sketch, tool, re) => {
    try {
      doc.editSketch('S', sketch, tool);
    } catch (e) {
      assert.match(e.detail ?? e.message, re, JSON.stringify(tool));
      return;
    }
    assert.fail(`${JSON.stringify(tool)} must fail`);
  };
  const extrude = (doc, sketch, distance) => {
    doc.editFeature('S', { sketch });
    doc.addFeature({ type: 'Extrude', id: 'E', parameters: { distance }, links: { sketch: 'S' } });
    doc.rebuild();
    return doc.properties('final').volume;
  };

  test('parabola y = x^2/20 over [-10, 10] closed by a line: length 22.956, Archimedes segment 66.667, extruded by 10: 666.67', () => {
    withSketch(empty(), (doc) => {
      const out = doc.editSketch('S', empty(), { name: 'equation-curve', mode: 'cartesian', y: 'x^2/20', t0: -10, t1: 10, tolerance: 0.001, closed: true });
      const length = 10 * (Math.sqrt(2) + Math.asinh(1));
      assert.equal(out.equation.mode, 'cartesian');
      assert.equal(out.equation.closed, 'line');
      assert.ok(out.equation.deviation <= 0.001, `deviation ${out.equation.deviation}`);
      close(out.equation.length, length, length * 1e-3, 'arc length 2 * 5 * (sqrt 2 + asinh 1)');
      assert.deepEqual(out.created, [1, 2], 'the spline and the closing line');
      assert.equal(out.sketch.geometry[0].type, 'interpolated-spline');
      assert.equal(out.sketch.geometry[1].type, 'line');
      assert.equal(out.points.length, out.equation.segments + 1);
      assert.ok(out.sketch.points.every((p) => p.fixed === true), 'every sampled point is fixed');
      const sol = doc.solveSketch('S', out.sketch);
      assert.equal(sol.definition, 'fully-defined');
      assert.equal(sol.dof, 0);
      close(sol.profile.regions[0].area, (2 / 3) * 20 * 5, (length + 20) * 1e-3, 'Archimedes segment 2/3 * 20 * 5');
      close(extrude(doc, out.sketch, 10), 666.667, 10 * (length + 20) * 1e-3, 'volume 66.667 * 10');
    });
  });

  test('circle x = 10 cos t, y = 10 sin t over [0, 360]: one closed spline, area pi R^2, perimeter 2 pi R', () => {
    withSketch(empty(), (doc) => {
      const out = doc.editSketch('S', empty(), { name: 'equation-curve', mode: 'parametric', x: '10*cos(t)', y: '10*sin(t)', t0: 0, t1: 360, tolerance: 0.001, closed: true });
      assert.equal(out.equation.closed, 'curve');
      assert.deepEqual(out.created, [1]);
      const perimeter = 20 * PI;
      close(out.equation.length, perimeter, perimeter * 1e-3, 'perimeter');
      const spline = out.sketch.geometry[0];
      assert.equal(spline.poles[0], spline.poles[spline.poles.length - 1], 'the spline ends where it starts');
      const sol = doc.solveSketch('S', out.sketch);
      close(sol.profile.regions[0].area, 100 * PI, perimeter * 1e-3, 'area pi R^2');
      close(extrude(doc, out.sketch, 10), 1000 * PI, 10 * perimeter * 1e-3, 'volume pi R^2 * 10');
    });
  });

  test('polar r = R with link: false takes the value of the document variable once (numbers, a later change of R does not move the curve)', () => {
    withSketch(empty(), (doc) => {
      doc.setVariable('R', '15');
      doc.rebuild(); // variables are evaluated by a rebuild
      const out = doc.editSketch('S', empty(), { name: 'equation-curve', mode: 'polar', r: 'R', t0: 0, t1: 360, tolerance: 0.001, closed: true, link: false });
      assert.equal(out.equation.linked, false);
      assert.deepEqual(out.equation.variables, ['R'], 'the variable is reported even when it is not linked');
      assert.ok(out.sketch.points.every((p) => !/R/.test(p.x + p.y)), 'numbers only');
      close(extrude(doc, out.sketch, 10), 2250 * PI, 10 * 30 * PI * 1e-3, 'volume pi * 15^2 * 10');
      doc.setVariable('R', '20');
      doc.rebuild();
      close(doc.properties('final').volume, 2250 * PI, 10 * 30 * PI * 1e-3, 'unchanged after R = 20');
    });
  });

  test('E5b: circle R cos t, R sin t linked to R: area pi R^2 314.16 -> 706.86, extruded by 10: 3141.6 -> 7068.6, one solve, no degrees of freedom', () => {
    withSketch(empty(), (doc) => {
      doc.setVariable('R', '10');
      doc.rebuild();
      const out = doc.editSketch('S', empty(), { name: 'equation-curve', mode: 'parametric', x: 'R*cos(t)', y: 'R*sin(t)', t0: 0, t1: 360, tolerance: 0.001, closed: true });
      assert.equal(out.equation.linked, true);
      assert.deepEqual(out.equation.variables, ['R']);
      assert.equal(out.equation.closed, 'curve');
      assert.ok(out.sketch.points.every((p) => p.fixed === true && /R/.test(p.x + p.y)), 'every point is a fixed expression of R');
      assert.ok(out.sketch.geometry[0].tangents.every((t) => /atan2/.test(t.angle)), 'the end tangents are expressions as well');
      close(extrude(doc, out.sketch, 10), 1000 * PI, 10 * 20 * PI * 1e-3, 'volume pi * 10^2 * 10 = 3141.6');
      assert.equal(doc.solveSketch('S', out.sketch).dof, 0);
      doc.setVariable('R', '15');
      doc.rebuild();
      assert.equal(doc.feature('S').state, 'ok');
      close(doc.properties('final').volume, 2250 * PI, 10 * 30 * PI * 1e-3 * 1.5, 'volume pi * 15^2 * 10 = 7068.6 after R = 15');
      // The file keeps the expressions and opens again with the same result.
      const reopened = doc.save();
      assert.ok(!reopened.includes('R*cos(t)'), 'the equation text is not in the file');
      assert.ok(reopened.includes('R*cos(('), 'the point expressions keep the variable name');
    });
  });

  test('E5b: parabola y = x^2/k closed by the chord follows k: segment 2/3 * 20 * (100 / k), extruded by 10', () => {
    withSketch(empty(), (doc) => {
      doc.setVariable('k', '20');
      doc.rebuild();
      const out = doc.editSketch('S', empty(), { name: 'equation-curve', mode: 'cartesian', y: 'x^2/k', t0: -10, t1: 10, tolerance: 0.001, closed: true });
      assert.equal(out.equation.linked, true);
      close(extrude(doc, out.sketch, 10), 666.667, 0.2, 'k = 20');
      for (const k of [40, 50]) {
        doc.setVariable('k', String(k));
        doc.rebuild();
        assert.equal(doc.feature('S').state, 'ok', `sketch at k = ${k}`);
        close(doc.properties('final').volume, 10 * (2 / 3) * 20 * (100 / k), 0.2, `k = ${k}`);
      }
    });
  });

  test('E5b: an equation without document variables is written as numbers, whatever link says', () => {
    withSketch(empty(), (doc) => {
      const out = doc.editSketch('S', empty(), { name: 'equation-curve', mode: 'cartesian', y: 'x^2/20', t0: -10, t1: 10, link: true });
      assert.equal(out.equation.linked, false);
      assert.deepEqual(out.equation.variables, []);
      assert.ok(out.sketch.points.every((p) => !Number.isNaN(Number(p.x)) && !Number.isNaN(Number(p.y))), 'numbers');
    });
  });

  test('Archimedean spiral r = t * pi / 180 over [0, 360] degrees: length 0.5 * (a sqrt(1 + a^2) + asinh a), a = 2 pi; limits may be expressions', () => {
    withSketch(empty(), (doc) => {
      doc.setVariable('TURN', '360');
      doc.rebuild();
      const out = doc.editSketch('S', empty(), { name: 'equation-curve', mode: 'polar', r: 't*pi/180', t0: 0, t1: 'TURN', tolerance: 0.001 });
      const a = 2 * PI;
      const length = 0.5 * (a * Math.sqrt(1 + a * a) + Math.asinh(a));
      assert.equal(out.equation.closed, 'none');
      close(out.equation.length, length, length * 1e-3, 'spiral length');
    });
  });

  test('the curve is added to an existing sketch without touching it', () => {
    const base = rectangle();
    withSketch(base, (doc) => {
      const s0 = doc.solveSketch('S', base).sketch;
      const out = doc.editSketch('S', s0, { name: 'equation-curve', mode: 'cartesian', y: '5*sin(x)', t0: 0, t1: 180, tolerance: 0.01 });
      assert.deepEqual(out.created, [5]);
      assert.equal(out.sketch.geometry.length, s0.geometry.length + 1);
      assert.equal(out.sketch.constraints.length, s0.constraints.length);
      assert.deepEqual(out.sketch.points.slice(0, s0.points.length), s0.points);
      assert.equal(out.points[0], s0.points.length);
    });
  });

  test('errors: range, unknown name, syntax, unsafe text, non-finite value, missing fields, tolerance, segments, unreachable tolerance', () => {
    withSketch(empty(), (doc) => {
      const s = empty();
      const base = { name: 'equation-curve', mode: 'cartesian', y: 'x', t0: 0, t1: 1 };
      failed(doc, s, { ...base, t0: 1, t1: 1 }, /t0 < t1/);
      failed(doc, s, { ...base, t1: 'nonsense(' }, /tool\.t1/);
      failed(doc, s, { ...base, y: 'k*x' }, /unknown name 'k'/);
      failed(doc, s, { ...base, y: 't' }, /unknown name 't'/);
      failed(doc, s, { ...base, y: 'x*' }, /cannot be parsed/);
      failed(doc, s, { ...base, y: 'x; 1' }, /equation y\(x\)/);
      failed(doc, s, { ...base, y: '=BOM.B5' }, /equation y\(x\)/);
      failed(doc, s, { ...base, y: 'x'.repeat(600) }, /longer than 512/);
      failed(doc, s, { ...base, y: '('.repeat(40) + 'x' + ')'.repeat(40) }, /nests parentheses/);
      failed(doc, s, { ...base, y: '1/x' }, /at x = 0/);
      failed(doc, s, { ...base, y: 'sqrt(x)', t0: -1 }, /at x = /);
      failed(doc, s, { ...base, y: 'pow(10, 400)' }, /not finite/);
      failed(doc, s, { ...base, y: '2000000*x' }, /farther than/);
      failed(doc, s, { name: 'equation-curve', mode: 'parametric', x: 't', t0: 0, t1: 1 }, /tool\.y/);
      failed(doc, s, { name: 'equation-curve', mode: 'parametric', x: '5', y: '5', t0: 0, t1: 1 }, /stands still/);
      failed(doc, s, { name: 'equation-curve', mode: 'spiral', y: 'x', t0: 0, t1: 1 }, /tool\.mode/);
      failed(doc, s, { ...base, tolerance: 1e-9 }, /tolerance/);
      failed(doc, s, { ...base, segments: 2 }, /segments/);
      failed(doc, s, { ...base, segments: 300 }, /segments/);
      failed(doc, s, { ...base, y: '50*sin(x*100)', t0: 0, t1: 3600, tolerance: 1e-6 }, /best deviation/);
    });
  });
});

describe('editSketch: whole sketch by move, rotate and scale with `points` (docs/modeling/SKETCH_EDIT_TOOLS.md, E4.6)', () => {
  const failed = (doc, sketch, tool, re) => {
    try {
      doc.editSketch('S', sketch, tool);
    } catch (e) {
      assert.match(e.detail ?? e.message, re, JSON.stringify(tool));
      return;
    }
    assert.fail(`${JSON.stringify(tool)} must fail`);
  };
  // Rectangle 60 x 40 and a point drawn on its own at (10, 10): index 4.
  const withFreePoint = () => {
    const s = rectangle();
    s.points.push({ x: '10', y: '10', fixed: false });
    return s;
  };
  const all = [1, 2, 3, 4];

  test('scale 2 about the origin: rectangle 120 x 80 = 9600, the free point at (20, 20), dimensions doubled, fully defined; the extrusion follows the width', () => {
    withSketch(withFreePoint(), (doc) => {
      const s0 = doc.solveSketch('S', withFreePoint()).sketch;
      const out = doc.editSketch('S', s0, { name: 'scale', entities: all, points: [4], center: [0, 0], factor: 2 });
      const sol = doc.solveSketch('S', out.sketch);
      assert.equal(sol.definition, 'under-defined', 'the free point has no constraints');
      assert.equal(sol.profile.issues.length, 0);
      close(sol.profile.regions[0].area, 60 * 2 * 40 * 2, 1e-6, 'area k^2 * 2400');
      close(Number(out.sketch.points[4].x), 20, 1e-9, 'free point x');
      close(Number(out.sketch.points[4].y), 20, 1e-9, 'free point y');
      assert.deepEqual(sol.constraintValues.slice(4), [120, 80]);
      // Without `points` the free point stays where it was.
      const plain = doc.editSketch('S', s0, { name: 'scale', entities: all, center: [0, 0], factor: 2 });
      close(Number(plain.sketch.points[4].x), 10, 1e-9, 'untouched free point');
      doc.editFeature('S', { sketch: out.sketch });
      doc.addFeature({ type: 'Extrude', id: 'E', parameters: { distance: 5 }, links: { sketch: 'S' } });
      doc.rebuild();
      close(doc.properties('final').volume, 9600 * 5, 1e-3, 'volume 120 * 80 * 5');
      const wider = structuredClone(out.sketch);
      const width = wider.constraints.find((c) => c.type === 'distance' && String(c.value) === '120');
      assert.ok(width, 'the width dimension is 120 after the scale');
      width.value = '150';
      doc.editFeature('S', { sketch: wider });
      doc.rebuild();
      close(doc.properties('final').volume, 150 * 80 * 5, 1e-3, 'volume after the width change');
    });
  });

  test('rotate 90 degrees about the origin: corners (0,0), (0,60), (-40,60), (-40,0), horizontal and vertical swap, the free point at (-10, 10)', () => {
    withSketch(withFreePoint(), (doc) => {
      const s0 = doc.solveSketch('S', withFreePoint()).sketch;
      const out = doc.editSketch('S', s0, { name: 'rotate', entities: all, points: [4], center: [0, 0], angle: 90 });
      const sol = doc.solveSketch('S', out.sketch);
      close(sol.profile.regions[0].area, 2400, 1e-6, 'area is kept');
      const xs = out.sketch.points.slice(0, 4).map((p) => Math.round(Number(p.x) * 1e6) / 1e6).sort((a, b) => a - b);
      const ys = out.sketch.points.slice(0, 4).map((p) => Math.round(Number(p.y) * 1e6) / 1e6).sort((a, b) => a - b);
      assert.deepEqual(xs, [-40, -40, 0, 0]);
      assert.deepEqual(ys, [0, 0, 60, 60]);
      close(Number(out.sketch.points[4].x), -10, 1e-9, 'free point x');
      close(Number(out.sketch.points[4].y), 10, 1e-9, 'free point y');
      assert.equal(out.sketch.constraints.filter((c) => c.type === 'horizontal').length, 2, 'the two verticals became horizontals and vice versa: still 2 + 2');
      assert.equal(out.sketch.constraints.filter((c) => c.type === 'vertical').length, 2);
    });
  });

  test('move carries the free point; `points` errors: a copy, an unknown point', () => {
    withSketch(withFreePoint(), (doc) => {
      const s0 = doc.solveSketch('S', withFreePoint()).sketch;
      const out = doc.editSketch('S', s0, { name: 'move', entities: all, points: [4], vector: [5, -3] });
      close(Number(out.sketch.points[4].x), 15, 1e-9, 'free point x');
      close(Number(out.sketch.points[4].y), 7, 1e-9, 'free point y');
      failed(doc, s0, { name: 'rotate', entities: all, points: [4], center: [0, 0], angle: 30, copy: true }, /only in place/);
      failed(doc, s0, { name: 'move', entities: all, points: [9], vector: [1, 0] }, /no sketch point 9/);
    });
  });
});

describe('solveSketch options.paths: diagnostics for the sketch check (docs/modeling/SKETCH_EDIT_TOOLS.md, E4.4)', () => {
  const lines = (pts, geo, extra = {}) => ({
    points: pts.map(([x, y]) => ({ x: String(x), y: String(y), fixed: false })),
    geometry: geo.map(([a, b]) => ({ type: 'line', start: a, end: b })),
    constraints: [],
    regions: [],
    ...extra,
  });
  const solve = (doc, sketch, options = { paths: true }) => doc.solveSketch('S', sketch, options);
  const open = (issues) => issues.filter((i) => i.kind === 'open contour');

  test('without options.paths the profile has no path fields; with it, a closed rectangle is a valid closed path', () => {
    withSketch(rectangle(), (doc) => {
      const plain = solve(doc, rectangle(), {});
      assert.equal(plain.profile.pathIssues, undefined);
      assert.equal(plain.profile.pathError, undefined);
      const sol = solve(doc, rectangle());
      assert.deepEqual(sol.profile.issues, []);
      assert.deepEqual(sol.profile.pathIssues, []);
      assert.equal(sol.profile.pathError, null);
      assert.equal(sol.profile.regions.length, 1);
    });
  });

  test('the rectangle 60 x 40 without its top side: one open contour for a profile, no blocking issue for a path', () => {
    const sketch = rectangle();
    sketch.geometry.splice(2, 1);
    withSketch(rectangle(), (doc) => {
      const sol = solve(doc, sketch);
      assert.equal(sol.profile.issues.length, 1, JSON.stringify(sol.profile.issues));
      assert.equal(sol.profile.issues[0].kind, 'open contour');
      assert.equal(sol.profile.issues[0].entities.length, 3);
      // The free ends of the chain are the corners (60, 40) and (0, 40).
      const [x, y] = sol.profile.issues[0].location;
      assert.ok((Math.abs(x) < 1e-9 || Math.abs(x - 60) < 1e-9) && Math.abs(y - 40) < 1e-9, `location ${x}, ${y}`);
      assert.deepEqual(sol.profile.regions, []);
      assert.equal(open(sol.profile.pathIssues).length, sol.profile.pathIssues.length, 'only open ends');
      assert.equal(sol.profile.pathError, null);
    });
  });

  test('two crossing diagonals: the strict path check reports the crossing at (5, 5) and the builder refuses', () => {
    const x = lines([[0, 0], [10, 10], [0, 10], [10, 0]], [[0, 1], [2, 3]]);
    withSketch(x, (doc) => {
      const sol = solve(doc, x);
      const crossing = sol.profile.pathIssues.filter((i) => i.kind === 'intersection');
      assert.equal(crossing.length, 1, JSON.stringify(sol.profile.pathIssues));
      close(crossing[0].location[0], 5, 1e-9, 'x');
      close(crossing[0].location[1], 5, 1e-9, 'y');
      assert.deepEqual(crossing[0].entities.slice().sort(), [1, 2]);
      assert.match(sol.profile.pathError, /intersect|cross/i);
    });
  });

  test('two separate chains are a path error, one chain of two lines is not', () => {
    const apart = lines([[0, 0], [10, 0], [20, 0], [30, 0]], [[0, 1], [2, 3]]);
    const chain = lines([[0, 0], [10, 0], [10, 10]], [[0, 1], [1, 2]]);
    withSketch(apart, (doc) => {
      assert.match(solve(doc, apart).profile.pathError, /several separate chains/);
      const ok = solve(doc, chain);
      assert.equal(ok.profile.pathError, null);
      assert.equal(open(ok.profile.issues).length, ok.profile.issues.length);
    });
  });

  test('curves of the solution carry what the revolve check measures: a construction axis line and the sampled profile', () => {
    const s = modeling.sketchTemplate({ profiles: [{ kind: 'rectangle', x: 5, y: 0, width: 10, height: 20 }] });
    s.points.push({ x: '0', y: '-10', fixed: false }, { x: '0', y: '40', fixed: false });
    s.geometry.push({ type: 'line', start: 4, end: 5, construction: true });
    withSketch(s, (doc) => {
      const sol = solve(doc, s);
      const axis = sol.curves.find((c) => c.entity === 5);
      assert.equal(axis.type, 'line');
      assert.equal(axis.construction, true);
      assert.deepEqual(Array.from(axis.polyline), [0, -10, 0, 40]);
      assert.deepEqual(sol.profile.issues, []);
      const xs = sol.curves.filter((c) => !c.construction).flatMap((c) => Array.from(c.polyline).filter((_, i) => i % 2 === 0));
      assert.ok(Math.min(...xs) >= 5 - 1e-9 && Math.max(...xs) <= 15 + 1e-9, 'the profile stays at x in [5, 15], on one side of x = 0');
    });
  });
});
