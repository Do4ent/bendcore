// Node check of the harnesses (stage E2; docs/assembly/HARNESS.md). Independent references: the wire length
// (straights + R * alpha), the bundle diameter k sqrt(sum d^2), the branch lengths of the flat development.
//
//   node tests/wasm/assembly_harness.test.mjs --module <dir with bendcore_assembly.mjs>

import assert from 'node:assert/strict';
import path from 'node:path';
import { after, before, describe, test } from 'node:test';
import { fileURLToPath, pathToFileURL } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const repo = path.resolve(here, '../..');

function argument(name, fallback) {
  const i = process.argv.indexOf(`--${name}`);
  return i >= 0 && i + 1 < process.argv.length ? path.resolve(process.argv[i + 1]) : fallback;
}

const assemblyDir = argument('module', path.join(repo, 'build-wasm-all/wasm_assembly'));
const near = (a, b, tol = 1e-6) => Math.abs(a - b) <= tol;
const harness = (extra = {}) =>
  JSON.stringify({
    wires: [1, 2, 3].map((n) => ({ name: String(n), section: 1, color: 'red', from: `X1:${n}`, to: `X2:${n}` })),
    branches: [{ from: 'X1', to: 'X2', via: [[500, 0, 0]] }],
    bendRadius: 50,
    ...extra,
  });

let assembly;

before(async () => {
  const glue = await import(pathToFileURL(path.join(assemblyDir, 'bendcore_assembly.mjs')).href);
  const api = await import(pathToFileURL(path.join(assemblyDir, 'bendcore_assembly_api.mjs')).href);
  assembly = await api.loadAssembly(glue.default);
});

after(() => {
  assert.equal(assembly.info().liveDocuments, 0, 'every assembly document created by the tests is disposed');
});

function withDoc(body) {
  const doc = assembly.createDocument('Harness');
  try {
    doc.insertConnector({ params: JSON.stringify({ type: 'rect-1x4', position: [0, 0, 0], direction: [1, 0, 0] }) });
    doc.insertConnector({ params: JSON.stringify({ type: 'rect-1x4', position: [500, 300, 0], direction: [0, -1, 0] }) });
    return body(doc);
  } finally {
    doc.dispose();
  }
}

describe('harnesses', () => {
  test('the catalogue is not verified', () => {
    const c = assembly.harnessCatalog();
    assert.equal(c.verified, false);
    assert.equal(c.wires.find((w) => w.section === 1).diameter, 2.7);
    assert.ok(c.connectors.some((t) => t.id === 'rect-1x4' && t.contacts === 4));
  });

  test('lengths, diameter, connection table, flat development, undo and file', () => {
    withDoc((doc) => {
      const { harness: id, state } = doc.createHarness({ params: harness() });
      assert.deepEqual(state.connectors.map((c) => c.name), ['X1', 'X2']);
      assert.equal(state.harnesses.length, 1);
      const report = doc.harnessReport(id);
      const length = 450 + 25 * Math.PI + 250;
      for (const w of report.wires) assert.ok(near(w.length, length) && near(w.cut, length * 1.05 + 60));
      assert.ok(near(report.branches[0].diameter, 1.2 * 2.7 * Math.sqrt(3)));
      assert.ok(report.csvExport.ru.includes('X1:3;X2:3;778.5;877.5'));
      assert.ok(report.flat.svg.includes('<svg') && report.flat.dxf.includes('EOF'));
      doc.updateHarness({ harness: id, params: harness({ bendRadius: 5 }) });
      assert.equal(doc.harnessReport(id).notes.length, 1);
      doc.undo();
      assert.equal(doc.harnessReport(id).notes.length, 0);
      assert.throws(() => doc.createHarness({ params: harness({ packing: 0.5 }) }), /packing/);
      const file = JSON.parse(doc.save());
      assert.ok(file.version >= 29);
      assert.equal(file.connectors.length, 2);
      assert.equal(file.harnesses.length, 1);
    });
  });
});
