// Node check of data exchange of level 2 in the part WebAssembly module
// (docs/modeling/EXCHANGE_LEVEL2.md, PART_LEVEL2_PLAN C4): glTF/GLB and OBJ with colours, 3MF and
// STL with selectable precision, STEP AP242 with the dimensions and tolerances of the saved
// measurements. Every file is read back by a reader written here (own GLB/glTF/JSON decoder, own
// OBJ/MTL parser, own STEP text parser; Python's zipfile for the ZIP packages) and compared with
// the formulas of the model: volume, area, bounding box, triangle counts against the chordal
// deflection bound, colours against the material library.
//
//   node tests/wasm/exchange_level2.test.mjs --module <dir with bendcore_modeling.mjs>
//   (also --kernel <dir>: the kernel module for the STEP read-back)
//
// Registered in ctest as wasm_exchange_level2 (cmake/wasm_modeling.cmake).

import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { after, before, describe, test } from 'node:test';
import { fileURLToPath, pathToFileURL } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const repo = path.resolve(here, '../..');

function argument(name, fallback) {
  const i = process.argv.indexOf(`--${name}`);
  return i >= 0 && i + 1 < process.argv.length ? path.resolve(process.argv[i + 1]) : fallback;
}

const modelingDir = argument('module', path.join(repo, 'build-wasm-all/wasm_modeling'));
const kernelDir = argument('kernel', path.join(path.dirname(modelingDir), 'wasm_kernel'));
const MESH = { linearDeflection: 0.05, angularDeflection: 0.2 };
const { PI } = Math;

function relClose(actual, expected, rel, what) {
  const err = Math.abs(actual - expected) / Math.abs(expected);
  assert.ok(err <= rel, `${what}: ${actual} vs ${expected} (relative error ${err.toExponential(2)} > ${rel})`);
}

let modeling;
let kernel = null;
let steel;

before(async () => {
  const glue = await import(pathToFileURL(path.join(modelingDir, 'bendcore_modeling.mjs')).href);
  const api = await import(pathToFileURL(path.join(modelingDir, 'bendcore_modeling_api.mjs')).href);
  modeling = await api.loadModeling(glue.default);
  steel = modeling.materials().find((m) => m.id === 'steel_s235');
  assert.ok(steel, 'the library has steel_s235');
  try {
    const kGlue = await import(pathToFileURL(path.join(kernelDir, 'bendcore_kernel.mjs')).href);
    const kApi = await import(pathToFileURL(path.join(kernelDir, 'bendcore_kernel_api.mjs')).href);
    kernel = await kApi.loadKernel(kGlue.default);
  } catch {
    kernel = null;
  }
});

after(() => {
  assert.equal(modeling.info().liveDocuments, 0, 'every part document is disposed');
  if (kernel) assert.equal(kernel.info().liveShapes, 0, 'every kernel shape is disposed');
});

// ------------------------------------------------------------------ models

const BOX = { l: 100, w: 60, h: 20 };
const CYL = { r: 20, h: 50 };

function withBox(body, material = 'steel_s235') {
  const doc = modeling.createDocument();
  try {
    doc.addFeature({ type: 'Box', id: 'Body', parameters: { length: String(BOX.l), width: String(BOX.w), height: String(BOX.h) } });
    doc.rebuild();
    if (material) doc.setDocumentProperties({ material });
    return body(doc);
  } finally {
    doc.dispose();
  }
}

function withCylinder(body, material = null) {
  const doc = modeling.createDocument();
  try {
    doc.addFeature({ type: 'Cylinder', id: 'Cyl', parameters: { radius: String(CYL.r), height: String(CYL.h) } });
    doc.rebuild();
    if (material) doc.setDocumentProperties({ material });
    return body(doc);
  } finally {
    doc.dispose();
  }
}

const boxVolume = BOX.l * BOX.w * BOX.h;
const boxArea = 2 * (BOX.l * BOX.w + BOX.w * BOX.h + BOX.h * BOX.l);
const cylVolume = PI * CYL.r ** 2 * CYL.h;
const cylArea = 2 * PI * CYL.r ** 2 + 2 * PI * CYL.r * CYL.h;

