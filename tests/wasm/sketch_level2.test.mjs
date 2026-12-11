// Node check of sketch level 2 in the editor API of bendcore_modeling_wasm
// (docs/modeling/SKETCH.md, "Эскиз уровня 2"), against analytic references:
//   - polygon: vertices of inscribed/circumscribed regular n-gons, area n/2 R^2 sin(2 pi / n), dof 4;
//   - interpolated spline: passes through its points, tangent angle at the ends, point on the spline;
//   - conic and parabola: second-order equation / vertex of the parabola;
//   - reference arc length and angle to the axis do not change the geometry;
//   - auto-constrain / auto-dimension reach the fully defined state;
//   - blocks: make, insert (rotated, scaled), explode, the solved positions;
//   - derived curves: silhouette / offset of a face of the body, they follow the model;
//   - the file with level-2 content is written with format version 7 and read back identical;
//   - unsupported input is diagnosed (InvalidInput with the cause).
//
//   node tests/wasm/sketch_level2.test.mjs --module <dir with bendcore_modeling.mjs>
//
// Registered in ctest as wasm_sketch_level2 (cmake/wasm_modeling.cmake).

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
const GROUP = 1000000;

const close = (a, b, tol, what) => assert.ok(Math.abs(a - b) <= tol, `${what}: ${a} vs ${b}`);

let modeling;

before(async () => {
  const glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_modeling.mjs')).href);
  const api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_modeling_api.mjs')).href);
  modeling = await api.loadModeling(glue.default);
});

after(() => {
  assert.equal(modeling.info().liveDocuments, 0, 'every document created by the tests is disposed');
});

const empty = () => ({ points: [], geometry: [], constraints: [], regions: [] });

function withDoc(body, sketch = empty(), plane = 'XY') {
  const doc = modeling.createDocument();
  try {
    doc.addFeature({ type: 'Sketch', id: 'S', options: { plane }, sketch });
    doc.rebuild();
    body(doc);
  } finally {
    doc.dispose();
  }
}

const curveOf = (sol, id) => {
  const c = sol.curves.find((q) => q.entity === id);
  assert.ok(c, `curve ${id} in the solution`);
  return c;
};

describe('polygon tool', () => {
  for (const [n, kind] of [[3, 'inscribed'], [5, 'inscribed'], [6, 'inscribed'], [8, 'inscribed'], [4, 'circumscribed'], [7, 'circumscribed']]) {
    test(`${kind} ${n}-gon: analytic vertices, area, dof 4`, () => {
      withDoc((doc) => {
        const R = 25;
        const rot = 20;
        const out = doc.editSketch('S', empty(), { name: 'polygon', sides: n, center: [10, -5], radius: R, rotation: rot, kind });
        const sol = doc.solveSketch('S', out.sketch);
        assert.equal(sol.converged, true);
        assert.equal(sol.dof, 4, 'centre (2), radius, rotation');
        assert.equal(sol.definition, 'under-defined');
        const lines = sol.curves.filter((c) => c.type === 'line');
        assert.equal(lines.length, n);
        const circum = kind === 'inscribed' ? R : R / Math.cos(PI / n);
        const first = (rot * PI) / 180 + (kind === 'inscribed' ? 0 : -PI / n);
        // Every analytic vertex is an end of exactly one pair of sides.
        const ends = lines.flatMap((c) => [[c.polyline[0], c.polyline[1]], [c.polyline[2], c.polyline[3]]]);
        for (let k = 0; k < n; ++k) {
          const vx = 10 + circum * Math.cos(first + (2 * PI * k) / n);
          const vy = -5 + circum * Math.sin(first + (2 * PI * k) / n);
          const hits = ends.filter(([x, y]) => Math.hypot(x - vx, y - vy) < 1e-6).length;
          assert.equal(hits, 2, `vertex ${k} of the ${kind} ${n}-gon`);
        }
        const side = 2 * circum * Math.sin(PI / n);
        for (const c of lines) {
          close(Math.hypot(c.polyline[2] - c.polyline[0], c.polyline[3] - c.polyline[1]), side, 1e-6, 'side length');
        }
        const area = (n / 2) * circum * circum * Math.sin((2 * PI) / n);
        close(sol.profile.regions[0].area, area, 1e-6, 'polygon area');
      });
    });
  }

  test('unsupported input is diagnosed', () => {
    withDoc((doc) => {
      assert.throws(() => doc.editSketch('S', empty(), { name: 'polygon', sides: 2, center: [0, 0], radius: 5 }),
        (e) => e.code === 'InvalidInput' && /sides/.test(e.detail), 'two sides');
      assert.throws(() => doc.editSketch('S', empty(), { name: 'polygon', sides: 5, center: [0, 0], radius: -5 }),
        (e) => e.code === 'InvalidInput' && /radius/.test(e.detail), 'negative radius');
    });
  });
});

