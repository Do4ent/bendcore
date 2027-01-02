// Node check of bendcore_modeling_wasm: mesh to B-rep and work with facets (PART_LEVEL2_PLAN D2;
// docs/modeling/MESH_TO_BREP.md). STL files of a cube, a cylinder and a sphere are written here from formulas.
// The nodes MeshToBody and MeshFitSurfaces give a cube of volume a^3 with 6 faces, a recognised cylinder
// (R, axis within the chordal tolerance) and a sphere; the cut of the cube through the middle has volume a^3/2;
// the distances are computed against formulas; the file is v26.
//
//   node tests/wasm/mesh_body.test.mjs --module <dir with bendcore_modeling.mjs>
//
// Registered in ctest as wasm_mesh_body (cmake/wasm_modeling.cmake).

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

const near = (a, b, tol) => Math.abs(a - b) <= tol;
const volume = (doc) => doc.properties('final').volume;
const feature = (doc, id) => doc.features().find((f) => f.id === id);

function binaryStl(tris) {
  const buf = Buffer.alloc(84 + 50 * tris.length);
  buf.write('mesh', 0, 'ascii');
  buf.writeUInt32LE(tris.length, 80);
  tris.forEach((t, i) => {
    const at = 84 + 50 * i + 12;
    t.forEach((v, k) => v.forEach((c, j) => buf.writeFloatLE(c, at + 12 * k + 4 * j)));
  });
  return new Uint8Array(buf);
}

function cubeTriangles(a, ox = 0, oy = 0, oz = 0) {
  const P = (x, y, z) => [ox + x * a, oy + y * a, oz + z * a];
  const quads = [
    [[0, 0, 0], [0, 1, 0], [1, 1, 0], [1, 0, 0]],
    [[0, 0, 1], [1, 0, 1], [1, 1, 1], [0, 1, 1]],
    [[0, 0, 0], [1, 0, 0], [1, 0, 1], [0, 0, 1]],
    [[0, 1, 0], [0, 1, 1], [1, 1, 1], [1, 1, 0]],
    [[0, 0, 0], [0, 0, 1], [0, 1, 1], [0, 1, 0]],
    [[1, 0, 0], [1, 1, 0], [1, 1, 1], [1, 0, 1]],
  ];
  const out = [];
  for (const q of quads) {
    const c = q.map((v) => P(...v));
    out.push([c[0], c[1], c[2]], [c[0], c[2], c[3]]);
  }
  return out;
}

function cylinderTriangles(r, h, n) {
  const ring = (z) => Array.from({ length: n }, (_, i) => [r * Math.cos((2 * Math.PI * i) / n), r * Math.sin((2 * Math.PI * i) / n), z]);
  const lo = ring(0);
  const hi = ring(h);
  const out = [];
  for (let i = 0; i < n; i++) {
    const j = (i + 1) % n;
    out.push([lo[i], lo[j], hi[i]], [lo[j], hi[j], hi[i]]);
    out.push([[0, 0, 0], lo[j], lo[i]], [[0, 0, h], hi[i], hi[j]]);
  }
  return out;
}

function sphereTriangles(r, lon, lat) {
  const P = (j, i) => {
    const phi = (Math.PI * j) / lat;
    const t = (2 * Math.PI * (i % lon)) / lon; // the seam reuses the first meridian exactly, as a real STL does
    return [r * Math.sin(phi) * Math.cos(t), r * Math.sin(phi) * Math.sin(t), r * Math.cos(phi)];
  };
  const out = [];
  for (let i = 0; i < lon; i++) {
    out.push([P(0, 0), P(1, i), P(1, i + 1)]);
    out.push([P(lat, 0), P(lat - 1, i + 1), P(lat - 1, i)]);
    for (let j = 1; j + 1 < lat; j++) {
      out.push([P(j, i), P(j + 1, i), P(j + 1, i + 1)], [P(j, i), P(j + 1, i + 1), P(j, i + 1)]);
    }
  }
  return out;
}

function rebuildOk(doc) {
  doc.rebuild();
  const bad = doc.features().filter((f) => f.state !== 'ok' && f.state !== 'warning');
  assert.deepEqual(bad.map((f) => `${f.id}: ${f.state} ${f.messages.join('; ')}`), [], 'all features ok');
}