// Face whose every triangle vertex satisfies pred(x, y, z); exactly one must match.
function faceWhere(mesh, pred, what) {
  const found = [];
  for (let s = 0; s < mesh.faceSpans.length; s += 3) {
    const first = mesh.faceSpans[s + 1];
    const count = mesh.faceSpans[s + 2];
    let all = true;
    for (let k = first; k < first + count && all; ++k) {
      const v = mesh.indices[k] * 3;
      all = pred(mesh.positions[v], mesh.positions[v + 1], mesh.positions[v + 2]);
    }
    if (all) found.push(mesh.faceSpans[s]);
  }
  assert.equal(found.length, 1, `${what}: ${found.length} faces match`);
  return found[0];
}

// ------------------------------------------------------------------ mesh measures

// Triangles are [[x,y,z] x3]. Volume by the divergence theorem, area by cross products.
function soupVolume(tris) {
  let v = 0;
  for (const [a, b, c] of tris) {
    v += a[0] * (b[1] * c[2] - b[2] * c[1]) - a[1] * (b[0] * c[2] - b[2] * c[0]) + a[2] * (b[0] * c[1] - b[1] * c[0]);
  }
  return v / 6;
}

function soupArea(tris) {
  let s = 0;
  for (const [a, b, c] of tris) {
    const u = [b[0] - a[0], b[1] - a[1], b[2] - a[2]];
    const w = [c[0] - a[0], c[1] - a[1], c[2] - a[2]];
    s += 0.5 * Math.hypot(u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0]);
  }
  return s;
}

function bounds(tris) {
  const lo = [Infinity, Infinity, Infinity];
  const hi = [-Infinity, -Infinity, -Infinity];
  for (const t of tris) {
    for (const p of t) {
      for (let c = 0; c < 3; ++c) {
        lo[c] = Math.min(lo[c], p[c]);
        hi[c] = Math.max(hi[c], p[c]);
      }
    }
  }
  return { lo, hi };
}

// ------------------------------------------------------------------ glTF reader (independent)

