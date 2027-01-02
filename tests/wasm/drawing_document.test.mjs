// Node check of bendcore_drawing_wasm: the drawing document through the JS API
// (docs/ui/DRAWING_UI.md).
//
// The model is reference part 1 of docs/modeling/REFERENCE_PARTS.md, the bracket
// (tests/wasm/fixtures/bracket.part.json: L-profile A = 60 along X, B = 50 along Z, wall T = 8,
// width Wd = 30 along Y, inner fillet r = 4, hole d = 8 at x = hx = 40). The edges for dimensions
// are chosen the way the UI does it: from the 2D edges of sheetPicture() by their sheet geometry.
// Dimension values are compared with the model parameters, view sizes with the part size times
// the scale; then a parameter change and update, annotations, view moves, export (PDF header and
// pdfinfo, DXF group structure and texts, ezdxf when available), save/load and errors.
//
//   node tests/wasm/drawing_document.test.mjs --module <dir with bendcore_drawing.mjs and DejaVuSans.ttf>
//
// Registered in ctest as wasm_drawing_document (cmake/wasm_drawing.cmake).

import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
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
const fontPath = argument('font', path.join(moduleDir, 'DejaVuSans.ttf'));
const partJson = fs.readFileSync(path.join(here, 'fixtures/bracket.part.json'), 'utf8');
const P = { A: 60, B: 50, T: 8, Wd: 30, r: 4, d: 8, hx: 40 };
const PROPS = { designation: 'РД.10.001', name: 'Кронштейн', material: 'Сталь 20', density: 7850 };
const EPS = 1e-6;

let api;
let kernel;

before(async () => {
  const glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_drawing.mjs')).href);
  api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_drawing_api.mjs')).href);
  kernel = await api.loadDrawingKernel(glue.default);
});

after(() => {
  assert.equal(kernel.info().liveDrawings, 0, 'every drawing created by the tests is disposed');
});

const view = (pic, id) => pic.views.find((v) => v.id === id);
const centre = (b) => [(b.minX + b.maxX) / 2, (b.minY + b.maxY) / 2];
const isVertical = (e) => e.type === 'line' && Math.abs(e.points[0][0] - e.points[1][0]) < EPS;
const isHorizontal = (e) => e.type === 'line' && Math.abs(e.points[0][1] - e.points[1][1]) < EPS;
const lineLength = (e) => Math.hypot(e.points[1][0] - e.points[0][0], e.points[1][1] - e.points[0][1]);

// The visible straight edge with an extreme coordinate (min/max x of verticals, y of horizontals).
function extremeLine(v, pred, coord, pick) {
  const lines = v.edges.filter((e) => e.visible && e.edgeIndex !== null && pred(e));
  assert.ok(lines.length > 0, `${v.id}: no lines`);
  const value = (e) => e.points[0][coord];
  const best = pick(...lines.map(value));
  const found = lines.filter((e) => Math.abs(value(e) - best) < EPS);
  // Several collinear pieces: the longest.
  return found.sort((a, b) => lineLength(b) - lineLength(a))[0];
}

function dimensionById(drawing, sheet, id) {
  const d = drawing.describe().sheets.find((s) => s.id === sheet).dimensions.find((x) => x.id === id);
  assert.ok(d, `dimension ${id}`);
  return d;
}

function expectKernelError(fn, code, what) {
  assert.throws(fn, (e) => e instanceof api.KernelError && e.code === code, what);
}

// DXF group pairs: code lines are integers, the file ends with "0 EOF".
function dxfPairs(text) {
  const lines = text.split(/\r?\n/);
  if (lines[lines.length - 1] === '') lines.pop();
  assert.equal(lines.length % 2, 0, 'DXF: even number of lines');
  const pairs = [];
  for (let i = 0; i < lines.length; i += 2) {
    const code = Number(lines[i].trim());
    assert.ok(Number.isInteger(code), `DXF: group code at line ${i + 1}: '${lines[i]}'`);
    pairs.push([code, lines[i + 1]]);
  }
  return pairs;
}
const decodeDxf = (s) => s.replace(/\\U\+([0-9A-Fa-f]{4})/g, (_, h) => String.fromCharCode(parseInt(h, 16)));
function dxfTexts(pairs) {
  const out = [];
  for (let i = 0; i < pairs.length; ++i) {
    if (pairs[i][0] === 0 && pairs[i][1] === 'TEXT') {
      for (let j = i + 1; j < pairs.length && pairs[j][0] !== 0; ++j) if (pairs[j][0] === 1) out.push(decodeDxf(pairs[j][1]));
    }
  }
  return out;
}
function dxfHeader(pairs, name) {
  const i = pairs.findIndex(([c, v]) => c === 9 && v === name);
  assert.ok(i >= 0, `DXF header ${name}`);
  const values = [];
  for (let j = i + 1; j < pairs.length && pairs[j][0] !== 9 && pairs[j][0] !== 0; ++j) values.push(Number(pairs[j][1]));
  return values;
}

const which = (tool) => spawnSync('sh', ['-c', `command -v ${tool}`], { encoding: 'utf8' }).status === 0;

