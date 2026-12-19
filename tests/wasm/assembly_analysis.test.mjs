// Node check of the level-2 analysis in bendcore_assembly_wasm (docs/assembly/ANALYSIS.md):
// mass of a two-level assembly, purchased item, clearance, hole coaxiality, interference classes,
// format v8 and the history of the analysis settings. Parts: tests/assembly-fixtures/block.json
// (80 x 60 x 20, bore D20 at (40, 30), holes D11 at (15, 30) and (65, 30)), shaft.json (D20 x 60),
// plate.json (100 x 60 x 20, holes D11 at (25, 30) and (75, 30)). Every expected number is an
// analytic formula (volume = box - cylinders, sum of masses, centre of mass as a weighted mean,
// overlap volume = product of the overlap lengths).
//
//   node tests/wasm/assembly_analysis.test.mjs --module <dir with bendcore_assembly.mjs>
//
// Registered in ctest as wasm_assembly_analysis (cmake/wasm_assembly.cmake).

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

// Analytic volumes (mm^3).
const blockVolume = 80 * 60 * 20 - PI * 100 * 20 - 2 * PI * 5.5 * 5.5 * 20;
const shaftVolume = PI * 100 * 60;
const plateVolume = 100 * 60 * 20 - 2 * PI * 5.5 * 5.5 * 20;
const plateSlab = 100 * 60 - 2 * PI * 5.5 * 5.5; // area of one plate layer (mm^2)
const kg = (mm3) => mm3 * 1e-9 * STEEL;

