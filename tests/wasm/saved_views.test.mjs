// Node check of the saved sections and measurements of the part and assembly WebAssembly modules
// (docs/ui/KERNEL_VIEWPORT.md, "Сохранённые сечения и измерения"; docs/modeling/PART_DOCUMENT.md;
// docs/assembly/ASSEMBLY_DOCUMENT.md, раздел 15). A block of the part has the width of the
// variable W: the saved distance between its end faces is W by the formula before and after the
// change; the file keeps the lists (part version 6, assembly version 5) and a file without them
// opens as before; without the body the measurement is dangling with the reason and the last
// value; undo and redo restore the lists. In the assembly the distance between faces of two
// components follows a move of one of them and a removed component makes it dangling.
//
//   node tests/wasm/saved_views.test.mjs --modeling <dir with bendcore_modeling.mjs> \
//        --assembly <dir with bendcore_assembly.mjs>
//   (also --module <dir>: the modeling directory)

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

const modelingDir = argument('modeling', argument('module', path.join(repo, 'build-wasm-all/wasm_modeling')));
const assemblyDir = argument('assembly', path.join(repo, 'build-wasm-all/wasm_assembly'));
const MESH = { linearDeflection: 0.05, angularDeflection: 0.2 };
const near = (a, b, tol = 1e-6) => Math.abs(a - b) <= tol;

async function load(dir, glueName, apiName, loader) {
  const glue = await import(pathToFileURL(path.join(dir, glueName)).href);
  const api = await import(pathToFileURL(path.join(dir, apiName)).href);
  return { api, instance: await api[loader](glue.default) };
}

// Face whose every triangle vertex satisfies pred(x, y, z); exactly one must match.
function faceWhere(mesh, pred, what) {
  const found = [];
  for (let s = 0; s < mesh.faceSpans.length; s += 3) {
    const first = mesh.faceSpans[s + 1];
    const count = mesh.faceSpans[s + 2];
    let all = true;
    for (let k = first; k < first + count && all; ++k) {
      const v = mesh.indices[k] * 3;
      all = pred(mesh.positions[v], mesh.positions[v + 1], mesh.positions[v + 2]);
    }
    if (all) found.push(mesh.faceSpans[s]);
  }
  assert.equal(found.length, 1, `${what}: ${found.length} faces match`);
  return found[0];
}

let modeling;
let assembly = null;
const haveAssembly = fs.existsSync(path.join(assemblyDir, 'bendcore_assembly.mjs'));

before(async () => {
  ({ instance: modeling } = await load(modelingDir, 'bendcore_modeling.mjs', 'bendcore_modeling_api.mjs', 'loadModeling'));
  if (haveAssembly) assembly = await load(assemblyDir, 'bendcore_assembly.mjs', 'bendcore_assembly_api.mjs', 'loadAssembly');
});

after(() => {
  assert.equal(modeling.info().liveDocuments, 0, 'every document created by the tests is disposed');
});

// Block W x 40 x 20 with the variable W.
function block(doc, w) {
  doc.setVariable('W', String(w));
  doc.addFeature({ type: 'Box', id: 'Box', parameters: { length: 'W', width: '40', height: '20' } });
  doc.rebuild();
  return doc.tessellate('final', MESH);
}