describe('bendcore_drawing_wasm', () => {
  test('a font is required and checked', () => {
    expectKernelError(() => kernel.createFromPart(partJson), 'InvalidInput', 'no font yet');
    expectKernelError(() => kernel.setFont(new Uint8Array([1, 2, 3, 4])), 'ParseError', 'not a TrueType font');
    const f = kernel.setFont(new Uint8Array(fs.readFileSync(fontPath)), path.basename(fontPath));
    assert.equal(f.postScriptName, 'DejaVuSans');
    assert.equal(kernel.info().font.postScriptName, 'DejaVuSans');
  });

  test('drawing of the bracket: views, dimensions = model parameters, update, export', () => {
    const drawing = kernel.createFromPart(partJson, { properties: PROPS, path: 'bracket.part.json' });
    try {
      // New drawing: one A3 landscape sheet with the title block only.
      let desc = drawing.describe();
      assert.equal(desc.sheets.length, 1);
      assert.equal(desc.sheets[0].name, 'А3');
      assert.equal(desc.sheets[0].width, 420);
      assert.equal(desc.sheets[0].height, 297);
      assert.equal(desc.sheets[0].views.length, 0);
      assert.equal(desc.sheets[0].titleShown.designation, PROPS.designation);
      assert.ok(drawing.sheetPicture('S1').svg.includes('Кронштейн'), 'title block text in the SVG');
      // Text font: GOST 2.304 single-stroke by default (paths + transparent text), TrueType on request, undoable.
      assert.equal(desc.textFont, 'gost2304');
      assert.ok(drawing.sheetPicture('S1').svg.includes('<g class="text" data-text="Кронштейн">'), 'GOST stroke text');
      drawing.setSettings({ textFont: 'truetype' });
      assert.equal(drawing.describe().textFont, 'truetype');
      const ttSvg = drawing.sheetPicture('S1').svg;
      assert.ok(!ttSvg.includes('class="text"') && ttSvg.includes('>Кронштейн</text>'), 'TrueType text');
      drawing.undo();
      assert.equal(drawing.describe().textFont, 'gost2304');
      expectKernelError(() => drawing.setSettings({ textFont: 'comic' }), 'InvalidInput', 'unknown font');

      // Front, top, left (GOST 2.305, first angle) and isometric.
      const F = drawing.addView('S1', { kind: 'base', standard: 'front' });
      const T = drawing.addView('S1', { kind: 'projected', standard: 'top' });
      const L = drawing.addView('S1', { kind: 'projected', standard: 'left' });
      const I = drawing.addView('S1', { kind: 'axonometric', axonometry: 'isometric' });
      desc = drawing.describe();
      const sheet = desc.sheets[0];
      assert.deepEqual(sheet.views.map((v) => v.kind), ['base', 'projected', 'projected', 'axonometric']);
      assert.equal(sheet.views[1].side, 'below', 'first angle: the top view stands below the front view');
      assert.equal(sheet.views[2].side, 'rightOf', 'first angle: the left view stands right of the front view');
      const scale = sheet.computedScale.ratio[0] / sheet.computedScale.ratio[1];
      assert.equal(sheet.titleShown.scale, sheet.computedScale.label);

      let pic = drawing.sheetPicture('S1');
      const fb = view(pic, F).bounds, tb = view(pic, T).bounds, lb = view(pic, L).bounds;
      // View sizes: front A × B, top A × Wd, left Wd × B (times the sheet scale).
      assert.ok(Math.abs(fb.maxX - fb.minX - P.A * scale) < 1e-6 && Math.abs(fb.maxY - fb.minY - P.B * scale) < 1e-6, 'front size');
      assert.ok(Math.abs(tb.maxY - tb.minY - P.Wd * scale) < 1e-6, 'top view depth = Wd');
      assert.ok(Math.abs(lb.maxX - lb.minX - P.Wd * scale) < 1e-6, 'left view width = Wd');
      // Projection relation: top under the front (same x), left beside it (same y), no overlap.
      assert.ok(Math.abs(fb.minX - tb.minX) < 1e-6 && Math.abs(fb.maxX - tb.maxX) < 1e-6, 'top aligned with front');
      assert.ok(tb.maxY < fb.minY, 'top below front');
      assert.ok(Math.abs(fb.minY - lb.minY) < 1e-6 && Math.abs(fb.maxY - lb.maxY) < 1e-6, 'left aligned with front');
      assert.ok(lb.minX > fb.maxX, 'left right of front');
      assert.ok(view(pic, I).edges.length > view(pic, F).edges.length, 'isometric shows more edges');
      for (const v of pic.views) {
        assert.ok(v.bounds.minX > 20 && v.bounds.maxX < 415 && v.bounds.minY > 5 && v.bounds.maxY < 292, `${v.id} inside the frame`);
      }

      // Dimensions by picked edges: A between the outer verticals of the front view, B between
      // the bottom and the top lines, d on the hole circle of the top view, r on the fillet arc.
      const front = view(pic, F);
      const left = extremeLine(front, isVertical, 0, Math.min);
      const right = extremeLine(front, isVertical, 0, Math.max);
      const dA = drawing.addDimension('S1', F, [left.index, right.index]);
      const bottom = extremeLine(front, isHorizontal, 1, Math.min);
      const top = extremeLine(front, isHorizontal, 1, Math.max);
      const dB = drawing.addDimension('S1', F, [bottom.index, top.index]);
      const hole = view(pic, T).edges.find((e) => e.type === 'circle' && e.visible);
      assert.ok(hole, 'hole circle in the top view');
      assert.ok(Math.abs(hole.radius - (P.d / 2) * scale) < 1e-6);
      const dd = drawing.addDimension('S1', T, [hole.index]);
      const arc = front.edges.find((e) => e.type === 'arc' && e.visible);
      assert.ok(arc, 'fillet arc in the front view');
      const dr = drawing.addDimension('S1', F, [arc.index]);
      const dAng = drawing.addDimension('S1', F, [left.index, bottom.index]);
      const values = Object.fromEntries([dA, dB, dd, dr, dAng].map((id) => [id, dimensionById(drawing, 'S1', id)]));
      assert.equal(values[dA].type, 'horizontal');
      assert.ok(Math.abs(values[dA].value - P.A) < 1e-9, `A = ${values[dA].value}`);
      assert.equal(values[dA].text, '60');
      assert.equal(values[dB].type, 'vertical');
      assert.ok(Math.abs(values[dB].value - P.B) < 1e-9, `B = ${values[dB].value}`);
      assert.equal(values[dd].type, 'diameter');
      assert.ok(Math.abs(values[dd].value - P.d) < 1e-9);
      assert.equal(values[dd].text, '⌀8');
      assert.equal(values[dr].type, 'radius');
      assert.ok(Math.abs(values[dr].value - P.r) < 1e-9);
      assert.equal(values[dr].text, 'R4');
      assert.equal(values[dAng].type, 'angle');
      assert.ok(Math.abs(values[dAng].value - 90) < 1e-9);
      // Dimension placed outside the view: the A line is above the front view.
      assert.ok(values[dA].labelPosition[1] > fb.maxY, 'A above the front view');
      // Tolerance class: ISO 286 H7 on ⌀8.
      drawing.setDimension('S1', dd, { tolerance: 'H7' });
      assert.equal(dimensionById(drawing, 'S1', dd).text, '⌀8H7');

      // Annotations on edges: roughness, flatness, datum + parallelism, requirements, title.
      drawing.addRoughness('S1', F, left.index, { value: '3,2' });
      drawing.addDatum('S1', F, bottom.index, 'А');
      const topOfFlange = extremeLine(front, isHorizontal, 1, Math.max);
      drawing.addTolerance('S1', F, topOfFlange.index, { characteristic: 'parallelism', tolerance: '0,02', datums: ['А'] });
      drawing.addTolerance('S1', F, left.index, { characteristic: 'flatness', tolerance: '0,05', at: 0.3 });
      drawing.setSheet('S1', {
        technicalRequirements: ['Острые кромки притупить.', 'Покрытие Хим. Окс. прм.'],
        roughnessRemainder: { value: '6,3' },
        title: { organization: 'bendcore', developer: { surname: 'Иванов', date: '11.26' } },
      });
      desc = drawing.describe();
      assert.deepEqual(desc.sheets[0].roughness.map((r) => r.state), ['ok']);
      assert.deepEqual(desc.sheets[0].tolerances.map((r) => r.state), ['ok', 'ok']);
      assert.deepEqual(desc.sheets[0].datums.map((r) => r.state), ['ok']);
      // A location tolerance needs a datum: rejected, the drawing is unchanged.
      expectKernelError(
        () => drawing.addTolerance('S1', F, right.index, { characteristic: 'perpendicularity', tolerance: '0,1' }),
        'InvalidInput',
        'perpendicularity without datum',
      );
      assert.equal(drawing.describe().sheets[0].tolerances.length, 2);
      // A hole circle is not a straight line: no roughness on it.
      expectKernelError(() => drawing.addRoughness('S1', T, hole.index, { value: '1,6' }), 'InvalidInput', 'roughness on a circle');

      // Model change: A = 80, d = 10 -> the drawing reports what will change, update recomputes.
      const stale = drawing.setVariable('A', 80);
      assert.equal(stale.modelChanged, true);
      assert.ok(stale.staleViews.includes(`S1/${F}`));
      drawing.setVariable('d', 10);
      assert.equal(dimensionById(drawing, 'S1', dA).value, P.A, 'the drawing is not updated until asked');
      const report = drawing.updateFromModel();
      assert.equal(report.modelChanged, true);
      assert.equal(report.revision, 2);
      assert.equal(report.viewsComputed, 4);
      assert.deepEqual(report.dangling, []);
      assert.ok(report.stale.includes(`S1/${dA}: 60 → 80`), report.stale.join('; '));
      assert.ok(report.stale.includes(`S1/${dd}: 8 → 10`), report.stale.join('; '));
      assert.ok(!report.stale.some((s) => s.startsWith(`S1/${dB}:`)), 'B did not change');
      assert.ok(Math.abs(dimensionById(drawing, 'S1', dA).value - 80) < 1e-9);
      assert.equal(dimensionById(drawing, 'S1', dd).text, '⌀10H7');
      assert.equal(drawing.checkModel().modelChanged, false);
      // Update again: nothing changed, views from the cache.
      const again = drawing.updateFromModel();
      assert.equal(again.modelChanged, false);
      assert.deepEqual(again.stale, []);
      assert.equal(again.viewsComputed, 0);
      assert.equal(again.viewsFromCache, 4);

      // Moving views: a projected view moves the whole group (relation kept); the isometric moves alone.
      pic = drawing.sheetPicture('S1');
      const before = Object.fromEntries(pic.views.map((v) => [v.id, centre(v.bounds)]));
      const moved = drawing.moveView('S1', T, before[T][0] - 10, before[T][1] + 5);
      assert.equal(moved.group, true);
      pic = drawing.sheetPicture('S1');
      for (const id of [F, T, L]) {
        const c = centre(view(pic, id).bounds);
        assert.ok(Math.abs(c[0] - (before[id][0] - 10)) < 1e-6 && Math.abs(c[1] - (before[id][1] + 5)) < 1e-6, `${id} moved with the group`);
      }
      assert.deepEqual(centre(view(pic, I).bounds), before[I], 'the isometric stays');
      drawing.moveView('S1', I, 330, 200);
      pic = drawing.sheetPicture('S1');
      const ic = centre(view(pic, I).bounds);
      assert.ok(Math.abs(ic[0] - 330) < 1e-6 && Math.abs(ic[1] - 200) < 1e-6, 'isometric centre at (330, 200)');
      // Off the sheet: the layout refuses nothing, but the dimension follows its view.
      assert.ok(Math.abs(dimensionById(drawing, 'S1', dA).value - 80) < 1e-9);

      // Section and detail element views.
      const S = drawing.addView('S1', { kind: 'section', side: 'leftOf', planePoint: [P.hx, 0, 0] });
      const D = drawing.addView('S1', { kind: 'detail', parent: F, detailCenter: [10, 10], detailRadius: 8 });
      desc = drawing.describe();
      const sv = desc.sheets[0].views.find((v) => v.id === S);
      const dv = desc.sheets[0].views.find((v) => v.id === D);
      assert.equal(sv.label, 'А–А');
      assert.match(dv.label, /^Б \(\d+(,\d+)?:\d+\)$/);
      // Detail scale: 2× the sheet where it fits its area (GOST 2.302 series), never below the sheet.
      assert.equal(dv.label, `Б (${dv.computedScale.label})`);
      assert.ok(dv.computedScale.ratio[0] / dv.computedScale.ratio[1] >= scale - 1e-12);
      // Its size is the circle of the detail (diameter 16) times its scale.
      const k = dv.computedScale.ratio[0] / dv.computedScale.ratio[1];
      assert.ok(Math.abs(dv.bounds.maxX - dv.bounds.minX - 16 * k) < 1e-6, 'detail bounds = its circle');
      // Removing the front view is refused (it is the base); removing the section removes only it.
      assert.deepEqual(drawing.removeView('S1', S), [S]);

      // Export: PDF, DXF, SVG.
      const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'bendcore-drawing-'));
      const pdf = drawing.exportPdf();
      assert.ok(pdf instanceof Uint8Array);
      assert.equal(Buffer.from(pdf.slice(0, 5)).toString('latin1'), '%PDF-');
      assert.ok(Buffer.from(pdf.slice(-6)).toString('latin1').includes('%%EOF'));
      fs.writeFileSync(path.join(tmp, 'bracket.pdf'), pdf);
      if (which('pdfinfo')) {
        const info = spawnSync('pdfinfo', [path.join(tmp, 'bracket.pdf')], { encoding: 'utf8' });
        assert.equal(info.status, 0, info.stderr);
        assert.match(info.stdout, /Pages:\s+1/);
        assert.match(info.stdout, /\(A3\)/);
      }
      if (which('pdftotext')) {
        const t = spawnSync('pdftotext', [path.join(tmp, 'bracket.pdf'), '-'], { encoding: 'utf8' });
        assert.equal(t.status, 0, t.stderr);
        for (const s of ['РД.10.001', 'Кронштейн', 'Сталь 20', 'Иванов', '80', 'Острые кромки притупить.']) {
          assert.ok(t.stdout.includes(s), `pdftotext: '${s}'`);
        }
      }
      const dxf = Buffer.from(drawing.exportSheet('S1', 'dxf')).toString('latin1');
      const pairs = dxfPairs(dxf);
      assert.deepEqual(pairs[pairs.length - 1], [0, 'EOF']);
      assert.ok(pairs.some(([c, v]) => c === 1 && v === 'AC1015'), 'AutoCAD R2000');
      assert.deepEqual(dxfHeader(pairs, '$LIMMAX'), [420, 297]);
      assert.deepEqual(dxfHeader(pairs, '$INSUNITS'), [4]);
      const texts = dxfTexts(pairs);
      for (const s of ['80', '50', '⌀10H7', 'R4', '90°', 'РД.10.001', '0,02', '0,05', 'А']) assert.ok(texts.includes(s), `DXF text '${s}'`);
      fs.writeFileSync(path.join(tmp, 'bracket.dxf'), dxf, 'latin1');
      if (process.env.BENDCORE_PYTHON_EZDXF) {
        const script =
          'import sys, ezdxf\ndoc = ezdxf.readfile(sys.argv[1])\na = doc.audit()\n' +
          "t = [ezdxf.decode_dxf_unicode(e.dxf.text) for e in doc.modelspace().query('TEXT')]\n" +
          "print(doc.dxfversion, len(a.errors), doc.header.get('$INSUNITS'), int('80' in t))\n";
        const r = spawnSync(process.env.BENDCORE_PYTHON_EZDXF, ['-c', script, path.join(tmp, 'bracket.dxf')], { encoding: 'utf8' });
        assert.equal(r.status, 0, r.stderr);
        assert.equal(r.stdout.trim(), 'AC1015 0 4 1');
      }
      const svg = Buffer.from(drawing.exportSheet('S1', 'svg')).toString('utf8');
      assert.ok(svg.startsWith('<?xml') && svg.includes('viewBox="0 0 420 297"'));
      fs.rmSync(tmp, { recursive: true, force: true });

      // Save and load: the same definitions and values; the model JSON carries A = 80.
      const saved = drawing.save();
      const savedModel = drawing.saveModel();
      const { drawing: copy, report: loadReport } = kernel.load(saved, savedModel);
      try {
        assert.equal(loadReport.modelChanged, false);
        assert.deepEqual(loadReport.stale, []);
        assert.equal(copy.save(), saved);
        const a = copy.describe().sheets[0];
        const b = drawing.describe().sheets[0];
        assert.deepEqual(a.dimensions.map((x) => [x.id, x.text]), b.dimensions.map((x) => [x.id, x.text]));
        assert.equal(copy.variables().find((v) => v.name === 'A').value, 80);
        // The original model (A = 60) against the saved drawing: one stale dimension per change.
        const { drawing: old, report: oldReport } = kernel.load(saved, partJson);
        try {
          assert.equal(oldReport.modelChanged, true);
          assert.ok(oldReport.stale.includes(`S1/${dA}: 80 → 60`), oldReport.stale.join('; '));
        } finally {
          old.dispose();
        }
      } finally {
        copy.dispose();
      }
    } finally {
      drawing.dispose();
    }
  });

  test('a parameter the part cannot be built with is refused; a moved hole keeps its dimension', () => {
    const drawing = kernel.createFromPart(partJson, { properties: PROPS });
    try {
      const F = drawing.addView('S1', { kind: 'base' });
      const T = drawing.addView('S1', { kind: 'projected', standard: 'top' });
      const hole = drawing.sheetPicture('S1').views.find((v) => v.id === T).edges.find((e) => e.type === 'circle');
      const dd = drawing.addDimension('S1', T, [hole.index]);
      // A hole of zero diameter cannot be built: the variable is restored, the part keeps its state.
      expectKernelError(() => drawing.setVariable('d', 0), 'OperationFailed', 'part does not rebuild');
      assert.equal(drawing.variables().find((v) => v.name === 'd').value, 8);
      assert.equal(drawing.checkModel().modelChanged, false);
      // hx moves the hole: the diameter follows the hole (reference resolved, not dangling).
      drawing.setVariable('hx', 30);
      const rep = drawing.updateFromModel();
      assert.deepEqual(rep.dangling, []);
      assert.equal(dimensionById(drawing, 'S1', dd).value, 8);
      assert.ok(rep.viewsComputed >= 2);
      assert.equal(drawing.describe().sheets[0].views[0].id, F);
    } finally {
      drawing.dispose();
    }
  });

  test('errors: bad arguments, unknown ids, part without specification, disposed drawing', () => {
    const drawing = kernel.createFromPart(partJson, { properties: PROPS, sheet: { format: 'A4', orientation: 'portrait' } });
    const desc = drawing.describe();
    assert.equal(desc.sheets[0].name, 'А4');
    expectKernelError(() => drawing.addView('S1', { kind: 'projected', standard: 'top' }), 'InvalidInput', 'no base view yet');
    const F = drawing.addView('S1', { kind: 'base' });
    expectKernelError(() => drawing.addView('S1', { kind: 'base' }), 'InvalidInput', 'second base view');
    expectKernelError(() => drawing.addView('S9', { kind: 'base' }), 'InvalidInput', 'unknown sheet');
    expectKernelError(() => drawing.addView('S1', { kind: 'nonsense' }), 'InvalidInput', 'unknown kind');
    expectKernelError(() => drawing.setSheet('S1', { scale: [1, 3] }), 'InvalidInput', 'scale not in GOST 2.302');
    expectKernelError(() => drawing.setSheet('S1', { format: 'A4', orientation: 'landscape', multiplier: 2 }), 'InvalidInput', 'A4x2');
    expectKernelError(() => drawing.addDimension('S1', F, [9999]), 'InvalidInput', 'no such edge');
    expectKernelError(() => drawing.addDimension('S1', F, []), 'InvalidInput', 'no picks');
    const front = drawing.sheetPicture('S1').views[0];
    const line = front.edges.find((e) => e.type === 'line' && e.visible && e.edgeIndex !== null);
    expectKernelError(() => drawing.addDimension('S1', F, [line.index]), 'InvalidInput', 'one line is not a dimension');
    expectKernelError(() => drawing.addDimension('S1', F, [line.index, line.index]), 'InvalidInput', 'same edge twice');
    expectKernelError(() => drawing.removeAnnotation('S1', 'nope'), 'InvalidInput', 'unknown annotation');
    expectKernelError(() => drawing.removeSheet('S1'), 'InvalidInput', 'last sheet');
    const S2 = drawing.addSheet({ format: 'A3', orientation: 'landscape' });
    assert.equal(drawing.describe().sheets[1].titleShown.sheet, 2);
    assert.equal(drawing.describe().sheets[0].titleShown.sheets, 2);
    drawing.removeSheet(S2);
    expectKernelError(() => drawing.specification(), 'Unsupported', 'a part has no specification');
    expectKernelError(() => drawing.setVariable('nope', 1), 'InvalidInput', 'unknown variable');
    expectKernelError(() => drawing.exportSheet('S1', 'png'), 'InvalidInput', 'unknown export format');
    expectKernelError(() => kernel.createFromPart('{"format": "bendcore-part"'), 'ParseError', 'broken part JSON');
    expectKernelError(() => kernel.load('{}', partJson), 'ParseError', 'not a drawing');
    drawing.dispose();
    drawing.dispose();
    expectKernelError(() => drawing.describe(), 'Disposed', 'disposed');
  });

  // Format v3: the drawing file keeps the exploded view of its assembly. The shaft of the unit goes
  // 100 mm up, so the front view grows by exactly 100 mm of the model.
  test(
    'exploded assembly view is kept in the drawing file, follows undo and redo; a v2 file opens assembled',
    { skip: fs.existsSync(path.join(argument('assembly-module', path.join(moduleDir, '../wasm_assembly')), 'bendcore_assembly.mjs')) ? false : 'no assembly module (--assembly-module)' },
    async () => {
      const dir = argument('assembly-module', path.join(moduleDir, '../wasm_assembly'));
      const glue = await import(pathToFileURL(path.join(dir, 'bendcore_assembly.mjs')).href);
      const asmApi = await import(pathToFileURL(path.join(dir, 'bendcore_assembly_api.mjs')).href);
      const { buildShaftUnit } = await import(pathToFileURL(path.join(repo, 'tests/assembly-fixtures/shaft_unit.mjs')).href);
      const unit = JSON.parse(buildShaftUnit(await asmApi.loadAssembly(glue.default)));
      const shaft = unit.occurrences.find((o) => o.name.startsWith('Вал'));
      unit.explodedViews = [{ name: 'Up', steps: [{ occurrences: [shaft.id], direction: [0, 0, 1], distance: 100 }] }];
      const model = JSON.stringify(unit);
      const drawing = kernel.createFromAssembly(model, { path: 'shaft_unit.bcasm.json' });
      const height = (d, id) => {
        const v = view(d.sheetPicture('S1'), id);
        return (v.bounds.maxY - v.bounds.minY) / v.factor;
      };
      try {
        const V = drawing.addView('S1', { kind: 'base', standard: 'front' });
        const assembled = height(drawing, V);
        drawing.setAssemblyExplode({ view: 0 });
        assert.ok(Math.abs(height(drawing, V) - assembled - 100) < 0.05, `${assembled} -> ${height(drawing, V)}`);
        drawing.undo();
        assert.equal(drawing.describe().assemblyExplode, null);
        assert.ok(Math.abs(height(drawing, V) - assembled) < 0.05);
        drawing.redo();
        assert.deepEqual(drawing.describe().assemblyExplode, { name: 'Up', view: 0 });
        assert.ok(Math.abs(height(drawing, V) - assembled - 100) < 0.05);

        const file = JSON.parse(drawing.save());
        assert.ok(file.version >= 3);
        assert.deepEqual(file.settings.assemblyExplode, { name: 'Up', index: 0 });
        const loaded = kernel.load(JSON.stringify(file), model);
        try {
          assert.ok(Math.abs(height(loaded.drawing, V) - assembled - 100) < 0.05);
        } finally {
          (loaded.drawing).dispose();
        }
        delete file.settings.assemblyExplode;
        file.version = 2;
        const old = kernel.load(JSON.stringify(file), model);
        try {
          assert.ok(Math.abs(height(old.drawing, V) - assembled) < 0.05);
        } finally {
          (old.drawing).dispose();
        }
      } finally {
        drawing.dispose();
      }
    },
  );

  // C2a (format v6): outline images of the standard fasteners of an assembly, a view flag, off by default.
  test(
    'fasteners flag: outline images in place of the model lines, saved in the file (v6), undo and redo',
    { skip: fs.existsSync(path.join(argument('assembly-module', path.join(moduleDir, '../wasm_assembly')), 'bendcore_assembly.mjs')) ? false : 'no assembly module (--assembly-module)' },
    async () => {
      const dir = argument('assembly-module', path.join(moduleDir, '../wasm_assembly'));
      const glue = await import(pathToFileURL(path.join(dir, 'bendcore_assembly.mjs')).href);
      const asmApi = await import(pathToFileURL(path.join(dir, 'bendcore_assembly_api.mjs')).href);
      const { buildShaftUnit } = await import(pathToFileURL(path.join(repo, 'tests/assembly-fixtures/shaft_unit.mjs')).href);
      const model = buildShaftUnit(await asmApi.loadAssembly(glue.default));
      const drawing = kernel.createFromAssembly(model, { path: 'shaft_unit.bcasm.json' });
      try {
        const V = drawing.addView('S1', { kind: 'base', standard: 'front' });
        const descView = () => drawing.describe().sheets[0].views.find((v) => v.id === V);
        assert.equal(descView().fasteners, false, 'off by default');
        assert.equal(descView().springs, false);
        const before = view(drawing.sheetPicture('S1'), V).edges.length;
        drawing.setView('S1', V, { fasteners: true });
        assert.equal(descView().fasteners, true);
        const after = view(drawing.sheetPicture('S1'), V).edges.length;
        assert.ok(after < before, `the model lines of the fasteners are replaced: ${before} -> ${after}`);
        const file = JSON.parse(drawing.save());
        assert.ok(file.version >= 6, `file version ${file.version}`);
        assert.equal(file.sheets[0].views.find((v) => v.id === V).fasteners, true);
        const loaded = kernel.load(JSON.stringify(file), model);
        try {
          assert.equal(view(loaded.drawing.sheetPicture('S1'), V).edges.length, after);
        } finally {
          loaded.drawing.dispose();
        }
        // The flag in a file of version 5 is a diagnostic; a file from the future is an error.
        file.version = 5;
        expectKernelError(() => kernel.load(JSON.stringify(file), model), 'ParseError', 'the flag needs version 6');
        file.version = 99;
        expectKernelError(() => kernel.load(JSON.stringify(file), model), 'Unsupported', 'newer version');
        // addView reads the flags like setView.
        const V2 = drawing.addView('S1', { kind: 'projected', standard: 'top', fasteners: true, springs: true });
        const v2 = drawing.describe().sheets[0].views.find((v) => v.id === V2);
        assert.equal(v2.fasteners, true);
        assert.equal(v2.springs, true);
        drawing.undo();
        assert.equal(drawing.describe().sheets[0].views.find((v) => v.id === V2), undefined);
        drawing.undo();
        assert.equal(descView().fasteners, false);
        assert.equal(view(drawing.sheetPicture('S1'), V).edges.length, before);
        drawing.redo();
        assert.equal(view(drawing.sheetPicture('S1'), V).edges.length, after);
      } finally {
        drawing.dispose();
      }
    },
  );

  // Positions ГОСТ 2.109 on the drawing of the shaft unit (tests/assembly-fixtures/shaft_unit.mjs,
  // made with the assembly module): two parts and three kinds of standard items — five positions.
  const assemblyDir = argument('assembly-module', path.join(moduleDir, '../wasm_assembly'));
  const haveAssembly = fs.existsSync(path.join(assemblyDir, 'bendcore_assembly.mjs'));
  test(
    'positions: automatic by the specification, manual with a leader, both follow the specification',
    { skip: haveAssembly ? false : `no bendcore_assembly.mjs in ${assemblyDir} (--assembly-module)` },
    async () => {
      const glue = await import(pathToFileURL(path.join(assemblyDir, 'bendcore_assembly.mjs')).href);
      const asmApi = await import(pathToFileURL(path.join(assemblyDir, 'bendcore_assembly_api.mjs')).href);
      const { buildShaftUnit } = await import(pathToFileURL(path.join(repo, 'tests/assembly-fixtures/shaft_unit.mjs')).href);
      const unit = buildShaftUnit(await asmApi.loadAssembly(glue.default));
      const drawing = kernel.createFromAssembly(unit, { path: 'shaft_unit.bcasm.json' });
      try {
        // Specification by construction (ГОСТ 2.106: documentation, parts, standard items).
        const spec = drawing.specification();
        const items = spec.sections.flatMap((s) => s.items.filter((i) => i.position > 0).map((i) => [i.position, i.name, i.quantity]));
        assert.deepEqual(items, [
          [1, 'Втулка', 1],
          [2, 'Вал', 1],
          [3, 'Болт М10×40 ГОСТ 7798-70', 2],
          [4, 'Гайка М10 ГОСТ 5915-70', 2],
          [5, 'Шайба 10 ГОСТ 11371-78', 4],
        ]);
        const V = drawing.addView('S1', { kind: 'base', standard: 'front' });
        drawing.setView('S1', V, { autoBalloons: true });
        let sheet = drawing.describe().sheets[0];
        // Every position of the specification once, the number of its definition.
        assert.deepEqual(sheet.balloons.map((b) => Number(b.text)).sort(), [1, 2, 3, 4, 5]);
        assert.ok(sheet.balloons.every((b) => b.id === null));
        const numberOf = new Map(sheet.balloons.map((b) => [b.definition, b.text]));
        assert.equal(numberOf.size, 5);

        // Manual position on the top line of the shaft (the highest horizontal visible line of the
        // front view: the shaft is 60 tall, the bushing 20, bolt heads below 30).
        const v = view(drawing.sheetPicture('S1'), V);
        const top = extremeLine(v, isHorizontal, 1, Math.max);
        const shelf = [top.points[0][0] + 60, top.points[0][1] + 25];
        const P = drawing.addBalloon('S1', V, top.index, { at: shelf });
        sheet = drawing.describe().sheets[0];
        assert.equal(sheet.positions.length, 1);
        const p = sheet.positions[0];
        assert.equal(p.id, P);
        assert.equal(p.state, 'ok');
        assert.equal(p.text, '2', 'the shaft is position 2');
        assert.equal(p.text, numberOf.get(p.definition), 'the same number as the automatic position of that part');
        assert.deepEqual(p.shelf, shelf);
        // The leader point is on the picked line.
        assert.ok(Math.abs(p.target[1] - top.points[0][1]) < 1e-6);
        const [x0, x1] = [Math.min(top.points[0][0], top.points[1][0]), Math.max(top.points[0][0], top.points[1][0])];
        assert.ok(p.target[0] >= x0 - 1e-6 && p.target[0] <= x1 + 1e-6);
        // The automatic positions leave out the part that has a manual one.
        assert.deepEqual(sheet.balloons.filter((b) => b.id === null).map((b) => Number(b.text)).sort(), [1, 3, 4, 5]);
        assert.deepEqual(sheet.balloons.filter((b) => b.id === P).map((b) => b.text), ['2']);
        // The sheet shows the number on the shelf (the kernel's SVG).
        assert.ok(drawing.exportSheet('S1', 'svg').length > 0);

        // Shelf moved, then saved and loaded: the position and its number stay.
        drawing.setBalloon('S1', P, { at: [shelf[0] + 10, shelf[1]] });
        assert.deepEqual(drawing.describe().sheets[0].positions[0].shelf, [shelf[0] + 10, shelf[1]]);
        drawing.setBalloon('S1', P, { at: null });
        const def = drawing.describe().sheets[0].positions[0];
        assert.equal(def.at, null);
        assert.deepEqual(def.shelf, [def.target[0] + 12, def.target[1] + 8]);
        const loaded = kernel.load(drawing.save(), drawing.saveModel());
        try {
          const lp = loaded.drawing.describe().sheets[0].positions;
          assert.deepEqual(lp.map((x) => [x.id, x.text, x.state]), [[P, '2', 'ok']]);
        } finally {
          loaded.drawing.dispose();
        }

        // "Разнести позиции" (ГОСТ 2.109): the manual shelf joins the column of the automatic ones,
        // leaders do not cross; moving the shelf by hand takes the position out of the arrangement.
        const ar = drawing.arrangeBalloons('S1');
        assert.equal(ar.arranged, 1);
        assert.equal(drawing.describe().history.undoLabel, 'arrangeBalloons');
        assert.ok(ar.views.some((x) => x.view === V && x.crossings === 0), JSON.stringify(ar.views));
        const arranged = drawing.describe().sheets[0];
        assert.equal(arranged.positions[0].arranged, true);
        const xs = arranged.balloons.map((b) => b.at[0]);
        for (const x of xs) assert.ok(Math.abs(x - xs[0]) < 1e-9, 'one vertical line of shelves');
        const crosses = (a, b) => {
          const c = (o, p, q) => (p[0] - o[0]) * (q[1] - o[1]) - (p[1] - o[1]) * (q[0] - o[0]);
          return c(b.target, b.at, a.target) * c(b.target, b.at, a.at) < -1e-9 && c(a.target, a.at, b.target) * c(a.target, a.at, b.at) < -1e-9;
        };
        for (let i = 0; i < arranged.balloons.length; ++i)
          for (let j = i + 1; j < arranged.balloons.length; ++j) assert.ok(!crosses(arranged.balloons[i], arranged.balloons[j]), 'leaders cross');
        drawing.setView('S1', V, { balloonLine: 'left' });
        assert.equal(drawing.describe().sheets[0].views.find((x) => x.id === V).balloonLine, 'left');
        drawing.setView('S1', V, { balloonLine: 'auto' });
        expectKernelError(() => drawing.setView('S1', V, { balloonLine: 'middle' }), 'InvalidInput', 'balloon line');
        expectKernelError(() => drawing.arrangeBalloons('S9'), 'InvalidInput', 'S9');
        drawing.setBalloon('S1', P, { at: [shelf[0] + 10, shelf[1]] });
        assert.equal(drawing.describe().sheets[0].positions[0].arranged, false);

        // Errors: silhouette lines are not edges of a part; unknown ids.
        const silhouette = v.edges.find((e) => e.edgeIndex === null);
        if (silhouette) expectKernelError(() => drawing.addBalloon('S1', V, silhouette.index), 'InvalidInput', 'silhouette');
        expectKernelError(() => drawing.addBalloon('S1', V, 99999), 'InvalidInput', 'no such edge');
        expectKernelError(() => drawing.setBalloon('S1', 'nope', { at: null }), 'InvalidInput', 'unknown position');

        // Removed: the automatic position of the shaft comes back.
        drawing.removeAnnotation('S1', P);
        sheet = drawing.describe().sheets[0];
        assert.equal(sheet.positions.length, 0);
        assert.deepEqual(sheet.balloons.map((b) => Number(b.text)).sort(), [1, 2, 3, 4, 5]);
      } finally {
        drawing.dispose();
      }

      // A part drawing has no specification: no positions.
      const part = kernel.createFromPart(partJson, { properties: PROPS });
      try {
        const F = part.addView('S1', { kind: 'base' });
        const line = part.sheetPicture('S1').views[0].edges.find((e) => e.visible && e.edgeIndex !== null);
        expectKernelError(() => part.addBalloon('S1', F, line.index), 'InvalidInput', 'positions need an assembly');
      } finally {
        part.dispose();
      }
    },
  );
});

