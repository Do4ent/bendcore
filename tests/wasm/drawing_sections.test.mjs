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

// Ribs and thin walls (A1b): the bracket of tests/wasm/fixtures/ribbed_bracket.part.json (made by make_ribbed_bracket_part.mjs):
// base 100 x 60 x 10, wall 10 x 60 x 80, a rib of thickness 6 (operation "Rib", the triangle 70 x 50 / 2 = 1750 mm2 in the plane y = 30).
// References (closed form): the section y = 30 is 1000 + 700 + 1750 = 3450 mm2; without the rib 1700 mm2 are hatched; the section
// x = 50 is 600 + 6 x (60 - 40 x 50 / 70 - 10) = 728.5714 mm2 and is hatched completely.
describe('ribs and thin walls in a lengthwise section', () => {
  const ribbedJson = fs.readFileSync(path.join(here, 'fixtures/ribbed_bracket.part.json'), 'utf8');
  const viewOf = (d, id) => sheetOf(d).views.find((v) => v.id === id);

  // The top view and, below it, the front section by the plane y = 30 through the rib.
  function lengthwise() {
    const d = kernel.createFromPart(ribbedJson, { properties: PROPS });
    const T = d.addView('S1', { kind: 'base', standard: 'top' });
    const S = d.addView('S1', { kind: 'section', parent: T, markView: T, side: 'below', planePoint: [0, 30, 0] });
    return { d, T, S };
  }

  test('the flag leaves the rib unhatched, the whole figure does not change, undo restores it', () => {
    const { d, S } = lengthwise();
    try {
      assert.equal(viewOf(d, S).ribsUnhatched, false);
      assert.ok(Math.abs(viewOf(d, S).sectionAreaMm2 - 3450) < 1e-6, String(viewOf(d, S).sectionAreaMm2));
      assert.ok(Math.abs(viewOf(d, S).hatchedAreaMm2 - 3450) < 1e-6);
      d.setView('S1', S, { ribsUnhatched: true });
      assert.equal(viewOf(d, S).ribsUnhatched, true);
      assert.ok(Math.abs(viewOf(d, S).sectionAreaMm2 - 3450) < 1e-6);
      assert.ok(Math.abs(viewOf(d, S).hatchedAreaMm2 - 1700) < 1e-6, String(viewOf(d, S).hatchedAreaMm2));
      const saved = JSON.parse(Buffer.from(d.save()).toString('utf8'));
      assert.equal(saved.sheets[0].views.find((v) => v.id === S).ribsUnhatched, true);
      d.undo();
      assert.equal(viewOf(d, S).ribsUnhatched, false);
      assert.ok(Math.abs(viewOf(d, S).hatchedAreaMm2 - 3450) < 1e-6);
      d.redo();
      assert.ok(Math.abs(viewOf(d, S).hatchedAreaMm2 - 1700) < 1e-6);
    } finally {
      d.dispose();
    }
  });

  test('a section view made with the flag, and the flag refused on other views', () => {
    const { d, T } = lengthwise();
    try {
      const S2 = d.addView('S1', { kind: 'section', parent: T, markView: T, side: 'rightOf', planePoint: [50, 0, 0], ribsUnhatched: true });
      assert.equal(viewOf(d, S2).ribsUnhatched, true);
      kernelError(() => d.setView('S1', T, { ribsUnhatched: true }), 'InvalidInput');
    } finally {
      d.dispose();
    }
  });

  test('a cross section hatches the rib even with the flag', () => {
    const d = kernel.createFromPart(ribbedJson, { properties: PROPS });
    try {
      const F = d.addView('S1', { kind: 'base', standard: 'front' });
      const S = d.addView('S1', { kind: 'section', parent: F, markView: F, side: 'leftOf', planePoint: [50, 0, 0], ribsUnhatched: true });
      const expected = 600 + 6 * (60 - (40 * 50) / 70 - 10);
      assert.ok(Math.abs(viewOf(d, S).sectionAreaMm2 - expected) < 1e-6, String(viewOf(d, S).sectionAreaMm2));
      assert.ok(Math.abs(viewOf(d, S).hatchedAreaMm2 - expected) < 1e-6, 'everything is hatched');
    } finally {
      d.dispose();
    }
  });

  test('side faces chosen by hand: two faces of the rib give the same result as the operation, the list is validated and undone', () => {
    const { d, S } = lengthwise();
    try {
      // The rib faces are the faces whose choice leaves 1700 mm2 hatched (the faces of the base and the wall parallel to the plane
      // would take the whole figure with them).
      const found = [];
      for (let i = 0; i < 80 && found.length < 2; i++) {
        try {
          d.setRibFaces('S1', S, [i]);
        } catch (e) {
          if (!(e instanceof api.KernelError)) throw e;
          continue;
        }
        if (Math.abs(viewOf(d, S).hatchedAreaMm2 - 1700) < 1e-6) found.push(i);
      }
      assert.equal(found.length, 2, `the two side faces of the rib: ${found}`);
      assert.equal(d.setRibFaces('S1', S, [found[0]]).count, 1);
      assert.equal(viewOf(d, S).ribFaces, 1);
      assert.ok(Math.abs(viewOf(d, S).hatchedAreaMm2 - 1700) < 1e-6);
      const saved = JSON.parse(Buffer.from(d.save()).toString('utf8'));
      assert.equal(saved.sheets[0].views.find((v) => v.id === S).ribFaces.length, 1);
      assert.equal(d.setRibFaces('S1', S, []).count, 0);
      assert.ok(Math.abs(viewOf(d, S).hatchedAreaMm2 - 3450) < 1e-6);
      kernelError(() => d.setRibFaces('S1', S, [-1]), 'InvalidInput');
      kernelError(() => d.setRibFaces('S1', S, [100000]), 'InvalidInput');
      d.undo();
      assert.equal(viewOf(d, S).ribFaces, 1, 'undo brings the list back');
    } finally {
      d.dispose();
    }
  });
});