function relClose(actual, expected, rel, what) {
  const err = Math.abs(actual - expected) / Math.max(Math.abs(expected), 1e-12);
  assert.ok(err <= rel, `${what}: ${actual} vs ${expected} (relative error ${err.toExponential(2)} > ${rel})`);
}
function close(actual, expected, tol, what) {
  assert.ok(Math.abs(actual - expected) <= tol, `${what}: ${actual} vs ${expected} (tolerance ${tol})`);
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

function insert(doc, file, name, position, extra = {}) {
  const r = doc.insertPart({ name, format: 'part-json', data: fixture(file), placement: { position }, ...extra });
  doc.setProperties(r.definition, { density: STEEL, material: 'Steel', designation: name });
  return r;
}

test('mass of a two-level assembly: sum of masses and the weighted centre of mass', () => {
  const subText = withDoc('Unit', (doc) => {
    insert(doc, 'block.json', 'Housing', [0, 0, 0], { fixed: true });
    insert(doc, 'shaft.json', 'Shaft', [40, 30, 0]);
    return doc.save();
  });
  assembly.registerSource('analysis_unit.json', subText);
  withDoc('Frame', (doc) => {
    const a = doc.insertSubassembly({ source: 'analysis_unit.json', fixed: true });
    doc.insertOccurrence({ definition: a.definition, placement: { position: [0, 100, 0] }, name: 'Unit 2' });
    const m = doc.massProperties();
    assert.equal(m.complete, true);
    assert.equal(m.parts, 4);
    relClose(m.volume, 2 * (blockVolume + shaftVolume), 1e-9, 'volume');
    relClose(m.mass.mass, kg(2 * (blockVolume + shaftVolume)), 1e-9, 'total mass');
    // Block centre (40, 30, 10), shaft centre (40, 30, 30); the second unit is shifted by 100 in Y.
    const mb = kg(blockVolume);
    const ms = kg(shaftVolume);
    const zc = (mb * 10 + ms * 30) / (mb + ms);
    close(m.mass.centerOfMass[0], 40, 1e-6, 'COM x');
    close(m.mass.centerOfMass[1], 80, 1e-6, 'COM y');
    close(m.mass.centerOfMass[2], zc, 1e-6, 'COM z');
    // A subassembly node holds the sum of its two parts.
    const sub = m.nodes.filter((n) => n.kind === 'assembly');
    assert.equal(sub.length, 2);
    for (const n of sub) {
      assert.equal(n.parts, 2);
      relClose(n.mass.mass, mb + ms, 1e-9, 'subassembly mass');
    }
    // Parallel axis theorem on the block alone: the whole assembly Izz about its centre is the sum of
    // the parts' own Izz plus m d^2 over the XY offsets from the common centre.
    const partNodes = m.nodes.filter((n) => n.kind === 'part');
    let izz = 0;
    for (const n of partNodes) {
      const dx = n.mass.centerOfMass[0] - m.mass.centerOfMass[0];
      const dy = n.mass.centerOfMass[1] - m.mass.centerOfMass[1];
      izz += n.mass.inertiaAtCenter[2][2] + n.mass.mass * (dx * dx + dy * dy);
    }
    relClose(m.mass.inertiaAtCenter[2][2], izz, 1e-6, 'Izz by Steiner');
  });
});

test('purchased item: given mass and centre of mass replace density x volume', () => {
  withDoc('Purchased', (doc) => {
    const r = insert(doc, 'plate.json', 'Plate', [0, 0, 0], { fixed: true });
    doc.setProperties(r.definition, { massOverride: 2.5, centerOfMass: [10, 20, 30] });
    let m = doc.massProperties();
    close(m.mass.mass, 2.5, 1e-12, 'given mass');
    for (let i = 0; i < 3; ++i) close(m.mass.centerOfMass[i], [10, 20, 30][i], 1e-9, `COM ${i}`);
    assert.equal(m.nodes[0].overridden, true);
    assert.throws(() => doc.setProperties(r.definition, { massOverride: -1 }), (e) => e.code === 'InvalidInput');
    doc.undo();
    m = doc.massProperties();
    relClose(m.mass.mass, kg(plateVolume), 1e-9, 'mass by density after undo');
  });
});

test('clearance of two parts equals the gap; threshold, contacts, undo of the setting', () => {
  withDoc('Clearance', (doc) => {
    insert(doc, 'block.json', 'Housing', [0, 0, 0], { fixed: true });
    insert(doc, 'plate.json', 'Plate', [-10, 0, 25]); // gap 5 mm over the housing top z = 20
    let r = doc.clearance({ threshold: 6 });
    assert.equal(r.violations, 1);
    close(r.pairs[0].distance, 5, 1e-6, 'gap');
    assert.equal(r.minimum !== null && Math.abs(r.minimum - 5) < 1e-6, true);
    r = doc.clearance({ threshold: 4 });
    assert.equal(r.violations, 0);
    const d = doc.minimumDistance({ members: [[1]] }, { members: [[2]] });
    close(d.distance, 5, 1e-6, 'minimum distance');
    doc.setAnalysisSettings({ clearanceThreshold: 7 });
    assert.equal(doc.state().analysis.clearanceThreshold, 7);
    assert.equal(doc.clearance().threshold, 7);
    doc.undo();
    assert.equal(doc.state().analysis.clearanceThreshold, 1);
    doc.redo();
    assert.equal(doc.state().analysis.clearanceThreshold, 7);
    assert.throws(() => doc.setAnalysisSettings({ clearanceThreshold: -1 }), (e) => e.code === 'InvalidInput');
  });
});

test('hole coaxiality: offset between holes of two plates, equal diameters', () => {
  withDoc('Coaxiality', (doc) => {
    insert(doc, 'block.json', 'Housing', [0, 0, 0], { fixed: true });
    // Plate holes land 0.4 mm off the housing holes (15, 30) and (65, 30).
    insert(doc, 'plate.json', 'Plate', [-9.6, 0, 20]);
    const r = doc.coaxiality({ tolerance: 0.1 });
    assert.equal(r.deviations, 2);
    assert.equal(r.pairs.length, 2);
    for (const p of r.pairs) {
      close(p.offset, 0.4, 1e-6, 'offset');
      assert.equal(p.offsetExceeded, true);
      assert.equal(p.diameterDiffers, false);
      close(p.diameterA, 11, 1e-6, 'diameter');
    }
    const ok = doc.coaxiality({ tolerance: 0.5 });
    assert.equal(ok.deviations, 0);
  });
});

test('interference classes: overlap volume is the product of the overlap lengths, sorted by volume', () => {
  withDoc('Interference', (doc) => {
    insert(doc, 'plate.json', 'A', [0, 0, 0], { fixed: true });
    insert(doc, 'plate.json', 'B', [0, 0, 10]);
    insert(doc, 'plate.json', 'C', [0, 0, 17]);
    const r = doc.interference({ sortByVolume: true });
    const interfering = r.pairs.filter((p) => p.kind === 'interference');
    assert.equal(interfering.length, 3);
    // Same holes in the same place, so the overlap of z layers is solid: layer area x overlap height.
    const names = (p) => [r.parts[p.a].pathName, r.parts[p.b].pathName].sort().join('');
    const expected = { BC: 13, AB: 10, AC: 3 };
    assert.deepEqual(interfering.map(names), ['BC', 'AB', 'AC']);
    for (const p of interfering) relClose(p.volume, plateSlab * expected[names(p)], 1e-6, `volume ${names(p)}`);
  });
  withDoc('Coincident', (doc) => {
    insert(doc, 'block.json', 'Housing', [0, 0, 0], { fixed: true });
    insert(doc, 'plate.json', 'Plate', [-10, 0, 20]); // plate holes coincide with the housing holes
    const plain = doc.interference({ reportTouching: true });
    assert.equal(plain.pairs.filter((p) => p.kind === 'touching').length, 1);
    const sep = doc.interference({ reportTouching: true, separateCoincidentFaces: true });
    const co = sep.pairs.filter((p) => p.kind === 'coincidentFaces');
    assert.equal(co.length, 1);
    // Housing top 80 x 60 minus its holes (the plate holes coincide with two of them).
    relClose(co[0].coincidentArea, 80 * 60 - PI * 100 - 2 * PI * 5.5 * 5.5, 1e-6, 'coincident area');
  });
});

test('format v8: mass override and thresholds survive save and load; defaults are not written', () => {
  const text = withDoc('Save', (doc) => {
    const r = insert(doc, 'plate.json', 'Plate', [0, 0, 0], { fixed: true });
    assert.equal(JSON.parse(doc.save()).analysis, undefined);
    doc.setProperties(r.definition, { massOverride: 1.25 });
    doc.setAnalysisSettings({ coaxialityTolerance: 0.25, fastenerFilter: true });
    return doc.save();
  });
  const json = JSON.parse(text);
  assert.equal(json.version, 8);
  assert.equal(json.analysis.coaxialityTolerance, 0.25);
  const loaded = assembly.loadDocument(text);
  try {
    const state = loaded.document.state();
    assert.equal(state.analysis.coaxialityTolerance, 0.25);
    assert.equal(state.analysis.fastenerFilter, true);
    close(loaded.document.massProperties().mass.mass, 1.25, 1e-12, 'mass override after load');
  } finally {
    loaded.document.dispose();
  }
});
