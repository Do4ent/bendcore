// Node check of bendcore_drawing_wasm: manual hatching of the figures of a section and the filling of narrow
// sections through the JS API (format v9; docs/drawing/SECTIONS_LEVEL2.md). The part is the bracket of
// tests/wasm/fixtures/bracket.part.json: base 60 x 8, width 30 (y -15...15), hole d = 8 at x = hx = 40. The section
// by the plane x = hx cuts the base through the hole axis: two figures, each 11 x 8 mm (y -15...-4 and 4...15, z 0...8).
//
//   node tests/wasm/drawing_sections.test.mjs --module <dir with bendcore_drawing.mjs>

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

const kernelError = (fn, code) => assert.throws(fn, (e) => e instanceof api.KernelError && e.code === code);
const sheetOf = (d) => d.describe().sheets[0];

// Front view and the section by x = hx to the left of it.
function withSection() {
  const d = kernel.createFromPart(partJson, { properties: PROPS });
  const F = d.addView('S1', { kind: 'base', standard: 'front' });
  const S = d.addView('S1', { kind: 'section', side: 'leftOf', planePoint: [40, 0, 0] });
  const view = d.sheetPicture('S1').views.find((v) => v.id === S);
  const scale = (view.bounds.maxX - view.bounds.minX) / 30;
  // Sheet points inside the two figures: 4 mm from the outer edge, 4 mm above the bottom of the base (z = 0...8); the wall behind
  // the plane makes the view taller than the figures.
  const left = [view.bounds.minX + 4 * scale, view.bounds.minY + 4 * scale];
  const right = [view.bounds.maxX - 4 * scale, view.bounds.minY + 4 * scale];
  return { d, F, S, left, right, scale };
}

