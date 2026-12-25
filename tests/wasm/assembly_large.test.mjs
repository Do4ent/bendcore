// Node check of the large-assembly functions in bendcore_assembly_wasm
// (docs/assembly/LARGE_ASSEMBLIES.md): geometry cache in the file (format v23), lightweight open
// without parsing B-rep, cached meshes with levels of detail, exclusion rules and
// representations, shrinkwrap and the supplier STEP export.
// Parts: tests/assembly-fixtures/block.json (80 x 60 x 20 with a bore and two holes) and
// plate.json (100 x 60 x 20 with two holes): their boxes are written out here.
//
//   node tests/wasm/assembly_large.test.mjs --module <dir with bendcore_assembly.mjs>
//
// Registered in ctest as wasm_assembly_large (cmake/wasm_assembly.cmake).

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

function scene(doc) {
  const block = doc.insertPart({ name: 'Block', format: 'part-json', data: fixture('block.json'), placement: { position: [0, 0, 0] }, fixed: true });
  const plate = doc.insertPart({ name: 'Plate', format: 'part-json', data: fixture('plate.json'), placement: { position: [-150, 0, 0] } });
  return { block: block.occurrence, plate: plate.occurrence };
}

test('lightweight open, cached levels of detail and the same file again', () => {
  const doc = assembly.createDocument('Large');
  let text;
  try {
    scene(doc);
    text = doc.save({ geometryCache: true });
  } finally {
    doc.dispose();
  }
  assert.ok(JSON.parse(text).version >= 23, 'format version 23 or newer');
  const { document: light } = assembly.loadDocument(text, { lightweight: true });
  try {
    assert.equal(light.state().pendingGeometry, 2);
    const tess = light.tessellate({ lod: true });
    assert.equal(tess.occurrences.length, 2);
    const meshes = Object.values(tess.meshes);
    assert.equal(meshes.length, 2);
    for (const m of meshes) {
      assert.equal(m.lods.length, 2, 'three levels of detail');
      assert.ok(m.lods[1].indices.length <= m.indices.length);
      assert.equal(m.box.length, 6);
    }
    // The placements and the meshes did not parse any B-rep, and saving writes the same text.
    assert.equal(light.state().pendingGeometry, 2);
    assert.equal(light.save({ geometryCache: true }), text);
    light.loadGeometry();
    assert.equal(light.state().pendingGeometry, 0);
    assert.equal(light.tessellate({ lod: true, skip: Object.keys(tess.meshes) }).occurrences.length, 2);
  } finally {
    light.dispose();
  }
});

test('rules, representation, shrinkwrap and supplier export', () => {
  const doc = assembly.createDocument('Simplify');
  try {
    const { block, plate } = scene(doc);
    // Diagonals: block sqrt(80^2 + 60^2 + 20^2) = 101.98, plate sqrt(100^2 + 60^2 + 20^2) = 118.32.
    const small = doc.evaluateRules({ minSize: 110 });
    assert.deepEqual(small, [{ path: [block], reason: 'small' }]);
    const id = doc.setRepresentation({ name: 'No block', rules: { minSize: 110 } });
    assert.equal(doc.state().representations[0].rules.minSize, 110);
    doc.removeRepresentation(id);
    assert.equal(doc.state().representations.length, 0);
    const supplier = doc.exportSupplierStep({ rules: { minSize: 110 }, minFeature: 40 });
    assert.equal(supplier.parts, 1);
    assert.ok(supplier.featuresRemoved >= 2, `holes removed: ${supplier.featuresRemoved}`);
    assert.match(supplier.step, /^ISO-10303-21;/);
    const wrap = doc.shrinkwrap(plate, { minFeature: 40 });
    // The plate without its holes is a box 100 x 60 x 20.
    assert.ok(Math.abs(wrap.volume - 100 * 60 * 20) < 1e-3, `envelope volume ${wrap.volume}`);
    const occurrences = doc.state().occurrences;
    assert.equal(occurrences.find((o) => o.id === plate).suppressed, true);
    assert.equal(occurrences.some((o) => o.id === wrap.occurrence), true);
    doc.undo();
    assert.equal(doc.state().occurrences.length, 2);
  } finally {
    doc.dispose();
  }
});

// Part files in the lightweight mode (format v36): the hash of the file text is saved and compared, nothing is parsed.
function thicker(text) {
  const doc = JSON.parse(text);
  doc.features.find((f) => f.id === 'Body').parameters.distance = '30';  // 20 -> 30 mm
  return JSON.stringify(doc);
}

