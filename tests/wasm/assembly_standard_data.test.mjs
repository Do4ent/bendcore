// Standard tables and materials in the assembly module (docs/assembly/STANDARD_DATA.md): the status
// of the rows, a table of the user with its schema report, the update of an inserted part and the
// materials of the user level. The O-ring is a torus, 2π²Rr².
//
//   node tests/wasm/assembly_standard_data.test.mjs --module <dir>

import fs from 'node:fs';
import assert from 'node:assert/strict';
import path from 'node:path';
import { after, before, test } from 'node:test';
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
after(() => setTimeout(() => process.exit(process.exitCode ?? 0), 100).unref());

/** The built-in o-ring table with its first row only, the section changed to d2. */
function oRingTable(d2) {
  const table = JSON.parse(fs.readFileSync(path.join(repo, 'data/standards/o-ring.json'), 'utf8'));
  table.rows = table.rows.slice(0, 1);
  table.rows[0].values.d2 = d2;
  return JSON.stringify(table);
}
const torus = (d1, d2) => 2 * Math.PI ** 2 * ((d1 + d2) / 2) * (d2 / 2) ** 2;
const near = (a, b) => assert.ok(Math.abs(a - b) <= 1e-6 * b, `${a} != ${b}`);

test('a user table changes the row, the inserted ring is updated, the level is removed', () => {
  const spec = { family: 'o-ring', designation: '10x1.8' };
  const row = () => kernel.standardPartCatalog().find((f) => f.id === 'o-ring').rows['10x1.8'];
  assert.deepEqual(row(), { verified: false, level: 'builtin' });
  const doc = kernel.createDocument('data');
  try {
    doc.insertStandardPart({ ...spec, fixed: true });
    assert.deepEqual(doc.outdatedStandardParts(), []);

    const refused = kernel.loadStandardTable('user', oRingTable(-1));
    assert.equal(refused.ok, false);
    assert.ok(refused.errors.length > 0);

    const report = kernel.loadStandardTable('user', oRingTable(2));
    assert.deepEqual([report.ok, report.tableId, report.replaced, report.added], [true, 'o-ring', 1, 0]);
    assert.equal(row().level, 'user');
    near(kernel.describeStandardPart(spec).volume, torus(10, 2));
    assert.equal(doc.outdatedStandardParts().length, 1);
    const result = doc.updateStandardParts();
    assert.equal(result.updated.length, 1);
    assert.deepEqual([result.failed, result.brokenMates], [[], []]);
    assert.deepEqual(doc.outdatedStandardParts(), []);
    near(doc.massProperties().volume, torus(10, 2));
    assert.ok(JSON.parse(doc.save()).version >= 33, 'format version 33 or newer');
  } finally {
    kernel.clearStandardTables('user');
    doc.dispose();
  }
  near(kernel.describeStandardPart(spec).volume, torus(10, 1.8));
});

test('materials of the user level over the built-in ones', () => {
  const base = kernel.materials();
  assert.equal(base.length, 21);
  const own = { id: 'user_x', name: 'X', category: 'steel', density_kg_m3: 7700, color: '#101010', source: 'test', verified: false, designation: 'X', standard: 'ГОСТ 1', edition: '2000' };
  const text = (m) => JSON.stringify({ format: 'bendcore-materials', version: 2, materials: [m] });
  assert.equal(kernel.loadMaterials('user', text(own)), 1);
  const added = kernel.materials().find((m) => m.id === 'user_x');
  assert.deepEqual([added.level, added.density, added.designation], ['user', 7700, 'X ГОСТ 1-2000']);
  assert.throws(() => kernel.loadMaterials('user', text({ ...own, density_kg_m3: -1 })));
  assert.equal(kernel.materials().length, 22, 'a refused library changes nothing');
  kernel.loadMaterials('user', '');
  assert.equal(kernel.materials().length, 21);
});
