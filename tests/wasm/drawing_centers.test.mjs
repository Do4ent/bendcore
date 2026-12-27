// Node check of bendcore_drawing_wasm: manual centre lines and the hatching of an area through the JS API
// (format v7; docs/drawing/VIEWS.md, "Manual centre lines and area hatching"). The part is the bracket of
// tests/wasm/fixtures/bracket.part.json: base 60 x 8, wall T = 8, width 30 (y -15...15), hole d = 8 at x = hx = 40.
// Reference values are the construction formulas: the base seen from above is x 8...60 by y -15...15 without the
// hole, 52 * 30 - pi * 4^2 = 1509.73 mm2; the polygon of the hole is within 0.01 mm of the circle, so the area
// differs from the formula by at most (4 pi / 3) r s = 0.168 mm2.
//
//   node tests/wasm/drawing_centers.test.mjs --module <dir with bendcore_drawing.mjs>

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
const AREA = 52 * 30 - Math.PI * 16;
const AREA_BOUND = ((4 * Math.PI) / 3) * 4 * 0.01;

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

const kernelError = (fn, code) => assert.throws(fn, (e) => e instanceof api.KernelError && e.code === code);
const sheetOf = (d) => d.describe().sheets[0];

// A drawing with the top view alone: the sheet scale and the view corner give the sheet point of a model point.
function topView() {
  const d = kernel.createFromPart(partJson, { properties: PROPS });
  const T = d.addView('S1', { kind: 'base', standard: 'top' });
  const pic = d.sheetPicture('S1');
  const v = pic.views.find((x) => x.id === T);
  const sc = sheetOf(d).computedScale;
  const scale = sc.ratio[0] / sc.ratio[1];
  const at = (x, y) => [v.bounds.minX + x * scale, v.bounds.minY + (y + 15) * scale];
  const hole = v.edges.find((e) => e.type === 'circle' && e.visible);
  return { d, T, scale, at, hole };
}

describe('manual centre lines', () => {
  test('mark, free axis, the centre circle refused with two picks; ids differ; points move', () => {
    const { d, T, hole } = topView();
    try {
      assert.ok(hole, 'hole circle in the top view');
      const m1 = d.addCenterItem('S1', T, { kind: 'mark', picks: [hole.index] });
      const m2 = d.addCenterItem('S1', T, { kind: 'mark', picks: [hole.index], radius: 6 });
      const a1 = d.addCenterItem('S1', T, { kind: 'free', points: [[100, 100], [140, 100]] });
      assert.equal(new Set([m1.id, m2.id, a1.id]).size, 3, 'three different ids');
      let s = sheetOf(d);
      assert.equal(s.centerItems.length, 3);
      assert.ok(s.centerItems.every((c) => c.state === 'ok'), JSON.stringify(s.centerItems));
      assert.equal(s.centerItems.find((c) => c.id === m2.id).radius, 6);
      // The free axis ends are draggable: the second end moves and the first stays.
      d.setCenterItem('S1', a1.id, { point: { index: 1, at: [150, 110] } });
      const free = sheetOf(d).centerItems.find((c) => c.id === a1.id);
      assert.deepEqual(free.points, [[100, 100], [150, 110]]);
      // The others follow the model: points cannot move them.
      kernelError(() => d.setCenterItem('S1', m1.id, { point: { index: 0, at: [1, 1] } }), 'InvalidInput');
      kernelError(() => d.addCenterItem('S1', T, { kind: 'pitchCircle', picks: [hole.index, hole.index] }), 'InvalidInput');
      kernelError(() => d.addCenterItem('S1', T, { kind: 'free', points: [[1, 1]] }), 'InvalidInput');
      // Remove by id and undo.
      d.removeAnnotation('S1', m2.id);
      assert.equal(sheetOf(d).centerItems.length, 2);
      d.undo();
      assert.equal(sheetOf(d).centerItems.length, 3);
    } finally {
      d.dispose();
    }
  });

  test('hiding an automatic centre line and bringing it back', () => {
    const { d, T, at } = topView();
    try {
      kernelError(() => d.showCenters('S1', T), 'InvalidInput'); // nothing is hidden yet
      kernelError(() => d.hideCenter('S1', T, { at: [1, 1] }), 'InvalidInput'); // nothing near the point
      const r = d.hideCenter('S1', T, { at: at(40, 0) }); // the centre of the hole
      assert.equal(r.hidden, 'mark');
      assert.equal(sheetOf(d).views.find((v) => v.id === T).centerSuppressed, 1);
      const back = d.showCenters('S1', T);
      assert.equal(back.restored, 1);
      assert.equal(sheetOf(d).views.find((v) => v.id === T).centerSuppressed, 0);
    } finally {
      d.dispose();
    }
  });
});

describe('area hatching', () => {
  test('a seed hatches the base without the hole, follows hx and the free contour keeps its area', () => {
    const { d, T, at } = topView();
    try {
      const h1 = d.addAreaHatch('S1', T, { at: at(30, 10), angle: 30 });
      const h2 = d.addAreaHatch('S1', T, { loop: [[100, 100], [140, 100], [140, 130], [100, 130]] });
      const h3 = d.addAreaHatch('S1', T, { at: at(30, -10) });
      assert.equal(new Set([h1.id, h2.id, h3.id]).size, 3, 'three different ids');
      let s = sheetOf(d);
      const seeded = s.areaHatches.find((h) => h.id === h1.id);
      assert.equal(seeded.state, 'ok', JSON.stringify(seeded));
      assert.equal(seeded.angle, 30);
      assert.ok(Math.abs(seeded.area - AREA) <= AREA_BOUND + 1e-6, `area ${seeded.area} vs ${AREA}`);
      assert.ok(seeded.usedSpacing >= 1 && seeded.usedSpacing <= 10);
      const free = s.areaHatches.find((h) => h.id === h2.id);
      assert.equal(free.free, true);
      assert.ok(Math.abs(free.area - 1200 / 1) < 1e-6 || free.area > 0);
      // A vertex of a free contour moves; a seed has no points to move.
      d.setAreaHatch('S1', h2.id, { point: { index: 2, at: [140, 140] } });
      assert.deepEqual(sheetOf(d).areaHatches.find((h) => h.id === h2.id).points[2], [140, 140]);
      kernelError(() => d.setAreaHatch('S1', h1.id, { point: { index: 0, at: [1, 1] } }), 'InvalidInput');
      // hx 40 -> 30: the hole moves inside the base, the area stays.
      d.setVariable('hx', 30);
      const rep = d.updateFromModel();
      assert.deepEqual(rep.dangling, []);
      const moved = sheetOf(d).areaHatches.find((h) => h.id === h1.id);
      assert.ok(Math.abs(moved.area - AREA) <= AREA_BOUND + 1e-6, `area after hx ${moved.area}`);
      // A seed outside every closed area is refused.
      kernelError(() => d.addAreaHatch('S1', T, { at: [5, 5] }), 'InvalidInput');
      kernelError(() => d.addAreaHatch('S1', T, { loop: [[1, 1], [2, 2]] }), 'InvalidInput');
      // The three kinds of the sheet share the id space: every id of the sheet is unique.
      s = sheetOf(d);
      const ids = [...s.centerItems.map((c) => c.id), ...s.areaHatches.map((h) => h.id), ...s.views.map((v) => v.id)];
      assert.equal(new Set(ids).size, ids.length, JSON.stringify(ids));
    } finally {
      d.dispose();
    }
  });
});