describe('part document', () => {
  test('a measurement is the formula of the model; the file keeps it; a dangling one keeps the last value', () => {
    const doc = modeling.createDocument();
    let loaded;
    try {
      const mesh = block(doc, 60);
      const left = faceWhere(mesh, (x) => near(x, 0), 'x = 0');
      const right = faceWhere(mesh, (x) => near(x, 60), 'x = W');
      const top = faceWhere(mesh, (x, y, z) => near(z, 20), 'top');
      const id = doc.addMeasurement({ type: 'distance', a: { kind: 'face', index: left }, b: { kind: 'face', index: right }, label: 'Width' });
      const area = doc.addMeasurement({ type: 'area', a: { kind: 'face', index: top } });
      assert.equal(id, 'Measure001');
      let list = doc.measurements();
      assert.deepEqual(list.map((m) => m.label), ['Width', 'Measure002']);
      assert.ok(near(list[0].value, 60) && near(list[1].value, 60 * 40));
      assert.equal(list[0].unit, 'mm');
      assert.equal(list[1].unit, 'mm2');
      assert.equal(list[0].points.length, 2);
      assert.equal(list[0].a.kind, 'face');
      assert.ok(typeof list[0].a.name === 'string' && list[0].a.name.length > 0);

      doc.setVariable('W', '85');
      doc.rebuild();
      list = doc.measurements();
      assert.ok(near(list[0].value, 85), `distance ${list[0].value}`);
      assert.ok(near(list[1].value, 85 * 40), `area ${list[1].value}`);
      assert.ok(list.every((m) => !m.dangling));

      // Sections: an axis plane and the file.
      const s = doc.addSection({ plane: 'X', offset: 12.5, name: 'Mid' });
      assert.equal(s, 'Section001');
      doc.editSection(s, { flip: true, visible: false });
      let sections = doc.sections();
      assert.equal(sections[0].name, 'Mid');
      assert.deepEqual(sections[0].origin, [12.5, 0, 0]);
      assert.deepEqual(sections[0].normal, [-1, 0, 0]);
      assert.equal(sections[0].visible, false);
      assert.throws(() => doc.addSection({ plane: 'datum', datum: 'Nope' }), (e) => e.code === 'InvalidInput');
      assert.throws(() => doc.addSection({ plane: 'X', offset: 'a' }), (e) => e.code === 'InvalidInput');

      const text = doc.save();
      const json = JSON.parse(text);
      assert.equal(json.version, 6);
      assert.equal(json.sections.length, 1);
      assert.equal(json.measurements.length, 2);
      assert.ok(near(json.measurements[0].value, 85));
      loaded = modeling.loadDocument(text).document;
      const again = loaded.measurements();
      assert.deepEqual(again.map((m) => [m.label, m.type, m.dangling]), [['Width', 'distance', false], ['Measure002', 'area', false]]);
      assert.ok(near(again[0].value, 85));
      assert.deepEqual(loaded.sections().map((x) => [x.name, x.plane, x.offset, x.flip, x.visible]), [['Mid', 'X', 12.5, true, false]]);
      loaded.dispose();
      loaded = null;

      // A file without the fields is an older file: it opens, the lists are empty.
      delete json.sections;
      delete json.measurements;
      json.version = 3;
      loaded = modeling.loadDocument(JSON.stringify(json)).document;
      assert.deepEqual(loaded.measurements(), []);
      assert.deepEqual(loaded.sections(), []);
      loaded.dispose();
      loaded = null;

      // Undo and redo go through the lists.
      doc.removeMeasurement(area);
      assert.equal(doc.measurements().length, 1);
      doc.undo();
      assert.equal(doc.measurements().length, 2);
      doc.redo();
      assert.equal(doc.measurements().length, 1);
      doc.undo();
      doc.removeSection(s);
      assert.equal(doc.sections().length, 0);
      doc.undo();
      assert.equal(doc.sections().length, 1);
      assert.throws(() => doc.removeSection('Nope'), (e) => e.code === 'InvalidInput');
      assert.throws(() => doc.addMeasurement({ type: 'length', a: { kind: 'face', index: top } }), (e) => e.code === 'InvalidInput');
      assert.throws(() => doc.addMeasurement({ type: 'distance', a: { kind: 'face', index: top } }), (e) => e.code === 'InvalidInput');
      assert.throws(() => doc.addMeasurement({ type: 'area', a: { kind: 'face', index: 9999 } }), (e) => e.code === 'InvalidInput');

      // Without the body the elements are gone: dangling with the reason, the last value 85.
      doc.removeFeature('Box');
      doc.rebuild();
      list = doc.measurements();
      assert.ok(list.every((m) => m.dangling && m.reason.length > 0 && m.a.index === null), JSON.stringify(list));
      assert.ok(near(list[0].value, 85));
      assert.deepEqual(list[0].points, []);
      doc.undo();
      list = doc.measurements();
      assert.ok(list.every((m) => !m.dangling), 'undo finds the elements again');
    } finally {
      loaded?.dispose();
      doc.dispose();
    }
  });

  test('a section by a datum plane follows the plane; without it the section is dangling', () => {
    const doc = modeling.createDocument();
    try {
      block(doc, 60);
      doc.addFeature({ type: 'DatumPlane', id: 'Mid', parameters: { offset: '5' }, options: { base: 'XY' } });
      doc.rebuild();
      const id = doc.addSection({ plane: 'datum', datum: 'Mid', offset: 3 });
      let [row] = doc.sections();
      assert.equal(row.dangling, false);
      assert.ok(near(row.origin[2], 8) && near(row.normal[2], 1));
      doc.removeFeature('Mid');
      doc.rebuild();
      [row] = doc.sections();
      assert.equal(row.dangling, true);
      assert.ok(row.reason.length > 0);
      assert.equal(row.id, id);
    } finally {
      doc.dispose();
    }
  });
});