// Local section (ГОСТ 2.305), undo/redo of the drawing edits, chain and baseline dimensions,
// dragging of a dimension (docs/ui/DRAWING_UI.md). Geometry of the bracket: the hole Ø8 at x = 40
// goes through the plate z ∈ [0, 8]; in the front view its walls x = 36 and 44 are hidden lines.
describe('local section, undo/redo, chain and baseline, drag', () => {
  const toSheet = (v, p) => [v.anchor[0] + v.factor * p[0], v.anchor[1] + v.factor * p[1]];
  // Length (model mm) of visible / hidden vertical edges of the view at view x = x0.
  const verticalAt = (v, x0, visible) => {
    const xs = v.anchor[0] + v.factor * x0;
    let len = 0;
    for (const e of v.edges) {
      if (e.visible !== visible || !isVertical(e) || Math.abs(e.points[0][0] - xs) > 1e-4) continue;
      len += Math.abs(e.points[1][1] - e.points[0][1]) / v.factor;
    }
    return len;
  };

  test('local section around the hole; undo and redo restore the document', () => {
    const drawing = kernel.createFromPart(partJson, { properties: PROPS });
    try {
      const F = drawing.addView('S1', { kind: 'base', standard: 'front' });
      drawing.addView('S1', { kind: 'projected', standard: 'top' });
      let v = view(drawing.sheetPicture('S1'), F);
      assert.ok(verticalAt(v, 36, false) > 7.9, 'hole wall hidden before the section');
      assert.equal(verticalAt(v, 36, true), 0);
      const before = drawing.save();
      const h0 = drawing.describe().history;
      assert.equal(h0.canUndo, true);
      assert.equal(h0.undoDepth, 2);

      // Region x ∈ [33, 47], z ∈ [1, 7]; depth 15 = half the width Wd: the plane y = 0 through the axis.
      const region = [[33, 1], [47, 1], [47, 7], [33, 7]].map((p) => toSheet(v, p));
      const r = drawing.addLocalSection('S1', F, { points: region, depth: P.Wd / 2 });
      assert.equal(r.index, 0);
      v = view(drawing.sheetPicture('S1'), F);
      // Inside the region the walls of the hole are visible (behind the plane), outside — hidden.
      assert.ok(Math.abs(verticalAt(v, 36, true) - 6) < 1e-3, `visible wall ${verticalAt(v, 36, true)}`);
      assert.ok(Math.abs(verticalAt(v, 44, true) - 6) < 1e-3);
      const desc = drawing.describe();
      const ls = desc.sheets[0].views.find((x) => x.id === F).localSections;
      assert.equal(ls.length, 1);
      assert.ok(Math.abs(ls[0].points[0][0] - 33) < 1e-9 && Math.abs(ls[0].points[0][1] - 1) < 1e-9, 'view coordinates');
      assert.equal(ls[0].depth, 15);
      assert.equal(desc.history.undoLabel, 'addLocalSection');
      // DXF: hatching of the section figure.
      const pairs = dxfPairs(new TextDecoder().decode(drawing.exportSheet('S1', 'dxf')));
      assert.ok(pairs.some(([c, val]) => c === 8 && val === 'HATCH'), 'hatch lines');
      const after = drawing.save();
      assert.notEqual(after, before);

      // Undo: the document is the one before the edit; redo: after it.
      const u = drawing.undo();
      assert.equal(u.label, 'addLocalSection');
      assert.equal(drawing.save(), before);
      assert.equal(verticalAt(view(drawing.sheetPicture('S1'), F), 36, true), 0);
      assert.equal(drawing.describe().history.canRedo, true);
      drawing.redo();
      assert.equal(drawing.save(), after);
      // Three undos: back to the empty sheet; nothing more to undo.
      drawing.undo();
      drawing.undo();
      drawing.undo();
      assert.equal(drawing.describe().sheets[0].views.length, 0);
      expectKernelError(() => drawing.undo(), 'InvalidInput', 'nothing to undo');
      drawing.redo();
      drawing.redo();
      drawing.redo();
      assert.equal(drawing.save(), after);
      // A failed edit is not recorded; a new edit clears redo.
      const depth = drawing.describe().history.undoDepth;
      expectKernelError(() => drawing.addLocalSection('S1', F, { points: region, depth: 0 }), 'InvalidInput', 'depth 0');
      expectKernelError(
        () => drawing.addLocalSection('S1', F, { points: [region[0], region[2], region[1], region[3]], depth: 5 }),
        'InvalidInput',
        'self-intersecting outline',
      );
      assert.equal(drawing.describe().history.undoDepth, depth);
      drawing.undo();
      assert.equal(drawing.describe().history.canRedo, true);
      drawing.setSheet('S1', { technicalRequirements: ['Острые кромки притупить.'] });
      assert.equal(drawing.describe().history.canRedo, false);
      expectKernelError(() => drawing.removeLocalSection('S1', F, 0), 'InvalidInput', 'no local section after undo');
    } finally {
      drawing.dispose();
    }
  });

  test('chain and baseline dimensions; a dragged dimension follows the pointer', () => {
    const drawing = kernel.createFromPart(partJson, { properties: PROPS });
    try {
      const F = drawing.addView('S1', { kind: 'base', standard: 'front' });
      const v = view(drawing.sheetPicture('S1'), F);
      // Vertical lines x = 0 (back of the wall), x = T (inner face of the wall), x = A (end of the plate).
      const left = extremeLine(v, isVertical, 0, Math.min);
      const right = extremeLine(v, isVertical, 0, Math.max);
      const xT = v.anchor[0] + v.factor * P.T;
      const inner = v.edges.find((e) => e.visible && e.edgeIndex !== null && isVertical(e) && Math.abs(e.points[0][0] - xT) < 1e-6);
      assert.ok(inner, 'inner wall line');
      const chain = drawing.addDimensionGroup('S1', F, [left.index, inner.index, right.index], { mode: 'chain' });
      assert.equal(chain.length, 2);
      const values = (ids) => ids.map((id) => dimensionById(drawing, 'S1', id).value).sort((a, b) => a - b);
      assert.deepEqual(values(chain).map((x) => Math.round(x * 1e6) / 1e6), [P.T, P.A - P.T]);
      // Chain: one dimension line (same label height).
      const y0 = chain.map((id) => dimensionById(drawing, 'S1', id).labelPosition[1]);
      assert.ok(Math.abs(y0[0] - y0[1]) < 1e-6, 'chain on one line');
      const base = drawing.addDimensionGroup('S1', F, [left.index, inner.index, right.index], { mode: 'baseline', spacing: 8 });
      expectKernelError(() => drawing.addDimensionGroup('S1', F, [left.index, inner.index], { mode: 'baseline', spacing: 5 }), 'InvalidInput', 'step below 7 mm (ГОСТ 2.307)');
      assert.deepEqual(values(base).map((x) => Math.round(x * 1e6) / 1e6), [P.T, P.A]);
      const yb = base.map((id) => dimensionById(drawing, 'S1', id).labelPosition[1]);
      assert.ok(Math.abs(Math.abs(yb[0] - yb[1]) - 8) < 1e-6, `baseline spacing ${yb}`);
      expectKernelError(() => drawing.addDimensionGroup('S1', F, [left.index], { mode: 'chain' }), 'InvalidInput', 'one pick');

      // Drag: the text lands at the pointer; the value does not change; undo puts it back.
      const id = chain[0];
      const d0 = dimensionById(drawing, 'S1', id);
      const target = [d0.labelPosition[0] + 6, d0.labelPosition[1] + 9];
      drawing.moveDimension('S1', id, target[0], target[1]);
      const d1 = dimensionById(drawing, 'S1', id);
      assert.ok(Math.hypot(d1.labelPosition[0] - target[0], d1.labelPosition[1] - target[1]) < 1e-6, `label ${d1.labelPosition}`);
      assert.equal(d1.value, d0.value);
      // The other link of the chain moved with it: one dimension line, one group (ГОСТ 2.307).
      const other = dimensionById(drawing, 'S1', chain[1]);
      assert.ok(Math.abs(other.dimensionLine[0][1] - d1.dimensionLine[0][1]) < 1e-9, 'chain stays on one line');
      assert.equal(other.group, d1.group);
      assert.equal(d1.groupMode, 'chain');
      assert.equal(drawing.describe().history.undoLabel, 'moveDimension');
      drawing.undo();
      const d2 = dimensionById(drawing, 'S1', id);
      assert.ok(Math.hypot(d2.labelPosition[0] - d0.labelPosition[0], d2.labelPosition[1] - d0.labelPosition[1]) < 1e-9);
      expectKernelError(() => drawing.moveDimension('S1', 'nope', 1, 1), 'InvalidInput', 'unknown dimension');

      // Arrangement of the view's dimensions (ГОСТ 2.307): values stay, texts do not overlap, the
      // baseline group keeps 7 mm or more between its lines; arranging again changes nothing.
      const all = drawing.describe().sheets[0].dimensions.filter((d) => d.view === F);
      const arranged = drawing.arrangeDimensions('S1', F);
      assert.ok(arranged.arranged >= 1, JSON.stringify(arranged));
      assert.equal(arranged.collisions, 0);
      assert.equal(drawing.describe().history.undoLabel, 'arrangeDimensions');
      const after = drawing.describe().sheets[0].dimensions.filter((d) => d.view === F);
      assert.deepEqual(after.map((d) => d.value), all.map((d) => d.value));
      const fb = view(drawing.sheetPicture('S1'), F).bounds;
      for (const d of after) {
        const [x, y] = d.labelPosition;
        assert.ok(Math.max(fb.minX - x, x - fb.maxX, fb.minY - y, y - fb.maxY) > 4, `${d.id} text outside the view`);
      }
      drawing.arrangeDimensions('S1', F);
      assert.deepEqual(drawing.describe().sheets[0].dimensions.filter((d) => d.view === F).map((d) => d.offset), after.map((d) => d.offset));
      expectKernelError(() => drawing.arrangeDimensions('S1', 'nope'), 'InvalidInput', 'nope');
    } finally {
      drawing.dispose();
    }
  });
});

