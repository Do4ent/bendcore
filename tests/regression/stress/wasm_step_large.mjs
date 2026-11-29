// Нагрузка в WASM: крупный STEP в модуле ядра bendcore_kernel_wasm (docs/qa/PERFORMANCE.md,
// раздел 6). Тот же файл и те же ожидаемые значения (<файл>.json генератора корпуса), что у
// нативного test_stress_step; сверка — по формулам генератора, не по «не упало».
//
//   node [--max-old-space-size=...] tests/regression/stress/wasm_step_large.mjs \
//        --module <каталог с bendcore_kernel.mjs> --file <large.step> [--report <файл.jsonl>] \
//        [--no-tessellate]
//
// Этапы: read_file (Node), readStep (копия байтов в память модуля + разбор + переход в BRep),
// counts / volume / bbox, tessellate. После каждого этапа — размер памяти модуля (WebAssembly
// .Memory, только растёт) и RSS процесса Node; пик процесса — VmHWM из /proc/self/status.
// Отказ readStep/tessellate — KernelError (ожидаемый исход при нехватке памяти модуля): печатается
// код и сообщение, код выхода 3; нарушение ожиданий — код 1; успех — 0.

import { readFileSync, appendFileSync, statSync } from 'node:fs';
import path from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const repo = path.resolve(here, '../../..');

function argument(name, fallback) {
  const i = process.argv.indexOf(`--${name}`);
  return i >= 0 && i + 1 < process.argv.length ? path.resolve(process.argv[i + 1]) : fallback;
}

const moduleDir = argument('module', path.join(repo, 'build-wasm-all/wasm_kernel'));
const file = argument('file', undefined);
const reportFile = argument('report', undefined);
const doTessellate = !process.argv.includes('--no-tessellate');
if (!file) {
  console.error('usage: wasm_step_large.mjs --module <dir> --file <large.step> [--report <file>] [--no-tessellate]');
  process.exit(2);
}

const MiB = 1024 * 1024;
function statusMiB(key) {
  const m = new RegExp(`^${key}:\\s+(\\d+) kB`, 'm').exec(readFileSync('/proc/self/status', 'utf8'));
  return m ? Number(m[1]) / 1024 : 0;
}

let wasmMemory = null;
const wasmMiB = () => (wasmMemory ? wasmMemory.buffer.byteLength / MiB : 0);

// Память модуля: Emscripten экспортирует её из экземпляра, перехватываем его создание, чтобы
// читать размер без экспорта HEAP* из модуля.
// Экспорт памяти в релизной сборке имеет сокращённое имя — ищем по типу.
function captureMemory(instance) {
  if (wasmMemory) return;
  for (const value of Object.values(instance?.exports ?? {})) {
    if (value instanceof WebAssembly.Memory) wasmMemory = value;
  }
}
for (const name of ['instantiate', 'instantiateStreaming']) {
  const original = WebAssembly[name];
  if (typeof original !== 'function') continue;
  WebAssembly[name] = async function (...args) {
    const out = await original.apply(this, args);
    const instance = out.instance ?? out;
    captureMemory(instance);
    return out;
  };
}

const results = [];
function report(step, seconds, extra = {}) {
  const row = {
    time: new Date().toISOString().replace(/\.\d+Z$/, 'Z'),
    test: 'step_large_wasm',
    step,
    seconds: Number(seconds.toFixed(3)),
    wasm_memory_mib: Math.round(wasmMiB()),
    rss_mib: Math.round(statusMiB('VmRSS')),
    peak_rss_mib: Math.round(statusMiB('VmHWM')),
    ...extra,
  };
  results.push(row);
  console.log(`[stress] ${JSON.stringify(row)}`);
  if (reportFile) appendFileSync(reportFile, `${JSON.stringify(row)}\n`);
}