// Broken section and section by a plane at an angle (A1c, format v9, ViewDef::sectionPath). The bracket of the fixture: the top
// view (x right, y up) is the marking view; the plane y = 0 passes through the axis of the hole (x = hx = 40).
describe('broken section and section by a plane at an angle', () => {
  function withTop() {
    const d = kernel.createFromPart(partJson, { properties: PROPS });
    d.addView('S1', { kind: 'base', standard: 'front' });
    const T = d.addView('S1', { kind: 'projected', standard: 'top' });
    return { d, T };
  }
  const viewOf = (d, id) => sheetOf(d).views.find((v) => v.id === id);
  const near = (a, b) => Math.abs(a - b) < 1e-6 * Math.max(1, Math.abs(b));

  test('a collinear path and a two-point path give the figure of the simple section; flip keeps the plane', () => {
    const { d, T } = withTop();
    try {
      const simple = d.addView('S1', { kind: 'section', parent: T, markView: T, planePoint: [0, 0, 0], toward: [0, -1, 0], right: [1, 0, 0] });
      const area = viewOf(d, simple).sectionAreaMm2;
      assert.ok(area > 0, String(area));
      const broken = d.addView('S1', { kind: 'section', parent: T, markView: T, sectionPath: [[-5, 0], [30, 0], [70, 0]] });
      assert.ok(near(viewOf(d, broken).sectionAreaMm2, area), `${viewOf(d, broken).sectionAreaMm2} vs ${area}`);
      assert.deepEqual(viewOf(d, broken).sectionPath, [[-5, 0], [30, 0], [70, 0]]);
      assert.equal(viewOf(d, broken).sectionFlip, false);
      const angled = d.addView('S1', { kind: 'section', parent: T, markView: T, sectionPath: [[-5, 0], [70, 0]] });
      assert.ok(near(viewOf(d, angled).sectionAreaMm2, area));
      d.setView('S1', angled, { sectionFlip: true });
      assert.equal(viewOf(d, angled).sectionFlip, true);
      assert.ok(near(viewOf(d, angled).sectionAreaMm2, area), 'the same plane seen from the other side');
      // The path is saved, read back and changed by setView.
      const saved = JSON.parse(Buffer.from(d.save()).toString('utf8'));
      const sv = saved.sheets[0].views.find((v) => v.id === angled);
      assert.deepEqual(sv.sectionPath, [[-5, 0], [70, 0]]);
      assert.equal(sv.sectionFlip, true);
      d.setView('S1', angled, { sectionPath: [[-5, 0], [20, 0], [70, 0]] });
      assert.equal(viewOf(d, angled).sectionPath.length, 3);
      assert.ok(near(viewOf(d, angled).sectionAreaMm2, area));
      d.undo();
      assert.equal(viewOf(d, angled).sectionPath.length, 2, 'undo brings the path back');
    } finally {
      d.dispose();
    }
  });

  test('a bend gives two figures, the marks are on the sheet, ribs give a warning, the errors are refused', () => {
    const { d, T } = withTop();
    try {
      const S = d.addView('S1', { kind: 'section', parent: T, markView: T, sectionPath: [[-5, 0], [40, 0], [40, 20]], ribsUnhatched: true });
      const view = viewOf(d, S);
      assert.ok(view.sectionAreaMm2 > 0);
      const pic = d.sheetPicture('S1').views.find((v) => v.id === S);
      assert.ok(pic.bounds.maxX > pic.bounds.minX);
      // Ribs left unhatched are made for one plane: the update says so and the figure is hatched as it is.
      const report = d.updateFromModel();
      assert.ok(report.warnings.some((m) => m.includes('broken section') && m.includes('ribs')), JSON.stringify(report.warnings));
      assert.ok(near(viewOf(d, S).hatchedAreaMm2, viewOf(d, S).sectionAreaMm2), 'hatched as a whole');
      kernelError(() => d.addView('S1', { kind: 'section', parent: T, markView: T, sectionPath: [[0, 0]] }), 'InvalidInput');
      kernelError(() => d.addView('S1', { kind: 'section', parent: T, markView: T, sectionPath: [[0, 0], [0, 0], [5, 5]] }), 'InvalidInput');
      kernelError(() => d.addView('S1', { kind: 'section', parent: T, markView: T, sectionPath: [[0, 0], [5, 5]], stepPoints: [[1, 1, 1]] }), 'InvalidInput');
      kernelError(() => d.addView('S1', { kind: 'section', parent: T, markView: T, side: 'leftOf', sectionPath: [[0, 0], [5, 5]] }), 'InvalidInput');
      kernelError(() => d.setView('S1', T, { sectionFlip: true }), 'InvalidInput');
    } finally {
      d.dispose();
    }
  });
});