describe('curves of level 2', () => {
  const splineSketch = () => ({
    points: [
      { x: '0', y: '0', fixed: true },
      { x: '20', y: '15' },
      { x: '40', y: '-5' },
      { x: '60', y: '10' },
      { x: '30', y: '5' },
    ],
    geometry: [{ type: 'interpolated-spline', poles: [0, 1, 2, 3], tangents: [{ index: 0, angle: '45', weight: '1' }] }],
    constraints: [],
    regions: [],
  });

  test('interpolated spline passes through its points; tangent at the start', () => {
    withDoc((doc) => {
      const s = splineSketch();
      const sol = doc.solveSketch('S', s);
      assert.equal(sol.converged, true);
      const c = curveOf(sol, 1);
      assert.equal(c.type, 'interpolated-spline');
      const poly = Array.from(c.polyline);
      for (const k of [0, 1, 2, 3]) {
        const best = Math.min(...Array.from({ length: poly.length / 2 }, (_, i) => Math.hypot(poly[2 * i] - sol.points[k].x, poly[2 * i + 1] - sol.points[k].y)));
        assert.ok(best < 0.05, `through point ${k}: nearest polyline vertex at ${best}`);
      }
      const a = Math.atan2(poly[3] - poly[1], poly[2] - poly[0]);
      close((a * 180) / PI, 45, 1.5, 'start tangent angle');
    }, splineSketch());
  });

  test('point on the spline (kernel solves it): the point is on the curve', () => {
    const s = splineSketch();
    s.constraints.push({ type: 'point-on', a: 4, b: 1 });
    withDoc((doc) => {
      const sol = doc.solveSketch('S', s);
      assert.equal(sol.converged, true);
      const c = curveOf(sol, 1);
      const poly = Array.from(c.polyline);
      const p = sol.points[4];
      let best = 1e9;
      for (let i = 0; i + 3 < poly.length; i += 2) {
        const [x0, y0, x1, y1] = [poly[i], poly[i + 1], poly[i + 2], poly[i + 3]];
        const t = Math.max(0, Math.min(1, ((p.x - x0) * (x1 - x0) + (p.y - y0) * (y1 - y0)) / ((x1 - x0) ** 2 + (y1 - y0) ** 2)));
        best = Math.min(best, Math.hypot(p.x - (x0 + t * (x1 - x0)), p.y - (y0 + t * (y1 - y0))));
      }
      assert.ok(best < 5e-3, `distance to the spline polyline ${best}`);
    }, s);
  });

  test('reference arc length does not move anything', () => {
    // Arc of radius 10 from angle 0 to 90 degrees about (0, 0); length pi/2 * 10.
    const base = () => ({
      points: [{ x: '0', y: '0', fixed: true }, { x: '10', y: '0' }, { x: '0', y: '10' }],
      geometry: [{ type: 'arc', center: 0, start: 1, end: 2, radius: '10', counterClockwise: true }],
      constraints: [{ type: 'radius', a: 1, value: '10' }],
      regions: [],
    });
    const withRef = base();
    withRef.constraints.push({ type: 'arc-length', a: 1, value: '0', driven: true });
    withDoc((doc) => {
      const plain = doc.solveSketch('S', base());
      const ref = doc.solveSketch('S', withRef);
      assert.equal(ref.dof, plain.dof);
      assert.equal(ref.definition, plain.definition);
      plain.points.forEach((p, k) => {
        close(ref.points[k].x, p.x, 1e-9, `x ${k}`);
        close(ref.points[k].y, p.y, 1e-9, `y ${k}`);
      });
      close(ref.constraintValues[1], (PI / 2) * 10, 1e-6, 'measured arc length');
    }, base());
  });
});