function decodeGltf(bytes) {
  const buf = Buffer.from(bytes);
  let json;
  let bin = null;
  if (buf.readUInt32LE(0) === 0x46546c67) {
    assert.equal(buf.readUInt32LE(4), 2, 'GLB version 2');
    assert.equal(buf.readUInt32LE(8), buf.length, 'GLB length');
    let at = 12;
    while (at < buf.length) {
      const len = buf.readUInt32LE(at);
      const type = buf.readUInt32LE(at + 4);
      const data = buf.subarray(at + 8, at + 8 + len);
      if (type === 0x4e4f534a) json = JSON.parse(data.toString('utf8'));
      else if (type === 0x004e4942) bin = data;
      assert.equal(len % 4, 0, 'chunks are 4-byte aligned');
      at += 8 + len;
    }
  } else {
    json = JSON.parse(buf.toString('utf8'));
  }
  assert.equal(json.asset.version, '2.0');
  const buffers = json.buffers.map((b, i) => {
    if (b.uri === undefined) {
      assert.equal(i, 0, 'only the first buffer is the GLB chunk');
      return bin;
    }
    const m = /^data:application\/(?:octet-stream|gltf-buffer);base64,(.*)$/.exec(b.uri);
    assert.ok(m, `buffer ${i} is embedded as a data URI`);
    return Buffer.from(m[1], 'base64');
  });
  const accessor = (index) => {
    const a = json.accessors[index];
    const view = json.bufferViews[a.bufferView];
    const data = buffers[view.buffer];
    const comps = { SCALAR: 1, VEC2: 2, VEC3: 3, VEC4: 4 }[a.type];
    const size = { 5126: 4, 5125: 4, 5123: 2, 5121: 1 }[a.componentType];
    const stride = view.byteStride || comps * size;
    const base = (view.byteOffset || 0) + (a.byteOffset || 0);
    const out = [];
    for (let i = 0; i < a.count; ++i) {
      const row = [];
      for (let c = 0; c < comps; ++c) {
        const o = base + i * stride + c * size;
        row.push(a.componentType === 5126 ? data.readFloatLE(o) : a.componentType === 5125 ? data.readUInt32LE(o) : a.componentType === 5123 ? data.readUInt16LE(o) : data.readUInt8(o));
      }
      out.push(comps === 1 ? row[0] : row);
    }
    return out;
  };
  const matMul = (a, b) => {
    const r = new Array(16).fill(0);
    for (let i = 0; i < 4; ++i) for (let j = 0; j < 4; ++j) for (let k = 0; k < 4; ++k) r[j * 4 + i] += a[k * 4 + i] * b[j * 4 + k];
    return r;
  };
  const local = (n) => {
    if (n.matrix) return n.matrix;
    const [x, y, z, w] = n.rotation ?? [0, 0, 0, 1];
    const s = n.scale ?? [1, 1, 1];
    const t = n.translation ?? [0, 0, 0];
    const R = [
      1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w), 0,
      2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w), 0,
      2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y), 0,
      0, 0, 0, 1,
    ];
    for (let c = 0; c < 3; ++c) for (let r = 0; r < 3; ++r) R[c * 4 + r] *= s[c];
    R[12] = t[0];
    R[13] = t[1];
    R[14] = t[2];
    return R;
  };
  const primitives = [];
  const walk = (index, parent) => {
    const node = json.nodes[index];
    const m = matMul(parent, local(node));
    if (node.mesh !== undefined) {
      for (const prim of json.meshes[node.mesh].primitives) {
        assert.equal(prim.mode ?? 4, 4, 'triangles');
        const pos = accessor(prim.attributes.POSITION);
        const idx = prim.indices !== undefined ? accessor(prim.indices) : pos.map((_, i) => i);
        const tris = [];
        for (let i = 0; i + 2 < idx.length; i += 3) {
          tris.push([idx[i], idx[i + 1], idx[i + 2]].map((k) => {
            const p = pos[k];
            return [0, 1, 2].map((r) => m[r] * p[0] + m[4 + r] * p[1] + m[8 + r] * p[2] + m[12 + r]);
          }));
        }
        const material = prim.material !== undefined ? json.materials[prim.material] : null;
        primitives.push({ tris, material, vertices: pos.length, name: node.name });
      }
    }
    for (const c of node.children ?? []) walk(c, m);
  };
  const I = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1];
  const scene = json.scenes[json.scene ?? 0];
  for (const n of scene.nodes) walk(n, I);
  const tris = primitives.flatMap((p) => p.tris);
  return { json, primitives, tris, vertices: primitives.reduce((n, p) => n + p.vertices, 0) };
}

const srgbToLinear = (c) => (c <= 0.04045 ? c / 12.92 : ((c + 0.055) / 1.055) ** 2.4);

// ------------------------------------------------------------------ OBJ / MTL reader (independent)

function decodeObj(text) {
  const verts = [];
  const tris = [];
  const mtllib = [];
  const used = [];
  for (const line of text.split(/\r?\n/)) {
    const t = line.trim().split(/\s+/);
    if (t[0] === 'v') verts.push(t.slice(1, 4).map(Number));
    else if (t[0] === 'mtllib') mtllib.push(t[1]);
    else if (t[0] === 'usemtl') used.push(t[1]);
    else if (t[0] === 'f') {
      const ids = t.slice(1).map((s) => {
        const i = Number(s.split('/')[0]);
        return i < 0 ? verts.length + i : i - 1;
      });
      for (let k = 1; k + 1 < ids.length; ++k) tris.push([ids[0], ids[k], ids[k + 1]].map((i) => verts[i]));
    }
  }
  return { tris, verts, mtllib, used };
}

function decodeMtl(text) {
  const materials = {};
  let current = null;
  for (const line of text.split(/\r?\n/)) {
    const t = line.trim().split(/\s+/);
    if (t[0] === 'newmtl') current = materials[t[1]] = {};
    else if (current && t[0] === 'Kd') current.kd = t.slice(1, 4).map(Number);
  }
  return materials;
}

