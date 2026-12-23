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
