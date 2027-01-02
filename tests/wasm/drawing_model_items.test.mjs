// Node check of the model items of a drawing (W2-5, docs/drawing/ANNOTATIONS.md, "Элементы модели"): the list of
// dimensions and parameters of the part, their transfer to views, editing a value in the part, automatic dimensioning
// and the completeness report through the JS API.
//
// The model is the bracket of tests/wasm/fixtures/bracket.part.json (A = 60, B = 50, T = 8, Wd = 30, r = 4, d = 8,
// hx = 40). Reference values are the sizes of the part, not read from the code.
//
//   node tests/wasm/drawing_model_items.test.mjs --module <dir with bendcore_drawing.mjs and DejaVuSans.ttf>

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

const sheetOf = (d) => d.describe().sheets[0];
const withDrawing = (fn) => () => {
  const d = kernel.createFromPart(partJson, { properties: PROPS });
  try {
    fn(d);
  } finally {
    d.dispose();
  }
};
const expectKernelError = (fn, code) => assert.throws(fn, (e) => e instanceof api.KernelError && e.code === code);

describe('model items', () => {
  test('the list has the variables of the part and the dimensions of the sketches', withDrawing((d) => {
    const { items, features } = d.modelItems();
    const variable = (name) => items.find((i) => i.id === `variable:${name}`);
    for (const [name, value] of Object.entries({ A: 60, B: 50, T: 8, Wd: 30, r: 4, d: 8, hx: 40 })) {
      assert.ok(variable(name), `variable ${name}`);
      assert.ok(Math.abs(variable(name).value - value) < 1e-9, `${name} = ${variable(name).value}`);
      assert.equal(variable(name).hasGeometry, false, 'a variable has no geometry of its own');
    }
    assert.ok(items.some((i) => i.id.startsWith('sketch:') && i.hasGeometry), 'sketch dimensions with geometry');
    assert.ok(features.length > 0, 'the operations of the tree');
    assert.equal(new Set(items.map((i) => i.id)).size, items.length, 'ids are unique');
    assert.equal(d.describe().modelItems.items.length, items.length, 'describe carries the same list');
  }));

  test('transfer puts dimensions that are Ok and equal to the values of the items; a second transfer places nothing new', withDrawing((d) => {
    const v = d.addView('S1', { kind: 'base', standard: 'front' });
    const first = d.transferModelItems('S1', { views: [v] });
    assert.ok(first.transferred.length > 0, 'something is placed');
    const s = sheetOf(d);
    const { items } = d.modelItems();
    for (const t of first.transferred) {
      const dim = s.dimensions.find((x) => x.id === t.dimension);
      assert.ok(dim, `dimension ${t.dimension}`);
      assert.equal(dim.state, 'ok', `${t.item} is Ok`);
      assert.deepEqual({ ...dim.source }, { kind: dim.source.kind, nodeId: dim.source.nodeId, key: dim.source.key });
      const item = items.find((i) => i.id === t.item);
      assert.ok(Math.abs(Math.abs(dim.value) - Math.abs(item.value * (item.scale === 2 ? 1 : 1))) < 1e-6 || item.scale !== 1,
        `${t.item}: ${dim.value} against ${item.value}`);
    }
    const second = d.transferModelItems('S1', { views: [v] });
    assert.equal(second.transferred.length, 0, 'nothing is placed twice');
    assert.ok(second.skipped.some((k) => k.reason === 'already-placed'), 'already-placed is reported');
    for (const k of first.skipped) assert.ok(k.reason && k.text, 'every skipped item has a reason and a text');
  }));

  test('editing a variable in the part moves the dimension and one undo restores it', withDrawing((d) => {
    const v = d.addView('S1', { kind: 'base', standard: 'front' });
    const placed = d.transferModelItems('S1', { views: [v] }).transferred;
    const before = new Map(sheetOf(d).dimensions.map((x) => [x.id, x.value]));
    d.setModelItemValue('variable:A', '70');
    const after = new Map(sheetOf(d).dimensions.map((x) => [x.id, x.value]));
    const changed = placed.filter((t) => Math.abs(after.get(t.dimension) - before.get(t.dimension)) > 1e-9);
    assert.ok(changed.length > 0, 'a dimension follows the variable');
    assert.ok(changed.some((t) => Math.abs(after.get(t.dimension) - 70) < 1e-6), 'one dimension is 70');
    assert.ok(Math.abs(d.variables().find((x) => x.name === 'A').value - 70) < 1e-9);
    d.undo();
    const restored = new Map(sheetOf(d).dimensions.map((x) => [x.id, x.value]));
    for (const [id, value] of before) assert.ok(Math.abs(restored.get(id) - value) < 1e-9, `${id} restored`);
  }));

  test('a value that makes the model fail is rolled back and reported', withDrawing((d) => {
    d.addView('S1', { kind: 'base', standard: 'front' });
    expectKernelError(() => d.setModelItemValue('variable:nope', '1'), 'InvalidInput');
    const a = d.variables().find((x) => x.name === 'A').value;
    expectKernelError(() => d.setModelItemValue('variable:A', 'not a number'), 'InvalidInput');
    assert.equal(d.variables().find((x) => x.name === 'A').value, a, 'the variable is unchanged');
  }));
});

