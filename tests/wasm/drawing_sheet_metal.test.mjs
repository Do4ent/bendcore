// Node check of bendcore_drawing_wasm: the flat pattern view, bend table, hole tables and the
// thread leader through the JS API (docs/drawing/SHEET_METAL_VIEWS.md).
//
// Sheet part: tests/wasm/fixtures/sheet_channel.part.json - channel 40 x 60 x 40 (outer, side A),
// depth 30, variables s (thickness 2), R (radius 3), K (0.44). Reference values are the formulas
// of sheet metal, written here from the sizes, not read from the code:
//   BA = pi (R + K s) 90 / 180, flat length L = 2 (40 - (R + s)) + (60 - 2 (R + s)) + 2 BA,
//   bend lines at (40 - (R + s)) + BA / 2 from the end.
// Plate: tests/wasm/fixtures/hole_plate.part.json - 60 x 50 x 20 with holes at known coordinates.
//
//   node tests/wasm/drawing_sheet_metal.test.mjs --module <dir with bendcore_drawing.mjs and DejaVuSans.ttf>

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
const channel = fs.readFileSync(path.join(here, 'fixtures/sheet_channel.part.json'), 'utf8');
const plate = fs.readFileSync(path.join(here, 'fixtures/hole_plate.part.json'), 'utf8');
const PROPS = { designation: 'РД.20.001', name: 'Швеллер', material: 'Сталь 08кп', density: 7850 };
const EPS = 1e-6;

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

const ba = (R, K, s) => (Math.PI * (R + K * s) * 90) / 180;
const flatLength = (s, R, K) => 2 * (40 - (R + s)) + (60 - 2 * (R + s)) + 2 * ba(R, K, s);
const sheetOf = (d) => d.describe().sheets[0];
const kernelError = (fn, code) => assert.throws(fn, (e) => e instanceof api.KernelError && e.code === code);
const size = (b) => [b.maxX - b.minX, b.maxY - b.minY];

describe('flat pattern and bend table', () => {
  test('view size, bend table and associativity follow the formulas', () => {
    const d = kernel.createFromPart(channel, { properties: PROPS });
    try {
      const U = d.addView('S1', { kind: 'flat' });
      assert.equal(sheetOf(d).views.find((v) => v.id === U).kind, 'flat');
      d.setBendTable('S1', U);
      let s = sheetOf(d);
      const view = s.views.find((v) => v.id === U);
      const scale = view.computedScale.ratio ? view.computedScale.ratio[0] / view.computedScale.ratio[1] : 1;
      const [w, h] = size(view.bounds);
      const L = flatLength(2, 3, 0.44);
      assert.ok(Math.abs(Math.max(w, h) - L * scale) < 1e-6, `flat length ${Math.max(w, h) / scale} against ${L}`);
      assert.ok(Math.abs(Math.min(w, h) - 30 * scale) < 1e-6, 'width 30');
      assert.equal(s.bendTable.state, 'ok');
      assert.deepEqual(s.bendTable.table.header.slice(0, 3), ['№', 'Направление', 'Угол']);
      assert.equal(s.bendTable.table.rows.length, 2);
      assert.equal(s.bendTable.table.rows[0][2], '90°');
      assert.equal(s.bendTable.table.rows[0][6], '6,09');
      assert.ok(d.sheetPicture('S1').svg.includes('Таблица гибов'));
      assert.ok(d.sheetPicture('S1').svg.includes('Развёртка'));

      // Thickness 1.5, radius 4, K 0.5: the table and the flat length follow the model.
      d.setVariable('s', 1.5);
      d.setVariable('R', 4);
      d.setVariable('K', 0.5);
      const report = d.updateFromModel();
      assert.equal(report.modelChanged, true);
      s = sheetOf(d);
      const row = s.bendTable.table.rows[0];
      assert.equal(row[3], '4');
      assert.equal(row[5], '0,5');
      assert.equal(row[6], ba(4, 0.5, 1.5).toFixed(2).replace('.', ','));
      const v2 = s.views.find((v) => v.id === U);
      const scale2 = v2.computedScale.ratio[0] / v2.computedScale.ratio[1];
      const [w2, h2] = size(v2.bounds);
      assert.ok(Math.abs(Math.max(w2, h2) / scale2 - flatLength(1.5, 4, 0.5)) < 1e-6, 'flat length after the model change');

      // Orientation: rotation and flip are view properties.
      d.setView('S1', U, { flatRotation: 90, flatFlip: true, bendLines: false });
      const v3 = sheetOf(d).views.find((v) => v.id === U);
      assert.equal(v3.flatRotation, 90);
      assert.equal(v3.flatFlip, true);
      assert.equal(v3.bendLines, false);
      kernelError(() => d.setView('S1', U, { flatRotation: 45 }), 'InvalidInput');
      // Undo restores the previous orientation.
      d.undo();
      assert.equal(sheetOf(d).views.find((v) => v.id === U).flatRotation, 0);
    } finally {
      d.dispose();
    }
  });

  test('flat on a part that is not sheet metal is a diagnosed error; bend table needs a flat view', () => {
    const d = kernel.createFromPart(plate, { properties: PROPS });
    try {
      d.addView('S1', { kind: 'base', standard: 'top' });
      let failed = false;
      try {
        d.addView('S1', { kind: 'flat' });
      } catch (e) {
        failed = e instanceof api.KernelError;
      }
      assert.ok(failed, 'no flat pattern for a solid block');
      kernelError(() => d.setBendTable('S1', 'V1'), 'InvalidInput');
    } finally {
      d.dispose();
    }
  });

  test('file round trip keeps the flat pattern and the bend table', () => {
    const d = kernel.createFromPart(channel, { properties: PROPS });
    try {
      const U = d.addView('S1', { kind: 'flat', flatRotation: 180 });
      d.setBendTable('S1', U);
      const saved = d.save();
      const mdl = d.saveModel();
      fs.writeFileSync('/tmp/claude-0/saved_test.json', saved);
      const { drawing: again } = kernel.load(saved, mdl);
      try {
        const s = sheetOf(again);
        assert.equal(s.bendTable.view, U);
        assert.equal(s.bendTable.state, 'ok');
        assert.equal(s.views.find((v) => v.id === U).flatRotation, 180);
      } finally {
        again.dispose();
      }
    } finally {
      d.dispose();
    }
  });
});

