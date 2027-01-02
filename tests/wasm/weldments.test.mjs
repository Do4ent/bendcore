// Node check of bendcore_modeling_wasm: weldments (PART_LEVEL2_PLAN C2b; docs/modeling/FRAMES.md sections 8, 9).
// End caps, a gusset, a plate and welds on a frame along a 3D rectangle: the cut list rows of the parts, the weld
// list with the GOST 2.312 texts, a rebuild after a change of a variable, errors, file v24. References are
// formulas: cap mass = area x t x 7850, gusset a*b*t/2, plate L*W*t, fillet weld k^2*L/2.
//
//   node tests/wasm/weldments.test.mjs --module <dir with bendcore_modeling.mjs>
//
// Registered in ctest as wasm_weldments (cmake/wasm_modeling.cmake).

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
let modeling;

before(async () => {
  const glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_modeling.mjs')).href);
  const api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_modeling_api.mjs')).href);
  modeling = await api.loadModeling(glue.default);
});

after(() => {
  assert.equal(modeling.info().liveDocuments, 0, 'every document created by the tests is disposed');
});

const feature = (doc, id) => doc.features().find((f) => f.id === id);
const pt = (x, y, z) => ({ x: String(x), y: String(y), z: String(z) });
const con = (type, a, b = -1, value = '0', name) => ({ type, a, b, value, ...(name ? { name } : {}) });

function rebuildOk(doc) {
  doc.rebuild();
  const bad = doc.features().filter((f) => f.state !== 'ok' && f.state !== 'warning');
  assert.deepEqual(bad.map((f) => `${f.id}: ${f.state} ${f.messages.join('; ')}`), [], 'all features ok');
}

function rectangleData() {
  return {
    points: [pt(0, 0, 0), pt('a*0.9', 0.1, 0), pt('a*0.9', 'b*0.9', 0), pt(0.1, 'b*0.9', 0)],
    geometry: [0, 1, 2, 3].map((i) => ({ type: 'line', points: [i, (i + 1) % 4] })),
    constraints: [
      con('fix', 0, -1, '0', 'origin'),
      ...[0, 1, 0, 1].map((ax, i) => con('parallelAxis', i, ax, '0', `axis ${i}`)),
      con('length', 0, -1, 'a', 'length a'),
      con('length', 1, -1, 'b', 'length b'),
    ],
  };
}

const outerArea = 1600 - (4 - Math.PI) * 36; // 40x40x3, R = 2t
const near = (a, b, tol, what) => assert.ok(Math.abs(a - b) <= tol, `${what}: ${a} vs ${b}`);

describe('weldments through the WASM API', () => {
  test('the catalog lists the weldment nodes and the format is v24', () => {
    const catalog = modeling.catalog();
    for (const t of ['EndCap', 'Gusset', 'Plate', 'Weld']) assert.ok(catalog.find((c) => c.type === t), t);
    assert.ok(modeling.info().formatVersion >= 24);
  });

  test('caps, gusset, plate and welds: formulas, cut list rows, weld list, rebuild, errors, file', () => {
    const doc = modeling.createDocument();
    try {
      doc.setVariable('a', '1000');
      doc.setVariable('b', '600');
      doc.addFeature({ type: 'Sketch3D', id: 'S3', sketch3d: rectangleData() });
      doc.addFeature({ type: 'Frame', id: 'F', links: { path: 'S3' }, options: { standard: 'GOST 30245', designation: '40x40x3', joint: 'butt' } });
      doc.addFeature({ type: 'EndCap', id: 'C', links: { frame: 'F' }, parameters: { thickness: '5' }, options: { members: 'Pos1.1', end: 'both' } });
      doc.addFeature({
        type: 'Gusset', id: 'G', links: { frame: 'C' }, parameters: { legA: '100', legB: '80', thickness: '6' },
        options: { memberA: 'Pos1.1', memberB: 'Pos2.1' },
      });
      doc.addFeature({
        type: 'Plate', id: 'P', links: { frame: 'G' }, parameters: { length: '100', width: '24', thickness: '4', offsetStart: '300' },
        options: { member: 'Pos1.1', face: '+y' },
      });
      doc.addFeature({
        type: 'Weld', id: 'W', links: { frame: 'P' }, parameters: { leg: '3' },
        options: { bodyA: 'Pos1.1', bodyB: 'Plt1', kind: 'fillet', standard: 'GOST 5264', designation: 'T1' },
      });
      doc.addFeature({
        type: 'Weld', id: 'W2', links: { frame: 'W' }, parameters: { leg: '4', dash: '50', pitch: '100' },
        options: { bodyA: 'Pos1.1', bodyB: 'Cap1', kind: 'cosmetic', standard: 'GOST 14771', designation: 'U4', contour: 'true', field: 'true' },
      });
      rebuildOk(doc);
      const rows = doc.cutList('W2');
      const kinds = Object.fromEntries(rows.map((r) => [r.kind, r]));
      assert.equal(kinds.EndCap.quantity, 2);
      near(kinds.EndCap.massTotal, 2 * outerArea * 5 * 7850e-9, 1e-6, 'cap mass');
      near(kinds.Gusset.massEach, (100 * 80 * 6) / 2 * 7850e-9, 1e-6, 'gusset mass');
      near(kinds.Plate.massEach, 100 * 24 * 4 * 7850e-9, 1e-6, 'plate mass');
      assert.ok(doc.exportCutListCsv('W2').includes('EndCap'));
      const welds = doc.weldList('W2');
      assert.equal(welds.length, 2);
      near(welds[0].volume, (3 * 3 * 2 * (100 + 24)) / 2, 1e-3, 'fillet weld volume');
      near(welds[0].length, 2 * (100 + 24), 1e-6, 'seam length');
      assert.equal(welds[0].standardText, '\u0413\u041e\u0421\u0422 5264-80-\u0422' + '1');
      assert.equal(welds[0].sizeText, '3');
      assert.equal(welds[1].kind, 'cosmetic');
      assert.equal(welds[1].volume, 0);
      assert.equal(welds[1].sizeText, '4-50Z100');
      assert.ok(welds[1].contour && welds[1].field);
      assert.ok(welds[1].segments.length >= 4);
      // A variable changes: the caps move with the member and the seams are rebuilt.
      doc.setVariable('a', '1400');
      rebuildOk(doc);
      const again = doc.weldList('W2');
      near(again[0].volume, welds[0].volume, 1e-3, 'volume after resize');
      // Errors name the cause.
      doc.editFeature('W', { options: { designation: 'C2' } });
      doc.rebuild();
      assert.equal(feature(doc, 'W').state, 'error');
      assert.ok(feature(doc, 'W').messages.join(' ').includes('butt joint'));
      doc.editFeature('W', { options: { designation: 'T1' } });
      rebuildOk(doc);
      assert.equal(JSON.parse(doc.save()).version, 24);
    } finally {
      doc.dispose();
    }
  });
});
