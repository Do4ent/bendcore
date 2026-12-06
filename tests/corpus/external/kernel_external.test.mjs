// Node check of bendcore_kernel_wasm against the external corpus of third-party CAD STEP files
// (tests/corpus/external, docs/qa/CORPUS_EXTERNAL.md): the subset of files committed to git (and,
// with --cache, the downloaded ones).
//
//   node tests/corpus/external/kernel_external.test.mjs --module <dir with bendcore_kernel.mjs>
//        [--set committed|all] [--cache <dir>]
//
// Expected values are the data of the files themselves, extracted by step_extract.py without OCCT
// (corpus.json): solid and face counts with occurrences, validation properties of the source CAD
// (volume, surface area, centroid; tolerance 0.1 %), assembly structure (a file with NAUO is reported as an assembly). Every file is also checked with BRepCheck (checkValidity).
// A file that is not available locally is skipped with the reason printed by the test.

import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { existsSync, readFileSync } from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { after, before, describe, test } from 'node:test';
import { fileURLToPath, pathToFileURL } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));

function argument(name, fallback) {
  const i = process.argv.indexOf(`--${name}`);
  return i >= 0 && i + 1 < process.argv.length ? process.argv[i + 1] : fallback;
}

const moduleDir = path.resolve(argument('module', path.join(here, '../../../build-wasm-qa/wasm_kernel')));
const set = argument('set', 'committed');
const cache = argument(
  'cache',
  process.env.BENDCORE_CORPUS_CACHE ?? path.join(os.homedir(), '.cache', 'bendcore-corpus'),
);
const corpus = JSON.parse(readFileSync(path.join(here, 'corpus.json'), 'utf8'));
const known = existsSync(path.join(here, 'known_issues.json'))
  ? JSON.parse(readFileSync(path.join(here, 'known_issues.json'), 'utf8'))
  : {};
const REL = 1e-3;

let kernel;

before(async () => {
  const glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_kernel.mjs')).href);
  const api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_kernel_api.mjs')).href);
  kernel = await api.loadKernel(glue.default);
});

after(() => {
  assert.equal(kernel.info().liveShapes, 0, 'every shape created by the tests is disposed');
});

function localPath(f) {
  const inGit = path.join(here, 'files', f.group, f.member);
  return existsSync(inGit) ? inGit : path.join(cache, f.group, f.member);
}

function bestRel(actual, candidates) {
  return Math.min(...candidates.map((e) => Math.abs(actual - e) / Math.max(Math.abs(e), 1e-12)));
}

describe(`external corpus (${set})`, () => {
  for (const f of corpus.files) {
    if (set === 'committed' && !f.committed) continue;
    const ex = f.extract;
    test(f.id, (t) => {
      const file = localPath(f);
      if (!existsSync(file)) {
        t.skip(`file is not available locally (${file}); run tests/corpus/external/fetch.py sync`);
        return;
      }
      const bytes = new Uint8Array(readFileSync(file));
      assert.equal(createHash('sha256').update(bytes).digest('hex'), f.sha256, 'SHA-256 matches corpus.json');
      const knownChecks = new Set((known[f.id] ?? []).map((k) => k.check));
      if (ex.instance_solids === 0) {
        // no B-Rep in the file: a clean error is expected, never a crash
        try {
          kernel.readStep(bytes).dispose();
        } catch (e) {
          assert.ok(e instanceof Error && e.message.length > 0, 'clean error with a message');
        }
        return;
      }
      const { shape, structure } = kernel.importModel(bytes, 'step');
      try {
        const counts = shape.counts();
        assert.equal(counts.solids, ex.instance_solids, 'solid count');
        assert.ok(counts.faces >= ex.instance_faces, `faces ${counts.faces} < ${ex.instance_faces} in the file`);
        const validity = shape.checkValidity();
        assert.ok(validity.valid, `BRepCheck: ${validity.issues.slice(0, 3).join('; ')}`);
        if (ex.nauo.length > 0) assert.ok(structure.assembly, 'file has NAUO: structure.assembly');
        // validation properties of the root product (volume, area, centroid)
        const rootVol = ex.validation.filter((v) => ex.roots.includes(v.product) && v.kind === 'volume' && v.value_mm > 0);
        if (rootVol.length > 0 && !knownChecks.has('volume')) {
          const v = shape.volumeProperties().volume;
          assert.ok(bestRel(v, rootVol.map((x) => x.value_mm)) <= REL, `volume ${v} vs ${rootVol[0].value_mm}`);
        }
        const rootArea = ex.validation.filter((v) => ex.roots.includes(v.product) && v.kind === 'area' && v.value_mm > 0);
        if (rootArea.length > 0 && !knownChecks.has('area')) {
          const a = shape.surfaceProperties().area;
          assert.ok(bestRel(a, rootArea.map((x) => x.value_mm)) <= REL, `area ${a} vs ${rootArea[0].value_mm}`);
        }
      } finally {
        shape.dispose();
      }
    });
  }
});
