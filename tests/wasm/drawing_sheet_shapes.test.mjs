// Node check of bendcore_drawing_wasm: free geometry of the sheet through the JS API (format v10, W2-2;
// docs/drawing/SHEET_GEOMETRY.md, "Programming interface"). The part is the bracket of tests/wasm/fixtures/bracket.part.json:
// base 60 x 8, wall T = 8, width 30 (y -15...15), hole d = 8 at x = hx = 40, y = 0, seen from above.
// Reference values are the construction formulas:
//  - line (20, 30)-(80, 70): length sqrt(60^2 + 40^2) = 72.111026;
//  - circle (150, 100) through (186, 148): radius sqrt(36^2 + 48^2) = 60;
//  - arc (100, 100) from (130, 100) toward (100, 140): radius 30, sweep 90 degrees;
//  - contour (100, 50), (160, 50), (100, 130): Gauss area 2400;
//  - a circle bound to the hole centre with the offset (8, 0): radius 8 mm of the model, concentric with the hole d = 8; it follows hx;
//  - a line from the hole centre to the corner (60, -15) of the base: sqrt((60 - hx)^2 + 15^2) = 25 for hx = 40, 33.541020 for hx = 30.
//
//   node tests/wasm/drawing_sheet_shapes.test.mjs --module <dir with bendcore_drawing.mjs>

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

const moduleDir = argument('module', path.join(repo, 'build-wasm-drawing/wasm_drawing'));
const partJson = fs.readFileSync(path.join(here, 'fixtures/bracket.part.json'), 'utf8');
const PROPS = { designation: 'РД.10.001', name: 'Кронштейн', material: 'Сталь 20', density: 7850 };

let api;
let kernel;
before(async () => {
  const glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_drawing.mjs')).href);
  api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_drawing_api.mjs')).href);
  kernel = await api.loadDrawingKernel(glue.default);
  const fontPath = argument('font', path.join(moduleDir, 'DejaVuSans.ttf'));
  kernel.setFont(new Uint8Array(fs.readFileSync(fontPath)), path.basename(fontPath));
});
after(() => assert.equal(kernel.info().liveDrawings, 0, 'every drawing is disposed'));

const kernelError = (fn, code, text) =>
  assert.throws(fn, (e) => e instanceof api.KernelError && e.code === code && (!text || e.message.includes(text)), `${code} ${text ?? ''}`);
const sheetOf = (d) => d.describe().sheets[0];
const shapeOf = (d, id) => sheetOf(d).sheetShapes.find((h) => h.id === id);
const dist = (a, b) => Math.hypot(b[0] - a[0], b[1] - a[1]);
const shoelace = (p) => p.reduce((s, a, i) => s + (a[0] * p[(i + 1) % p.length][1] - p[(i + 1) % p.length][0] * a[1]), 0) / 2;

// A drawing with the top view alone; `scale` is the sheet scale, `at` the sheet point of a point of the view.
function topView() {
  const d = kernel.createFromPart(partJson, { properties: PROPS });
  const T = d.addView('S1', { kind: 'base', standard: 'top' });
  const v = d.sheetPicture('S1').views.find((x) => x.id === T);
  const sc = sheetOf(d).computedScale;
  const scale = sc.ratio[0] / sc.ratio[1];
  const at = (x, y) => [v.anchor[0] + v.factor * x, v.anchor[1] + v.factor * y];
  return { d, T, scale, at };
}

// The picture edges of the view, refreshed after an update.
const edgesOf = (d, T) => d.sheetPicture('S1').views.find((x) => x.id === T).edges;
const near = (a, b, tol = 1e-3) => dist(a, b) < tol;
function holeEdge(d, T) {
  const e = edgesOf(d, T).find((x) => x.type === 'circle' && x.visible && x.edgeIndex !== null);
  assert.ok(e, 'the circle of the hole in the top view');
  return e;
}
// The picture line that ends at the sheet point `p` (a corner of the base).
function lineEndingAt(d, T, p) {
  for (const e of edgesOf(d, T)) {
    if (e.type !== 'line' || !e.visible || e.edgeIndex === null) continue;
    if (near(e.points[0], p) || near(e.points[1], p)) return { edge: e, end: near(e.points[0], p) ? 'start' : 'end' };
  }
  assert.fail(`no line of the top view ends at ${p}`);
}