test('a changed part file is found by its hash, the cache is renewed by an undo step', () => {
  const plate = fixture('plate.json');
  assembly.registerPartSource('large-plate.json', plate);
  const doc = assembly.createDocument('Files');
  let text;
  try {
    doc.insertPart({ name: 'Plate', format: 'part-json', data: plate, source: 'large-plate.json', fixed: true });
    text = doc.save({ geometryCache: true });
  } finally {
    doc.dispose();
  }
  const saved = JSON.parse(text);
  assert.ok(saved.version >= 36, 'format version 36 or newer');
  assert.equal(typeof saved.definitions[0].sourceHash, 'string');
  const { document: light } = assembly.loadDocument(text, { lightweight: true });
  try {
    assert.equal(light.state().pendingGeometry, 1);
    assert.deepEqual(light.externalChanges(), [], 'the file did not change');
    assembly.registerPartSource('large-plate.json', thicker(plate));  // another editor saved the part
    const changes = light.externalChanges();
    assert.equal(changes.length, 1);
    assert.equal(changes[0].kind, 'part');
    assert.equal(changes[0].state, 'Changed');
    assert.equal(changes[0].source, 'large-plate.json');
    assert.equal(light.state().pendingGeometry, 1, 'the check did not parse the B-rep');
    assert.equal(light.state().externalChanges.length, 1, 'state() lists it for the page');
    const report = light.reloadPart(changes[0].definition);
    assert.deepEqual(report.broken, []);
    assert.deepEqual(light.externalChanges(), []);
    assert.equal(light.state().pendingGeometry, 0);
    const box = Object.values(light.tessellate({ lod: true }).meshes)[0].box;
    assert.ok(Math.abs(box[5] - box[2] - 30) < 1e-6, `thickness ${box[5] - box[2]}`);
    // The saved file carries the new hash and the new cache: opened lightweight, the part is not a change.
    const again = assembly.loadDocument(light.save({ geometryCache: true }), { lightweight: true }).document;
    try {
      assert.deepEqual(again.externalChanges(), []);
    } finally {
      again.dispose();
    }
    light.undo();  // the old cache and the old hash come back: the file is a change again
    assert.equal(light.externalChanges().length, 1);
  } finally {
    light.dispose();
  }
});

test('a shrinkwrap shell becomes stale when what it wraps changes and is updated by one undo step', () => {
  const plate = fixture('plate.json');
  assembly.registerPartSource('large-plate.json', plate);
  const doc = assembly.createDocument('Shell');
  try {
    const p = doc.insertPart({ name: 'Plate', format: 'part-json', data: plate, source: 'large-plate.json', fixed: true });
    const wrap = doc.shrinkwrap(p.occurrence, { minFeature: 40 });
    assert.ok(Math.abs(wrap.volume - 100 * 60 * 20) < 1e-3);
    const shell = doc.state().occurrences.find((o) => o.id === wrap.occurrence).definition;
    assert.deepEqual(doc.state().shrinkwraps.map((w) => [w.definition, w.state, w.stale]), [[shell, 'current', false]]);
    // The part file changes and is read again: the composition under the source is another one.
    assembly.registerPartSource('large-plate.json', thicker(plate));
    const change = doc.externalChanges()[0];
    doc.reloadPart(change.definition);
    assert.deepEqual(doc.state().shrinkwraps.map((w) => [w.state, w.stale]), [['stale', true]]);
    const updated = doc.updateShrinkwrap(shell);
    assert.ok(Math.abs(updated.volume - 100 * 60 * 30) < 1e-3, `updated envelope volume ${updated.volume}`);
    assert.deepEqual(doc.state().shrinkwraps.map((w) => w.state), ['current']);
    doc.undo();
    assert.deepEqual(doc.state().shrinkwraps.map((w) => w.state), ['stale']);
    // The shell is in the file with its record; a file read again keeps it stale.
    const back = assembly.loadDocument(doc.save()).document;
    try {
      assert.deepEqual(back.state().shrinkwraps.map((w) => w.state), ['stale']);
    } finally {
      back.dispose();
    }
    assert.throws(() => doc.updateShrinkwrap(999), /not a shrinkwrap shell|unknown|not a part/);
  } finally {
    doc.dispose();
  }
});