// Thread dimension (ГОСТ 2.311) from the API the editor uses: the block with M10×1,25LH
// (tests/wasm/fixtures/threaded_block.part.json, make_threaded_block_part.mjs).
describe('thread dimension', () => {
  test('nearest thread to the click, tolerance class, undo', () => {
    const json = fs.readFileSync(path.join(here, 'fixtures/threaded_block.part.json'), 'utf8');
    const drawing = kernel.createFromPart(json, { properties: PROPS });
    try {
      const F = drawing.addView('S1', { kind: 'base', standard: 'front' });
      const v = view(drawing.sheetPicture('S1'), F);
      // Front view (x, z): the thread at x = 20 from the top z = 20 down to z = 8.
      const at = [v.anchor[0] + v.factor * 25, v.anchor[1] + v.factor * 15];
      const r = drawing.addThreadNote('S1', F, { at, toleranceField: '6H' });
      assert.equal(r.thread, 'M10×1,25LH');
      let note = drawing.describe().sheets[0].threadNotes.find((n) => n.id === r.id);
      assert.equal(note.state, 'ok');
      assert.equal(note.text, 'M10×1,25LH-6H');
      assert.ok(drawing.sheetPicture('S1').svg.includes('M10×1,25LH-6H'));
      drawing.setThreadNote('S1', r.id, { toleranceField: '7H' });
      note = drawing.describe().sheets[0].threadNotes[0];
      assert.equal(note.text, 'M10×1,25LH-7H');
      expectKernelError(() => drawing.setThreadNote('S1', r.id, { toleranceField: '6 H' }), 'InvalidInput', 'bad class');
      drawing.undo();
      assert.equal(drawing.describe().sheets[0].threadNotes[0].text, 'M10×1,25LH-6H');
      drawing.removeAnnotation('S1', r.id);
      assert.equal(drawing.describe().sheets[0].threadNotes.length, 0);
      // The isometric shows the thread as an ellipse but takes no thread dimension (GOST 2.317).
      const I = drawing.addView('S1', { kind: 'axonometric', axonometry: 'isometric' });
      expectKernelError(() => drawing.addThreadNote('S1', I, { at }), 'InvalidInput', 'no thread on the view');
    } finally {
      drawing.dispose();
    }
  });

  test('ISO 7200 sheet style, third-angle projection and an auxiliary view with an arrow', () => {
    const drawing = kernel.createFromPart(partJson, { properties: PROPS });
    try {
      const F = drawing.addView('S1', { kind: 'base', standard: 'front' });
      const T = drawing.addView('S1', { kind: 'projected', standard: 'top' });
      const L = drawing.addView('S1', { kind: 'projected', standard: 'left' });
      const at = (id) => centre(drawing.describe().sheets[0].views.find((x) => x.id === id).bounds);
      // First angle (GOST 2.305): top view below the front view, left view right of it.
      assert.equal(drawing.describe().projection, 'firstAngle');
      assert.ok(at(T)[1] < at(F)[1] && at(L)[0] > at(F)[0]);
      const topWidth = view(drawing.sheetPicture('S1'), T).bounds.maxX - view(drawing.sheetPicture('S1'), T).bounds.minX;
      // Third angle (ISO 128-30, method A): top above, left on the left; the images stay the same.
      const r = drawing.setSettings({ projection: 'thirdAngle' });
      assert.ok(r.warnings.some((w) => w.includes('third-angle')), 'ESKD sheet: warning');
      assert.equal(drawing.describe().projection, 'thirdAngle');
      assert.ok(at(T)[1] > at(F)[1], 'top view above the front view');
      assert.ok(at(L)[0] < at(F)[0], 'left view left of the front view');
      assert.ok(Math.abs(at(T)[0] - at(F)[0]) < EPS);
      const tv = view(drawing.sheetPicture('S1'), T);
      assert.ok(Math.abs(tv.bounds.maxX - tv.bounds.minX - topWidth) < EPS);
      assert.ok(Math.abs(tv.frame.toward[2] - 1) < EPS, 'still the view from above');
      // ISO sheet: ISO 5457 frame, ISO 7200 title block with the third-angle symbol.
      drawing.setSettings({ sheetStyle: 'iso7200' });
      drawing.setSheet('S1', { title: { revision: 'B', issueDate: '2026-11-21', language: 'en', department: 'KB-3' } });
      const desc = drawing.describe();
      assert.equal(desc.sheetStyle, 'iso7200');
      const iso = desc.sheets[0].isoTitleShown;
      assert.equal(iso.identification, PROPS.designation);
      assert.equal(iso.title, PROPS.name);
      assert.equal(iso.documentType, 'Detail drawing');
      assert.equal(iso.projectionSymbol, 'thirdAngle');
      assert.equal(desc.sheets[0].title.revision, 'B');
      const pairs = dxfPairs(new TextDecoder().decode(drawing.exportSheet('S1', 'dxf')));
      const texts = pairs.filter(([c]) => c === 1).map(([, v]) => v.replace(/\\U\+([0-9A-F]{4})/g, (_, h) => String.fromCharCode(parseInt(h, 16))));
      for (const want of ['Legal owner', 'Identification number', 'Date of issue', '2026-11-21', 'KB-3', '1/1', PROPS.designation])
        assert.ok(texts.includes(want), `DXF text ${want}`);
      assert.ok(!texts.includes('Разраб.'), 'no GOST 2.104 title block');
      // Symbol circles (h = 2.5: radii 1.25 and 2.5) left of the cone (third angle): x = 20 + 7.5 − 3.75.
      const circles = [];
      for (let i = 0; i < pairs.length; ++i) if (pairs[i][0] === 0 && pairs[i][1] === 'CIRCLE') {
        const get = (code) => { for (let j = i + 1; j < pairs.length && pairs[j][0] !== 0; ++j) if (pairs[j][0] === code) return Number(pairs[j][1]); return NaN; };
        circles.push([get(10), get(20), get(40)]);
      }
      const symbol = circles.filter(([x, y]) => y > 10 && y < 46 && x > 230);
      assert.deepEqual(symbol.map((c) => c[2]).sort(), [1.25, 2.5]);
      for (const [x] of symbol) assert.ok(Math.abs(x - (230 + 7.5 - 3.75)) < 1e-6, `circle x ${x}`);

      // Auxiliary view: arrow at −45° on the front view (sight right-down), letter А, label А.
      const A = drawing.addView('S1', { kind: 'auxiliary', parent: F, arrowAngle: -45 });
      let av = drawing.describe().sheets[0].views.find((x) => x.id === A);
      assert.equal(av.kind, 'auxiliary');
      assert.equal(av.letter, 'А');
      assert.equal(av.label, 'А');
      assert.equal(av.rotationDeg, 0);
      const k = Math.SQRT1_2;
      assert.ok(Math.abs(av.arrow.direction[0] - k) < EPS && Math.abs(av.arrow.direction[1] + k) < EPS);
      const fb = drawing.describe().sheets[0].views.find((x) => x.id === F).bounds;
      assert.ok(av.arrow.tip[0] < fb.minX || av.arrow.tip[1] > fb.maxY, 'arrow outside the front view, upper left');
      const pf = view(drawing.sheetPicture('S1'), A).frame;
      assert.ok(Math.abs(pf.toward[0] + k) < EPS && Math.abs(pf.toward[2] - k) < EPS, 'sight (1, 0, −1)/√2');
      // Rotated: the front view's up is up on the sheet; −45°; undo restores.
      drawing.setView('S1', A, { rotated: true });
      av = drawing.describe().sheets[0].views.find((x) => x.id === A);
      assert.equal(av.rotated, true);
      assert.ok(Math.abs(av.rotationDeg + 45) < 1e-9);
      assert.ok(Math.abs(view(drawing.sheetPicture('S1'), A).frame.up[2] - k) < EPS);
      drawing.undo();
      assert.equal(drawing.describe().sheets[0].views.find((x) => x.id === A).rotationDeg, 0);
      expectKernelError(() => drawing.setView('S1', F, { rotated: true }), 'InvalidInput', 'only an auxiliary view');
      expectKernelError(() => drawing.addView('S1', { kind: 'auxiliary', parent: F }), 'InvalidInput', 'no direction');
      expectKernelError(() => drawing.setSettings({ projection: 'third' }), 'InvalidInput', 'unknown method');
      // Saved and loaded with the model: style, method, rotation flag.
      const back = kernel.load(drawing.save(), drawing.saveModel());
      try {
        const d2 = back.drawing.describe();
        assert.equal(d2.sheetStyle, 'iso7200');
        assert.equal(d2.projection, 'thirdAngle');
        assert.equal(d2.sheets[0].views.find((x) => x.id === A).kind, 'auxiliary');
      } finally {
        back.drawing.dispose();
      }
    } finally {
      drawing.dispose();
    }
  });
});

