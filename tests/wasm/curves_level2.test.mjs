// Node check of bendcore_modeling_wasm: curves of level 2 (PART_LEVEL2_PLAN, B2a;
// docs/modeling/CURVES_LEVEL2.md): helix, curve through points (table, CSV), projection, equation curve
// with document variables, sweep along a helix, spring, modeled thread, split line. Lengths and volumes
// are compared with formulas written out here by hand; then save -> open -> rebuild (format v15),
// an older file stays old, a newer file is refused, errors are diagnosed.
//
//   node tests/wasm/curves_level2.test.mjs --module <dir with bendcore_modeling.mjs>
//
// Registered in ctest as wasm_curves_level2 (cmake/wasm_modeling.cmake).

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
const MESH = { linearDeflection: 0.05, angularDeflection: 0.2 };
const { PI } = Math;

function relClose(actual, expected, rel, what) {
  const err = Math.abs(actual - expected) / Math.abs(expected);
  assert.ok(err <= rel, `${what}: ${actual} vs ${expected} (relative error ${err.toExponential(2)} > ${rel})`);
}

const helixLength = (r, p, n) => n * Math.hypot(2 * PI * r, p);

let api;
let modeling;

before(async () => {
  const glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_modeling.mjs')).href);
  api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_modeling_api.mjs')).href);
  modeling = await api.loadModeling(glue.default);
});

after(() => {
  assert.equal(modeling.info().liveDocuments, 0, 'every document created by the tests is disposed');
});

const feature = (doc, id) => doc.features().find((f) => f.id === id);

function rebuildOk(doc, allowWarnings = false) {
  doc.rebuild();
  const bad = doc.features().filter((f) => f.state !== 'ok' && !(allowWarnings && f.state === 'warning'));
  assert.deepEqual(
    bad.map((f) => `${f.id}: ${f.state} ${f.messages.join('; ')}`),
    [],
    'all features ok',
  );
}

const volume = (doc) => doc.properties('final').volume;