// ZIP package through Python's zipfile (an implementation independent of ours): {name: base64}.
function pythonZip(bytes) {
  const probe = spawnSync('python3', ['--version']);
  if (probe.status !== 0) return null;
  const dir = mkdtempSync(path.join(os.tmpdir(), 'bendcore-zip-'));
  try {
    const file = path.join(dir, 'package.zip');
    writeFileSync(file, bytes);
    const script =
      'import sys, zipfile, json, base64\n' +
      'z = zipfile.ZipFile(sys.argv[1])\n' +
      'assert z.testzip() is None\n' +
      'print(json.dumps({n: base64.b64encode(z.read(n)).decode() for n in z.namelist()}))\n';
    const r = spawnSync('python3', ['-I', '-c', script, file], { encoding: 'utf8', maxBuffer: 1 << 28 });
    assert.equal(r.status, 0, `python zipfile: ${r.stderr}`);
    const entries = JSON.parse(r.stdout);
    return Object.fromEntries(Object.entries(entries).map(([k, v]) => [k, Buffer.from(v, 'base64')]));
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
}

// ------------------------------------------------------------------ 3MF / STL readers

function decode3mf(files) {
  const model = files['3D/3dmodel.model'].toString('utf8');
  const verts = [...model.matchAll(/<vertex x="([^"]+)" y="([^"]+)" z="([^"]+)"/g)].map((m) => [Number(m[1]), Number(m[2]), Number(m[3])]);
  const tris = [...model.matchAll(/<triangle v1="(\d+)" v2="(\d+)" v3="(\d+)"/g)].map((m) => [m[1], m[2], m[3]].map((i) => verts[Number(i)]));
  const colors = [...model.matchAll(/displaycolor="(#[0-9A-Fa-f]{6,8})"/g)].map((m) => m[1].toUpperCase());
  return { model, tris, colors };
}

function readStl(bytes) {
  const buf = Buffer.from(bytes);
  const n = buf.readUInt32LE(80);
  assert.equal(84 + n * 50, buf.length, 'binary STL size');
  const tris = [];
  for (let i = 0; i < n; ++i) {
    const o = 84 + i * 50 + 12;
    tris.push([0, 1, 2].map((v) => [0, 1, 2].map((c) => buf.readFloatLE(o + v * 12 + c * 4))));
  }
  return tris;
}

// ------------------------------------------------------------------ STEP text reader (independent)

function stepEntities(text) {
  const body = text.slice(text.indexOf('DATA;'));
  const map = new Map();
  for (const m of body.matchAll(/#(\d+)\s*=\s*([\s\S]*?);\s*(?=#\d+\s*=|ENDSEC)/g)) map.set(Number(m[1]), m[2].replace(/\s+/g, ' ').trim());
  return map;
}

const withKeyword = (map, keyword) => [...map].filter(([, v]) => v.startsWith(`${keyword}(`)).map(([id]) => id);
const refsOf = (s) => [...s.matchAll(/#(\d+)/g)].map((m) => Number(m[1]));

// Deviations [lower, upper] of every PLUS_MINUS_TOLERANCE of the file, in file order.
function stepTolerances(map) {
  const out = [];
  for (const id of withKeyword(map, 'PLUS_MINUS_TOLERANCE')) {
    const [range] = refsOf(map.get(id));
    const value = map.get(range);
    assert.ok(value.startsWith('TOLERANCE_VALUE('), `tolerance range ${value}`);
    out.push(refsOf(value).map((r) => Number(/MEASURE_WITH_UNIT\((?:LENGTH_MEASURE\()?([^,)]*)/.exec(map.get(r))[1])));
  }
  return out;
}

// ================================================================== tests

describe('glTF and GLB', () => {
  test('box: 12 triangles, metres and Y-up, volume and area by the formula, material colour', () => {
    withBox((doc) => {
      const g = decodeGltf(doc.exportFile('glb', { name: 'Box' }));
      assert.equal(g.tris.length, 12);
      assert.equal(g.vertices, 24, 'a box has 24 vertices: 4 per face, flat normals');
      // mm^3 from m^3
      relClose(soupVolume(g.tris) * 1e9, boxVolume, 1e-6, 'volume');
      relClose(soupArea(g.tris) * 1e6, boxArea, 1e-6, 'area');
      const b = bounds(g.tris);
      // The part is x 0..100, y 0..60, z 0..20 mm; glTF is Y-up: (x, z, -y) in metres.
      const near = (a, e) => assert.ok(Math.abs(a - e) < 1e-7, `${a} vs ${e}`);
      near(b.lo[0], 0); near(b.hi[0], 0.1);
      near(b.lo[1], 0); near(b.hi[1], 0.02);
      near(b.lo[2], -0.06); near(b.hi[2], 0);
      assert.equal(g.json.asset.generator && typeof g.json.asset.generator, 'string');
      const m = g.primitives[0].material.pbrMetallicRoughness.baseColorFactor;
      for (let c = 0; c < 3; ++c) assert.ok(Math.abs(m[c] - srgbToLinear(steel.color[c] / 255)) < 2e-3, `base colour ${c}: ${m[c]}`);
      assert.equal(m[3], 1);
    });
  });

  test('.gltf embeds the buffer and has the same geometry; no material colour without a material', () => {
    withBox((doc) => {
      const glb = decodeGltf(doc.exportFile('glb'));
      const gltf = decodeGltf(doc.exportFile('gltf'));
      assert.equal(gltf.tris.length, glb.tris.length);
      relClose(soupVolume(gltf.tris) * 1e9, boxVolume, 1e-6, 'volume of the .gltf');
      assert.equal(doc.exportFile('gltf')[0], '{'.charCodeAt(0), 'the .gltf is JSON text');
    });
    withBox((doc) => {
      const plain = decodeGltf(doc.exportFile('glb', { colors: false }));
      const colour = plain.primitives[0].material?.pbrMetallicRoughness?.baseColorFactor;
      if (colour) for (let c = 0; c < 3; ++c) assert.ok(Math.abs(colour[c] - srgbToLinear(steel.color[c] / 255)) > 1e-3 || steel.color[c] === 0, 'no material colour with colors: false');
    });
  });

  test('cylinder: area and volume within the chordal bound, finer deflection means more triangles and a smaller error', () => {
    withCylinder((doc) => {
      let last = null;
      for (const d of [0.5, 0.1, 0.02]) {
        const g = decodeGltf(doc.exportFile('glb', { linearDeflection: d, angularDeflectionDeg: 45 }));
        const volume = soupVolume(g.tris) * 1e9;
        const area = soupArea(g.tris) * 1e6;
        // A polygon inscribed in a circle of radius r with sag d: area/exact = sin(t)/t with
        // cos(t) = 1 - d/r, so the relative deficit is below d/r (loosely) and never negative.
        const deficitV = (cylVolume - volume) / cylVolume;
        const deficitA = (cylArea - area) / cylArea;
        assert.ok(deficitV >= -1e-6 && deficitV <= d / CYL.r, `volume deficit ${deficitV} for d=${d}`);
        assert.ok(deficitA >= -1e-6 && deficitA <= d / CYL.r, `area deficit ${deficitA} for d=${d}`);
        if (last) {
          assert.ok(g.tris.length > last.n, `triangles ${g.tris.length} > ${last.n}`);
          assert.ok(deficitV < last.deficit, 'the error decreases with the deflection');
        }
        last = { n: g.tris.length, deficit: deficitV };
      }
    });
  });
});

describe('OBJ', () => {
  test('geometry only: millimetres, Z-up, volume and area; no material library', () => {
    withBox((doc) => {
      const text = Buffer.from(doc.exportFile('obj', { name: 'Box' })).toString('utf8');
      const o = decodeObj(text);
      assert.deepEqual(o.mtllib, []);
      assert.deepEqual(o.used, []);
      assert.equal(o.tris.length, 12);
      relClose(soupVolume(o.tris), boxVolume, 1e-6, 'volume');
      relClose(soupArea(o.tris), boxArea, 1e-6, 'area');
      const b = bounds(o.tris);
      assert.deepEqual(b.lo.map((x) => Math.round(x * 1e6) / 1e6), [0, 0, 0]);
      assert.deepEqual(b.hi.map((x) => Math.round(x * 1e6) / 1e6), [BOX.l, BOX.w, BOX.h]);
    });
  });

  test('Y-up rotates the model: the height is along Y', () => {
    withBox((doc) => {
      const o = decodeObj(Buffer.from(doc.exportFile('obj', { objUp: 'y' })).toString('utf8'));
      const b = bounds(o.tris);
      const ext = b.hi.map((v, i) => Math.round((v - b.lo[i]) * 1e6) / 1e6);
      assert.deepEqual(ext, [BOX.l, BOX.h, BOX.w]);
      relClose(soupVolume(o.tris), boxVolume, 1e-6, 'volume');
    });
  });

  test('obj-zip: .obj and .mtl with the material colour, read by Python zipfile', () => {
    withBox((doc) => {
      const files = pythonZip(doc.exportFile('obj-zip', { name: 'Box' }));
      if (!files) return;
      const names = Object.keys(files).sort();
      assert.equal(names.length, 2, names.join(','));
      const objName = names.find((n) => n.endsWith('.obj'));
      const mtlName = names.find((n) => n.endsWith('.mtl'));
      assert.ok(objName && mtlName, names.join(','));
      const o = decodeObj(files[objName].toString('utf8'));
      assert.deepEqual(o.mtllib, [mtlName], 'mtllib names the .mtl in the package');
      assert.ok(o.used.length >= 1);
      const mtl = decodeMtl(files[mtlName].toString('utf8'));
      assert.ok(o.used.every((u) => u in mtl), 'every usemtl has a newmtl');
      const kd = mtl[o.used[0]].kd;
      // OBJ keeps the sRGB values of the colour (OCCT writes them as they are).
      for (let c = 0; c < 3; ++c) assert.ok(Math.abs(kd[c] - steel.color[c] / 255) < 5e-3, `Kd ${c}: ${kd[c]} vs ${steel.color[c] / 255}`);
      relClose(soupVolume(o.tris), boxVolume, 1e-6, 'volume');
    });
  });

  test('the cylinder has the area of the formula within the deflection', () => {
    withCylinder((doc) => {
      const o = decodeObj(Buffer.from(doc.exportFile('obj', { linearDeflection: 0.02, angularDeflectionDeg: 45 })).toString('utf8'));
      relClose(soupArea(o.tris), cylArea, 0.02 / CYL.r, 'area');
      relClose(soupVolume(o.tris), cylVolume, 0.02 / CYL.r, 'volume');
    });
  });
});

describe('3MF and STL with selectable precision', () => {
  test('3MF: Python zipfile reads it; volume, area and material colour', () => {
    withBox((doc) => {
      const files = pythonZip(doc.exportFile('3mf'));
      if (!files) return;
      const m = decode3mf(files);
      assert.equal(m.tris.length, 12);
      relClose(soupVolume(m.tris), boxVolume, 1e-6, 'volume');
      relClose(soupArea(m.tris), boxArea, 1e-6, 'area');
      const hex = `#${steel.color.map((c) => c.toString(16).padStart(2, '0')).join('')}`.toUpperCase();
      assert.ok(m.colors.some((c) => c.startsWith(hex)), `displaycolor ${m.colors} has ${hex}`);
    });
  });

  test('STL and 3MF: the triangle count follows the deflection and the error stays within the bound', () => {
    withCylinder((doc) => {
      let previous = Infinity;
      for (const d of [0.5, 0.1, 0.02]) {
        const stl = readStl(doc.exportFile('stl', { linearDeflection: d, angularDeflectionDeg: 45 }));
        const stats = doc.meshStats({ linearDeflection: d, angularDeflectionDeg: 45 });
        assert.equal(stats.triangles, stl.length, 'meshStats counts the triangles that the file has');
        relClose(stats.area, soupArea(stl), 1e-5, 'meshStats area');
        relClose(stats.volume, soupVolume(stl), 1e-5, 'meshStats volume');
        const deficitA = (cylArea - soupArea(stl)) / cylArea;
        assert.ok(deficitA >= -1e-6 && deficitA <= d / CYL.r, `area deficit ${deficitA} for d=${d}`);
        assert.ok(stl.length > (previous === Infinity ? 0 : previous), 'finer deflection, more triangles');
        previous = stl.length;
        const files = pythonZip(doc.exportFile('3mf', { linearDeflection: d, angularDeflectionDeg: 45 }));
        if (files) {
          const m = decode3mf(files);
          assert.equal(m.tris.length, stl.length, '3MF and STL share the tessellation');
          relClose(soupVolume(m.tris), cylVolume, d / CYL.r, '3MF volume');
        }
      }
    });
  });

  test('deflections outside the range are InvalidInput', () => {
    withBox((doc) => {
      for (const f of ['stl', '3mf', 'glb', 'gltf', 'obj', 'obj-zip']) {
        assert.throws(() => doc.exportFile(f, { linearDeflection: 0 }), (e) => e.code === 'InvalidInput', f);
        assert.throws(() => doc.exportFile(f, { angularDeflectionDeg: 120 }), (e) => e.code === 'InvalidInput', f);
      }
      assert.throws(() => doc.exportFile('fbx', {}), (e) => e.code === 'InvalidInput');
      assert.throws(() => doc.exportFile('obj', { objUp: 'x' }), (e) => e.code === 'InvalidInput');
    });
  });
});

describe('STEP AP242 with PMI', () => {
  function measured(doc) {
    const mesh = doc.tessellate('final', MESH);
    const x0 = faceWhere(mesh, (x) => Math.abs(x) < 1e-9, 'x = 0');
    const x1 = faceWhere(mesh, (x) => Math.abs(x - BOX.l) < 1e-9, 'x = 100');
    return { x0, x1 };
  }

  test('a saved distance becomes a dimension with deviations; the geometry survives a read back', () => {
    withBox((doc) => {
      const { x0, x1 } = measured(doc);
      const id = doc.addMeasurement({ type: 'distance', a: { kind: 'face', index: x0 }, b: { kind: 'face', index: x1 }, label: 'Length' });
      doc.addMeasurement({ type: 'area', a: { kind: 'face', index: x0 } });
      const bytes = doc.exportFile('step', { pmi: { dimensions: [{ id, upper: 0.1, lower: -0.2 }] } });
      const text = Buffer.from(bytes).toString('latin1');
      assert.match(text, /AP242_MANAGED_MODEL_BASED_3D_ENGINEERING/);
      const map = stepEntities(text);
      assert.equal(withKeyword(map, 'DIMENSIONAL_LOCATION').length, 1);
      assert.deepEqual(stepTolerances(map), [[-0.2, 0.1]]);
      assert.ok([...map.values()].some((v) => /POSITIVE_LENGTH_MEASURE\(100\.?0*(?:E\+?0+)?\)/i.test(v)), 'nominal value 100');
      if (kernel) {
        const { shape } = kernel.importModel(bytes, 'step');
        try {
          relClose(shape.volumeProperties().volume, boxVolume, 1e-9, 'volume after read back');
          relClose(shape.surfaceProperties().area, boxArea, 1e-9, 'area after read back');
        } finally {
          shape.dispose();
        }
      }
    });
  });

  test('dimensions: "all" takes the saved measurements except an area; without pmi there is none', () => {
    withBox((doc) => {
      const { x0, x1 } = measured(doc);
      doc.addMeasurement({ type: 'distance', a: { kind: 'face', index: x0 }, b: { kind: 'face', index: x1 } });
      doc.addMeasurement({ type: 'area', a: { kind: 'face', index: x0 } });
      const withAll = stepEntities(Buffer.from(doc.exportFile('step', { pmi: {} })).toString('latin1'));
      assert.equal(withKeyword(withAll, 'DIMENSIONAL_LOCATION').length, 1);
      assert.equal(withKeyword(withAll, 'PLUS_MINUS_TOLERANCE').length, 0);
      const plain = Buffer.from(doc.exportFile('step', {})).toString('latin1');
      assert.doesNotMatch(plain, /DIMENSIONAL_LOCATION/);
      assert.match(plain, /AUTOMOTIVE_DESIGN|CONFIG_CONTROL_DESIGN/);
    });
  });

  test('ISO 286: the class takes the deviations of the standard for the nominal size', () => {
    withCylinder((doc) => {
      const mesh = doc.tessellate('final', MESH);
      const side = mesh.faceTypes.indexOf('Cylinder');
      assert.ok(side >= 0, 'the cylinder has a cylindrical face');
      const id = doc.addMeasurement({ type: 'radius', a: { kind: 'face', index: side } });
      // Ø40: ISO 286-1 tables, 30..50 mm: H7 = +25 / 0 um, k6 = +18 / +2 um, h9 = 0 / -62 um.
      const text = (cls) => Buffer.from(doc.exportFile('step', { pmi: { dimensions: [{ id, diameter: true, class: cls }] } })).toString('latin1');
      const check = (cls, lower, upper) => {
        const map = stepEntities(text(cls));
        assert.equal(withKeyword(map, 'DIMENSIONAL_SIZE').length, 1, cls);
        const [[lo, hi]] = stepTolerances(map);
        assert.ok(Math.abs(lo - lower) < 1e-9 && Math.abs(hi - upper) < 1e-9, `${cls}: ${lo}/${hi}`);
        assert.ok([...map.values()].some((v) => /POSITIVE_LENGTH_MEASURE\(40\.?0*\)/.test(v)), `${cls}: nominal diameter 40`);
      };
      check('H7', 0, 0.025);
      check('k6', 0.002, 0.018);
      check('h9', -0.062, 0);
    });
  });

  test('geometric tolerances and datums', () => {
    withBox((doc) => {
      const { x0, x1 } = measured(doc);
      const text = Buffer.from(
        doc.exportFile('step', {
          pmi: {
            dimensions: [],
            datums: [{ label: 'A', element: { kind: 'face', index: x0 } }],
            geometric: [
              { type: 'flatness', element: { kind: 'face', index: x0 }, value: 0.05 },
              { type: 'parallelism', element: { kind: 'face', index: x1 }, value: 0.1, datums: ['A'] },
            ],
          },
        }),
      ).toString('latin1');
      const map = stepEntities(text);
      assert.equal(withKeyword(map, 'FLATNESS_TOLERANCE').length, 1);
      // A tolerance with datums is a complex entity: GEOMETRIC_TOLERANCE_WITH_DATUM_REFERENCE + PARALLELISM_TOLERANCE.
      assert.equal([...map.values()].filter((v) => /PARALLELISM_TOLERANCE\(/.test(v) && /GEOMETRIC_TOLERANCE_WITH_DATUM_REFERENCE/.test(v)).length, 1);
      assert.ok(withKeyword(map, 'DATUM').length >= 1);
      assert.match(text, /'A'/);
    });
  });

  test('errors are diagnosed: AP214, other formats, a missing or dangling measurement, a bad class', () => {
    withBox((doc) => {
      const { x0, x1 } = measured(doc);
      const id = doc.addMeasurement({ type: 'distance', a: { kind: 'face', index: x0 }, b: { kind: 'face', index: x1 } });
      const bad = (opts, format = 'step') => assert.throws(() => doc.exportFile(format, opts), (e) => e.code === 'InvalidInput', JSON.stringify(opts));
      bad({ schema: 'AP214', pmi: {} });
      bad({ pmi: {} }, 'iges');
      bad({ pmi: {} }, 'stl');
      bad({ pmi: { dimensions: [{ id: 'Measure999' }] } });
      bad({ pmi: { dimensions: [{ id, class: 'Q7' }] } });
      bad({ pmi: { dimensions: [{ id, class: 'H7', upper: 0.1 }] } });
      bad({ pmi: { dimensions: [{ id, upper: -1, lower: 1 }] } });
      bad({ pmi: { dimensions: 'some' } });
      bad({ pmi: { geometric: [{ type: 'wobble', element: { kind: 'face', index: x0 }, value: 0.1 }] } });
      bad({ pmi: { geometric: [{ type: 'flatness', element: { kind: 'face', index: 999 }, value: 0.1 }] } });
      assert.throws(() => doc.exportFile('step', { pmi: {} }, 'before:Body'), (e) => e.code === 'InvalidInput');
    });
  });
});

describe('the part file does not change', () => {
  test('exports leave the document and its file as they were', () => {
    withBox((doc) => {
      const before = doc.save();
      for (const f of ['step', 'iges', 'stl', '3mf', 'glb', 'gltf', 'obj', 'obj-zip']) doc.exportFile(f, {});
      doc.meshStats({});
      assert.equal(doc.save(), before);
      assert.ok(JSON.parse(before).version <= 12, 'the format version is not raised by C4');
    });
  });
});