// Group drawing of GOST 2.113 (docs/drawing/DRAWING_DOCUMENT.md, "Групповой чертёж"): the bracket
// with a configuration table — base РД.10.001 (A = 60, d = 8), -01 (A = 80, d = 10), -02 (A = 60,
// without the hole). Letters stand exactly at the dimensions that differ; the table of
// configurations holds the values of the part table; a changed cell → updated table.
function bracketWithConfigurations() {
  const doc = JSON.parse(partJson);
  doc.version = 4;
  doc.configurations = {
    columns: [{ kind: 'variable', target: 'A' }, { kind: 'variable', target: 'd' }, { kind: 'suppression', target: 'MountHole' }],
    rows: [
      { designation: 'РД.10.001', name: 'Кронштейн', cells: ['60', '8', '0'] },
      { designation: '-01', name: 'Кронштейн', cells: ['80', '10', '0'] },
      { designation: '-02', name: 'Кронштейн', cells: ['60', '8', '1'] },
    ],
    active: 'РД.10.001',
  };
  return JSON.stringify(doc);
}

describe('group drawing (GOST 2.113)', () => {
  test('letters at the differing dimensions, table of configurations, cell change, DXF', () => {
    const drawing = kernel.createFromPart(bracketWithConfigurations(), { properties: PROPS, path: 'bracket.part.json' });
    try {
      assert.equal(drawing.describe().group.configurations, 3);
      assert.equal(drawing.configurations().rows[1].fullDesignation, 'РД.10.001-01');
      const F = drawing.addView('S1', { kind: 'base', standard: 'front' });
      const T = drawing.addView('S1', { kind: 'projected', standard: 'top' });
      const pic = drawing.sheetPicture('S1');
      const front = view(pic, F);
      const dA = drawing.addDimension('S1', F, [extremeLine(front, isVertical, 0, Math.min).index, extremeLine(front, isVertical, 0, Math.max).index]);
      const dB = drawing.addDimension('S1', F, [extremeLine(front, isHorizontal, 1, Math.min).index, extremeLine(front, isHorizontal, 1, Math.max).index]);
      const dd = drawing.addDimension('S1', T, [view(pic, T).edges.find((e) => e.type === 'circle' && e.visible).index]);

      drawing.setSettings({ group: { enabled: true } });
      const desc = drawing.describe();
      assert.equal(desc.group.enabled, true);
      const table = desc.group.table;
      assert.ok(table, 'table of configurations');
      assert.deepEqual(table.dimensions.map((x) => x.id).sort(), [dA, dd].sort(), 'letters only at A and d');
      assert.equal(dimensionById(drawing, 'S1', dA).text, table.dimensions.find((x) => x.id === dA).letter);
      assert.equal(dimensionById(drawing, 'S1', dB).text, '50');
      assert.ok(dimensionById(drawing, 'S1', dd).text.startsWith('⌀'));
      const col = (key) => table.columns.findIndex((c) => c.key === key);
      assert.deepEqual(table.rows.map((r) => r[col(`dim:S1/${dA}`)]), ['60', '80', '60']);
      assert.deepEqual(table.rows.map((r) => r[col(`dim:S1/${dd}`)]), ['8', '10', '–']);
      assert.deepEqual(table.rows.map((r) => r[col('suppress:MountHole')]), ['есть', 'есть', 'нет']);
      assert.deepEqual(table.rows.map((r) => r[0]), ['РД.10.001', 'РД.10.001-01', 'РД.10.001-02']);
      assert.equal(desc.sheets[0].titleShown.designation, 'РД.10.001');

      // Header edited by the user; the cell of the part table changes → update → new value.
      drawing.setSettings({ group: { headers: { 'suppress:MountHole': 'Отверстие' } } });
      assert.equal(drawing.describe().group.table.columns[col('suppress:MountHole')].header, 'Отверстие');
      const st = drawing.setConfigurationCell(1, 0, '90');
      assert.equal(st.modelChanged, true, 'a changed configuration is a changed model of the group drawing');
      drawing.updateFromModel();
      assert.deepEqual(drawing.describe().group.table.rows.map((r) => r[col(`dim:S1/${dA}`)]), ['60', '90', '60']);

      // DXF of the sheet: letters and the table texts.
      const texts = dxfTexts(dxfPairs(new TextDecoder().decode(drawing.exportSheet('S1', 'dxf'))));
      for (const want of ['РД.10.001-01', 'РД.10.001-02', 'Отверстие', 'нет', '90', 'Обозначение'])
        assert.ok(texts.includes(want), `DXF text ${want}`);
      // Saved and loaded: the group setting survives; off again — numbers, undo — back on.
      const back = kernel.load(drawing.save(), drawing.saveModel());
      try {
        assert.equal(back.drawing.describe().group.enabled, true);
        assert.ok(back.drawing.describe().group.table);
      } finally {
        back.drawing.dispose();
      }
      drawing.setSettings({ group: { enabled: false } });
      assert.equal(dimensionById(drawing, 'S1', dA).text, '60');
      assert.equal(drawing.describe().group.table, null);
      drawing.undo();
      assert.equal(drawing.describe().group.enabled, true);
      expectKernelError(() => drawing.setConfigurationCell(7, 0, '1'), 'InvalidInput', 'no such row');
    } finally {
      drawing.dispose();
    }
  });
});