describe('free shapes of the sheet', () => {
  test('a line, a circle, an arc and a contour: the values of the description are the formulas', () => {
    const { d } = topView();
    try {
      const l = d.addSheetShape('S1', { kind: 'line', points: [{ at: [20, 30] }, { at: [80, 70] }] });
      const c = d.addSheetShape('S1', { kind: 'circle', points: [{ at: [150, 100] }, { at: [186, 148] }], lineType: 'dashed' });
      const a = d.addSheetShape('S1', { kind: 'arc', points: [{ at: [100, 100] }, { at: [130, 100] }, { at: [100, 140] }], lineType: 'dashDotThin' });
      const p = d.addSheetShape('S1', { kind: 'polyline', closed: true, points: [{ at: [100, 50] }, { at: [160, 50] }, { at: [100, 130] }], layer: 'MY_GEOM' });
      assert.equal(new Set([l.id, c.id, a.id, p.id]).size, 4, 'four different ids');
      assert.ok([l.id, c.id, a.id, p.id].every((id) => /^SG\d+$/.test(id)), JSON.stringify([l.id, c.id, a.id, p.id]));
      assert.deepEqual([l.id, c.id], ['SG1', 'SG2']);
      const shapes = sheetOf(d).sheetShapes;
      assert.equal(shapes.length, 4);
      assert.ok(shapes.every((h) => h.state === 'ok' && h.view === ''), JSON.stringify(shapes));
      const sl = shapeOf(d, l.id);
      assert.equal(sl.kind, 'line');
      assert.equal(sl.lineType, 'solidThin');
      assert.equal(sl.layer, '');
      assert.deepEqual(sl.anchored, [false, false]);
      assert.ok(Math.abs(dist(sl.points[0], sl.points[1]) - 72.111026) < 1e-6, `${dist(sl.points[0], sl.points[1])}`);
      const sc = shapeOf(d, c.id);
      assert.equal(sc.lineType, 'dashed');
      assert.ok(Math.abs(dist(sc.points[0], sc.points[1]) - 60) < 1e-9);
      const sa = shapeOf(d, a.id);
      assert.equal(sa.lineType, 'dashDotThin');
      assert.ok(Math.abs(dist(sa.points[0], sa.points[1]) - 30) < 1e-9);
      const ang = (q) => (Math.atan2(q[1] - sa.points[0][1], q[0] - sa.points[0][0]) * 180) / Math.PI;
      assert.ok(Math.abs(ang(sa.points[1])) < 1e-9 && Math.abs(ang(sa.points[2]) - 90) < 1e-9, 'angles 0 and 90 degrees');
      const sp = shapeOf(d, p.id);
      assert.equal(sp.closed, true);
      assert.equal(sp.layer, 'MY_GEOM');
      assert.ok(Math.abs(Math.abs(shoelace(sp.points)) - 2400) < 1e-9);
      // The shapes are in the files that the sheet is exported to.
      const dxf = Buffer.from(d.exportSheet('S1', 'dxf')).toString('latin1');
      assert.ok(dxf.includes('GEOMETRY') && dxf.includes('MY_GEOM') && dxf.includes('GOST_DASHED'), 'layers and line types in the DXF');
      const svg = Buffer.from(d.exportSheet('S1', 'svg')).toString('utf8');
      assert.ok(svg.includes('layer-GEOMETRY') && svg.includes('<circle cx="150"'), 'the circle in the SVG');
    } finally {
      d.dispose();
    }
  });

  test('changes, undo and redo, removal, save and load', () => {
    const { d } = topView();
    try {
      const l = d.addSheetShape('S1', { kind: 'line', points: [{ at: [20, 30] }, { at: [80, 70] }] });
      const before = d.save();
      d.setSheetShape('S1', l.id, { point: { index: 1, at: [20, 90] }, lineType: 'solidThick', layer: 'NOTES' });
      let s = shapeOf(d, l.id);
      assert.deepEqual(s.points, [[20, 30], [20, 90]]);
      assert.equal(s.lineType, 'solidThick');
      assert.equal(s.layer, 'NOTES');
      assert.ok(Math.abs(dist(s.points[0], s.points[1]) - 60) < 1e-9);
      d.setSheetShape('S1', l.id, { layer: null });
      assert.equal(shapeOf(d, l.id).layer, '');
      // One call is one step of the history.
      d.undo();
      assert.equal(shapeOf(d, l.id).layer, 'NOTES');
      d.undo();
      assert.equal(d.save(), before);
      d.redo();
      assert.deepEqual(shapeOf(d, l.id).points, [[20, 30], [20, 90]]);
      // Save and load keep the shape.
      const saved = d.save();
      const { drawing: copy } = kernel.load(saved, d.saveModel());
      try {
        assert.equal(copy.save(), saved);
        assert.deepEqual(sheetOf(copy).sheetShapes.map((h) => [h.id, h.kind, h.lineType, h.points]), sheetOf(d).sheetShapes.map((h) => [h.id, h.kind, h.lineType, h.points]));
      } finally {
        copy.dispose();
      }
      // Removal by id (the same command as for the other items) and undo.
      d.removeAnnotation('S1', l.id);
      assert.equal(sheetOf(d).sheetShapes.length, 0);
      d.undo();
      assert.equal(sheetOf(d).sheetShapes.length, 1);
      // The drawing is refused when the shape degenerates: zero length.
      kernelError(() => d.setSheetShape('S1', l.id, { point: { index: 1, at: [20, 30] } }), 'InvalidInput', 'zero length');
    } finally {
      d.dispose();
    }
  });

  test('wrong input is refused with a kernel error and changes nothing', () => {
    const { d, T, at } = topView();
    try {
      const before = d.save();
      kernelError(() => d.addSheetShape('S1', { kind: 'spline', points: [] }), 'InvalidInput', 'sheet shape kind');
      kernelError(() => d.addSheetShape('S1', { kind: 'line', points: [{ at: [1, 1] }] }), 'InvalidInput', 'wrong number of points');
      kernelError(() => d.addSheetShape('S1', { kind: 'line', points: [{ at: [1, 1] }, { at: [1, 1] }] }), 'InvalidInput', 'zero length');
      kernelError(() => d.addSheetShape('S1', { kind: 'circle', points: [{ at: [1, 1] }, { at: [1, 1] }] }), 'InvalidInput', 'zero radius');
      kernelError(() => d.addSheetShape('S1', { kind: 'arc', points: [{ at: [0, 0] }, { at: [10, 0] }, { at: [20, 0] }] }), 'InvalidInput', 'zero sweep');
      kernelError(() => d.addSheetShape('S1', { kind: 'line', lineType: 'open', points: [{ at: [1, 1] }, { at: [30, 1] }] }), 'InvalidInput');
      kernelError(() => d.addSheetShape('S1', { kind: 'line', layer: 'a b', points: [{ at: [1, 1] }, { at: [30, 1] }] }), 'InvalidInput', 'layer name');
      kernelError(() => d.addSheetShape('S1', { kind: 'line', view: 'NOPE', points: [{ at: [1, 1] }, { at: [30, 1] }] }), 'InvalidInput');
      kernelError(() => d.addSheetShape('S1', { kind: 'line', points: [{ edge: 0, end: 'start' }, { at: [1, 1] }] }), 'InvalidInput', 'needs a view');
      kernelError(() => d.addSheetShape('S1', { kind: 'line', view: T, points: [{ edge: 0, end: 'middle' }, { at: at(1, 1) }] }), 'InvalidInput');
      const hole = holeEdge(d, T);
      kernelError(() => d.addSheetShape('S1', { kind: 'line', view: T, points: [{ edge: hole.index, end: 'start' }, { at: at(1, 1) }] }), 'InvalidInput', 'no ends');
      kernelError(() => d.setSheetShape('S1', 'NOPE', {}), 'InvalidInput', 'unknown sheet shape');
      assert.equal(d.save(), before, 'nothing was changed');
    } finally {
      d.dispose();
    }
  });
});