// Extracted, overlaid and turned sections (A1d, format v9: sectionKind 'slice', sectionOverlay, sectionRotation). The top view of the
// bracket is the marking view; the plane y = 0 (through the axis of the hole) is seen from the front.
describe('extracted, overlaid and turned sections', () => {
  function withTop() {
    const d = kernel.createFromPart(partJson, { properties: PROPS });
    d.addView('S1', { kind: 'base', standard: 'front' });
    const T = d.addView('S1', { kind: 'projected', standard: 'top' });
    return { d, T };
  }
  const viewOf = (d, id) => sheetOf(d).views.find((v) => v.id === id);
  const pictureOf = (d, id) => d.sheetPicture('S1').views.find((v) => v.id === id);
  const near = (a, b, tol = 1e-6) => Math.abs(a - b) < tol * Math.max(1, Math.abs(b));
  const frontFrame = { toward: [0, -1, 0], right: [1, 0, 0] };

  test('an extracted section keeps the figure of the cut, a turn keeps the area and swaps the bounds', () => {
    const { d, T } = withTop();
    try {
      const cut = d.addView('S1', { kind: 'section', parent: T, markView: T, planePoint: [0, 0, 0], ...frontFrame });
      const slice = d.addView('S1', { kind: 'section', parent: T, markView: T, planePoint: [0, 0, 0], sectionKind: 'slice', ...frontFrame });
      assert.equal(viewOf(d, slice).sectionKind, 'slice');
      assert.equal(viewOf(d, slice).sectionOverlay, false);
      assert.equal(viewOf(d, slice).sectionRotation, 0);
      assert.ok(near(viewOf(d, slice).sectionAreaMm2, viewOf(d, cut).sectionAreaMm2));
      const b0 = pictureOf(d, slice).bounds;
      d.setView('S1', slice, { sectionRotation: 90 });
      assert.equal(viewOf(d, slice).sectionRotation, 90);
      assert.ok(near(viewOf(d, slice).sectionAreaMm2, viewOf(d, cut).sectionAreaMm2), 'the area does not change');
      const b1 = pictureOf(d, slice).bounds;
      const w0 = b0.maxX - b0.minX, h0 = b0.maxY - b0.minY, w1 = b1.maxX - b1.minX, h1 = b1.maxY - b1.minY;
      assert.ok(near(w1, h0, 1e-6) && near(h1, w0, 1e-6), `${w0}x${h0} -> ${w1}x${h1}`);
      d.undo();
      assert.equal(viewOf(d, slice).sectionRotation, 0, 'undo brings the turn back');
      // The keys are saved only when set and read back.
      const saved = JSON.parse(Buffer.from(d.save()).toString('utf8'));
      const sv = saved.sheets[0].views.find((v) => v.id === slice);
      assert.equal(sv.sectionKind, 'slice');
      assert.equal('sectionRotation' in sv, false);
      assert.equal('sectionOverlay' in sv, false);
    } finally {
      d.dispose();
    }
  });

  test('an overlaid section lies at the trace of the plane at the scale of the view and takes no letter', () => {
    const { d, T } = withTop();
    try {
      const S = d.addView('S1', { kind: 'section', parent: T, markView: T, planePoint: [30, 0, 0], sectionKind: 'slice', sectionOverlay: true, ...frontFrame });
      const view = viewOf(d, S);
      assert.equal(view.sectionOverlay, true);
      assert.ok(view.sectionAreaMm2 > 0);
      const top = pictureOf(d, T), pic = pictureOf(d, S);
      assert.ok(near(pic.factor, top.factor), 'the scale of the marking view');
      // The centre of the bounds of the figure = the projection of the plane point on the marking view (sheet mm).
      const r = top.frame.right, u = top.frame.up, p = [30, 0, 0];
      const x = top.anchor[0] + top.factor * (p[0] * r[0] + p[1] * r[1] + p[2] * r[2]);
      const y = top.anchor[1] + top.factor * (p[0] * u[0] + p[1] * u[1] + p[2] * u[2]);
      assert.ok(Math.abs(0.5 * (pic.bounds.minX + pic.bounds.maxX) - x) < 1e-6, `${0.5 * (pic.bounds.minX + pic.bounds.maxX)} vs ${x}`);
      assert.ok(Math.abs(0.5 * (pic.bounds.minY + pic.bounds.maxY) - y) < 1e-6);
      // No letter: a next extracted section is "A".
      const E = d.addView('S1', { kind: 'section', parent: T, markView: T, planePoint: [0, 0, 0], sectionKind: 'slice', ...frontFrame });
      assert.equal(pictureOf(d, E).label, 'А–А');
      assert.equal(pictureOf(d, S).label, '', 'no label over an overlaid section');
      // Switching the flag on an existing section and back; undo.
      d.setView('S1', E, { sectionOverlay: true });
      assert.equal(viewOf(d, E).sectionOverlay, true);
      d.undo();
      assert.equal(viewOf(d, E).sectionOverlay, false);
    } finally {
      d.dispose();
    }
  });

  test('the errors are refused: a cut cannot be overlaid or turned, a turn stays within 360 degrees, no side', () => {
    const { d, T } = withTop();
    try {
      kernelError(() => d.addView('S1', { kind: 'section', parent: T, markView: T, planePoint: [0, 0, 0], sectionOverlay: true, ...frontFrame }), 'InvalidInput');
      kernelError(() => d.addView('S1', { kind: 'section', parent: T, markView: T, planePoint: [0, 0, 0], sectionKind: 'slice', sectionRotation: 400, ...frontFrame }), 'InvalidInput');
      kernelError(() => d.addView('S1', { kind: 'section', parent: T, markView: T, side: 'leftOf', planePoint: [0, 0, 0], sectionKind: 'slice', sectionRotation: 90 }), 'InvalidInput');
      kernelError(() => d.addView('S1', { kind: 'section', parent: T, markView: T, planePoint: [0, 0, 0], sectionKind: 'slice', sectionOverlay: true, scale: [2, 1], ...frontFrame }), 'InvalidInput');
      kernelError(() => d.setView('S1', T, { sectionOverlay: true }), 'InvalidInput');
      kernelError(() => d.setView('S1', T, { sectionRotation: 30 }), 'InvalidInput');
    } finally {
      d.dispose();
    }
  });
});