const failures = [];
function expectNear(what, actual, expected, tol) {
  if (!(Math.abs(actual - expected) <= tol)) failures.push(`${what}: ${actual} vs ${expected} (tol ${tol})`);
}
function expectEqual(what, actual, expected) {
  if (actual !== expected) failures.push(`${what}: ${actual} vs ${expected}`);
}

const expect = JSON.parse(readFileSync(`${file}.json`, 'utf8'));
const fileMiB = statSync(file).size / MiB;

const factory = (await import(pathToFileURL(path.join(moduleDir, 'bendcore_kernel.mjs')).href)).default;
const { loadKernel, KernelError } = await import(pathToFileURL(path.join(moduleDir, 'bendcore_kernel_api.mjs')).href);
const kernel = await loadKernel(factory);
console.log(`module ${moduleDir}; OCCT ${kernel.info().occtVersion}; file ${fileMiB.toFixed(1)} MiB, ` +
            `${expect.solids} solids; wasm memory at start ${wasmMiB().toFixed(0)} MiB`);

let t0 = performance.now();
let bytes = new Uint8Array(readFileSync(file));
report('read_file', (performance.now() - t0) / 1000, { file_mib: Number(fileMiB.toFixed(1)) });

let shape;
t0 = performance.now();
try {
  shape = kernel.readStep(bytes);
} catch (e) {
  const seconds = (performance.now() - t0) / 1000;
  const isKernel = e instanceof KernelError;
  report('readStep', seconds, {
    outcome: 'error',
    error_kind: isKernel ? 'KernelError' : e?.constructor?.name ?? typeof e,
    error_code: isKernel ? e.code : undefined,
    error_message: String(isKernel ? e.detail : e?.message ?? e).slice(0, 300),
  });
  process.exit(3);
}
report('readStep', (performance.now() - t0) / 1000, { outcome: 'ok' });
bytes = null;

try {
  t0 = performance.now();
  const c = shape.counts();
  expectEqual('solids', c.solids, expect.solids);
  expectEqual('faces', c.faces, expect.faces);
  const v = shape.volumeProperties().volume;
  expectNear('volume', v, expect.volume, expect.volume * expect.volume_rel_tol);
  const b = shape.boundingBox();
  const lo = b.min ?? b.lo ?? [b.xmin, b.ymin, b.zmin];
  const hi = b.max ?? b.hi ?? [b.xmax, b.ymax, b.zmax];
  for (let k = 0; k < 3; ++k) {
    expectNear(`bbox_min[${k}]`, lo[k], expect.bbox_min[k], 1e-4);
    expectNear(`bbox_max[${k}]`, hi[k], expect.bbox_max[k], 1e-4);
  }
  report('counts_volume_bbox', (performance.now() - t0) / 1000, { solids: c.solids, faces: c.faces, volume: v });

  if (doTessellate) {
    t0 = performance.now();
    const mesh = shape.tessellate({ linearDeflection: 0.1, angularDeflection: 0.5 });
    const triangles = mesh.indices.length / 3;
    const boxes = expect.boxes;
    const cyl = expect.cylinders;
    if (!(triangles >= 12 * boxes + (2 * 14 + 2 * 16) * cyl)) failures.push(`triangles: ${triangles} below the topological bound`);
    expectEqual('face spans', mesh.faceSpans.length / 3, expect.faces);
    expectEqual('missing faces', mesh.missingFaces?.length ?? 0, 0);
    report('tessellate', (performance.now() - t0) / 1000, { outcome: 'ok', triangles });
  }
  shape.dispose();
} catch (e) {
  const isKernel = e instanceof KernelError;
  report('after_import', (performance.now() - t0) / 1000, {
    outcome: 'error',
    error_kind: isKernel ? 'KernelError' : e?.constructor?.name ?? typeof e,
    error_code: isKernel ? e.code : undefined,
    error_message: String(isKernel ? e.detail : e?.message ?? e).slice(0, 300),
  });
  process.exit(3);
}

if (failures.length) {
  console.error(`FAILED:\n  ${failures.join('\n  ')}`);
  process.exit(1);
}
console.log('OK');