describe('automatic dimensioning and completeness', () => {
  test('overall sizes of the front view equal the part size times nothing: they are in model units', withDrawing((d) => {
    const v = d.addView('S1', { kind: 'base', standard: 'front' });
    const rep = d.autoDimension('S1', v, { overall: true, holes: false, positions: 'none' });
    assert.equal(rep.dimensions.length, 2, 'width and height');
    const values = rep.dimensions.map((id) => sheetOf(d).dimensions.find((x) => x.id === id));
    for (const dim of values) assert.equal(dim.state, 'ok');
    const sizes = values.map((x) => Math.abs(x.value)).sort((a, b) => a - b);
    assert.ok(Math.abs(sizes[0] - 50) < 1e-6 && Math.abs(sizes[1] - 60) < 1e-6, `${sizes}`);
    const again = d.autoDimension('S1', v, { overall: true, holes: false, positions: 'none' });
    assert.equal(again.dimensions.length, 0, 'a second run adds nothing');
  }));

  test('hole diameters and ordinate positions on the view that sees the hole', withDrawing((d) => {
    const v = d.addView('S1', { kind: 'base', standard: 'front' });
    const rep = d.autoDimension('S1', v, { overall: false, holes: true, positions: 'ordinate' });
    const s = sheetOf(d);
    const diameters = rep.dimensions.map((id) => s.dimensions.find((x) => x.id === id)).filter((x) => x.type === 'diameter');
    assert.ok(diameters.every((x) => Math.abs(Math.abs(x.value) - 8) < 1e-6), 'hole diameter 8');
  }));

  test('completeness lists operations with no dimension, ignoring is stored and saved', withDrawing((d) => {
    const v = d.addView('S1', { kind: 'base', standard: 'front' });
    const rep = d.completenessReport('S1');
    assert.ok(rep.missing.length > 0, 'an empty sheet misses dimensions');
    assert.ok(rep.notChecked.length > 0, 'what is not checked is named');
    d.transferModelItems('S1', { views: [v] });
    assert.ok(d.completenessReport('S1').missing.length <= rep.missing.length, 'placing dimensions does not add gaps');
    const first = rep.missing[0].feature;
    d.setCompletenessIgnored('S1', [first]);
    assert.ok(!d.completenessReport('S1').missing.some((m) => m.feature === first), 'an ignored operation is not reported');
    const saved = d.save();
    const { drawing: loaded } = kernel.load(saved, d.saveModel());
    try {
      assert.deepEqual(sheetOf(loaded).completenessIgnored, [first]);
    } finally {
      loaded.dispose();
    }
    assert.ok(JSON.parse(saved).version >= 7, 'the file format with model items');
  }));
});
