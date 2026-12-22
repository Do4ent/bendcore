// Node check of the level-2 analysis, part 2, in bendcore_assembly_wasm (docs/assembly/ANALYSIS.md,
// sections 8-10): comparison of two assemblies with known changes, colouring by mass / material /
// quantity / property, sensors (mass, clearance, distance) with a threshold, format v10, undo.
// Parts: tests/assembly-fixtures/block.json (80 x 60 x 20, bore D20, two holes D11), plate.json
// (100 x 60 x 20, two holes D11) and shaft.json (D20 x 60). Every expected number is an analytic
// formula (volume = box - cylinders; the shift and the angle are the given ones; the gap of two
// parts is the difference of their coordinates).
//
//   node tests/wasm/assembly_compare_sensors.test.mjs --module <dir with bendcore_assembly.mjs>
//
// Registered in ctest as wasm_assembly_compare_sensors (cmake/wasm_assembly.cmake).

import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { after, before, test } from 'node:test';
import { fileURLToPath, pathToFileURL } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const repo = path.resolve(here, '../..');

function argument(name, fallback) {
  const i = process.argv.indexOf(`--${name}`);
  return i >= 0 && i + 1 < process.argv.length ? path.resolve(process.argv[i + 1]) : fallback;
}

const moduleDir = argument('module', path.join(repo, 'build-wasm/wasm_assembly'));
const fixture = (name) => fs.readFileSync(path.join(repo, 'tests/assembly-fixtures', name), 'utf8');
const { PI } = Math;
const STEEL = 7850;

const blockVolume = 80 * 60 * 20 - PI * 100 * 20 - 2 * PI * 5.5 * 5.5 * 20;
const shaftVolume = PI * 100 * 60;
const plateVolume = 100 * 60 * 20 - 2 * PI * 5.5 * 5.5 * 20;
const kg = (mm3) => mm3 * 1e-9 * STEEL;

function close(actual, expected, tol, what) {
  assert.ok(Math.abs(actual - expected) <= tol, `${what}: ${actual} vs ${expected} (tolerance ${tol})`);
}
function relClose(actual, expected, rel, what) {
  const err = Math.abs(actual - expected) / Math.max(Math.abs(expected), 1e-12);
  assert.ok(err <= rel, `${what}: ${actual} vs ${expected} (relative error ${err.toExponential(2)} > ${rel})`);
}

let api;
let assembly;

before(async () => {
  const glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_assembly.mjs')).href);
  api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_assembly_api.mjs')).href);
  assembly = await api.loadAssembly(glue.default);
});

after(() => {
  assert.equal(assembly.info().liveDocuments, 0, 'every document created by the tests is disposed');
});

function withDoc(name, body) {
  const doc = assembly.createDocument(name);
  try {
    return body(doc);
  } finally {
    doc.dispose();
  }
}

function insert(doc, file, name, position, extra = {}, props = {}) {
  const r = doc.insertPart({ name, format: 'part-json', data: fixture(file), placement: { position }, ...extra });
  doc.setProperties(r.definition, { density: STEEL, material: 'Steel', designation: name, ...props });
  return r;
}

// Colour of the scale at t, from the stops the report gives (piecewise linear).
function scaleAt(stops, t) {
  for (let i = 1; i < stops.length; ++i) {
    if (t <= stops[i].t) {
      const u = (t - stops[i - 1].t) / (stops[i].t - stops[i - 1].t);
      return stops[i].color.map((c, k) => stops[i - 1].color[k] + u * (c - stops[i - 1].color[k]));
    }
  }
  return stops[stops.length - 1].color;
}