// Reference dimensions from the measurements saved in the part (tests/wasm/fixtures/
// measured_block.part.json, written by make_measured_block_part.mjs: block 60 × 40 × 20; width 60,
// height 20, depth 40 between faces, angle 90° between the faces x = 60 and z = 20, top area 2400).
describe('reference dimension from a saved measurement (GOST 2.307 «*», ISO 129-1 parentheses)', () => {
  const measuredJson = fs.readFileSync(path.join(here, 'fixtures/measured_block.part.json'), 'utf8');
  test('values from the view = the measurements, refusals with the reason, DXF/SVG/PDF, undo, save', () => {
    const drawing = kernel.createFromPart(measuredJson, { properties: PROPS, path: 'measured_block.part.json' });
    try {
      const F = drawing.addView('S1', { kind: 'base', standard: 'front' });
      const T = drawing.addView('S1', { kind: 'projected', standard: 'top' });
      const ms = drawing.describe().measurements;
      assert.deepEqual(ms.map((m) => [m.label, m.type, m.value]), [
        ['Ширина', 'distance', 60], ['Высота', 'distance', 20], ['Глубина', 'distance', 40], ['Угол', 'angle', 90], ['Площадь', 'area', 2400],
      ]);
      assert.ok(ms.every((m) => !m.dangling && m.reason === ''));
      const id = (label) => ms.find((m) => m.label === label).id;
      const w = drawing.addReferenceDimension('S1', F, id('Ширина'));
      const h = drawing.addReferenceDimension('S1', F, id('Высота'));
      const a = drawing.addReferenceDimension('S1', F, id('Угол'));
      const d = drawing.addReferenceDimension('S1', T, id('Глубина'));
      const ratio = drawing.describe().sheets[0].computedScale.ratio;
      const scale = ratio[0] / ratio[1];
      for (const [dim, value, text, type] of [[w, 60, '60*', 'horizontal'], [h, 20, '20*', 'vertical'], [a, 90, '90°*', 'angle'], [d, 40, '40*', 'vertical']]) {
        const info = dimensionById(drawing, 'S1', dim);
        assert.equal(info.state, 'ok', `${dim}: ${info.reason}`);
        assert.ok(Math.abs(info.value - value) < 1e-9, `${dim} value ${info.value}`);
        assert.equal(info.text, text);
        assert.equal(info.type, type);
        assert.equal(info.reference, true);
        assert.equal(info.tolerance, null);
        if (type !== 'angle') {
          // The dimension line between the extension lines: the value times the sheet scale.
          const [p, q] = info.dimensionLine;
          const len = Math.hypot(q[0] - p[0], q[1] - p[1]);
          assert.ok(Math.abs(len - value * scale) < 1e-6, `${dim} line ${len} vs ${value * scale}`);
        }
      }
      assert.equal(dimensionById(drawing, 'S1', w).measurement, id('Ширина'));
      assert.deepEqual(drawing.describe().sheets[0].technicalRequirements, ['* Размеры для справок.']);
      // Not projectable on the front view: depth along the line of sight, an area — Unsupported, nothing added.
      const before = drawing.describe().sheets[0].dimensions.length;
      assert.throws(() => drawing.addReferenceDimension('S1', F, id('Глубина')),
        (e) => e instanceof api.KernelError && e.code === 'Unsupported' && e.detail.includes('not parallel to the view plane'));
      assert.throws(() => drawing.addReferenceDimension('S1', F, id('Площадь')),
        (e) => e instanceof api.KernelError && e.code === 'Unsupported' && e.detail.includes('an area is not a dimension'));
      expectKernelError(() => drawing.addReferenceDimension('S1', F, 'Measure999'), 'InvalidInput', 'unknown measurement');
      assert.equal(drawing.describe().sheets[0].dimensions.length, before);

      // Export: the texts with «*».
      const texts = dxfTexts(dxfPairs(new TextDecoder().decode(drawing.exportSheet('S1', 'dxf'))));
      for (const want of ['60*', '20*', '40*', '90°*']) assert.ok(texts.includes(want), `DXF text ${want}`);
      assert.ok(texts.some((t) => t.includes('Размеры для справок')), 'DXF: technical requirement');
      const svg = new TextDecoder().decode(drawing.exportSheet('S1', 'svg'));
      assert.ok(svg.includes('data-text="60*"'), 'SVG text 60*');
      const pdf = drawing.exportSheet('S1', 'pdf');
      assert.equal(new TextDecoder().decode(pdf.slice(0, 5)), '%PDF-');

      // ISO 7200 sheet style: the same dimensions in parentheses; undo — back to «*».
      drawing.setSettings({ sheetStyle: 'iso7200' });
      assert.equal(dimensionById(drawing, 'S1', w).text, '(60)');
      assert.equal(dimensionById(drawing, 'S1', a).text, '(90°)');
      drawing.undo();
      assert.equal(dimensionById(drawing, 'S1', w).text, '60*');
      drawing.undo();  // the last reference dimension is removed
      assert.equal(drawing.describe().sheets[0].dimensions.some((x) => x.id === d), false);
      drawing.redo();
      assert.equal(dimensionById(drawing, 'S1', d).text, '40*');

      // Saved and loaded: the flag and the source measurement survive.
      const back = kernel.load(drawing.save(), drawing.saveModel());
      try {
        const again = dimensionById(back.drawing, 'S1', w);
        assert.equal(again.reference, true);
        assert.equal(again.text, '60*');
        assert.equal(again.measurement, id('Ширина'));
        assert.equal(back.drawing.describe().measurements.length, 5);
      } finally {
        back.drawing.dispose();
      }
    } finally {
      drawing.dispose();
    }
  });
});