describe('mesh to B-rep through the WASM API', () => {
  test('the catalog lists the mesh nodes and the format is v26', () => {
    const catalog = modeling.catalog();
    for (const type of ['MeshToBody', 'MeshFitSurfaces', 'MeshBoolean']) assert.ok(catalog.find((c) => c.type === type), type);
    assert.ok(modeling.info().formatVersion >= 26);
  });

  test('a cube from STL: 6 planar faces, volume a^3, dimension edit through the placement, file v26', () => {
    const a = 12;
    const doc = modeling.createDocument();
    try {
      const id = doc.addMesh({ fileName: 'cube.stl', data: binaryStl(cubeTriangles(a)) });
      doc.addFeature({ type: 'MeshToBody', id: 'Body', options: { mesh: id } });
      rebuildOk(doc);
      assert.ok(near(volume(doc), a ** 3, 1e-6));
      const r = feature(doc, 'Body').meshResult;
      assert.equal(r.closed, true);
      assert.equal(r.faces, 6);
      assert.equal(r.freeEdges.length, 0);
      doc.editMesh(id, { unit: 'cm' });
      rebuildOk(doc);
      assert.ok(near(volume(doc), (10 * a) ** 3, 1e-3));
      assert.equal(JSON.parse(doc.save()).version, 26);
    } finally {
      doc.dispose();
    }
  });

  test('a cylinder is recognised: radius and axis within the chordal tolerance, analytic face, region facets', () => {
    const R = 7;
    const H = 20;
    const n = 64;
    const sagitta = R * (1 - Math.cos(Math.PI / n));
    const doc = modeling.createDocument();
    try {
      const id = doc.addMesh({ fileName: 'cyl.stl', data: binaryStl(cylinderTriangles(R, H, n)) });
      doc.addFeature({ type: 'MeshFitSurfaces', id: 'Fit', options: { mesh: id } });
      rebuildOk(doc);
      const r = feature(doc, 'Fit').meshResult;
      assert.equal(r.regions.length, 3);
      const cyl = r.regions.find((g) => g.kind === 'cylinder');
      assert.ok(cyl && cyl.built);
      assert.ok(near(cyl.radius, R, sagitta + 1e-4), `radius ${cyl.radius}`);
      assert.ok(Math.abs(cyl.axis[2]) > 1 - 1e-6);
      assert.ok(near(volume(doc), Math.PI * R * R * H, 0.01 * Math.PI * R * R * H));
      const tris = doc.meshRegionTriangles('Fit', cyl.index);
      assert.equal(tris.length, 2 * n);
      assert.ok(near(doc.meshRegionArea('Fit', cyl.index), n * 2 * R * Math.sin(Math.PI / n) * H, 1e-3));
      assert.throws(() => doc.meshRegionTriangles('Fit', 99));
    } finally {
      doc.dispose();
    }
  });

  test('a sphere is recognised with its radius', () => {
    const R = 9;
    const doc = modeling.createDocument();
    try {
      const id = doc.addMesh({ fileName: 'ball.stl', data: binaryStl(sphereTriangles(R, 40, 20)) });
      doc.addFeature({ type: 'MeshFitSurfaces', id: 'Fit', options: { mesh: id } });
      rebuildOk(doc);
      const sphere = feature(doc, 'Fit').meshResult.regions.find((g) => g.kind === 'sphere');
      assert.ok(sphere && sphere.built);
      assert.ok(near(sphere.radius, R, R * (1 - Math.cos(Math.PI / 20)) + 1e-4));
      const exact = (4 / 3) * Math.PI * R ** 3;
      assert.ok(near(volume(doc), exact, 1e-3 * exact));
    } finally {
      doc.dispose();
    }
  });

  test('clip through the middle: volume a^3/2; distances; boolean with a body; open mesh gives free edges', () => {
    const a = 10;
    const doc = modeling.createDocument();
    try {
      const id = doc.addMesh({ fileName: 'cube.stl', data: binaryStl(cubeTriangles(a)) });
      const half = doc.clipMesh(id, { origin: [0, 0, a / 2], normal: [0, 0, 1] }, true);
      const info = doc.meshes().find((m) => m.id === half);
      assert.equal(info.properties.closed, true);
      assert.ok(near(info.properties.volume, a ** 3 / 2, 1e-6));
      assert.throws(() => doc.clipMesh(id, { origin: [0, 0, 500], normal: [0, 0, -1] }, false));
      const far = doc.addMesh({ fileName: 'far.stl', data: binaryStl(cubeTriangles(a, 0, 0, 25)) });
      assert.ok(near(doc.meshDistance(id, far), 15, 1e-9));
      assert.ok(near(doc.meshPointDistance(id, [5, 5, 18]), 8, 1e-9));
      // Boolean: a box 10^3 and the cube shifted by 5 along X.
      doc.addFeature({ type: 'Box', id: 'Base', parameters: { length: '10', width: '10', height: '10' } });
      const tool = doc.addMesh({ fileName: 'tool.stl', data: binaryStl(cubeTriangles(a, 5, 0, 0)) });
      doc.addFeature({ type: 'MeshBoolean', id: 'Merge', options: { mesh: tool, operation: 'union' } });
      rebuildOk(doc);
      assert.ok(near(volume(doc), 1500, 1e-6));
      doc.editFeature('Merge', { options: { operation: 'subtract' } });
      rebuildOk(doc);
      assert.ok(near(volume(doc), 500, 1e-6));
      // An open mesh: the shell and its four free edges.
      const open = cubeTriangles(a).filter((_, i) => i !== 2 && i !== 3);
      const hole = doc.addMesh({ fileName: 'open.stl', data: binaryStl(open) });
      doc.addFeature({ type: 'MeshToBody', id: 'Shell', options: { mesh: hole } });
      doc.rebuild();
      const r = feature(doc, 'Shell').meshResult;
      assert.equal(r.closed, false);
      assert.equal(r.freeEdges.length, 4);
    } finally {
      doc.dispose();
    }
  });
});