test('comparison: one added, one removed, one shifted and rotated by the given values', () => {
  const baseText = withDoc('Base', (doc) => {
    insert(doc, 'block.json', 'Housing', [0, 0, 0], { fixed: true });
    insert(doc, 'plate.json', 'Plate', [200, 0, 0]);
    insert(doc, 'shaft.json', 'Shaft', [0, 200, 0]);
    return doc.save();
  });
  const loaded = assembly.loadDocument(baseText);
  const current = loaded.document;
  try {
    const st = current.state();
    const id = (name) => st.occurrences.find((o) => o.name === name).id;
    const shift = [3, -4, 12];
    const axis = [1, 2, 2];
    const norm = Math.hypot(...axis);
    const angle = 37;
    current.removeOccurrence(id('Shaft'));
    insert(current, 'shaft.json', 'Extra', [0, 300, 0]);
    current.setOccurrence(id('Plate'), { placement: { position: [200 + shift[0], shift[1], shift[2]], axis: axis.map((a) => a / norm), angle } });

    const r = current.compare(baseText);
    assert.equal(r.added, 1);
    assert.equal(r.removed, 1);
    assert.equal(r.changed, 1);
    assert.equal(r.unchanged, 1);
    assert.equal(r.identical, false);
    const by = (kind) => r.changes.filter((c) => c.kind === kind);
    assert.equal(by('added')[0].pathName, 'Extra');
    assert.equal(by('removed')[0].pathName, 'Shaft');
    const moved = by('changed')[0];
    assert.equal(moved.pathName, 'Plate');
    assert.equal(moved.moved, true);
    assert.equal(moved.replaced, false);
    for (let i = 0; i < 3; ++i) close(moved.shift[i], shift[i], 1e-9, `shift ${i}`);
    close(moved.shiftDistance, Math.hypot(...shift), 1e-9, 'shift length');
    close(moved.angle, angle, 1e-9, 'angle');
    for (let i = 0; i < 3; ++i) close(moved.axis[i], axis[i] / norm, 1e-9, `axis ${i}`);

    // Tolerances hide a small move; a document equals itself; a bad tolerance is refused.
    assert.equal(current.compare(current.save(), {}).identical, true);
    assert.throws(() => current.compare(baseText, { positionTolerance: -1 }), (e) => e.code === 'InvalidInput');
    // The base can be an open document, too.
    const other = assembly.loadDocument(baseText).document;
    try {
      assert.equal(current.compare(other).added, 1);
    } finally {
      other.dispose();
    }
  } finally {
    current.dispose();
  }
});

test('comparison: replacement and suppression', () => {
  const baseText = withDoc('Base', (doc) => {
    insert(doc, 'block.json', 'Housing', [0, 0, 0], { fixed: true });
    insert(doc, 'plate.json', 'Plate', [200, 0, 0]);
    return doc.save();
  });
  const current = assembly.loadDocument(baseText).document;
  try {
    const st = current.state();
    const id = (name) => st.occurrences.find((o) => o.name === name).id;
    // "Plate" is now another part (the shaft) at the same place; the housing is suppressed.
    current.removeOccurrence(id('Plate'));
    const shaft = insert(current, 'shaft.json', 'Shaft', [200, 0, 0]);
    current.setOccurrence(shaft.occurrence, { name: 'Plate' });
    current.setOccurrence(id('Housing'), { suppressed: true });
    const r = current.compare(baseText);
    const housing = r.changes.find((c) => c.pathName === 'Housing');
    assert.equal(housing.suppressionChanged, true);
    assert.equal(housing.suppressedB, true);
    assert.equal(housing.moved, false);
    const plate = r.changes.find((c) => c.pathName === 'Plate');
    assert.equal(plate.replaced, true);
    assert.equal(plate.definitionA, 'Plate');
    assert.equal(plate.definitionB, 'Shaft');
    assert.equal(r.changed, 2);
    assert.equal(r.added + r.removed, 0);
  } finally {
    current.dispose();
  }
});

