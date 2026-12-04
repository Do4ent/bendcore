// Нагрузка в WASM: крупный STEP в модуле ядра bendcore_kernel_wasm (docs/qa/PERFORMANCE.md,
// раздел 6). Тот же файл и те же ожидаемые значения (<файл>.json генератора корпуса), что у
// нативного test_stress_step; сверка — по формулам генератора, не по «не упало».
//
//   node [--max-old-space-size=...] tests/regression/stress/wasm_step_large.mjs \
//        --module <каталог с bendcore_kernel.mjs> --file <large.step> [--report <файл.jsonl>] \
//        [--no-tessellate] [--batch-faces <N>] [--import-model]
//
// --import-model: импорт через importModel(bytes, 'step') (XCAF: структура, имена, цвета — путь
// приложения, KernelViewerApp) вместо readStep; этап в отчёте называется так же, readStep.
//
// Для сверки качества между сборками строка tessellate содержит число вершин и треугольников,
// хэш (индекс грани, число треугольников) по faceSpans и площадь сетки против точной (BRepGProp).
//
// Этапы: read_file (Node), readStep (разбор прямо из буфера JS кусками по 1 МиБ, без копии файла
// в памяти модуля, + переход в BRep),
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
const viaImportModel = process.argv.includes('--import-model');
// Faces per BRepMesh run (TessellationParams.batchFaceLimit); absent: the kernel default.
const batchIdx = process.argv.indexOf('--batch-faces');
const batchFaceLimit = batchIdx >= 0 ? Number(process.argv[batchIdx + 1]) : undefined;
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
let kernelRef = null;
// A module with pthreads imports its (shared) memory instead of exporting it: then the heap size
// the module reports (kernel.info().heapBytes, emscripten_get_heap_size) is the same number.
const wasmMiB = () => (wasmMemory ? wasmMemory.buffer.byteLength / MiB
  : kernelRef?.info().heapBytes !== undefined ? kernelRef.info().heapBytes / MiB : 0);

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
    // Held by malloc now (modules that report it): the heap above minus this is free space.
    allocated_mib: kernelRef?.info().allocatedBytes !== undefined
      ? Math.round(kernelRef.info().allocatedBytes / MiB) : undefined,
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

// Mesh area in double precision and a hash of the per-face triangle counts.
function meshFingerprint(mesh) {
  const p = mesh.positions;
  const ix = mesh.indices;
  let area = 0;
  for (let t = 0; t < ix.length; t += 3) {
    const a = 3 * ix[t], b = 3 * ix[t + 1], c = 3 * ix[t + 2];
    const ux = p[b] - p[a], uy = p[b + 1] - p[a + 1], uz = p[b + 2] - p[a + 2];
    const vx = p[c] - p[a], vy = p[c + 1] - p[a + 1], vz = p[c + 2] - p[a + 2];
    const cx = uy * vz - uz * vy, cy = uz * vx - ux * vz, cz = ux * vy - uy * vx;
    area += 0.5 * Math.sqrt(cx * cx + cy * cy + cz * cz);
  }
  let hash = 0x811c9dc5;
  const mix = (v) => {
    for (let k = 0; k < 4; ++k) {
      hash ^= (v >>> (8 * k)) & 0xff;
      hash = Math.imul(hash, 0x01000193) >>> 0;
    }
  };
  const spans = mesh.faceSpans;
  for (let s = 0; s < spans.length; s += 3) {
    mix(spans[s]);
    mix(spans[s + 2] / 3);
  }
  return { area, hash: hash.toString(16).padStart(8, '0') };
}

const expect = JSON.parse(readFileSync(`${file}.json`, 'utf8'));
const fileMiB = statSync(file).size / MiB;

const factory = (await import(pathToFileURL(path.join(moduleDir, 'bendcore_kernel.mjs')).href)).default;
const { loadKernel, KernelError } = await import(pathToFileURL(path.join(moduleDir, 'bendcore_kernel_api.mjs')).href);
const kernel = await loadKernel(factory);
kernelRef = kernel;
console.log(`module ${moduleDir}; OCCT ${kernel.info().occtVersion}; file ${fileMiB.toFixed(1)} MiB, ` +
            `${expect.solids} solids; wasm memory at start ${wasmMiB().toFixed(0)} MiB`);

let t0 = performance.now();
let bytes = new Uint8Array(readFileSync(file));
report('read_file', (performance.now() - t0) / 1000, { file_mib: Number(fileMiB.toFixed(1)) });

let shape;
t0 = performance.now();
try {
  shape = viaImportModel ? kernel.importModel(bytes, 'step').shape : kernel.readStep(bytes);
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
report('readStep', (performance.now() - t0) / 1000, { outcome: 'ok', via: viaImportModel ? 'importModel' : 'readStep' });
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
    const mesh = shape.tessellate({ linearDeflection: 0.1, angularDeflection: 0.5, batchFaceLimit });
    const seconds = (performance.now() - t0) / 1000;
    const triangles = mesh.indices.length / 3;
    const boxes = expect.boxes;
    const cyl = expect.cylinders;
    if (!(triangles >= 12 * boxes + (2 * 14 + 2 * 16) * cyl)) failures.push(`triangles: ${triangles} below the topological bound`);
    expectEqual('face spans', mesh.faceSpans.length / 3, expect.faces);
    expectEqual('missing faces', mesh.missingFaces?.length ?? 0, 0);
    // Quality fingerprint, to compare builds on the same file and parameters: vertex count,
    // FNV-1a hash of (face index, triangle count) over the face spans, and the mesh area
    // against the exact B-rep area (BRepGProp). The chord error of a 0.1 mm mesh on cylinders
    // R5 bounds the area defect: |mesh - exact| / exact stays below 1 %.
    const fp = meshFingerprint(mesh);
    const exactArea = shape.surfaceProperties().area;
    const areaRel = Math.abs(fp.area - exactArea) / exactArea;
    if (!(areaRel < 0.01)) failures.push(`mesh area ${fp.area} vs B-rep ${exactArea} (rel ${areaRel})`);
    report('tessellate', seconds, {
      outcome: 'ok', triangles, vertices: mesh.positions.length / 3, spans_hash: fp.hash,
      mesh_area: Number(fp.area.toFixed(3)), brep_area: Number(exactArea.toFixed(3)),
      area_rel: Number(areaRel.toExponential(3)),
    });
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
// The worker pool of a module with pthreads keeps the event loop alive: exit explicitly.
process.exit(0);