// Half view and half section (A1e, format v9: ViewSpec.halfSection). The front view of the bracket looks along +Y; the plane y = 0 through
// the axis of symmetry of the part (y -15...15) is the cutting plane. References are identities that do not depend on the fixture's details:
// an axis at the left edge of the part (x = 0) cuts away the quarter x > 0, y < 0 - the whole figure of the plane y = 0 lies in it, so the
// half section is the full section; the two halves of an axis in the middle of the base (x = hx = 40) add up to the full section.
describe('half view and half section', () => {
  const viewOf = (d, id) => sheetOf(d).views.find((v) => v.id === id);
  const frontFrame = { toward: [0, -1, 0], right: [1, 0, 0] };
  // The front view F (the half section is made on it) and the top view T that marks the plane y = 0 of the reference sections.
  function withFront() {
    const d = kernel.createFromPart(partJson, { properties: PROPS });
    const F = d.addView('S1', { kind: 'base', standard: 'front' });
    const T = d.addView('S1', { kind: 'projected', standard: 'top' });
    return { d, F, T };
  }
  const near = (a, b, tol = 1e-6) => Math.abs(a - b) < tol * Math.max(1, Math.abs(b));

  test('the section at the edge is the full section, the two halves add up to it, and the description and the letter', () => {
    const { d, F, T } = withFront();
    try {
      assert.equal(viewOf(d, F).halfSection, null);
      assert.equal(viewOf(d, F).letter, undefined, 'a base view has no letter');
      const full = d.addView('S1', { kind: 'section', parent: T, markView: T, planePoint: [0, 0, 0], ...frontFrame });
      const fullArea = viewOf(d, full).sectionAreaMm2;
      assert.equal(viewOf(d, full).letter, 'А', 'the designation letter of a section is in the description');
      d.setView('S1', F, { halfSection: { point: [0, 0, 0] } });
      assert.deepEqual(viewOf(d, F).halfSection, { point: [0, 0, 0], horizontal: false, flip: false });
      assert.ok(near(viewOf(d, F).sectionAreaMm2, fullArea), `${viewOf(d, F).sectionAreaMm2} vs ${fullArea}`);
      assert.ok(near(viewOf(d, F).hatchedAreaMm2, fullArea));
      d.setView('S1', F, { halfSection: { point: [40, 0, 0] } });
      const right = viewOf(d, F).sectionAreaMm2;
      assert.ok(right > 0 && right < fullArea);
      d.setView('S1', F, { halfSection: { point: [40, 0, 0], flip: true } });
      const left = viewOf(d, F).sectionAreaMm2;
      assert.ok(near(left + right, fullArea), `${left} + ${right} vs ${fullArea}`);
      d.setView('S1', F, { halfSection: { point: [40, 0, 0], flip: true, horizontal: true } });
      assert.equal(viewOf(d, F).halfSection.horizontal, true);
      d.undo();
      assert.equal(viewOf(d, F).halfSection.horizontal, false, 'undo');
      // Saved only when set; the flags at their defaults are not written; read back; null switches it off.
      const saved = JSON.parse(Buffer.from(d.save()).toString('utf8'));
      const sv = saved.sheets[0].views.find((v) => v.id === F);
      assert.deepEqual(sv.halfSection, { point: [40, 0, 0], flip: true });
      const back = kernel.load(d.save(), partJson).drawing;
      try {
        assert.deepEqual(sheetOf(back).views.find((v) => v.id === F).halfSection, { point: [40, 0, 0], horizontal: false, flip: true });
      } finally {
        back.dispose();
      }
      d.setView('S1', F, { halfSection: null });
      assert.equal(viewOf(d, F).halfSection, null);
      assert.equal('halfSection' in JSON.parse(Buffer.from(d.save()).toString('utf8')).sheets[0].views[0], false);
    } finally {
      d.dispose();
    }
  });

  // Number of LINE entities of a DXF text on a layer.
  const linesOn = (dxfText, layer) => {
    const dxf = dxfText.split(/\r?\n/);
    let n = 0;
    for (let i = 0; i + 1 < dxf.length; i++) {
      if (dxf[i].trim() !== '0' || dxf[i + 1].trim() !== 'LINE') continue;
      for (let j = i + 2; j + 1 < dxf.length && dxf[j].trim() !== '0'; j += 2) if (dxf[j].trim() === '8' && dxf[j + 1].trim() === layer) n += 1;
    }
    return n;
  };

  test('exported sheets carry the halves: no hidden lines, the hatching only on the section half', () => {
    const { d, F } = withFront();
    try {
      const whole = Buffer.from(d.exportSheet('S1', 'dxf')).toString('utf8');
      d.setView('S1', F, { halfSection: { point: [40, 0, 0] } });
      const half = Buffer.from(d.exportSheet('S1', 'dxf')).toString('utf8');
      assert.ok(linesOn(whole, 'HIDDEN') > 0, 'the whole view has hidden lines (the hole)');
      assert.equal(linesOn(half, 'HIDDEN'), 0, 'no hidden lines in a half section');
      assert.equal(linesOn(whole, 'HATCH'), 0);
      assert.ok(linesOn(half, 'HATCH') > 0, 'the section half is hatched');
      assert.match(Buffer.from(d.exportSheet('S1', 'svg')).toString('utf8'), /<svg/);
      assert.equal(Buffer.from(d.exportSheet('S1', 'pdf')).subarray(0, 5).toString('latin1'), '%PDF-');
    } finally {
      d.dispose();
    }
  });

  test('the errors are refused: a section view, a bad object, an axis that misses the model on that side', () => {
    const { d, F, T } = withFront();
    try {
      const S = d.addView('S1', { kind: 'section', parent: T, markView: T, planePoint: [0, 0, 0], ...frontFrame });
      kernelError(() => d.setView('S1', S, { halfSection: { point: [10, 0, 0] } }), 'InvalidInput');
      kernelError(() => d.setView('S1', F, { halfSection: 5 }), 'InvalidInput');
      kernelError(() => d.setView('S1', F, { halfSection: { horizontal: true } }), 'InvalidInput');
      kernelError(() => d.setView('S1', F, { halfSection: { point: [0, 0, 0], flip: true } }), 'InvalidInput');
      assert.equal(viewOf(d, F).halfSection, null, 'a refused change leaves the view whole');
      kernelError(() => d.addView('S1', { kind: 'axonometric', halfSection: { point: [0, 0, 0] } }), 'InvalidInput');
    } finally {
      d.dispose();
    }
  });
});