describe('assembly document', { skip: !haveAssembly }, () => {
  function build(asm) {
    const part = modeling.createDocument();
    let text;
    try {
      block(part, 60);
      text = part.save({ includeCache: true });
    } finally {
      part.dispose();
    }
    const doc = asm.createDocument('Pair');
    const a = doc.insertPart({ name: 'Left', format: 'part-json', data: text, fixed: true });
    const b = doc.insertPart({ name: 'Right', format: 'part-json', data: text, placement: { position: [100, 0, 0] }, fixed: true });
    return { doc, a: [a.occurrence], b: [b.occurrence] };
  }

  function planeFace(doc, path, x, nx) {
    for (let i = 0; i < 6; ++i) {
      const e = doc.element({ path, kind: 'face', index: i }).entity;
      if (e && e.type === 'plane' && near(e.point[0], x) && near(e.direction[0], nx, 1e-9)) return { path, kind: 'face', index: i };
    }
    assert.fail(`no face at x = ${x}`);
  }

  test('the distance follows a move; a removed component makes it dangling; the file keeps both lists', () => {
    const { doc, a, b } = build(assembly.instance);
    let loaded;
    try {
      const right = planeFace(doc, a, 60, 1);
      const left = planeFace(doc, b, 100, -1);
      const id = doc.addMeasurement({ type: 'distance', a: right, b: left, label: 'Gap' });
      let m = doc.state().measurements;
      assert.equal(m.length, 1);
      assert.equal(m[0].label, 'Gap');
      assert.ok(near(m[0].value, 40), `gap ${m[0].value}`);
      assert.ok(m[0].a.name && m[0].a.index === undefined, 'saved by the element name');
      assert.ok(near(m[0].points[1][0], 100));

      doc.setOccurrence(b[0], { placement: { position: [130, 0, 0] } });
      m = doc.state().measurements;
      assert.ok(near(m[0].value, 70), `moved gap ${m[0].value}`);
      doc.undo();
      assert.ok(near(doc.state().measurements[0].value, 40));

      const s = doc.addSection({ plane: 'Z', offset: 10, name: 'Cut' });
      doc.editSection(s, { flip: true });
      assert.deepEqual(doc.state().sections.map((x) => [x.name, x.plane, x.offset, x.flip]), [['Cut', 'Z', 10, true]]);
      assert.deepEqual(doc.state().sections[0].normal, [0, 0, -1]);
      assert.throws(() => doc.addSection({ plane: 'datum' }), (e) => e.code === 'Unsupported');

      const text = doc.save();
      const json = JSON.parse(text);
      assert.equal(json.version, 5);
      assert.equal(json.sections.length, 1);
      assert.equal(json.measurements.length, 1);
      loaded = assembly.instance.loadDocument(text).document;
      const state = loaded.state();
      assert.ok(near(state.measurements[0].value, 40));
      assert.equal(state.sections[0].name, 'Cut');
      loaded.dispose();
      loaded = null;

      doc.removeOccurrence(b[0]);
      m = doc.state().measurements;
      assert.equal(m[0].dangling, true);
      assert.ok(m[0].reason.length > 0);
      assert.ok(near(m[0].value, 40), 'the last value is kept');
      doc.undo();
      assert.equal(doc.state().measurements[0].dangling, false);
      doc.removeMeasurement(id);
      assert.deepEqual(doc.state().measurements, []);
      doc.undo();
      assert.equal(doc.state().measurements.length, 1);
      doc.removeSection(s);
      assert.deepEqual(doc.state().sections, []);
      assert.throws(() => doc.removeSection('Nope'), (e) => e.code === 'InvalidInput');
    } finally {
      loaded?.dispose();
      doc.dispose();
    }
  });
});