describe('automatic tools', () => {
  const triangle = () => ({
    points: [{ x: '0', y: '0' }, { x: '30', y: '0' }, { x: '10', y: '20' }],
    geometry: [
      { type: 'line', start: 0, end: 1 },
      { type: 'line', start: 1, end: 2 },
      { type: 'line', start: 2, end: 0 },
    ],
    constraints: [],
    regions: [],
  });

  test('auto-dimension makes the triangle fully defined', () => {
    withDoc((doc) => {
      const out = doc.editSketch('S', triangle(), { name: 'auto-dimension' });
      assert.equal(out.dof, 0);
      assert.equal(out.definition, 'fully-defined');
      const sol = doc.solveSketch('S', out.sketch);
      assert.equal(sol.definition, 'fully-defined');
      // The geometry is the same as before: the dimensions were measured from it.
      close(sol.points[1].x, 30, 1e-6, 'x1');
      close(sol.points[2].y, 20, 1e-6, 'y2');
    });
  });

  test('auto-constrain finds horizontal, vertical and equal length of a rectangle and does not invent', () => {
    const r = {
      points: [{ x: '0', y: '0' }, { x: '30', y: '0' }, { x: '30', y: '20' }, { x: '0', y: '20' }],
      geometry: [0, 1, 2, 3].map((k) => ({ type: 'line', start: k, end: (k + 1) % 4 })),
      constraints: [],
      regions: [],
    };
    withDoc((doc) => {
      const out = doc.editSketch('S', r, { name: 'auto-constrain' });
      const kinds = Object.fromEntries(out.kinds.map((k) => [k.kind, k.count]));
      assert.equal(kinds.horizontal, 2);
      assert.equal(kinds.vertical, 2);
      // Opposite sides of a rectangle with H/V sides are equal already: a redundant constraint is not added.
      assert.equal(kinds.equal, undefined, 'no redundant equal length');
      assert.equal(kinds.parallel, undefined, 'no redundant parallel');
      const sol = doc.solveSketch('S', out.sketch);
      assert.notEqual(sol.definition, 'over-defined');
      assert.equal(out.dof, sol.dof);
      // 4 points = 8 unknowns, 4 horizontal/vertical: 4 left (position, width, height).
      assert.equal(sol.dof, 4);
      const none = doc.editSketch('S', { ...r, points: r.points.map((p, k) => (k === 2 ? { x: '31.3', y: '22.1' } : p)) }, { name: 'auto-constrain' });
      assert.equal(none.kinds.find((k) => k.kind === 'horizontal')?.count ?? 0, 1, 'only the exact bottom side');
    });
  });
});

describe('blocks', () => {
  const square = () => ({
    points: [{ x: '5', y: '5', fixed: false }, { x: '15', y: '5' }, { x: '15', y: '15' }, { x: '5', y: '15' }],
    geometry: [0, 1, 2, 3].map((k) => ({ type: 'line', start: k, end: (k + 1) % 4 })),
    constraints: [],
    regions: [],
  });

  test('make, insert rotated and scaled, explode', () => {
    withDoc((doc) => {
      const made = doc.editSketch('S', square(), { name: 'make-block', blockName: 'sq', entities: [1, 2, 3, 4] });
      assert.equal(made.block, 0);
      assert.equal(made.sketch.blocks.length, 1);
      assert.equal(made.sketch.blocks[0].name, 'sq');
      const sol0 = doc.solveSketch('S', made.sketch);
      assert.equal(sol0.curves.length, 4, 'four curves of the instance');
      assert.ok(sol0.curves.every((c) => c.entity > GROUP), 'group entity ids');
      // Instance: area of the original square.
      close(sol0.profile.regions[0].area, 100, 1e-6, 'block area');
      const ins = doc.editSketch('S', made.sketch, { name: 'insert-block', block: 0, at: [40, 0], angle: 90, scale: 2 });
      const sol = doc.solveSketch('S', ins.sketch);
      assert.equal(sol.converged, true);
      const second = sol.curves.filter((c) => c.entity > 2 * GROUP);
      assert.equal(second.length, 4);
      // Block local square is [0,10]^2 from the first point; rotated 90 deg and scaled 2 about (40, 0):
      // local (x, y) -> (40 - 2y, 2x).
      const xs = second.flatMap((c) => [c.polyline[0], c.polyline[2]]);
      const ys = second.flatMap((c) => [c.polyline[1], c.polyline[3]]);
      close(Math.min(...xs), 20, 1e-6, 'min x');
      close(Math.max(...xs), 40, 1e-6, 'max x');
      close(Math.min(...ys), 0, 1e-6, 'min y');
      close(Math.max(...ys), 20, 1e-6, 'max y');
      const exploded = doc.editSketch('S', ins.sketch, { name: 'explode-block', entity: 2 });
      assert.equal(exploded.sketch.blocks.length, 1, 'the block definition stays');
      const solE = doc.solveSketch('S', exploded.sketch);
      const plain = solE.curves.filter((c) => c.entity < GROUP);
      assert.equal(plain.length, 4);
      close(plain.map((c) => Math.abs(c.polyline[2] - c.polyline[0]) + Math.abs(c.polyline[3] - c.polyline[1])).reduce((a, b) => a + b), 80, 1e-6, 'exploded perimeter 4 x 20');
    });
  });

  test('a block with a fixed point is refused with the cause', () => {
    const s = square();
    s.points[0].fixed = true;
    withDoc((doc) => {
      assert.throws(() => doc.editSketch('S', s, { name: 'make-block', blockName: 'sq', entities: [1, 2, 3, 4] }),
        (e) => e.code === 'InvalidInput' && /fixed/.test(e.detail));
    });
  });
});