// A1f: local sections on a section and on an axonometric view, the line of the boundary with breaks, the cutaway of a quarter. The part is
// the bracket (L profile 60 x 50, thickness 8, extruded symmetrically by 30 along y, hole d = 8 at x = 40). References are closed-form values:
// a pocket that stays over the material keeps the figure of the plane (the plane with the hole plus the floor); in the isometric view
// (toward = (1, -1, 1) / sqrt(3), the nearest point of the model (60, -15, 8) at x - y + z = 83) a square pocket 3 x 3 at the point
// (25, 0, 4) (x - y + z = 29, depth (83 - 29) / sqrt(3) = 31.177) has a floor parallel to the view: 9 mm2, not 9 / sqrt(3); the cutaway
// x >= 20, y <= 0 (the edge along z) leaves the figures 40 * 8 - 8 * 8 = 256 (plane y = 0) and 15 * 8 = 120 (plane x = 20): 376.
// W2-4 (docs/drawing/SECTIONS_LEVEL2.md, section 13): manual hatching of a half section goes with the figure; the prefix of a
// dimension is in the description; the picture says which views have a figure of a section.
describe('manual hatching of a half section', () => {
  test('added on a half section, removed with it, brought back by one undo, reopened from the file', () => {
    const d = kernel.createFromPart(partJson, { properties: PROPS });
    try {
      const F = d.addView('S1', { kind: 'base', standard: 'front' });
      const viewOf = () => sheetOf(d).views.find((v) => v.id === F);
      kernelError(() => d.addSectionHatch('S1', F, { target: 'view' }), 'InvalidInput');
      assert.equal(d.sheetPicture('S1').views[0].sectionFigure, false);
      d.setView('S1', F, { halfSection: { point: [40, 0, 0] } });
      assert.equal(d.sheetPicture('S1').views[0].sectionFigure, true);
      d.addSectionHatch('S1', F, { target: 'view', angle: 30 });
      d.addSectionHatch('S1', F, { target: 'view', hatched: false });
      const ids = sheetOf(d).sectionHatches.map((h) => h.id);
      assert.equal(new Set(ids).size, 2);
      assert.ok(Math.abs(viewOf().hatchedAreaMm2) < 1e-6);
      d.setView('S1', F, { halfSection: null });
      assert.equal(sheetOf(d).sectionHatches.length, 0);
      d.undo();
      assert.deepEqual(sheetOf(d).sectionHatches.map((h) => h.id), ids);
      assert.notEqual(viewOf().halfSection, null);
      const again = kernel.load(d.save(), partJson).drawing;
      try {
        assert.equal(sheetOf(again).sectionHatches.length, 2);
      } finally {
        again.dispose();
      }
    } finally {
      d.dispose();
    }
  });
});