// DXF underlay of a sheet (docs/drawing/DXF_IMPORT.md, "Подложка листа чертежа"): the ezdxf file
// tests/dxf/sketch/plate_inch.dxf (inches; CONTOUR 4 x 2 in of separate lines, HOLES circle
// r 0.25 in at (1, 1), DIMS line and text, FROZEN frozen layer, a line in paper space).
describe('DXF underlay', () => {
  // DXF entities of a layer: {type, groups: Map code -> [values]}.
  const entitiesOn = (pairs, layer) => {
    const out = [];
    let cur = null;
    for (const [c, v] of pairs) {
      if (c === 0) {
        if (cur && cur.groups.get(8)?.[0] === layer) out.push(cur);
        cur = { type: v, groups: new Map() };
      } else if (cur) {
        if (!cur.groups.has(c)) cur.groups.set(c, []);
        cur.groups.get(c).push(v);
      }
    }
    return out;
  };
  const num = (e, c) => Number(e.groups.get(c)[0]);
  const IN = 25.4;
  const dxfBytes = () => new Uint8Array(fs.readFileSync(path.join(repo, 'tests/dxf/sketch/plate_inch.dxf')));
  const near = (a, b, tol = 1e-6) => Math.abs(a - b) < tol;
  const sheetDxf = (drawing) => dxfPairs(new TextDecoder().decode(drawing.exportSheet('S1', 'dxf')));

  test('import, placement in the exported DXF, move and scale, undo, save and load', () => {
    const drawing = kernel.createFromPart(partJson, { properties: PROPS });
    try {
      drawing.addView('S1', { kind: 'base', standard: 'front' });
      const r = drawing.addUnderlay('S1', dxfBytes(), { source: 'plate_inch.dxf', position: [100, 60] });
      assert.equal(r.id, 'U1');
      assert.deepEqual(r.counts, { CIRCLE: 1, LINE: 5, TEXT: 1 });
      assert.equal(r.skipped['layer off'], 1);
      assert.equal(r.skipped['paper space'], 1);
      assert.deepEqual(r.dxfWarnings, []);
      const u = drawing.describe().sheets[0].underlays[0];
      assert.equal(u.source, 'plate_inch.dxf');
      assert.equal(u.entities, 7);
      // Bounds: the contour from x = 0, the DIMS line at y = -0.5 in.
      assert.ok(near(u.bounds.min[0], 100) && near(u.bounds.min[1], 60 - 0.5 * IN), JSON.stringify(u.bounds));

      let ents = entitiesOn(sheetDxf(drawing), 'UNDERLAY');
      const lines = ents.filter((e) => e.type === 'LINE');
      // The bottom side of the contour (0, 0)–(4, 0) in.
      assert.ok(
        lines.some((e) => near(num(e, 10), 100) && near(num(e, 20), 60) && near(num(e, 11), 100 + 4 * IN) && near(num(e, 21), 60)),
        'contour line',
      );
      const circle = ents.find((e) => e.type === 'CIRCLE');
      assert.ok(circle && near(num(circle, 10), 100 + IN) && near(num(circle, 20), 60 + IN) && near(num(circle, 40), 0.25 * IN), 'hole');

      // Scale 1:2 about the DXF origin at the same sheet point.
      drawing.setUnderlay('S1', 'U1', { scale: 0.5 });
      ents = entitiesOn(sheetDxf(drawing), 'UNDERLAY');
      const c2 = ents.find((e) => e.type === 'CIRCLE');
      assert.ok(near(num(c2, 10), 100 + 0.5 * IN) && near(num(c2, 40), 0.125 * IN), 'scaled hole');
      assert.equal(drawing.describe().history.undoLabel, 'setUnderlay');
      assert.ok(drawing.save().includes('"underlays"'));

      // Undo restores scale 1; remove; undo brings the underlay back.
      drawing.undo();
      assert.equal(drawing.describe().sheets[0].underlays[0].scale, 1);
      drawing.removeUnderlay('S1', 'U1');
      assert.equal(drawing.describe().sheets[0].underlays.length, 0);
      assert.equal(entitiesOn(sheetDxf(drawing), 'UNDERLAY').length, 0);
      drawing.undo();
      assert.equal(drawing.describe().sheets[0].underlays.length, 1);

      // Without a position the underlay is centred in the frame of the sheet.
      const r2 = drawing.addUnderlay('S1', dxfBytes(), { layers: ['CONTOUR'] });
      assert.equal(r2.id, 'U2');
      const b = r2.underlay.bounds;
      const sheet = drawing.describe().sheets[0];
      assert.ok(near((b.min[0] + b.max[0]) / 2, (20 + sheet.width - 5) / 2) && near((b.min[1] + b.max[1]) / 2, sheet.height / 2), JSON.stringify(b));

      // Errors: a duplicate id, not a DXF, nothing to take, unknown underlay, bad scale; nothing is recorded.
      const depth = drawing.describe().history.undoDepth;
      expectKernelError(() => drawing.addUnderlay('S1', dxfBytes(), { id: 'U1' }), 'InvalidInput', 'duplicate id');
      expectKernelError(() => drawing.addUnderlay('S1', new TextEncoder().encode('not a dxf'), {}), 'ParseError', 'not a DXF');
      expectKernelError(() => drawing.addUnderlay('S1', dxfBytes(), { layers: ['NONE'] }), 'InvalidInput', 'nothing to take');
      expectKernelError(() => drawing.setUnderlay('S1', 'U9', { scale: 2 }), 'InvalidInput', 'unknown underlay');
      expectKernelError(() => drawing.setUnderlay('S1', 'U1', { scale: 0 }), 'InvalidInput', 'scale 0');
      assert.equal(drawing.describe().history.undoDepth, depth);

      // The saved drawing keeps the underlays.
      const { drawing: copy } = kernel.load(drawing.save(), partJson);
      try {
        assert.deepEqual(copy.describe().sheets[0].underlays, drawing.describe().sheets[0].underlays);
      } finally {
        copy.dispose();
      }
    } finally {
      drawing.dispose();
    }
  });
});

// Undo and redo cover the model: a parameter change, an update by the model and the drawing edits
// are steps of one history (docs/ui/DRAWING_UI.md, «Отмена и модель»). The bracket's length A is
// the width of the front view: the expected widths are the typed values 60 and 80 (times the view
// factor), not values read from the update report.
describe('undo and redo with the model', () => {
  const widthOf = (drawing, id) => {
    const v = view(drawing.sheetPicture('S1'), id);
    return (v.bounds.maxX - v.bounds.minX) / v.factor;
  };
  const variableA = (drawing) => drawing.variables().find((v) => v.name === 'A');

  test('setVariable and updateFromModel are undone and redone in order with the drawing edits', () => {
    const drawing = kernel.createFromPart(partJson, { properties: PROPS });
    try {
      const F = drawing.addView('S1', { kind: 'base', standard: 'front' });
      assert.ok(Math.abs(widthOf(drawing, F) - P.A) < 1e-6, `front view is A wide: ${widthOf(drawing, F)}`);
      const savedDrawing = drawing.save();
      const savedModel = drawing.saveModel();
      const depth0 = drawing.describe().history.undoDepth;

      drawing.setVariable('A', 80);
      let h = drawing.describe().history;
      assert.equal(h.undoDepth, depth0 + 1);
      assert.equal(h.undoLabel, 'setVariable');
      // The drawing is not updated by a variable.
      assert.ok(Math.abs(widthOf(drawing, F) - 60) < 1e-6);
      drawing.updateFromModel();
      assert.equal(drawing.describe().history.undoLabel, 'updateFromModel');
      assert.ok(Math.abs(widthOf(drawing, F) - 80) < 1e-6);
      // An update that changes nothing is not a step.
      const depth2 = drawing.describe().history.undoDepth;
      assert.equal(drawing.updateFromModel().modelChanged, false);
      assert.equal(drawing.describe().history.undoDepth, depth2);
      // A drawing edit after them.
      drawing.addView('S1', { kind: 'projected', standard: 'top' });
      assert.equal(drawing.describe().history.undoLabel, 'addView');

      // Undo: the added view, the update (the drawing shows A = 60 again, the model is still 80 and
      // the check says so), the variable (the model is 60, the check is clean).
      assert.equal(drawing.undo().label, 'addView');
      assert.equal(drawing.undo().label, 'updateFromModel');
      assert.ok(Math.abs(widthOf(drawing, F) - 60) < 1e-6);
      assert.equal(variableA(drawing).value, 80);
      assert.equal(drawing.checkModel().modelChanged, true);
      assert.equal(drawing.undo().label, 'setVariable');
      assert.equal(variableA(drawing).value, 60);
      assert.equal(drawing.checkModel().modelChanged, false);
      assert.deepEqual(JSON.parse(drawing.save()).sheets, JSON.parse(savedDrawing).sheets);
      assert.equal(drawing.saveModel(), savedModel);
      assert.equal(drawing.describe().history.undoDepth, depth0);
      assert.equal(drawing.describe().history.redoDepth, 3);

      // Redo in the same order.
      assert.equal(drawing.redo().label, 'setVariable');
      assert.equal(variableA(drawing).value, 80);
      assert.ok(Math.abs(widthOf(drawing, F) - 60) < 1e-6, 'the drawing waits for the update');
      assert.equal(drawing.redo().label, 'updateFromModel');
      assert.ok(Math.abs(widthOf(drawing, F) - 80) < 1e-6);
      assert.equal(drawing.redo().label, 'addView');
      assert.equal(drawing.describe().sheets[0].views.length, 2);
      // A new step after an undo clears the redo, also for model steps.
      drawing.undo();
      drawing.undo();
      drawing.undo();
      drawing.setVariable('d', 10);
      assert.equal(drawing.describe().history.redoDepth, 0);
      assert.equal(variableA(drawing).value, 60);
      assert.equal(drawing.variables().find((v) => v.name === 'd').value, 10);
      drawing.undo();
      assert.equal(drawing.variables().find((v) => v.name === 'd').value, P.d);
    } finally {
      drawing.dispose();
    }
  });

  test('a rejected parameter change is not a step; an undone one restores the model text', () => {
    const drawing = kernel.createFromPart(partJson, { properties: PROPS });
    try {
      const depth = drawing.describe().history.undoDepth;
      expectKernelError(() => drawing.setVariable('d', 0), 'OperationFailed', 'part does not rebuild');
      assert.equal(drawing.describe().history.undoDepth, depth);
      expectKernelError(() => drawing.setVariable('nope', 1), 'InvalidInput', 'unknown variable');
      assert.equal(drawing.describe().history.undoDepth, depth);
      const savedModel = drawing.saveModel();
      drawing.setVariable('hx', 30);
      assert.notEqual(drawing.saveModel(), savedModel);
      drawing.undo();
      assert.equal(drawing.saveModel(), savedModel);
    } finally {
      drawing.dispose();
    }
  });
});