describe('manual hatching of a section', () => {
  test('view, seed and part targets; ids differ; values reach the description; removal and undo', () => {
    const { d, S, left, right } = withSection();
    try {
      assert.equal(sheetOf(d).sectionHatches.length, 0);
      const a = d.addSectionHatch('S1', S, { target: 'view', angle: 30, spacing: 4, shift: 1, material: 'wood' });
      const b = d.addSectionHatch('S1', S, { at: left, hatched: false });
      const c = d.addSectionHatch('S1', S, { target: 'part', part: 0, angle: 120 });
      assert.equal(new Set([a.id, b.id, c.id]).size, 3, 'three different ids');
      const items = sheetOf(d).sectionHatches;
      const ia = items.find((h) => h.id === a.id);
      assert.equal(ia.state, 'ok', JSON.stringify(ia));
      assert.deepEqual([ia.target, ia.angle, ia.spacing, ia.shift, ia.material], ['view', 30, 4, 1, 'wood']);
      assert.equal(ia.regions.length, 2, 'the view item covers both figures');
      const ib = items.find((h) => h.id === b.id);
      assert.equal(ib.target, 'seed');
      assert.equal(ib.hatched, false);
      assert.equal(ib.regions.length, 1, 'the seed item covers one figure');
      // The seed of the other figure selects the other region.
      const b2 = d.addSectionHatch('S1', S, { at: right, angle: 60 });
      const ib2 = sheetOf(d).sectionHatches.find((h) => h.id === b2.id);
      assert.equal(ib2.regions.length, 1);
      assert.notEqual(ib2.regions[0], ib.regions[0], 'the two seeds are in different figures');
      // A change and the removal.
      d.setSectionHatch('S1', a.id, { angle: 75, spacing: null, material: null });
      const ia2 = sheetOf(d).sectionHatches.find((h) => h.id === a.id);
      assert.deepEqual([ia2.angle, ia2.spacing, ia2.material], [75, null, null]);
      d.removeAnnotation('S1', c.id);
      assert.equal(sheetOf(d).sectionHatches.some((h) => h.id === c.id), false);
      d.undo();
      assert.equal(sheetOf(d).sectionHatches.some((h) => h.id === c.id), true, 'undo brings the item back');
      // Saved as format 9 and read back.
      const saved = JSON.parse(Buffer.from(d.save()).toString('utf8'));
      assert.ok(saved.version >= 9);
      assert.equal(saved.sheets[0].sectionHatches.length, 4);
    } finally {
      d.dispose();
    }
  });

  test('wrong input is refused with InvalidInput', () => {
    const { d, F, S } = withSection();
    try {
      kernelError(() => d.addSectionHatch('S1', F, { target: 'view' }), 'InvalidInput'); // not a section
      kernelError(() => d.addSectionHatch('S1', S, { at: [1, 1] }), 'InvalidInput'); // outside the figures
      kernelError(() => d.addSectionHatch('S1', S, { target: 'part', part: 7 }), 'InvalidInput');
      kernelError(() => d.addSectionHatch('S1', S, { target: 'view', spacing: 20 }), 'InvalidInput');
      kernelError(() => d.addSectionHatch('S1', S, { target: 'view', material: 'gold' }), 'InvalidInput');
      kernelError(() => d.addSectionHatch('S1', S, { target: 'nowhere' }), 'InvalidInput');
      kernelError(() => d.setSectionHatch('S1', 'nope', { angle: 1 }), 'InvalidInput');
      assert.equal(sheetOf(d).sectionHatches.length, 0, 'a refused call changes nothing');
    } finally {
      d.dispose();
    }
  });

  test('the seed item follows the model when hx changes', () => {
    const { d, S, left } = withSection();
    try {
      const h = d.addSectionHatch('S1', S, { at: left, angle: 30 });
      d.setVariable('hx', 30);
      const rep = d.updateFromModel();
      assert.deepEqual(rep.dangling, []);
      const item = sheetOf(d).sectionHatches.find((x) => x.id === h.id);
      assert.equal(item.state, 'ok', JSON.stringify(item));
      assert.equal(item.regions.length, 1);
    } finally {
      d.dispose();
    }
  });

  test('new materials are accepted by the view, the area hatching and the section hatching', () => {
    const { d, S, F } = withSection();
    try {
      for (const m of ['stone', 'ceramic', 'soil']) {
        d.setView('S1', S, { hatchMaterial: m });
        assert.equal(sheetOf(d).views.find((v) => v.id === S).hatchMaterial, m);
        const h = d.addSectionHatch('S1', S, { target: 'view', material: m });
        assert.equal(sheetOf(d).sectionHatches.find((x) => x.id === h.id).material, m);
      }
      d.setView('S1', S, { hatchMaterial: null });
      const front = d.sheetPicture('S1').views.find((v) => v.id === F);
      assert.ok(front, 'the front view is still there');
    } finally {
      d.dispose();
    }
  });

  test('the fill threshold: blackenBelow is stored, validated and reaches the file', () => {
    const { d, S } = withSection();
    try {
      assert.equal(sheetOf(d).views.find((v) => v.id === S).blackenBelow, null);
      d.setView('S1', S, { blackenBelow: 2 });
      assert.equal(sheetOf(d).views.find((v) => v.id === S).blackenBelow, 2);
      const saved = JSON.parse(Buffer.from(d.save()).toString('utf8'));
      assert.equal(saved.sheets[0].views.find((v) => v.id === S).blackenBelow, 2);
      kernelError(() => d.setView('S1', S, { blackenBelow: 50 }), 'InvalidInput');
      d.setView('S1', S, { blackenBelow: null });
      assert.equal(sheetOf(d).views.find((v) => v.id === S).blackenBelow, null);
    } finally {
      d.dispose();
    }
  });

  test('the exported DXF carries the manual angle on the hatch layer', () => {
    const { d, S } = withSection();
    try {
      d.addSectionHatch('S1', S, { target: 'view', angle: 30, spacing: 2 });
      const dxf = Buffer.from(d.exportSheet('S1', 'dxf')).toString('utf8').split(/\r?\n/);
      let hatchLines = 0;
      for (let i = 0; i + 1 < dxf.length; i++) {
        if (dxf[i].trim() !== '0' || dxf[i + 1].trim() !== 'LINE') continue;
        const rec = new Map();
        for (let j = i + 2; j + 1 < dxf.length && dxf[j].trim() !== '0'; j += 2) rec.set(dxf[j].trim(), dxf[j + 1].trim());
        if (rec.get('8') !== 'HATCH') continue;
        const dx = Number(rec.get('11')) - Number(rec.get('10'));
        const dy = Number(rec.get('21')) - Number(rec.get('20'));
        const a = ((Math.atan2(dy, dx) * 180) / Math.PI + 180) % 180;
        assert.ok(Math.abs(a - 30) < 1e-3, `angle ${a}`);
        hatchLines += 1;
      }
      assert.ok(hatchLines >= 10, `hatch lines ${hatchLines}`);
    } finally {
      d.dispose();
    }
  });
});
