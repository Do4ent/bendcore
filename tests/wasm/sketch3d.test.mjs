// Node check of bendcore_modeling_wasm: 3D sketch (PART_LEVEL2_PLAN, B2b; docs/modeling/SKETCH3D.md): box of
// twelve segments, regular tetrahedron, attachment to a model face, diagnostics of an over-defined set, the
// editor solve (solveSketch3D), kinematics along a polyline with rounded corners, format v17. Dimensions,
// volumes and lengths are compared with formulas written out here by hand.
//
//   node tests/wasm/sketch3d.test.mjs --module <dir with bendcore_modeling.mjs>
//
// Registered in ctest as wasm_sketch3d (cmake/wasm_modeling.cmake).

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
const { PI } = Math;

function relClose(actual, expected, rel, what) {
  const err = Math.abs(actual - expected) / Math.abs(expected);
  assert.ok(err <= rel, `${what}: ${actual} vs ${expected} (relative error ${err.toExponential(2)} > ${rel})`);
}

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

const volume = (doc) => doc.properties('final').volume;
const feature = (doc, id) => doc.features().find((f) => f.id === id);

function rebuildOk(doc) {
  doc.rebuild();
  const bad = doc.features().filter((f) => f.state !== 'ok' && f.state !== 'warning');
  assert.deepEqual(bad.map((f) => `${f.id}: ${f.state} ${f.messages.join('; ')}`), [], 'all features ok');
}

const pt = (x, y, z, extra = {}) => ({ x: String(x), y: String(y), z: String(z), ...extra });
const con = (type, a, b = -1, value = '0', name) => ({ type, a, b, value, ...(name ? { name } : {}) });

function boxData() {
  const X = [[0, 0, 0], [1, 0, 0], [1, 1, 0], [0, 1, 0], [0, 0, 1], [1, 0, 1], [1, 1, 1], [0, 1, 1]];
  const points = X.map((v, i) => (i === 0 ? pt(0, 0, 0) : pt(v[0] ? 'a*0.9' : '0.2', v[1] ? 'b*1.1' : '-0.3', v[2] ? 'c*0.8' : '0.4')));
  const E = [[0, 1], [1, 2], [2, 3], [3, 0], [4, 5], [5, 6], [6, 7], [7, 4], [0, 4], [1, 5], [2, 6], [3, 7]];
  const axis = [0, 1, 0, 1, 0, 1, 0, 1, 2, 2, 2, 2];
  return {
    points,
    geometry: E.map((e) => ({ type: 'line', points: e })),
    constraints: [
      con('fix', 0, -1, '0', 'origin'),
      ...axis.map((ax, i) => con('parallelAxis', i, ax, '0', `axis ${i}`)),
      con('length', 0, -1, 'a', 'length a'),
      con('length', 1, -1, 'b', 'length b'),
      con('length', 8, -1, 'c', 'length c'),
    ],
  };
}