describe('dimensions of level 2 (format v5)', () => {
  const eq = (a, b, what) => assert.ok(Math.abs(a - b) < 1e-6, `${what}: ${a} != ${b}`);

  test('arc length, ordinate, half dimension, notation: values from the model, refusals, save and load', () => {
    const drawing = kernel.createFromPart(partJson, { properties: PROPS });
    try {
      const F = drawing.addView('S1', { kind: 'base', standard: 'front' });
      const front = view(drawing.sheetPicture('S1'), F);
      const left = extremeLine(front, isVertical, 0, Math.min);
      const right = extremeLine(front, isVertical, 0, Math.max);
      const xT = front.anchor[0] + front.factor * P.T;
      const inner = front.edges.find((e) => e.visible && e.edgeIndex !== null && isVertical(e) && Math.abs(e.points[0][0] - xT) < 1e-6);
      assert.ok(inner, 'inner face of the wall');

      // Arc length of the inner fillet: a quarter circle, r * pi / 2.
      const arc = front.edges.find((e) => e.type === 'arc' && e.visible);
      const dl = drawing.addDimension('S1', F, [arc.index], { kind: 'arcLength' });
      let d = dimensionById(drawing, 'S1', dl);
      assert.equal(d.type, 'arcLength');
      eq(d.value, (P.r * Math.PI) / 2, 'arc length');
      assert.ok(d.text.startsWith('∩'), `arc sign: ${d.text}`);

      // Ordinate dimensions along X from the back of the wall: T to the inner face, A to the end of the plate.
      const o1 = drawing.addDimension('S1', F, [left.index, inner.index], { kind: 'ordinate' });
      const o2 = drawing.addDimension('S1', F, [left.index, right.index], { kind: 'ordinate' });
      eq(Math.abs(dimensionById(drawing, 'S1', o1).value), P.T, 'ordinate to the inner face');
      eq(Math.abs(dimensionById(drawing, 'S1', o2).value), P.A, 'ordinate to the end');
      assert.equal(dimensionById(drawing, 'S1', o2).ordinateY, undefined, 'X ordinate: no ordinateY key');

      // Half dimension: the number is twice the distance; notation: a prefix of the text.
      const lin = drawing.addDimension('S1', F, [left.index, inner.index]);
      eq(dimensionById(drawing, 'S1', lin).value, P.T, 'linear before');
      drawing.setDimension('S1', lin, { half: true });
      d = dimensionById(drawing, 'S1', lin);
      eq(d.value, 2 * P.T, 'half dimension');
      assert.equal(d.half, true);
      drawing.setDimension('S1', lin, { notation: 'thickness' });
      assert.ok(dimensionById(drawing, 'S1', lin).text.startsWith('s'), 'thickness sign');
      drawing.setDimension('S1', lin, { arrows: 'outside', textPlacement: 'shelf' });
      d = dimensionById(drawing, 'S1', lin);
      assert.equal(d.arrows, 'outside');
      assert.equal(d.textPlacement, 'shelf');
      drawing.undo();
      assert.equal(dimensionById(drawing, 'S1', lin).arrows, undefined, 'undo restores the default placement');

      // Refusals: wrong number of picks, a line instead of an arc, a half circle dimension, unknown kind and enum.
      expectKernelError(() => drawing.addDimension('S1', F, [left.index], { kind: 'chamfer' }), 'InvalidInput', 'chamfer needs two picks');
      expectKernelError(() => drawing.addDimension('S1', F, [left.index], { kind: 'arcLength' }), 'InvalidInput', 'arc length of a line');
      expectKernelError(() => drawing.addDimension('S1', F, [left.index, right.index], { kind: 'nonsense' }), 'InvalidInput', 'unknown kind');
      expectKernelError(() => drawing.setDimension('S1', lin, { notation: 'nonsense' }), 'InvalidInput', 'unknown notation');
      expectKernelError(() => drawing.setDimension('S1', dl, { half: true }), 'InvalidInput', 'only a linear dimension can be half');

      // Save and load keep the fields; the file is format version 5.
      const saved = drawing.save();
      assert.ok(JSON.parse(saved).version >= 5, 'format version of a drawing with level-2 dimensions');
      const { drawing: copy } = kernel.load(saved, partJson);
      try {
        const c = dimensionById(copy, 'S1', lin);
        assert.equal(c.half, true);
        assert.equal(c.notation, 'thickness');
        eq(dimensionById(copy, 'S1', dl).value, (P.r * Math.PI) / 2, 'arc length after load');
        assert.equal(copy.save(), saved);
      } finally {
        copy.dispose();
      }

    } finally {
      drawing.dispose();
    }
  });
});

describe('level-2 sheet items (format v5): coordinate table, hole notes, general tolerances, ordinates, hole table by picks', () => {
  const plate = fs.readFileSync(path.join(here, 'fixtures/hole_plate.part.json'), 'utf8');
  const eq = (a, b, what) => assert.ok(Math.abs(a - b) < 1e-6, `${what}: ${a} != ${b}`);
  const num = (s) => Number(String(s).replace(/\u2212/g, '-').replace(',', '.'));
  // Plate 60 x 50 x 20, top view: holes at (10, 40), (15, 15), (45, 15), (30, 35) from the corner (fixture parameters).
  const HOLES = [[10, 40], [15, 15], [45, 15], [30, 35]];

  // The visible circle of the top view nearest to the model point (x, y) with the smallest radius.
  function circleAt(pic, viewId, b, k, [x, y]) {
    const v = view(pic, viewId);
    const cs = v.edges.filter((e) => e.type === 'circle' && e.visible && e.edgeIndex !== null);
    const near = cs.filter((e) => Math.hypot(e.center[0] - (b.minX + k * x), e.center[1] - (b.minY + k * y)) < 1e-3);
    assert.ok(near.length > 0, `circle at ${x}, ${y}`);
    return near.sort((a, c) => a.radius - c.radius)[0];
  }

  test('values are the construction coordinates, follow the model, survive save/load, export', () => {
    const drawing = kernel.createFromPart(plate, { properties: PROPS });
    try {
      const T = drawing.addView('S1', { kind: 'base', standard: 'top' });
      const pic = drawing.sheetPicture('S1');
      const b = view(pic, T).bounds;
      const k = (b.maxX - b.minX) / 60;
      const at = (i) => circleAt(pic, T, b, k, HOLES[i]).index;
      // Coordinate table: origin - the hole at (10, 40); points - the other three. Differences are exact.
      const { id: ct } = drawing.addCoordinateTable('S1', T, [at(0), at(1), at(2), at(3)], { decimals: 2 });
      let s = drawing.describe().sheets[0];
      let t = s.coordinateTables.find((c) => c.id === ct);
      assert.equal(t.state, 'ok');
      assert.equal(t.count, 3);
      const rows = t.table.rows.map((r) => [num(r[1]), num(r[2])]);
      HOLES.slice(1).forEach((h, i) => {
        eq(rows[i][0], h[0] - HOLES[0][0], `x of point ${i + 1}`);
        eq(rows[i][1], h[1] - HOLES[0][1], `y of point ${i + 1}`);
      });
      assert.deepEqual(t.table.rows.map((r) => r[0]), ['1', '2', '3']);

      // Ordinate group along x from the same origin: |x - 10| for the other holes, one group.
      const ids = drawing.addDimensionGroup('S1', T, [at(0), at(1), at(2), at(3)], { mode: 'ordinate', axis: 'x' });
      assert.equal(ids.length, 3);
      s = drawing.describe().sheets[0];
      const ords = ids.map((id) => s.dimensions.find((d) => d.id === id));
      assert.ok(ords.every((d) => d.type === 'ordinate' && d.groupMode === 'ordinate' && d.group === ords[0].group));
      assert.deepEqual(ords.map((d) => Math.abs(d.value)).sort((a, c) => a - c).map((v) => Math.round(v * 1e6) / 1e6), [5, 20, 35]);

      // Short hole notes: three kinds of holes, two identical counterbores in one note.
      const { id: hn } = drawing.addHoleNotes('S1', T, {});
      const notes = drawing.describe().sheets[0].holeNotes.find((n) => n.id === hn);
      assert.equal(notes.state, 'ok');
      assert.equal(notes.notes.length, 3, notes.notes.join(' | '));
      assert.ok(notes.notes.some((n) => n.startsWith('2 отв.')), notes.notes.join(' | '));

      // General tolerances: the line of the technical requirements; removed with null.
      drawing.setSheet('S1', { generalTolerances: { linear: 'm' } });
      s = drawing.describe().sheets[0];
      assert.equal(s.generalTolerances.line, 'Общие допуски по ГОСТ 30893.1-m');
      assert.ok(drawing.sheetPicture('S1').svg.includes('Общие допуски по ГОСТ 30893.1-m'), 'the line is drawn');
      drawing.setSheet('S1', { generalTolerances: { linear: 'c', geometric: 'K' } });
      assert.equal(drawing.describe().sheets[0].generalTolerances.line, 'Общие допуски по ГОСТ 30893.2-cK');
      expectKernelError(() => drawing.setSheet('S1', { generalTolerances: { linear: 'x' } }), 'InvalidInput', 'unknown class');
      drawing.setSheet('S1', { generalTolerances: { linear: 'f' } });

      // The table, the notes and the ordinates follow the model: hx 15 -> 25 moves the first counterbore.
      drawing.setVariable('hx', 25);
      drawing.updateFromModel();
      s = drawing.describe().sheets[0];
      t = s.coordinateTables.find((c) => c.id === ct);
      assert.equal(t.state, 'ok');
      eq(num(t.table.rows[0][1]), 25 - HOLES[0][0], 'x of the moved hole');

      // Save and load keep the items; the file is format version 5.
      const saved = drawing.save();
      const file = JSON.parse(saved);
      assert.ok(file.version >= 5);
      assert.equal(file.sheets[0].coordinateTables.length, 1);
      assert.equal(file.sheets[0].holeNotes.length, 1);
      assert.equal(file.sheets[0].generalTolerances.linear, 'f');
      assert.ok(file.sheets[0].dimensions.every((d) => d.groupMode === 'ordinate'));
      const { drawing: copy } = kernel.load(saved, drawing.saveModel());
      try {
        const c = copy.describe().sheets[0];
        assert.equal(c.coordinateTables[0].count, 3);
        assert.equal(c.holeNotes[0].notes.length, 3);
        assert.equal(c.generalTolerances.linear, 'f');
        assert.deepEqual(JSON.parse(copy.save()).sheets, file.sheets, 'the sheets round-trip');
      } finally {
        copy.dispose();
      }

      // DXF carries the point numbers, the notes and the line of the general tolerances.
      const dxf = dxfTexts(dxfPairs(new TextDecoder().decode(drawing.exportSheet('S1', 'dxf'))));
      for (const text of ['1', '2', '3', 'Таблица координат', 'Общие допуски по ГОСТ 30893.1-f']) assert.ok(dxf.includes(text), `DXF text '${text}'`);
      assert.ok(dxf.some((x) => x.startsWith('2 отв.')), 'DXF: the hole note');

      // Undo removes the last edit; removal by id takes the table away.
      drawing.removeAnnotation('S1', ct);
      assert.equal(drawing.describe().sheets[0].coordinateTables.length, 0);
      drawing.undo();
      assert.equal(drawing.describe().sheets[0].coordinateTables.length, 1);
      expectKernelError(() => drawing.addCoordinateTable('S1', T, [at(0)], {}), 'InvalidInput', 'the origin alone');
      expectKernelError(() => drawing.addDimensionGroup('S1', T, [at(0), at(1)], { mode: 'ordinate', axis: 'z' }), 'InvalidInput', 'bad axis');
    } finally {
      drawing.dispose();
    }
  });

  test('hole table by the face and the base picked on the view', () => {
    const drawing = kernel.createFromPart(plate, { properties: PROPS });
    try {
      const T = drawing.addView('S1', { kind: 'base', standard: 'top' });
      const pic = drawing.sheetPicture('S1');
      const b = view(pic, T).bounds;
      const k = (b.maxX - b.minX) / 60;
      // The plain hole (10, 40) has one circle, on the top face: its edge picks the entry face; the base is the hole (15, 15).
      const base = circleAt(pic, T, b, k, HOLES[1]);
      const entry = circleAt(pic, T, b, k, HOLES[0]);
      const { id } = drawing.addHoleTable('S1', T, { faceEdge: entry.index, originEdge: base.index });
      const t = drawing.describe().sheets[0].holeTables.find((h) => h.id === id);
      assert.equal(t.state, 'ok', JSON.stringify(t));
      assert.equal(t.hasOrigin, true);
      assert.equal(t.hasFace, true);
      // The coordinates are from the picked base (15, 15): the base hole is at (0, 0), the hole (45, 15) at (30, 0).
      const rows = t.table.rows.map((r) => [num(r[1]), num(r[2])]);
      assert.ok(rows.some(([x, y]) => Math.abs(x) < 1e-9 && Math.abs(y) < 1e-9), JSON.stringify(rows));
      assert.ok(rows.some(([x, y]) => Math.abs(x - 30) < 1e-9 && Math.abs(y) < 1e-9), JSON.stringify(rows));
      assert.equal(rows.length, 4, 'all four holes enter through the picked face');
    } finally {
      drawing.dispose();
    }
  });
});