test('colouring by mass: order follows the analytic masses, colours follow the scale', () => {
  withDoc('Mass', (doc) => {
    insert(doc, 'block.json', 'Block', [0, 0, 0], { fixed: true });
    insert(doc, 'plate.json', 'Plate', [200, 0, 0]);
    insert(doc, 'shaft.json', 'Shaft', [0, 200, 0]);
    assert.equal(doc.visualization().components.length, 0); // mode none
    doc.setVisualization({ mode: 'mass' });
    const v = doc.visualization();
    const masses = { Block: kg(blockVolume), Plate: kg(plateVolume), Shaft: kg(shaftVolume) };
    const expected = Object.entries(masses).sort((a, b) => b[1] - a[1]).map(([n]) => n);
    assert.deepEqual(v.order.map((i) => v.components[i].pathName), expected);
    assert.equal(v.legend.numeric, true);
    assert.equal(v.legend.unit, 'kg');
    relClose(v.legend.minimum, masses.Shaft, 1e-9, 'scale minimum');
    relClose(v.legend.maximum, masses.Plate, 1e-9, 'scale maximum');
    for (const c of v.components) {
      relClose(c.value, masses[c.pathName], 1e-9, `mass of ${c.pathName}`);
      const t = (masses[c.pathName] - masses.Shaft) / (masses.Plate - masses.Shaft);
      const want = scaleAt(v.legend.stops, t);
      for (let k = 0; k < 3; ++k) close(c.color[k], want[k], 1e-9, `colour of ${c.pathName}`);
    }
    // Ascending order reverses the list; the settings are in the state and one undo step each.
    doc.setVisualization({ descending: false });
    const up = doc.visualization();
    assert.deepEqual(up.order.map((i) => up.components[i].pathName), [...expected].reverse());
    assert.equal(doc.state().visualization.descending, false);
    doc.undo();
    assert.equal(doc.state().visualization.descending, true);
    doc.undo();
    assert.equal(doc.state().visualization.mode, 'none');
    // Overrides do not change the document.
    assert.equal(doc.visualization({ mode: 'count' }).legend.unit, 'pcs');
    assert.equal(doc.state().visualization.mode, 'none');
  });
});

test('colouring by material, quantity and a property', () => {
  withDoc('Categories', (doc) => {
    const a = insert(doc, 'block.json', 'Block', [0, 0, 0], { fixed: true }, { material: 'Steel', designation: 'X-1' });
    insert(doc, 'plate.json', 'Plate', [200, 0, 0], {}, { material: 'Aluminium', density: 2700, designation: 'X-2' });
    doc.insertOccurrence({ definition: a.definition, placement: { position: [0, 200, 0] }, name: 'Block 2' });
    doc.insertOccurrence({ definition: a.definition, placement: { position: [0, 400, 0] }, name: 'Block 3' });
    const m = doc.visualization({ mode: 'material' });
    assert.deepEqual(m.legend.categories.map((c) => [c.label, c.count]), [['Aluminium', 1], ['Steel', 3]]);
    const block = m.components.find((c) => c.pathName === 'Block');
    const block3 = m.components.find((c) => c.pathName === 'Block 3');
    assert.deepEqual(block.color, block3.color);
    assert.notDeepEqual(block.color, m.components.find((c) => c.pathName === 'Plate').color);
    const q = doc.visualization({ mode: 'count' });
    assert.equal(q.legend.maximum, 3);
    assert.equal(q.legend.minimum, 1);
    assert.equal(q.components.find((c) => c.pathName === 'Plate').value, 1);
    assert.equal(q.components.find((c) => c.pathName === 'Block 2').value, 3);
    const d = doc.visualization({ mode: 'property', property: 'designation', descending: false });
    assert.deepEqual(d.legend.categories.map((c) => c.label), ['X-1', 'X-2']);
    const density = doc.visualization({ mode: 'property', property: 'density' });
    assert.equal(density.legend.minimum, 2700);
    assert.equal(density.legend.maximum, 7850);
    assert.throws(() => doc.visualization({ mode: 'property', property: 'nonsense' }), (e) => e.code === 'InvalidInput');
    assert.throws(() => doc.setVisualization({ mode: 'sparkle' }), (e) => e.code === 'InvalidInput');
  });
});

