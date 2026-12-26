// Standard parts in the assembly (docs/assembly/FASTENERS.md, sections 10–13): the catalogue of
// bearings, retaining rings and seals, the insertion of components, one definition per
// designation, mass = volume × density and the BOM rows, mate references («Ось», «Упор»),
// save / load, errors. Analytic expectations: the O-ring is a torus (2π²Rr²).
//
//   node tests/wasm/assembly_standard_parts.test.mjs --module <dir>
//
// Run for the single-threaded module and for the -mt module; registered in ctest as
// wasm_assembly_standard_parts (cmake/wasm_assembly.cmake).

import fs from 'node:fs';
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
    assert.equal(catalog.length, 32);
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
      // A spring has no cylindrical or planar face for an axis (compression: the ground end).
      if (f.id === 'spring-compression') assert.deepEqual(d.mateReferences, ['Упор']);
      else if (f.id === 'spring-extension') assert.deepEqual(d.mateReferences, []);
      else assert.ok(d.mateReferences.includes('Ось'), f.id);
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

  test('lengths: the series of the catalogue, the default, a chosen length and a wrong one', () => {
    const catalog = kernel.standardPartCatalog();
    const rivets = catalog.find((f) => f.id === 'rivet-round');
    assert.ok(rivets.lengths['5'].includes(16));
    assert.ok(rivets.lengths['5'].includes(rivets.defaultLengths['5']));
    assert.deepEqual(catalog.find((f) => f.id === 'castle-nut').lengths, {});
    const d = kernel.describeStandardPart({ family: 'rivet-round', designation: '5', length: 16 });
    assert.equal(d.designation, 'Заклёпка 5×16 ГОСТ 10299-80');
    // Shank plus the spherical head D 8.8, H 3.
    const R = (4.4 ** 2 + 9) / 6;
    near(d.volume, Math.PI * 6.25 * 16 + (Math.PI * 9 * (3 * R - 3)) / 3);
    assert.throws(() => kernel.describeStandardPart({ family: 'rivet-round', designation: '5', length: 17 }),
      (e) => e.code === 'Unsupported');
    assert.throws(() => kernel.describeStandardPart({ family: 'castle-nut', designation: '6', length: 10 }),
      (e) => e.code === 'InvalidInput');
  });

  test('the spherical roller bearing of GOST 5721 is in the catalogue under both designations', () => {
    const family = kernel.standardPartCatalog().find((f) => f.id === 'spherical-roller');
    assert.ok(family);
    assert.equal(family.designations.length, 16);
    const a = kernel.describeStandardPart({ family: 'spherical-roller', designation: '3505' });
    const b = kernel.describeStandardPart({ family: 'spherical-roller', designation: '22205' });
    assert.equal(a.designation, 'Подшипник 3505 ГОСТ 5721-75');
    assert.equal(a.equivalentDesignation, 'Подшипник 22205 ISO 15');
    assert.equal(b.designation, a.designation);
    assert.deepEqual(a.mateReferences, ['Ось', 'Упор']);
    assert.equal(a.dimensions.D, 52);
    assert.equal(a.dimensions.B, 18);
    assert.ok(a.mass > 0);
  });

  test('a library table makes the sizes of a washer: volumes pi/4 (D^2 - d^2) s, errors name the variable', () => {
    const fixtures = path.join(repo, 'tests/assembly-fixtures');
    const part = fs.readFileSync(path.join(fixtures, 'library_washer.json'), 'utf8');
    const table = fs.readFileSync(path.join(fixtures, 'library_washer_table.json'), 'utf8');
    const source = 'library/Шайба.part.json';
    assert.throws(() => kernel.describeLibraryPart(part), /configuration table/);
    const text = kernel.applyLibraryTable(part, table, source);
    const info = kernel.describeLibraryPart(text);
    assert.deepEqual(info.configurations.map((c) => c.designation), ['Ш6', 'Ш8', 'Ш10']);
    assert.deepEqual(info.mateReferences, ['Ось', 'Упор']);
    // Applying the table again to the result gives the same document.
    assert.equal(kernel.applyLibraryTable(text, table, source), text);
    kernel.registerPartSource(source, text);
    // DefinitionInfo.partSource is the name of the source; its text is read by name (the project set needs it).
    assert.equal(kernel.partSourceText(source), text);
    assert.equal(kernel.partSourceText('library/нет.part.json'), null);
    const doc = kernel.createDocument('Washers');
    const sizes = { Ш6: [12, 6.4, 1.6], Ш8: [16, 8.4, 1.6], Ш10: [20, 10.5, 2] };
    const expected = [];
    let first = true;
    for (const [configuration, [D, d, s]] of Object.entries(sizes)) {
      doc.insertPart({ name: 'Шайба', data: text, source, configuration, fixed: first, beside: !first });
      first = false;
      expected.push((Math.PI / 4) * (D * D - d * d) * s);
    }
    assert.ok(doc.state().definitions.some((d) => d.partSource === source));
    const volumes = doc.bom().rows.map((r) => r.unitVolume).sort((x, y) => x - y);
    expected.sort((x, y) => x - y);
    for (let k = 0; k < 3; k += 1) near(volumes[k], expected[k]);
    doc.dispose();
    // An unknown variable is an error that names the key and the row; another tableId is refused.
    const wrongKey = JSON.parse(table);
    wrongKey.rows[1].values.width = 3;
    assert.throws(() => kernel.applyLibraryTable(part, JSON.stringify(wrongKey), source), /"width"/);
    assert.throws(() => kernel.applyLibraryTable(part, table, 'library/Втулка.part.json'), /tableId/);
    const standard = JSON.parse(table);
    standard.format = 'bendcore-standard-table';
    assert.throws(() => kernel.applyLibraryTable(part, JSON.stringify(standard), source), /format/);
  });

  test('a part with configurations and mate references is a library part and is inserted by size', () => {
    const fixtures = path.join(repo, 'tests/assembly-fixtures');
    const text = fs.readFileSync(path.join(fixtures, 'library_block.json'), 'utf8');
    const info = kernel.describeLibraryPart(text);
    assert.deepEqual(info.mateReferences, ['Ось', 'Упор']);
    assert.deepEqual(info.configurations.map((c) => c.designation), ['РЦ.080.00.010', '-01', '-02']);
    const noReferences = fs.readFileSync(path.join(fixtures, 'configured_block.json'), 'utf8');
    assert.throws(() => kernel.describeLibraryPart(noReferences), /mate reference/);
    assert.throws(() => kernel.describeLibraryPart(fs.readFileSync(path.join(fixtures, 'plate.json'), 'utf8')), /configuration table/);

    kernel.registerPartSource('library/Брусок.part.json', text);
    const doc = kernel.createDocument('Library');
    const first = doc.insertPart({ name: 'Брусок', data: text, source: 'library/Брусок.part.json', configuration: '-01', fixed: true });
    const second = doc.insertPart({ name: 'Брусок', data: text, source: 'library/Брусок.part.json', configuration: '-01', beside: true, matchReferences: true });
    assert.equal(second.definition, first.definition);
    assert.equal(second.referenceMates.mates.length, 2);
    // Configuration -01: 80 x 50 x 30 aluminium with the hole; -02 is a different definition.
    const third = doc.insertPart({ name: 'Брусок', data: text, source: 'library/Брусок.part.json', configuration: '-02', beside: true });
    assert.notEqual(third.definition, first.definition);
    const volumes = doc.bom().rows.map((r) => r.unitVolume).sort((x, y) => x - y);
    assert.ok(volumes[1] > volumes[0], `${volumes}`);
    const saved = doc.save();
    const loaded = kernel.loadDocument(saved).document;
    assert.equal(loaded.state().occurrences.length, 3);
    near(loaded.bom().totalMass, doc.bom().totalMass);
    loaded.dispose();
    doc.dispose();
  });
});