describe('curves of level 2 through the WASM API', () => {
  test('the catalog lists the curve nodes, their tables and the new options', () => {
    const catalog = modeling.catalog();
    for (const type of ['Helix', 'CurveThroughPoints', 'ProjectedCurve', 'IntersectionCurve', 'CompositeCurve', 'EquationCurve', 'SplitLine', 'Spring', 'ModeledThread']) {
      assert.ok(catalog.find((c) => c.type === type), type);
    }
    const t = catalog.find((c) => c.type === 'CurveThroughPoints');
    assert.deepEqual(t.tables.find((x) => x.name === 'curvePoints').columns, ['x', 'y', 'z']);
    const sweep = catalog.find((c) => c.type === 'Sweep');
    assert.ok(sweep.options.find((o) => o.name === 'path').allowed.includes('curve'));
    assert.ok(sweep.options.find((o) => o.name === 'binormal').allowed.includes('axis'));
    assert.ok(catalog.find((c) => c.type === 'CurvePattern').options.find((o) => o.name === 'path').allowed.includes('curve'));
  });

  test('helix: length by the formula, polyline for the viewport, variables, errors', () => {
    const doc = modeling.createDocument();
    try {
      doc.setVariable('R', '10');
      doc.addFeature({ type: 'Helix', id: 'H', parameters: { radius: 'R', pitch: '4', turns: '6' } });
      rebuildOk(doc);
      let c = feature(doc, 'H').curve;
      assert.ok(c, 'the node reports its curve');
      assert.equal(c.kind, 'helix');
      relClose(c.length, helixLength(10, 4, 6), 1e-6, 'helix length');
      assert.equal(c.polylines.length, 1);
      assert.ok(c.polylines[0].length > 100, 'the polyline follows the turns');
      for (const [x, y, z] of c.polylines[0]) {
        assert.ok(Math.abs(Math.hypot(x, y) - 10) < 1e-6, 'points on the cylinder');
        assert.ok(z > -1e-9 && z < 24 + 1e-9);
      }
      assert.deepEqual(c.axisDirection, [0, 0, 1]);
      doc.setVariable('R', '15');
      rebuildOk(doc);
      c = feature(doc, 'H').curve;
      relClose(c.length, helixLength(15, 4, 6), 1e-6, 'after R = 15');
      doc.editFeature('H', { parameters: { pitch: '0' } });
      doc.rebuild();
      const h = feature(doc, 'H');
      assert.equal(h.state, 'error');
      assert.ok(/pitch/i.test(h.messages.join(' ')), h.messages.join('; '));
    } finally {
      doc.dispose();
    }
  });

  test('curve through points from CSV, equation curve with variables', () => {
    const doc = modeling.createDocument();
    try {
      const pts = [];
      for (let i = 0; i <= 8; ++i) pts.push([10 * Math.cos((PI * i) / 8), 10 * Math.sin((PI * i) / 8), 0]);
      const csv = `x;y;z\n${pts.map((p) => p.map((v) => v.toFixed(9).replace('.', ',')).join(';')).join('\n')}\n`;
      doc.addFeature({ type: 'CurveThroughPoints', id: 'Arc', tables: { curvePoints: modeling.tableFromCsv(csv, ['x', 'y', 'z']) } });
      doc.setVariable('Q', '12');
      doc.addFeature({
        type: 'EquationCurve',
        id: 'Eq',
        options: { x: 'Q*cos(t)', y: 'Q*sin(t)', z: '0', closed: 'true' },
        parameters: { tMin: '0', tMax: '360', samples: '64', tolerance: '0.001' },
      });
      rebuildOk(doc, true);
      relClose(feature(doc, 'Arc').curve.length, PI * 10, 2e-3, 'semicircle');
      relClose(feature(doc, 'Eq').curve.length, 2 * PI * 12, 1e-3, 'circle by the equation');
      assert.ok(feature(doc, 'Eq').curve.deviation <= 0.001);
      doc.setVariable('Q', '20');
      doc.rebuild();
      relClose(feature(doc, 'Eq').curve.length, 2 * PI * 20, 1e-3, 'after Q = 20');
      doc.editFeature('Eq', { options: { x: 'Z9*cos(t)' } });
      doc.rebuild();
      assert.equal(feature(doc, 'Eq').state, 'error');
      assert.ok(/Z9/.test(feature(doc, 'Eq').messages.join(' ')));
    } finally {
      doc.dispose();
    }
  });

  test('sweep along a helix, spring; save v15, reopen, newer file refused', () => {
    const doc = modeling.createDocument();
    try {
      doc.setVariable('R', '10');
      doc.addFeature({ type: 'Helix', id: 'H', parameters: { radius: 'R', pitch: '5', turns: '4' } });
      doc.addFeature({
        type: 'Sketch',
        id: 'Prof',
        options: { plane: 'XZ' },
        sketch: modeling.sketchTemplate({ profiles: [{ kind: 'circle', cx: 'R', cy: 0, radius: 1 }] }),
      });
      doc.addFeature({
        type: 'Sweep',
        id: 'Coil',
        options: { mode: 'newBody', path: 'curve', orientation: 'binormal', binormal: 'axis' },
        links: { sketch: 'Prof', pathCurve: 'H' },
      });
      rebuildOk(doc);
      relClose(volume(doc), 4 * 2 * PI * 10 * PI, 5e-3, 'screw motion of a circle (Pappus)');
      doc.setVariable('R', '14');
      rebuildOk(doc);
      relClose(volume(doc), 4 * 2 * PI * 14 * PI, 5e-3, 'after R = 14');
      const text = doc.save();
      assert.equal(JSON.parse(text).version, 15, 'curves of level 2 are written as format v15');
      const re = modeling.loadDocument(text);
      try {
        relClose(re.document.properties('final').volume, 4 * 2 * PI * 14 * PI, 5e-3, 'reopened');
        const json = JSON.parse(text);
        json.version = 99;
        assert.throws(() => modeling.loadDocument(JSON.stringify(json)), (e) => e.code === 'Unsupported');
      } finally {
        re.document.dispose();
      }

      const sp = modeling.createDocument();
      try {
        sp.addFeature({
          type: 'Spring',
          id: 'Spring',
          parameters: { wireDiameter: '2', meanDiameter: '12', pitch: '4', turns: '5' },
          options: { mode: 'newBody' },
        });
        rebuildOk(sp);
        relClose(volume(sp), PI * helixLength(6, 4, 5), 3e-3, 'spring volume = pi r^2 L');
        sp.editFeature('Spring', { parameters: { pitch: '1' } });
        sp.rebuild();
        assert.equal(feature(sp, 'Spring').state, 'error');
        assert.ok(/overlap/i.test(feature(sp, 'Spring').messages.join(' ')));
      } finally {
        sp.dispose();
      }
    } finally {
      doc.dispose();
    }
  });

  test('modeled thread M6x1 on a shaft: volume by the profile of GOST 9150', () => {
    const doc = modeling.createDocument();
    try {
      doc.addFeature({ type: 'Cylinder', id: 'Bolt', parameters: { radius: '3', height: '4' } });
      rebuildOk(doc);
      const mesh = doc.tessellate('final', MESH);
      // The lateral face: the face all of whose mesh points lie on r = 3.
      let lateral = -1;
      for (let s = 0; s < mesh.faceSpans.length; s += 3) {
        const first = mesh.faceSpans[s + 1];
        const count = mesh.faceSpans[s + 2];
        let all = true;
        let zMin = Infinity;
        let zMax = -Infinity;
        for (let k = first; k < first + count && all; ++k) {
          const v = mesh.indices[k] * 3;
          all = Math.abs(Math.hypot(mesh.positions[v], mesh.positions[v + 1]) - 3) < 1e-6;
          zMin = Math.min(zMin, mesh.positions[v + 2]);
          zMax = Math.max(zMax, mesh.positions[v + 2]);
        }
        // The caps have their boundary on r = 3 too; the lateral face is the one that spans the height.
        if (all && zMax - zMin > 1) lateral = mesh.faceSpans[s];
      }
      assert.ok(lateral >= 0, 'lateral face found');
      const face = doc.makeReference('final', 'face', lateral);
      doc.addFeature({ type: 'ModeledThread', id: 'M6', options: { ends: 'runOut' }, references: { face: [face] } });
      rebuildOk(doc);
      const P = 1;
      const H = 0.866025404 * P;
      const H1 = 0.625 * H;
      const wBase = P / 4;
      const wMouth = (7 * P) / 8;
      const A = 0.5 * (wBase + wMouth) * H1;
      const rc = 3 - H1 + (H1 * (wBase + 2 * wMouth)) / (3 * (wBase + wMouth));
      const expected = PI * 9 * 4 - (4 / P) * 2 * PI * A * rc;
      relClose(volume(doc), expected, 3e-3, 'threaded shaft');
      doc.editFeature('M6', { parameters: { thread: '10' } });
      doc.rebuild();
      assert.equal(feature(doc, 'M6').state, 'error');
      assert.ok(/diameter/i.test(feature(doc, 'M6').messages.join(' ')));
    } finally {
      doc.dispose();
    }
  });

  test('a file without curves stays at the older version', () => {
    const doc = modeling.createDocument();
    try {
      doc.addFeature({ type: 'Box', id: 'B', parameters: { length: '10', width: '10', height: '10' } });
      doc.rebuild();
      assert.ok(JSON.parse(doc.save()).version <= 11);
    } finally {
      doc.dispose();
    }
  });
});