test('clearance sensor alerts exactly below the threshold; new alert once per rebuild', () => {
  withDoc('Sensors', (doc) => {
    const housing = insert(doc, 'block.json', 'Housing', [0, 0, 0], { fixed: true });
    const plate = insert(doc, 'plate.json', 'Plate', [-10, 0, 25]); // gap 5 over the housing top z = 20
    const spec = (threshold, extra = {}) => ({ kind: 'clearance', condition: 'less', threshold, a: [[housing.occurrence]], b: [[plate.occurrence]], ...extra });
    const id = doc.addSensor(spec(5 - 1e-4));
    let r = doc.sensors();
    close(r.sensors[0].value, 5, 1e-6, 'gap');
    assert.equal(r.sensors[0].status, 'ok');
    assert.equal(r.alerts, 0);
    doc.editSensor(id, { threshold: 5 + 1e-4 });
    r = doc.sensors();
    assert.equal(r.sensors[0].status, 'alert');
    assert.equal(r.sensors[0].newlyAlerted, true);
    assert.equal(r.newAlerts, 1);
    assert.equal(doc.sensors().newAlerts, 0); // the same alert is not new the second time
    // Rebuild: the plate moves away (gap 12), then back (gap 3).
    doc.setOccurrence(plate.occurrence, { placement: { position: [-10, 0, 32] } });
    assert.equal(doc.sensors().sensors[0].status, 'ok');
    doc.setOccurrence(plate.occurrence, { placement: { position: [-10, 0, 23] } });
    r = doc.sensors();
    close(r.sensors[0].value, 3, 1e-6, 'gap after the move');
    assert.equal(r.sensors[0].newlyAlerted, true);
    // Range: allowed [4, 6]; the gap 3 is outside.
    doc.editSensor(id, { condition: 'outside', threshold: 4, thresholdMax: 6 });
    assert.equal(doc.sensors().sensors[0].status, 'alert');
    doc.setOccurrence(plate.occurrence, { placement: { position: [-10, 0, 25] } });
    assert.equal(doc.sensors().sensors[0].status, 'ok');
    // Switched off, then dangling when the plate is removed.
    doc.editSensor(id, { enabled: false });
    assert.equal(doc.sensors().sensors[0].status, 'disabled');
    doc.editSensor(id, { enabled: true });
    doc.removeOccurrence(plate.occurrence);
    const gone = doc.sensors().sensors[0];
    assert.equal(gone.status, 'dangling');
    assert.ok(gone.reason.length > 0);
    // Validation.
    assert.throws(() => doc.addSensor({ kind: 'clearance', threshold: 1, a: [[housing.occurrence]], b: [] }), (e) => e.code === 'InvalidInput');
    assert.throws(() => doc.addSensor({ kind: 'mass', condition: 'outside', threshold: 5, thresholdMax: 1 }), (e) => e.code === 'InvalidInput');
    assert.throws(() => doc.addSensor({ kind: 'volume', threshold: 1 }), (e) => e.code === 'InvalidInput');
    assert.throws(() => doc.editSensor('Nope', { threshold: 1 }), (e) => e.code === 'InvalidInput');
  });
});

test('mass sensor: assembly and a group against the analytic masses', () => {
  withDoc('MassSensor', (doc) => {
    const block = insert(doc, 'block.json', 'Block', [0, 0, 0], { fixed: true });
    insert(doc, 'shaft.json', 'Shaft', [0, 200, 0]);
    const total = kg(blockVolume + shaftVolume);
    doc.addSensor({ kind: 'mass', condition: 'greater', threshold: total * 0.999 });
    doc.addSensor({ kind: 'mass', condition: 'greater', threshold: kg(blockVolume) * 1.001, a: [[block.occurrence]], name: 'Block only' });
    const r = doc.sensors();
    relClose(r.sensors[0].value, total, 1e-9, 'total mass');
    assert.equal(r.sensors[0].status, 'alert');
    relClose(r.sensors[1].value, kg(blockVolume), 1e-9, 'group mass');
    assert.equal(r.sensors[1].status, 'ok');
    assert.equal(r.sensors[1].unit, 'kg');
    assert.equal(doc.state().sensors[1].name, 'Block only');
  });
});