describe('3D sketch through the WASM API', () => {
  test('the catalog lists Sketch3D and the curve options of the loft', () => {
    const catalog = modeling.catalog();
    assert.ok(catalog.find((c) => c.type === 'Sketch3D'));
    const loft = catalog.find((c) => c.type === 'Loft');
    assert.ok(loft.options.find((o) => o.name === 'guides').allowed.includes('curve'));
    assert.ok(loft.options.find((o) => o.name === 'centerline').allowed.includes('curve'));
    assert.ok(modeling.info().formatVersion >= 17);
  });

  test('box from twelve segments: vertices in (0..a, 0..b, 0..c), dimensions follow the variables', () => {
    const doc = modeling.createDocument();
    try {
      for (const [n, v] of [['a', '40'], ['b', '25'], ['c', '15']]) doc.setVariable(n, v);
      doc.addFeature({ type: 'Sketch3D', id: 'S3', sketch3d: boxData() });
      rebuildOk(doc);
      let f = feature(doc, 'S3');
      assert.equal(f.sketch3dResult.dof, 0);
      assert.equal(f.sketch3dResult.definition, 'fully-defined');
      assert.deepEqual(f.sketch3dResult.pointDefined, Array(8).fill(true));
      const corner = f.sketch3dResult.points[6];
      for (const [got, want] of [[corner[0], 40], [corner[1], 25], [corner[2], 15]]) assert.ok(Math.abs(got - want) < 1e-6);
      assert.ok(Math.abs(f.curve.length - 4 * 80) < 1e-6);
      assert.equal(f.curve.kind, 'sketch3d');
      assert.ok(f.curve.polylines.length >= 1);
      doc.setVariable('b', '33');
      rebuildOk(doc);
      f = feature(doc, 'S3');
      assert.ok(Math.abs(f.sketch3dResult.points[6][1] - 33) < 1e-6);
    } finally {
      doc.dispose();
    }
  });

  test('regular tetrahedron: all edges s, volume s^3 / (6 sqrt 2)', () => {
    const doc = modeling.createDocument();
    try {
      doc.setVariable('s', '12');
      const geometry = [];
      for (let i = 0; i < 4; i++) for (let j = i + 1; j < 4; j++) geometry.push({ type: 'line', points: [i, j] });
      doc.addFeature({
        type: 'Sketch3D',
        id: 'Tet',
        sketch3d: {
          points: [pt(0, 0, 0), pt(10, 1, 0), pt(4, 9, 1), pt(5, 3, 8)],
          geometry,
          constraints: [con('fix', 0), con('length', 0, -1, 's'), ...[1, 2, 3, 4, 5].map((e) => con('equalLength', 0, e))],
        },
      });
      rebuildOk(doc);
      const p = feature(doc, 'Tet').sketch3dResult.points;
      const sub = (a, b) => a.map((v, k) => v - b[k]);
      const dist = (a, b) => Math.hypot(...sub(a, b));
      for (let i = 0; i < 4; i++) for (let j = i + 1; j < 4; j++) assert.ok(Math.abs(dist(p[i], p[j]) - 12) < 1e-7);
      const a = sub(p[1], p[0]), b = sub(p[2], p[0]), c = sub(p[3], p[0]);
      const triple = a[0] * (b[1] * c[2] - b[2] * c[1]) - a[1] * (b[0] * c[2] - b[2] * c[0]) + a[2] * (b[0] * c[1] - b[1] * c[0]);
      relClose(Math.abs(triple) / 6, 12 ** 3 / (6 * Math.SQRT2), 1e-9, 'tetrahedron volume');
    } finally {
      doc.dispose();
    }
  });

  test('point on a cylindrical face: the distance to the axis is R; the reference survives the rebuild', () => {
    const doc = modeling.createDocument();
    try {
      doc.setVariable('R', '8');
      doc.addFeature({ type: 'Cylinder', id: 'Cyl', parameters: { radius: 'R', height: '30' } });
      rebuildOk(doc);
      const mesh = doc.tessellate('final', { linearDeflection: 0.05, angularDeflection: 0.2 });
      let lateral = -1;
      for (let s = 0; s < mesh.faceSpans.length; s += 3) {
        const first = mesh.faceSpans[s + 1];
        const count = mesh.faceSpans[s + 2];
        let all = true;
        let zMin = Infinity;
        let zMax = -Infinity;
        for (let k = first; k < first + count && all; ++k) {
          const v = mesh.indices[k] * 3;
          all = Math.abs(Math.hypot(mesh.positions[v], mesh.positions[v + 1]) - 8) < 1e-6;
          zMin = Math.min(zMin, mesh.positions[v + 2]);
          zMax = Math.max(zMax, mesh.positions[v + 2]);
        }
        if (all && zMax - zMin > 1) lateral = mesh.faceSpans[s];
      }
      assert.ok(lateral >= 0, 'lateral face found');
      const faceRef = doc.makeReference('final', 'face', lateral);
      const data = {
        points: [pt(0, 0, 0), pt(1, 1, 5, { attach: 'face', ref: 0 })],
        geometry: [{ type: 'line', points: [0, 1] }],
        constraints: [con('fix', 0), con('length', 0, -1, '12', 'segment')],
      };
      doc.addFeature({ type: 'Sketch3D', id: 'S3', sketch3d: data, references: { faces: [faceRef] } });
      rebuildOk(doc);
      let q = feature(doc, 'S3').sketch3dResult.points[1];
      assert.ok(Math.abs(Math.hypot(q[0], q[1]) - 8) < 1e-7, `distance to the axis ${Math.hypot(q[0], q[1])}`);
      doc.setVariable('R', '11');
      rebuildOk(doc);
      q = feature(doc, 'S3').sketch3dResult.points[1];
      assert.ok(Math.abs(Math.hypot(q[0], q[1]) - 11) < 1e-7);
      const draft = doc.solveSketch3D(data, { faces: [faceRef] }, 'S3');
      assert.notEqual(draft.definition, 'over-defined');
      assert.ok(Math.abs(Math.hypot(draft.points[1][0], draft.points[1][1]) - 11) < 1e-7);
    } finally {
      doc.dispose();
    }
  });

  test('an over-defined set is diagnosed by constraint names; the editor solve reports it without an error', () => {
    const doc = modeling.createDocument();
    try {
      const data = {
        points: [pt(0, 0, 0), pt(10, 0, 0)],
        geometry: [{ type: 'line', points: [0, 1] }],
        constraints: [con('fix', 0, -1, '0', 'anchor'), con('length', 0, -1, '10', 'length ten'), con('distance', 0, 1, '15', 'distance fifteen')],
      };
      doc.addFeature({ type: 'Sketch3D', id: 'S3', sketch3d: data });
      doc.rebuild();
      const f = feature(doc, 'S3');
      assert.equal(f.state, 'error');
      const text = f.messages.join(' ');
      assert.ok(text.includes('length ten') && text.includes('distance fifteen') && !text.includes('anchor'), text);
      const draft = doc.solveSketch3D(data);
      assert.equal(draft.definition, 'over-defined');
      assert.deepEqual(draft.conflicting.map((k) => draft.constraintNames[k]).sort(), ['distance fifteen', 'length ten']);
      data.constraints.splice(1, 2);
      const under = doc.solveSketch3D(data);
      assert.equal(under.definition, 'under-defined');
      assert.equal(under.dof, 3);
      assert.deepEqual(under.pointDefined, [true, false]);
      assert.equal(under.polylines.length, 1);
    } finally {
      doc.dispose();
    }
  });

  test('a circle along a 3D polyline with rounded corners: V = pi r^2 L', () => {
    const doc = modeling.createDocument();
    try {
      doc.setVariable('rho', '6');
      doc.setVariable('r', '2');
      const data = {
        points: [pt(0, 0, 0), pt(34, 0, 0), pt(34, 6, 0), pt(40, 6, 0), pt(40, 36, 0), pt(40, 36, 6), pt(40, 42, 6), pt(40, 42, 50)],
        geometry: [
          { type: 'line', points: [0, 1] },
          { type: 'arcCenter', points: [2, 1, 3] },
          { type: 'line', points: [3, 4] },
          { type: 'arcCenter', points: [5, 4, 6] },
          { type: 'line', points: [6, 7] },
        ],
        constraints: [
          con('fix', 0), con('parallelAxis', 0, 0), con('length', 0, -1, '34'), con('radius', 1, -1, 'rho'),
          con('tangent', 0, 1), con('tangent', 1, 2), con('parallelAxis', 2, 1), con('length', 2, -1, '30'),
          con('radius', 3, -1, 'rho'), con('tangent', 2, 3), con('tangent', 3, 4), con('parallelAxis', 4, 2), con('length', 4, -1, '44'),
        ],
      };
      doc.addFeature({ type: 'Sketch3D', id: 'Path', sketch3d: data });
      doc.addFeature({ type: 'Sketch', id: 'Prof', options: { plane: 'YZ' },
        sketch: modeling.sketchTemplate({ profiles: [{ kind: 'circle', cx: 0, cy: 0, radius: 'r' }] }) });
      doc.addFeature({ type: 'Sweep', id: 'Tube', options: { mode: 'newBody', path: 'curve' }, links: { sketch: 'Prof', pathCurve: 'Path' } });
      rebuildOk(doc);
      const L = 34 + 30 + 44 + PI * 6;
      assert.ok(Math.abs(feature(doc, 'Path').curve.length - L) < 1e-6);
      relClose(volume(doc), PI * 4 * L, 5e-3, 'tube volume pi r^2 L');
      doc.setVariable('r', '1');
      rebuildOk(doc);
      relClose(volume(doc), PI * L, 5e-3, 'tube follows r');
    } finally {
      doc.dispose();
    }
  });

  test('format v17: saved, opened, rebuilt; an older file stays old; a newer file is refused', () => {
    const doc = modeling.createDocument();
    try {
      for (const [n, v] of [['a', '40'], ['b', '25'], ['c', '15']]) doc.setVariable(n, v);
      doc.addFeature({ type: 'Sketch3D', id: 'S3', sketch3d: boxData() });
      rebuildOk(doc);
      const text = doc.save();
      assert.equal(JSON.parse(text).version, 17);
      const again = modeling.loadDocument(text).document;
      try {
        rebuildOk(again);
        assert.ok(Math.abs(feature(again, 'S3').curve.length - 320) < 1e-6);
        assert.equal(feature(again, 'S3').sketch3d.constraints[0].name, 'origin');
      } finally {
        again.dispose();
      }
      const newer = JSON.parse(text);
      newer.version = 99;
      assert.throws(() => modeling.loadDocument(JSON.stringify(newer)));
    } finally {
      doc.dispose();
    }
  });
});
