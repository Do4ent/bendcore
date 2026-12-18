// Node check of bendcore_modeling_wasm: frames (PART_LEVEL2_PLAN C2a; docs/modeling/FRAMES.md). A frame along a
// 3D sketch: the cut list through the API and as CSV, the library of profiles against the theoretical mass of
// the tables (1 %), a rebuild after a change of a variable, a trim, file v23. References are formulas: outer length
// L + w, miter 45 degrees, mass of a metre = area x 7850.
//
//   node tests/wasm/frame.test.mjs --module <dir with bendcore_modeling.mjs>
//
// Registered in ctest as wasm_frame (cmake/wasm_modeling.cmake).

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

describe('frames through the WASM API', () => {
  test('the catalog lists the frame nodes and the format is v23', () => {
    const catalog = modeling.catalog();
    assert.ok(catalog.find((c) => c.type === 'Frame'));
    assert.ok(catalog.find((c) => c.type === 'TrimExtendMember'));
    assert.ok(modeling.info().formatVersion >= 23);
  });

  test('the library: every size with a table mass is within 1 % of the mass computed from its section', () => {
    const lib = modeling.frameProfiles();
    const ids = lib.standards.map((s) => s.id);
    for (const id of ['GOST 8509', 'GOST 8510', 'GOST 8240', 'GOST 8239', 'GOST 26020', 'GOST 30245', 'GOST 8732', 'GOST 10704',
      'GOST 3262', 'GOST 103', 'GOST 2590', 'EN 10056', 'EN 10279', 'EN 10365', 'EN 10219']) assert.ok(ids.includes(id), id);
    assert.ok(lib.standards.every((s) => s.verified === false), 'tables are not verified by a human');
    let checked = 0;
    for (const s of lib.standards)
      for (const z of s.sizes) {
        assert.ok(z.area > 0, `${s.id} ${z.designation}`);
        if (z.tableMass > 0) {
          assert.ok(Math.abs(z.massPerMeter - z.tableMass) <= 0.01 * z.tableMass, `${s.id} ${z.designation}: ${z.massPerMeter} vs ${z.tableMass}`);
          checked += 1;
        }
      }
    assert.ok(checked > 100);
    assert.ok(lib.anchors.includes('centroid') && lib.anchors.includes('mid4'));
  });

  test('a frame along a 3D rectangle: outer lengths, 45 degrees, quantities, CSV, rebuild, trim, file', () => {
    const doc = modeling.createDocument();
    try {
      doc.setVariable('a', '1000');
      doc.setVariable('b', '600');
      doc.addFeature({ type: 'Sketch3D', id: 'S3', sketch3d: rectangleData() });
      doc.addFeature({ type: 'Frame', id: 'F', links: { path: 'S3' }, options: { standard: 'GOST 30245', designation: '40x40x3' } });
      rebuildOk(doc);
      const rows = doc.cutList('F');
      assert.equal(rows.length, 2);
      assert.deepEqual(rows.map((r) => Math.round(r.length)).sort((x, y) => x - y), [640, 1040]);
      for (const r of rows) {
        assert.equal(r.quantity, 2);
        assert.ok(Math.abs(r.angle1 - 45) < 1e-6 && Math.abs(r.angle2 - 45) < 1e-6);
        assert.equal(r.endKind1, 'miter');
      }
      const fr = feature(doc, 'F').frame;
      assert.equal(fr.members.length, 4);
      assert.equal(fr.members[0].bodyName, 'Pos1.1');
      // Mass of a metre = section area x 7850; the table value of 40x40x3 is 3.30 kg/m.
      assert.ok(Math.abs(fr.members[0].massPerMeter - 3.3) <= 0.033);
      const csv = doc.exportCutListCsv('F');
      assert.ok(csv.startsWith('\uFEFFPosition,Standard,Designation'));
      assert.equal(csv.trim().split('\n').length, 3);
      assert.ok(doc.exportCutListCsv('F', { bom: false }).startsWith('Position,'));
      // A variable changes: the members follow.
      doc.setVariable('a', '1400');
      rebuildOk(doc);
      assert.deepEqual(doc.cutList('F').map((r) => Math.round(r.length)).sort((x, y) => x - y), [640, 1440]);
      // Trim the end of the first member to the plane x = a - 100 (a square cut).
      doc.addFeature({
        type: 'TrimExtendMember', id: 'T', links: { frame: 'F' },
        parameters: { offset: 'a - 100' }, options: { tool: 'YZ', end: 'end', members: 'Pos1.1' },
      });
      rebuildOk(doc);
      const trimmed = doc.cutList('T').flatMap((r) => r.bodies.map((b) => [b, r.length, r.angle1, r.angle2]));
      const first = trimmed.find((t) => t[0] === 'Pos1.1');
      assert.ok(Math.abs(first[1] - (1400 - 100 + 20)) < 1e-6);
      // A bad profile is an error with the table listed.
      doc.editFeature('F', { options: { designation: '9x9x9' } });
      doc.rebuild();
      assert.equal(feature(doc, 'F').state, 'error');
      assert.ok(feature(doc, 'F').messages.join(' ').includes('40x40x3'));
      doc.editFeature('F', { options: { designation: '40x40x3' } });
      rebuildOk(doc);
      const text = doc.save();
      assert.equal(JSON.parse(text).version, 23);
    } finally {
      doc.dispose();
    }
  });
});
