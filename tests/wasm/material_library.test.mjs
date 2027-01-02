// Materials of the user and project levels in the part module (docs/kernel/ANALYSIS.md, section 1).
//
//   node tests/wasm/material_library.test.mjs --module <dir>

import assert from 'node:assert/strict';
import path from 'node:path';
import { test } from 'node:test';
import { fileURLToPath, pathToFileURL } from 'node:url';

const repo = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
const i = process.argv.indexOf('--module');
const moduleDir = path.resolve(i >= 0 ? process.argv[i + 1] : path.join(repo, 'build-wasm-all/wasm_modeling'));

test('project over user over built-in', async () => {
  const glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_modeling.mjs')).href);
  const api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_modeling_api.mjs')).href);
  const kernel = await api.loadModeling(glue.default, { bendcoreThreads: 4 });
  const text = (density) =>
    JSON.stringify({ format: 'bendcore-materials', version: 1, materials: [{ id: 'steel_s235', name: 'S235', category: 'steel', density_kg_m3: density, color: '#101010', source: 'test', verified: false }] });
  const density = () => kernel.materials().find((m) => m.id === 'steel_s235');
  assert.equal(density().density, 7850);
  kernel.loadMaterials('user', text(7000));
  kernel.loadMaterials('project', text(6000));
  assert.deepEqual([density().density, density().level], [6000, 'project']);
  kernel.loadMaterials('project', '');
  assert.deepEqual([density().density, density().level], [7000, 'user']);
  kernel.loadMaterials('user', '');
  assert.deepEqual([density().density, density().level], [7850, 'builtin']);
  setTimeout(() => process.exit(process.exitCode ?? 0), 100).unref();
});
