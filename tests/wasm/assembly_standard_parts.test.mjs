// Standard parts in the assembly (docs/assembly/FASTENERS.md, sections 10–13): the catalogue of
// bearings, retaining rings and seals, the insertion of components, one definition per
// designation, mass = volume × density and the BOM rows, mate references («Ось», «Упор»),
// save / load, errors. Analytic expectations: the O-ring is a torus (2π²Rr²).
//
//   node tests/wasm/assembly_standard_parts.test.mjs --module <dir>
//
// Run for the single-threaded module and for the -mt module; registered in ctest as
// wasm_assembly_standard_parts (cmake/wasm_assembly.cmake).

import assert from 'node:assert/strict';
import path from 'node:path';
import { after, before, describe, test } from 'node:test';
import { fileURLToPath, pathToFileURL } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const repo = path.resolve(here, '../..');
const i = process.argv.indexOf('--module');
const moduleDir = path.resolve(i >= 0 ? process.argv[i + 1] : path.join(repo, 'build-wasm-all/wasm_assembly'));

let kernel;
before(async () => {
  const glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_assembly.mjs')).href);
  const api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_assembly_api.mjs')).href);
  kernel = await api.loadAssembly(glue.default, { bendcoreThreads: 4 });
});
after(() => {
  assert.equal(kernel.info().liveDocuments, 0, 'every document is disposed');
  setTimeout(() => process.exit(process.exitCode ?? 0), 100).unref();
});

const near = (a, b, rel = 1e-7) => assert.ok(Math.abs(a - b) <= rel * Math.abs(b), `${a} != ${b}`);

describe('standard parts', () => {
  test('the catalogue lists every family as unverified', () => {
    const catalog = kernel.standardPartCatalog();
    assert.equal(catalog.length, 13);
    for (const f of catalog) {
      assert.equal(f.verified, false, f.id);
      assert.ok(f.designations.length > 0, f.id);
    }
  });

  test('every family builds its first size', () => {
    for (const f of kernel.standardPartCatalog()) {
      const d = kernel.describeStandardPart({ family: f.id, designation: f.designations[0] });
      assert.ok(d.mass > 0 && d.volume > 0, f.id);
      near(d.mass, d.volume * 1e-9 * d.density);
      assert.ok(d.mateReferences.includes('Ось'), f.id);
    }
  });

  test('O-ring volume is the torus formula', () => {
    const d = kernel.describeStandardPart({ family: 'o-ring', designation: '20x3.55' });
    near(d.volume, 2 * Math.PI ** 2 * ((20 + 3.55) / 2) * (3.55 / 2) ** 2);
    assert.equal(d.material, 'Резина НБК (NBR 70 Shore A)');
  });

  test('insertion shares the definition, the BOM counts, the document reloads', () => {
    const doc = kernel.createDocument('Bearings');
    const a = doc.insertStandardPart({ family: 'needle', designation: 'NA4905', fixed: true });
    const b = doc.insertStandardPart({ family: 'needle', designation: 'NA4905', beside: true });
    assert.equal(b.definition, a.definition);
    assert.notEqual(b.occurrence, a.occurrence);
    doc.insertStandardPart({ family: 'circlip-shaft-gost', designation: '25', beside: true });
    const bom = doc.bom();
    assert.equal(bom.rows.length, 2);
    const needle = bom.rows.find((r) => r.name === 'Подшипник NA4905 ISO 1206');
    assert.equal(needle.quantity, 2);
    const mass = kernel.describeStandardPart({ family: 'needle', designation: 'NA4905' }).mass;
    near(needle.unitMass, mass);
    near(needle.totalMass, 2 * mass);
    const text = doc.save();
    const loaded = kernel.loadDocument(text).document;
    near(loaded.bom().totalMass, bom.totalMass);
    loaded.dispose();
    doc.dispose();
  });

  test('unknown family or size is refused and the document is unchanged', () => {
    const doc = kernel.createDocument('Errors');
    assert.throws(() => doc.insertStandardPart({ family: 'nope', designation: '1' }), (e) => e.code === 'InvalidInput');
    assert.throws(() => doc.insertStandardPart({ family: 'lip-seal', designation: '1x2x3' }), (e) => e.code === 'Unsupported');
    assert.equal(doc.state().occurrences.length, 0);
    doc.dispose();
  });
});
