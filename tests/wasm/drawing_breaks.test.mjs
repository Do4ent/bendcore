// Node check of bendcore_drawing_wasm: broken and cropped views through the JS API (format v12, W2-3; docs/drawing/VIEWS.md).
// The part is the bracket of tests/wasm/fixtures/bracket.part.json seen from above: x 0...60, hole d = 8 at x = 40, y = 0.
// Reference values: a break [10, 30] of 20 mm with the gap 5 mm of the sheet at 1:1 gives a picture 60 - 20 + 5 = 45 mm long,
// a point at x = 40 is drawn at 40 - 20 + 5 = 25.
//
//   node tests/wasm/drawing_breaks.test.mjs --module <dir with bendcore_drawing.mjs>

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
const PROPS = { designation: 'РД.23.001', name: 'Кронштейн', material: 'Сталь 20', density: 7850 };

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
const viewOf = (d, id) => d.describe().sheets[0].views.find((v) => v.id === id);
const pictureOf = (d, id) => d.sheetPicture('S1').views.find((v) => v.id === id);
const width = (b) => b.maxX - b.minX;

function topView() {
  const d = kernel.createFromPart(partJson, { properties: PROPS });
  d.setSheet('S1', { scale: [1, 1] });
  const T = d.addView('S1', { kind: 'base', standard: 'top' });
  return { d, T };
}

describe('broken views', () => {
  test('a break shortens the picture, keeps the view points and is one undo step', () => {
    const { d, T } = topView();
    try {
      assert.deepEqual(viewOf(d, T).breaks, []);
      const plain = d.save();
      assert.ok(Math.abs(width(viewOf(d, T).bounds) - 60) < 1e-6);
      d.setView('S1', T, { breaks: [{ axis: 'x', from: 10, to: 30, style: 'straight' }] });
      const v = viewOf(d, T);
      assert.deepEqual(v.breaks, [{ axis: 'x', from: 10, to: 30, style: 'straight', gap: 5 }]);
      assert.ok(Math.abs(width(v.bounds) - 45) < 1e-6, `${width(v.bounds)}`);
      // The hole at x = 40 is drawn 25 mm to the right of the point of x = 0.
      const p = pictureOf(d, T);
      const circle = p.edges.find((e) => e.type === 'circle' && e.visible);
      assert.ok(Math.abs(circle.center[0] - p.anchor[0] - 25) < 1e-6, `${circle.center[0] - p.anchor[0]}`);
      assert.deepEqual(p.breaks, [{ axis: 'x', from: 10, to: 30, gap: 5 }]);
      const after = d.save();
      assert.equal(JSON.parse(after).version >= 12, true);
      d.undo();
      assert.equal(d.save(), plain);
      d.redo();
      assert.equal(d.save(), after);
      const { drawing: copy } = kernel.load(after, d.saveModel());
      try {
        assert.equal(copy.save(), after);
        assert.deepEqual(copy.describe().sheets[0].views[0].breaks, v.breaks);
      } finally {
        copy.dispose();
      }
      d.setView('S1', T, { breaks: null });
      assert.deepEqual(viewOf(d, T).breaks, []);
    } finally {
      d.dispose();
    }
  });

  test('wrong breaks are refused and nothing changes', () => {
    const { d, T } = topView();
    try {
      const before = d.save();
      const set = (b) => () => d.setView('S1', T, { breaks: b });
      kernelError(set([{ axis: 'x', from: 30, to: 38 }]), 'InvalidInput', 'an arc or circle crosses the break');
      kernelError(set([{ axis: 'x', from: 30, to: 20 }]), 'InvalidInput', 'from less than to');
      kernelError(set([{ axis: 'x', from: 10, to: 12 }]), 'InvalidInput', 'removes less than its gap');
      kernelError(set([{ axis: 'x', from: 50, to: 90 }]), 'InvalidInput', 'goes beyond the view');
      kernelError(set([{ axis: 'z', from: 10, to: 30 }]), 'InvalidInput', "must be 'x' or 'y'");
      assert.equal(d.save(), before);
    } finally {
      d.dispose();
    }
  });
});

describe('cropped views', () => {
  test('a contour in view coordinates or by points of the sheet, and its removal', () => {
    const { d, T } = topView();
    try {
      const contour = [[30, -10], [50, -10], [50, 10], [30, 10]];
      d.setView('S1', T, { crop: contour });
      assert.deepEqual(viewOf(d, T).crop, contour);
      assert.ok(Math.abs(width(viewOf(d, T).bounds) - 20) < 1e-6);
      const p = pictureOf(d, T);
      const circle = p.edges.find((e) => e.type === 'circle');
      assert.ok(circle && Math.abs(circle.radius - 4) < 1e-9, 'the hole inside the contour stays whole');
      // The same contour given by sheet points.
      d.setView('S1', T, { crop: null });
      const a = pictureOf(d, T);
      d.setView('S1', T, { cropSheet: contour.map(([x, y]) => [a.anchor[0] + a.factor * x, a.anchor[1] + a.factor * y]) });
      viewOf(d, T).crop.forEach((q, i) => assert.ok(Math.hypot(q[0] - contour[i][0], q[1] - contour[i][1]) < 1e-6, `${q}`));
      kernelError(() => d.setView('S1', T, { crop: [[0, 0], [1, 1]] }), 'InvalidInput', 'at least 3 points');
      kernelError(() => d.setView('S1', T, { crop: [[200, 0], [210, 0], [210, 10]] }), 'InvalidInput', 'holds nothing of the view');
    } finally {
      d.dispose();
    }
  });
});