describe('hole table', () => {
  test('rows, marking, origin shift and associativity', () => {
    const d = kernel.createFromPart(plate, { properties: PROPS });
    try {
      const T = d.addView('S1', { kind: 'base', standard: 'top' });
      const r = d.addHoleTable('S1', T, {});
      let s = sheetOf(d);
      let t = s.holeTables.find((h) => h.id === r.id);
      assert.equal(t.state, 'ok');
      assert.equal(t.count, 4);
      const rows = t.table.rows;
      // By (x, y): plain O6,6 at (10, 40); counterbores at (15, 15) and (45, 15); thread at (30, 35).
      const byMark = Object.fromEntries(rows.map((row) => [row[0], row]));
      assert.deepEqual(byMark.A1.slice(1, 3), ['10', '40']);
      assert.deepEqual(byMark.B1.slice(1, 3), ['15', '15']);
      assert.deepEqual(byMark.B2.slice(1, 3), ['45', '15']);
      assert.deepEqual(byMark.C1.slice(1, 3), ['30', '35']);
      assert.ok(byMark.C1[3].includes('M10×1,25'));
      assert.ok(d.sheetPicture('S1').svg.includes('Таблица отверстий') || t.table.caption === 'Таблица отверстий');

      d.setHoleTable('S1', r.id, { marking: 'byType' });
      t = sheetOf(d).holeTables[0];
      assert.equal(t.table.rows.length, 3);
      assert.equal(t.marking, 'byType');
      d.setHoleTable('S1', r.id, { marking: 'perHole', originShift: [5, 5] });
      t = sheetOf(d).holeTables[0];
      assert.deepEqual(t.table.rows.find((row) => row[0] === 'A1').slice(1, 3), ['5', '35']);

      // Associativity: the first counterbore moves with the variable hx.
      d.setVariable('hx', 25);
      d.updateFromModel();
      t = sheetOf(d).holeTables[0];
      assert.ok(t.table.rows.some((row) => row[1] === '20' && row[2] === '10'), 'coordinates after the shift 5: (25 - 5, 15 - 5)');
      d.removeAnnotation('S1', r.id);
      assert.equal(sheetOf(d).holeTables.length, 0);
    } finally {
      d.dispose();
    }
  });
});

describe('thread by leader', () => {
  test('designation on a leader shelf', () => {
    const json = fs.readFileSync(path.join(here, 'fixtures/threaded_block.part.json'), 'utf8');
    const d = kernel.createFromPart(json, { properties: PROPS });
    try {
      const F = d.addView('S1', { kind: 'base', standard: 'front' });
      const pic = d.sheetPicture('S1');
      const v = pic.views.find((x) => x.id === F);
      const at = [v.anchor[0] + v.factor * 25, v.anchor[1] + v.factor * 15];
      const r = d.addThreadNote('S1', F, { at, toleranceField: '6H', leader: true, leaderLength: 14 });
      const note = sheetOf(d).threadNotes.find((n) => n.id === r.id);
      assert.equal(note.leader, true);
      assert.equal(note.leaderLength, 14);
      assert.equal(note.text, 'M10×1,25LH-6H');
      d.setThreadNote('S1', r.id, { leader: false });
      assert.equal(sheetOf(d).threadNotes[0].leader, false);
    } finally {
      d.dispose();
    }
  });
});