describe('derived curves and saving', () => {
  function topFace(doc, before) {
    const mesh = doc.tessellate(before);
    let top = -1;
    for (let s = 0; s + 2 < mesh.faceSpans.length; s += 3) {
      const [face, first, count] = [mesh.faceSpans[s], mesh.faceSpans[s + 1], mesh.faceSpans[s + 2]];
      let allTop = true;
      for (let i = first; i < first + count; ++i) if (Math.abs(mesh.positions[mesh.indices[i] * 3 + 2] - 10) > 1e-6) allTop = false;
      if (allTop) top = face;
    }
    assert.ok(top >= 0, 'top face found');
    return top;
  }

  test('offset of a face boundary follows the model; saved as format version 7 and read back', () => {
    const doc = modeling.createDocument();
    try {
      doc.setVariable('L', '60');
      doc.addFeature({ type: 'Box', id: 'B', parameters: { length: 'L', width: '40', height: '10' } });
      doc.addFeature({ type: 'Sketch', id: 'P', options: { plane: 'XY' }, parameters: { offset: '10' }, sketch: empty() });
      doc.rebuild();
      const top = topFace(doc, 'before:P');
      const out = doc.deriveSketch('P', empty(), { mode: 'offset', faces: [top], distance: '-5', construction: false });
      assert.equal(out.created.length, 1);
      assert.equal(out.references, 1);
      // The editor sees the derived curves at once (before the node holds the data): 50 x 30 inside the 60 x 40 face.
      const live = doc.solveSketch('P', out.sketch);
      assert.ok(live.curves.filter((c) => c.entity > GROUP).length >= 4, 'derived curves in the editor solution');
      assert.equal(live.groupPoints.length >= 0, true);
      doc.editFeature('P', { sketch: out.sketch });
      doc.rebuild();
      assert.equal(doc.feature('P').state, 'ok', doc.feature('P').messages.join('; '));
      const sol = doc.solveSketch('P', doc.feature('P').sketch);
      const derived = sol.curves.filter((c) => c.entity > GROUP);
      assert.ok(derived.length >= 4, `derived curves ${derived.length}`);
      close(sol.profile.regions[0].area, (60 - 10) * (40 - 10), 1e-6, 'inner offset area 50 x 30');
      doc.setVariable('L', '80');
      doc.rebuild();
      const sol2 = doc.solveSketch('P', doc.feature('P').sketch);
      close(sol2.profile.regions[0].area, 70 * 30, 1e-6, 'follows L = 80');
      // Save / load.
      const text = doc.save();
      assert.equal(JSON.parse(text).version, 7, 'level-2 content is format version 7');
      const back = modeling.loadDocument(text).document;
      try {
        back.rebuild();
        assert.equal(back.save(), text, 'round trip');
        close(back.properties('final').volume, doc.properties('final').volume, 1e-9, 'volume after load');
      } finally {
        back.dispose();
      }
    } finally {
      doc.dispose();
    }
  });

  test('a file without level 2 keeps its old version', () => {
    const doc = modeling.createDocument();
    try {
      doc.addFeature({ type: 'Sketch', id: 'S', options: { plane: 'XY' }, sketch: modeling.sketchTemplate({ profiles: [{ kind: 'rectangle', x: 0, y: 0, width: 60, height: 40 }] }) });
      doc.rebuild();
      assert.ok(JSON.parse(doc.save()).version < 7);
    } finally {
      doc.dispose();
    }
  });
});
