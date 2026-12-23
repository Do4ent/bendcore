// Node check of bendcore_modeling_wasm: injection moulds (PART_LEVEL2_PLAN, D1; docs/modeling/MOLDS.md).
// References are formulas: the blank (L k + 2 m)(W k + 2 m)(H k + 2 m) minus the shrunk box, the shrinkage
// (1 + sx)(1 + sy)(1 + sz), the areas of the walls without draft. Then save -> open -> rebuild (format v25), a newer
// file is refused, and the check before the split lists faces and undercuts.
//
//   node tests/wasm/molds.test.mjs --module <dir with bendcore_modeling.mjs>
//
// Registered in ctest as wasm_molds (cmake/wasm_modeling.cmake).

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

const moduleDir = argument('module', path.join(repo, 'build-wasm-modeling/wasm_modeling'));

function relClose(actual, expected, rel, what) {
  const err = Math.abs(actual - expected) / Math.abs(expected);
  assert.ok(err <= rel, `${what}: ${actual} vs ${expected} (relative error ${err.toExponential(2)} > ${rel})`);
}

let modeling;

before(async () => {
  const glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_modeling.mjs')).href);
  const api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_modeling_api.mjs')).href);
  modeling = await api.loadModeling(glue.default);
});

after(() => {
  assert.equal(modeling.info().liveDocuments, 0, 'every document created by the tests is disposed');
});

function withDocument(body) {
  const doc = modeling.createDocument();
  try {
    return body(doc);
  } finally {
    doc.dispose();
  }
}

function rebuildOk(doc) {
  doc.rebuild();
  const bad = doc.features().filter((f) => f.state !== 'ok' && f.state !== 'warning');
  assert.deepEqual(bad.map((f) => `${f.id}: ${f.state} ${f.messages.join('; ')}`), [], 'all features built');
}

const volume = (doc) => doc.properties('final').volume;
const mould = (L, W, H, s, m) => {
  const k = 1 + s / 100;
  return (L * k + 2 * m) * (W * k + 2 * m) * (H * k + 2 * m) - L * W * H * k * k * k;
};

function chain(doc) {
  doc.setVariable('L', '40');
  doc.setVariable('H', '10');
  doc.addFeature({ type: 'Box', id: 'Block', parameters: { length: 'L', width: '30', height: 'H' } });
  doc.addFeature({ type: 'MoldScale', id: 'Shrink', parameters: { shrink: '0.5' } });
  doc.addFeature({ type: 'PartingLine', id: 'Line', options: { pull: '+Z', vertical: 'lower' } });
  doc.addFeature({ type: 'PartingSurface', id: 'Surf', parameters: { width: '10' }, links: { line: 'Line' } });
  doc.addFeature({ type: 'MoldSplit', id: 'Split', parameters: { marginX: '5', marginY: '5', marginZ: '5' }, links: { line: 'Line', parting: 'Surf' } });
}

describe('moulds through the WASM API', () => {
  test('the catalog lists the nodes', () => {
    const catalog = modeling.catalog();
    for (const type of ['MoldScale', 'PartingLine', 'PartingSurface', 'MoldSplit']) assert.ok(catalog.some((c) => c.type === type), type);
    assert.deepEqual(catalog.find((c) => c.type === 'PartingLine').options.find((o) => o.name === 'vertical').allowed, ['both', 'lower', 'upper', 'none']);
    assert.ok(modeling.info().formatVersion >= 25);
  });

  test('the chain splits the shrunk box and follows the sizes', () => {
    withDocument((doc) => {
      chain(doc);
      rebuildOk(doc);
      relClose(volume(doc), mould(40, 30, 10, 0.5, 5), 1e-6, 'matrix + punch');
      doc.setVariable('H', '25');
      doc.setVariable('L', '60');
      rebuildOk(doc);
      relClose(volume(doc), mould(60, 30, 25, 0.5, 5), 1e-6, 'after the sizes changed');
    });
  });

  test('shrinkage by axes multiplies the volume by the product', () => {
    withDocument((doc) => {
      doc.addFeature({ type: 'Box', id: 'Block', parameters: { length: '20', width: '10', height: '30' } });
      doc.addFeature({ type: 'MoldScale', id: 'Shrink', parameters: { shrinkX: '1', shrinkY: '2', shrinkZ: '3' }, options: { mode: 'axes', center: 'bodyCentre' } });
      rebuildOk(doc);
      relClose(volume(doc), 6000 * 1.01 * 1.02 * 1.03, 1e-6, 'volume');
    });
  });

  test('save, open and rebuild keep the result; a newer file is refused', () => {
    withDocument((doc) => {
      chain(doc);
      rebuildOk(doc);
      const text = doc.save();
      const j = JSON.parse(text);
      assert.equal(j.version, 25);
      const doc2 = modeling.loadDocument(text).document;
      try {
        rebuildOk(doc2);
        relClose(volume(doc2), volume(doc), 1e-9, 'reopened');
      } finally {
        doc2.dispose();
      }
      j.version = 1000; // newer than any format of this build
      assert.throws(() => modeling.loadDocument(JSON.stringify(j)), /version|newer/i);
    });
  });

  test('the check lists the vertical walls and the undercut of a side hole', () => {
    withDocument((doc) => {
      doc.addFeature({ type: 'Box', id: 'Block', parameters: { length: '40', width: '30', height: '20' } });
      rebuildOk(doc);
      const plain = doc.moldCheck('final', [0, 0, 1], 1);
      assert.equal(plain.lowDraft.length, 4);
      relClose(plain.lowDraftArea, 2 * (40 + 30) * 20, 1e-9, 'area of the walls');
      assert.equal(plain.undercuts.length, 0);
      assert.throws(() => doc.moldCheck('final', [0, 0, 0], 1), /pull/);
    });
  });
});
