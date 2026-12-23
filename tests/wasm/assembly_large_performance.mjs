// Measurement of a large assembly in bendcore_assembly_wasm (docs/qa/PERFORMANCE.md). The file
// (10 000 occurrences, 500 parts) is written by the native test
// test_assembly_document_large_performance with BENDCORE_LARGE_OUT=<file>.
//
//   node tests/wasm/assembly_large_performance.mjs --module <dir> --file <assembly.json> --drag <occurrence id>

import fs from 'node:fs';
import path from 'node:path';
import { pathToFileURL } from 'node:url';

const argument = (name) => {
  const i = process.argv.indexOf(`--${name}`);
  if (i < 0 || i + 1 >= process.argv.length) throw new Error(`--${name} is required`);
  return process.argv[i + 1];
};
const moduleDir = path.resolve(argument('module'));
const text = fs.readFileSync(argument('file'), 'utf8');
const drag = Number(argument('drag'));

const glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_assembly.mjs')).href);
const api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_assembly_api.mjs')).href);
const assembly = await api.loadAssembly(glue.default);

const time = (label, body) => {
  const start = performance.now();
  const value = body();
  console.log(`${label}: ${((performance.now() - start) / 1000).toFixed(3)} s; rss ${(process.memoryUsage().rss / 1048576).toFixed(0)} MB`);
  return value;
};

console.log(`file ${(text.length / 1048576).toFixed(1)} MB`);
const { document: doc } = time('lightweight load', () => assembly.loadDocument(text, { lightweight: true }));
const tess = time('cached meshes and placements (tessellate lod)', () => doc.tessellate({ lod: true }));
console.log(`occurrences ${tess.occurrences.length}, meshes ${Object.keys(tess.meshes).length}`);
const state = time('state (tree, diagnostics)', () => doc.state());
console.log(`pending B-rep ${state.pendingGeometry}`);
const place = state.occurrences.find((o) => o.id === drag).placement.position;
time('drag begin', () => doc.dragBegin(drag, place));
for (let pass = 0; pass < 3; ++pass)
  time(`drag move ${pass}`, () => doc.dragMove([place[0], place[1], place[2] + 5 * (pass + 1)], { changedOnly: true }));
time('drag end', () => doc.dragEnd());
time('state after drag', () => doc.state());
time('save', () => doc.save());
doc.dispose();
console.log(`peak RSS of the process ${(process.resourceUsage().maxRSS / 1024).toFixed(0)} MB`);