describe('local sections on a section and an axonometric view, cutaway of a quarter', () => {
  const viewOf = (d, id) => sheetOf(d).views.find((v) => v.id === id);
  const frontFrame = { toward: [0, -1, 0], right: [1, 0, 0] };
  const near = (a, b, tol = 1e-6) => Math.abs(a - b) < tol * Math.max(1, Math.abs(b));
  function withSectionOfTheBracket() {
    const d = kernel.createFromPart(partJson, { properties: PROPS });
    const F = d.addView('S1', { kind: 'base', standard: 'front' });
    const T = d.addView('S1', { kind: 'projected', standard: 'top' });
    const S = d.addView('S1', { kind: 'section', parent: T, markView: T, planePoint: [0, 0, 0], ...frontFrame });
    return { d, F, T, S };
  }
  // A view point (model mm, x to the right of the view, z up for the front frame) to a sheet point.
  const sheetPoint = (pv, x, y) => [pv.anchor[0] + pv.factor * x, pv.anchor[1] + pv.factor * y];
  const linesOn = (dxfText, layer) => {
    const dxf = dxfText.split(/\r?\n/);
    let n = 0;
    for (let i = 0; i + 1 < dxf.length; i++) {
      if (dxf[i].trim() !== '0' || dxf[i + 1].trim() !== 'LINE') continue;
      for (let j = i + 2; j + 1 < dxf.length && dxf[j].trim() !== '0'; j += 2) if (dxf[j].trim() === '8' && dxf[j + 1].trim() === layer) n += 1;
    }
    return n;
  };
  const polylinesOn = (dxfText, layer) => {
    const dxf = dxfText.split(/\r?\n/);
    let n = 0;
    for (let i = 0; i + 1 < dxf.length; i++) {
      if (dxf[i].trim() !== '0' || dxf[i + 1].trim() !== 'LWPOLYLINE') continue;
      for (let j = i + 2; j + 1 < dxf.length && dxf[j].trim() !== '0'; j += 2) if (dxf[j].trim() === '8' && dxf[j + 1].trim() === layer) n += 1;
    }
    return n;
  };

  test('a pocket on a section keeps the figure of the plane, its line of the boundary is wavy or with breaks, saved and read back', () => {
    const { d, S } = withSectionOfTheBracket();
    try {
      const full = viewOf(d, S).sectionAreaMm2;
      assert.ok(full > 0);
      const pv = () => d.sheetPicture('S1').views.find((v) => v.id === S);
      // The pocket x in [2, 6], z in [15, 40] in the wall, 5 mm behind the plane y = 0: the wall is 8 thick, 15 deep behind the plane.
      const points = [sheetPoint(pv(), 2, 15), sheetPoint(pv(), 6, 15), sheetPoint(pv(), 6, 40), sheetPoint(pv(), 2, 40)];
      const wavyDxf = (() => {
        d.addLocalSection('S1', S, { points, depth: 5 });
        assert.ok(near(viewOf(d, S).sectionAreaMm2, full), `${viewOf(d, S).sectionAreaMm2} vs ${full}`);
        assert.equal(viewOf(d, S).localSections.length, 1);
        assert.equal(viewOf(d, S).localSections[0].breakStyle, 'wavy');
        return Buffer.from(d.exportSheet('S1', 'dxf')).toString('utf8');
      })();
      d.undo();
      assert.equal(viewOf(d, S).localSections.length, 0, 'undo');
      d.addLocalSection('S1', S, { points, depth: 5, breakStyle: 'zigzag' });
      assert.equal(viewOf(d, S).localSections[0].breakStyle, 'zigzag');
      assert.ok(near(viewOf(d, S).sectionAreaMm2, full));
      const zigDxf = Buffer.from(d.exportSheet('S1', 'dxf')).toString('utf8');
      assert.notEqual(zigDxf, wavyDxf, 'the boundary line differs');
      assert.equal(polylinesOn(zigDxf, 'THIN'), polylinesOn(wavyDxf, 'THIN'), 'one polyline per run in both styles');
      assert.ok(polylinesOn(zigDxf, 'THIN') >= 1);
      const saved = JSON.parse(Buffer.from(d.save()).toString('utf8'));
      assert.equal(saved.sheets[0].views.find((v) => v.id === S).localSections[0].breakStyle, 'zigzag');
      const back = kernel.load(d.save(), partJson).drawing;
      try {
        assert.equal(sheetOf(back).views.find((v) => v.id === S).localSections[0].breakStyle, 'zigzag');
        assert.ok(near(sheetOf(back).views.find((v) => v.id === S).sectionAreaMm2, full));
      } finally {
        back.dispose();
      }
      // A depth beyond the material behind the plane (15 mm) and a bad style are refused; the view stays as it was.
      kernelError(() => d.addLocalSection('S1', S, { points, depth: 20 }), 'InvalidInput');
      kernelError(() => d.addLocalSection('S1', S, { points, depth: 5, breakStyle: 'curly' }), 'InvalidInput');
      assert.equal(viewOf(d, S).localSections.length, 1);
      d.removeLocalSection('S1', S, 0);
      assert.equal(viewOf(d, S).localSections.length, 0);
    } finally {
      d.dispose();
    }
  });

  test('a pocket on an isometric view has a floor parallel to the view: 3 x 3 = 9 mm2', () => {
    const d = kernel.createFromPart(partJson, { properties: PROPS });
    try {
      d.addView('S1', { kind: 'base', standard: 'front' });
      const A = d.addView('S1', { kind: 'axonometric' });
      const pv = d.sheetPicture('S1').views.find((v) => v.id === A);
      assert.ok(near(pv.frame.toward[0], 1 / Math.sqrt(3)) && near(pv.frame.toward[1], -1 / Math.sqrt(3)) && near(pv.frame.toward[2], 1 / Math.sqrt(3)));
      // The point Q = (25, 0, 4) in the view: (Q . right, Q . up); a square of 3 mm of the model around it.
      const q = [25, 0, 4];
      const vx = q[0] * pv.frame.right[0] + q[1] * pv.frame.right[1] + q[2] * pv.frame.right[2];
      const vy = q[0] * pv.frame.up[0] + q[1] * pv.frame.up[1] + q[2] * pv.frame.up[2];
      const h = 1.5;
      const points = [[vx - h, vy - h], [vx + h, vy - h], [vx + h, vy + h], [vx - h, vy + h]].map(([x, y]) => sheetPoint(pv, x, y));
      d.addLocalSection('S1', A, { points, depth: (83 - 29) / Math.sqrt(3), breakStyle: 'zigzag' });
      assert.ok(near(viewOf(d, A).sectionAreaMm2, 9), `${viewOf(d, A).sectionAreaMm2}`);
      assert.ok(Math.abs(viewOf(d, A).sectionAreaMm2 - 9 / Math.sqrt(3)) > 1, 'not the 9 / sqrt(3) of a face of a coordinate plane');
      assert.equal(viewOf(d, A).localSections[0].breakStyle, 'zigzag');
      assert.ok(Buffer.from(d.exportSheet('S1', 'dxf')).toString('utf8').includes('LWPOLYLINE'));
      d.undo();
      assert.equal(viewOf(d, A).localSections.length, 0);
    } finally {
      d.dispose();
    }
  });

  test('the cutaway of a quarter on the isometric view: the two faces 256 + 120, saved, read back, undone, refused when turned away', () => {
    const d = kernel.createFromPart(partJson, { properties: PROPS });
    try {
      const F = d.addView('S1', { kind: 'base', standard: 'front' });
      const A = d.addView('S1', { kind: 'axonometric' });
      assert.equal(viewOf(d, A).cutaway, null);
      const whole = Buffer.from(d.exportSheet('S1', 'dxf')).toString('utf8');
      d.setView('S1', A, { cutaway: { point: [20, 0, 0], a: [1, 0, 0], b: [0, -1, 0] } });
      assert.deepEqual(viewOf(d, A).cutaway, { point: [20, 0, 0], a: [1, 0, 0], b: [0, -1, 0] });
      assert.ok(near(viewOf(d, A).sectionAreaMm2, 256 + 120), `${viewOf(d, A).sectionAreaMm2}`);
      assert.ok(near(viewOf(d, A).hatchedAreaMm2, 256 + 120));
      const cut = Buffer.from(d.exportSheet('S1', 'dxf')).toString('utf8');
      assert.equal(linesOn(whole, 'HATCH'), 0);
      assert.ok(linesOn(cut, 'HATCH') > 0, 'the faces are hatched');
      assert.equal(Buffer.from(d.exportSheet('S1', 'pdf')).subarray(0, 5).toString('latin1'), '%PDF-');
      const saved = JSON.parse(Buffer.from(d.save()).toString('utf8'));
      assert.deepEqual(saved.sheets[0].views.find((v) => v.id === A).cutaway, { point: [20, 0, 0], a: [1, 0, 0], b: [0, -1, 0] });
      const back = kernel.load(d.save(), partJson).drawing;
      try {
        assert.ok(near(sheetOf(back).views.find((v) => v.id === A).sectionAreaMm2, 376));
      } finally {
        back.dispose();
      }
      // Turned away from the viewer, not perpendicular, a zero direction, on a view that takes none, a bad object: refused, the view stays.
      kernelError(() => d.setView('S1', A, { cutaway: { point: [20, 0, 0], a: [-1, 0, 0], b: [0, -1, 0] } }), 'InvalidInput');
      kernelError(() => d.setView('S1', A, { cutaway: { point: [20, 0, 0], a: [1, 0, 0], b: [1, -1, 0] } }), 'InvalidInput');
      kernelError(() => d.setView('S1', A, { cutaway: { point: [20, 0, 0], a: [0, 0, 0], b: [0, -1, 0] } }), 'InvalidInput');
      kernelError(() => d.setView('S1', A, { cutaway: { point: [500, 0, 0], a: [1, 0, 0], b: [0, -1, 0] } }), 'InvalidInput');
      kernelError(() => d.setView('S1', A, { cutaway: 5 }), 'InvalidInput');
      assert.ok(near(viewOf(d, A).sectionAreaMm2, 376));
      // It excludes local sections and a half section on the same view.
      kernelError(() => d.setView('S1', F, { cutaway: { point: [20, 0, 0], a: [1, 0, 0], b: [0, -1, 0] }, halfSection: { point: [0, 0, 0] } }), 'InvalidInput');
      d.setView('S1', A, { cutaway: null });
      assert.equal(viewOf(d, A).cutaway, null);
      d.undo();
      assert.ok(near(viewOf(d, A).sectionAreaMm2, 376), 'undo restores the cutaway');
      assert.equal('cutaway' in JSON.parse(Buffer.from(d.save()).toString('utf8')).sheets[0].views[0], false, 'not written when absent');
    } finally {
      d.dispose();
    }
  });
});