describe('shapes bound to the model', () => {
  test('a circle on the hole and a line to a corner follow hx; only a free point is moved', () => {
    const { d, T, scale, at } = topView();
    try {
      const hole = holeEdge(d, T);
      const corner = at(60, -15);
      const { edge: side, end } = lineEndingAt(d, T, corner);
      // The circle: the centre of the hole and the same centre plus the offset (8, 0) mm of the model: radius 8 mm of the model.
      const ring = d.addSheetShape('S1', {
        kind: 'circle',
        view: T,
        points: [{ edge: hole.index, end: 'center' }, { edge: hole.index, end: 'center', offset: [8, 0] }],
      });
      // The chord from the centre of the hole to the corner of the base (an end of a line of the view).
      const chord = d.addSheetShape('S1', {
        kind: 'line',
        view: T,
        points: [{ edge: hole.index, end: 'center' }, { edge: side.index, end }],
      });
      // A free line on the view is in the plane of the view: 10 mm of the model.
      const mark = d.addSheetShape('S1', { kind: 'line', view: T, points: [{ at: at(0, 0) }, { at: at(10, 0) }] });
      let r = shapeOf(d, ring.id);
      assert.equal(r.state, 'ok');
      assert.deepEqual(r.anchored, [true, true]);
      assert.ok(near(r.points[0], at(40, 0), 1e-6), `centre ${r.points[0]} vs ${at(40, 0)}`);
      assert.ok(Math.abs(dist(r.points[0], r.points[1]) - 8 * scale) < 1e-6);
      let c = shapeOf(d, chord.id);
      assert.equal(c.state, 'ok');
      assert.ok(near(c.points[1], corner, 1e-6), `the corner ${c.points[1]} vs ${corner}`);
      assert.ok(Math.abs(dist(c.points[0], c.points[1]) / scale - 25) < 1e-6, `${dist(c.points[0], c.points[1]) / scale}`);
      const m = shapeOf(d, mark.id);
      assert.deepEqual(m.anchored, [false, false]);
      assert.ok(Math.abs(dist(m.points[0], m.points[1]) - 10 * scale) < 1e-9);
      // hx 40 -> 30: the circle follows the hole (radius 8), the chord is sqrt(30^2 + 15^2) = 33.541020.
      d.setVariable('hx', 30);
      const rep = d.updateFromModel();
      assert.deepEqual(rep.dangling, []);
      r = shapeOf(d, ring.id);
      c = shapeOf(d, chord.id);
      assert.ok(near(r.points[0], at(30, 0), 1e-6), `centre after hx ${r.points[0]} vs ${at(30, 0)}`);
      assert.ok(Math.abs(dist(r.points[0], r.points[1]) / scale - 8) < 1e-6);
      assert.ok(Math.abs(dist(c.points[0], c.points[1]) / scale - 33.54102) < 1e-5, `${dist(c.points[0], c.points[1]) / scale}`);
      // Only a free point moves.
      d.setSheetShape('S1', mark.id, { point: { index: 1, at: at(10, 10) } });
      assert.ok(near(shapeOf(d, mark.id).points[1], at(10, 10), 1e-9));
      kernelError(() => d.setSheetShape('S1', ring.id, { point: { index: 0, at: [1, 1] } }), 'InvalidInput', 'only a free point');
      kernelError(() => d.setSheetShape('S1', mark.id, { point: { index: 5, at: [1, 1] } }), 'InvalidInput', 'outside the shape');
      // Removing the view removes the shapes of the view with it.
      d.removeView('S1', T);
      assert.equal(sheetOf(d).sheetShapes.length, 0);
      d.undo();
      assert.equal(sheetOf(d).sheetShapes.length, 3);
    } finally {
      d.dispose();
    }
  });
});
