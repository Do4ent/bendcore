// Element names and geometry of the parts of gear pairs (stage F6c, docs/assembly/GENERATORS.md "Speeding up").
// The reference file tests/wasm/golden/gear_names_v1.json.gz was written by the build before the speed-up:
// for every part of the pairs below the list of elements in TopologyIndex order, each with its name, its
// geometry type and (when it has one) its mate entity. A speed-up must not change a name, its order or an
// entity beyond 1e-6 of the part size.
//
//   node tests/wasm/assembly_gear_names.test.mjs --module <dir with bendcore_assembly.mjs> [--write <file.json.gz>]

import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { test } from 'node:test';
import { fileURLToPath, pathToFileURL } from 'node:url';
import zlib from 'node:zlib';

const here = path.dirname(fileURLToPath(import.meta.url));
const repo = path.resolve(here, '../..');

function argument(name, fallback) {
  const i = process.argv.indexOf(`--${name}`);
  return i >= 0 && i + 1 < process.argv.length ? path.resolve(process.argv[i + 1]) : fallback;
}

const moduleDir = argument('module', path.join(repo, 'build-wasm-all/wasm_assembly'));
const writeTo = argument('write', '');
const goldenFile = path.join(here, 'golden/gear_names_v1.json.gz');

// A pair with the teeth cut without trimming, with trimmed tips (shift), helical, an undercut pinion.
const cases = [
  { name: 'spur m2 z20/40', params: { module: 2, z1: 20, z2: 40 } },
  { name: 'undercut m2 z12/20', params: { module: 2, z1: 12, z2: 20, bore1: 8, bore2: 12 } },
  { name: 'helical shifted m3 z17/33', params: { helix: 15, z1: 17, z2: 33, x1: 0.3, x2: 0.2, width: 12 } },
];

function elementsOf(doc, part) {
  const out = [];
  let scale = 1;
  for (const kind of ['face', 'edge', 'vertex']) {
    for (let index = 0; ; index += 1) {
      let info;
      try {
        info = doc.element({ path: part.path, kind, index });
      } catch (error) {
        if (/out of range/.test(String(error.message))) break;
        throw error;
      }
      const e = info.entity;
      out.push({
        kind,
        index,
        name: info.name,
        geometry: info.geometry,
        point: e ? e.point.map((x) => Number(x.toPrecision(10))) : null,
        direction: e && e.direction ? e.direction.map((x) => Number(x.toPrecision(10))) : null,
        radius: e && e.radius !== undefined ? Number(e.radius.toPrecision(10)) : null,
      });
      if (e) scale = Math.max(scale, ...e.point.map(Math.abs));
    }
  }
  return { scale, elements: out };
}

async function collect() {
  const glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_assembly.mjs')).href);
  const api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_assembly_api.mjs')).href);
  const assembly = await api.loadAssembly(glue.default);
  const result = {};
  for (const c of cases) {
    const doc = assembly.createDocument('Names');
    try {
      doc.createGenerator({ kind: 'spurGear', params: JSON.stringify(c.params) });
      const mass = doc.massProperties();
      for (const part of mass.components.filter((x) => /Шестерня|Колесо/.test(x.pathName))) {
        result[`${c.name}|${part.pathName.split('/').pop()}`] = elementsOf(doc, part);
      }
    } finally {
      doc.dispose();
    }
  }
  return result;
}

const near = (a, b, tol) => a === b || (a !== null && b !== null && Math.abs(a - b) <= tol);
const nearVec = (a, b, tol) => (a === null || b === null ? a === b : a.every((x, i) => Math.abs(x - b[i]) <= tol));

test('gear parts keep the names, the order and the geometry of the reference', async () => {
  const now = await collect();
  if (writeTo) {
    fs.mkdirSync(path.dirname(writeTo), { recursive: true });
    fs.writeFileSync(writeTo, zlib.gzipSync(JSON.stringify(now)));
    return;
  }
  const golden = JSON.parse(zlib.gunzipSync(fs.readFileSync(goldenFile)).toString());
  assert.deepEqual(Object.keys(now).sort(), Object.keys(golden).sort());
  for (const key of Object.keys(golden)) {
    const g = golden[key];
    const n = now[key];
    assert.equal(n.elements.length, g.elements.length, `${key}: number of elements`);
    const tol = 1e-6 * Math.max(1, g.scale);
    g.elements.forEach((ge, i) => {
      const ne = n.elements[i];
      assert.equal(ne.kind, ge.kind, `${key}[${i}] kind`);
      assert.equal(ne.name, ge.name, `${key}[${i}] name`);
      assert.equal(ne.geometry, ge.geometry, `${key}[${i}] ${ge.name} geometry`);
      assert.ok(nearVec(ne.point, ge.point, tol), `${key}[${i}] ${ge.name} point ${ne.point} vs ${ge.point}`);
      assert.ok(nearVec(ne.direction, ge.direction, 1e-9), `${key}[${i}] ${ge.name} direction`);
      assert.ok(near(ne.radius, ge.radius, tol), `${key}[${i}] ${ge.name} radius`);
    });
  }
});