test('distance sensor follows a saved measurement', () => {
  withDoc('DistanceSensor', (doc) => {
    const housing = insert(doc, 'block.json', 'Housing', [0, 0, 0], { fixed: true });
    const plate = insert(doc, 'plate.json', 'Plate', [-10, 0, 25]);
    const faces = (occ) => {
      const out = [];
      const info = doc.state();
      const def = info.definitions.find((d) => d.id === info.occurrences.find((o) => o.id === occ).definition);
      for (let i = 0; i < def.faces; ++i) out.push(doc.element({ path: [occ], kind: 'face', index: i }));
      return out;
    };
    // The housing top face (world z = 20) and the plate bottom face (world z = 25): planes in world coordinates.
    const planeAt = (list, z) => list.findIndex((f) => f.entity?.type === 'plane' && Math.abs(f.entity.point[2] - z) < 1e-9);
    const top = planeAt(faces(housing.occurrence), 20);
    const bottom = planeAt(faces(plate.occurrence), 25);
    assert.ok(top >= 0 && bottom >= 0, 'faces found');
    const measure = doc.addMeasurement({ type: 'distance', a: { path: [housing.occurrence], kind: 'face', index: top }, b: { path: [plate.occurrence], kind: 'face', index: bottom }, label: 'Gap' });
    const id = doc.addSensor({ kind: 'distance', condition: 'less', threshold: 5.5, measurement: measure });
    let s = doc.sensors().sensors[0];
    close(s.value, 5, 1e-6, 'distance');
    assert.equal(s.status, 'alert');
    doc.setOccurrence(plate.occurrence, { placement: { position: [-10, 0, 26] } });
    s = doc.sensors().sensors[0];
    close(s.value, 6, 1e-6, 'distance after the move');
    assert.equal(s.status, 'ok');
    doc.removeMeasurement(measure);
    assert.equal(doc.sensors().sensors[0].status, 'dangling');
    assert.equal(doc.state().sensors[0].id, id);
  });
});

test('format v10: sensors and settings survive save and load; undo and redo of the sensor list', () => {
  const text = withDoc('Save', (doc) => {
    const a = insert(doc, 'block.json', 'Housing', [0, 0, 0], { fixed: true });
    const b = insert(doc, 'plate.json', 'Plate', [-10, 0, 25]);
    const json = JSON.parse(doc.save());
    assert.equal(json.sensors, undefined);
    assert.equal(json.visualization, undefined);
    doc.addSensor({ kind: 'clearance', condition: 'outside', threshold: 4, thresholdMax: 8, a: [[a.occurrence]], b: [[b.occurrence]], name: 'Gap' });
    doc.setVisualization({ mode: 'property', property: 'material', descending: false });
    // History: undo removes the sensor, redo restores it.
    doc.undo();
    assert.equal(doc.state().visualization.mode, 'none');
    doc.undo();
    assert.equal(doc.state().sensors.length, 0);
    doc.redo();
    assert.equal(doc.state().sensors.length, 1);
    doc.redo();
    assert.equal(doc.state().visualization.property, 'material');
    return doc.save();
  });
  const json = JSON.parse(text);
  assert.ok(json.version >= 10);
  assert.equal(json.sensors.length, 1);
  assert.equal(json.sensors[0].condition, 'outside');
  assert.equal(json.visualization.mode, 'property');
  const loaded = assembly.loadDocument(text);
  try {
    const state = loaded.document.state();
    assert.equal(state.sensors[0].name, 'Gap');
    assert.equal(state.sensors[0].thresholdMax, 8);
    assert.equal(state.visualization.descending, false);
    assert.equal(loaded.document.sensors().sensors[0].status, 'ok'); // gap 5 inside [4, 8]
    assert.ok(assembly.info().formatVersion >= 10);
  } finally {
    loaded.document.dispose();
  }
  // A file of an older version has neither field.
  const old = JSON.parse(text);
  delete old.sensors;
  delete old.visualization;
  // An older file also has no later fields: the embedded part document (v17) is removed too.
  for (const d of old.definitions ?? []) delete d.partDocument;
  old.version = 7;
  const oldLoaded = assembly.loadDocument(JSON.stringify(old));
  try {
    assert.equal(oldLoaded.report.migrated, true);
    assert.equal(oldLoaded.document.state().sensors.length, 0);
  } finally {
    oldLoaded.document.dispose();
  }
});
