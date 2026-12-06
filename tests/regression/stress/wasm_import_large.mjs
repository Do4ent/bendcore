// Память модуля при импорте крупного STEP/IGES в документ сборки и в деталь сборки
// (docs/qa/PERFORMANCE.md, раздел 7, «Импорт в сборку и в деталь»). Один путь импорта на процесс:
// память модуля WebAssembly только растёт, поэтому каждый замер — в свежем модуле.
//
//   node tests/regression/stress/wasm_import_large.mjs --module <каталог wasm_assembly> \
//        --file <large.step|large.igs> --path <importStep|insertPart|importIges|insertPartIges> \
//        --input <bytes|text> [--report <файл.jsonl>]
//
// --input bytes: Uint8Array файла — чтение без копии файла в памяти модуля (STEP кусками из буфера
// JS, IGES — файл MEMFS над буфером JS); text: строка JS (latin1) — прежний путь с копией файла в
// std::string модуля. Сверка — с эталоном генератора (<файл>.json: объём, число тел), не «не
// упало»: importStep/importIges — объём всех деталей документа, insertPart — объём вставленной
// детали. Строка отчёта: время импорта, память модуля после импорта (WebAssembly.Memory), RSS и
// пик RSS процесса Node. Код выхода: 0 — успех, 1 — расхождение с эталоном, 3 — KernelError.

import { readFileSync, appendFileSync, statSync } from 'node:fs';
import path from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const repo = path.resolve(here, '../../..');

function argument(name, fallback) {
  const i = process.argv.indexOf(`--${name}`);
  return i >= 0 && i + 1 < process.argv.length ? process.argv[i + 1] : fallback;
}

const moduleDir = path.resolve(argument('module', path.join(repo, 'build-wasm-all/wasm_assembly')));
const file = argument('file', undefined);
const reportFile = argument('report', undefined);
const importPath = argument('path', 'importStep');
const input = argument('input', 'bytes');
const PATHS = ['importStep', 'insertPart', 'importIges', 'insertPartIges'];
if (!file || !PATHS.includes(importPath) || !['bytes', 'text'].includes(input)) {
  console.error(`usage: wasm_import_large.mjs --module <dir> --file <file> --path <${PATHS.join('|')}> --input <bytes|text>`);
  process.exit(2);
}

const MiB = 1024 * 1024;
function statusMiB(key) {
  const m = new RegExp(`^${key}:\\s+(\\d+) kB`, 'm').exec(readFileSync('/proc/self/status', 'utf8'));
  return m ? Number(m[1]) / 1024 : 0;
}

// Память модуля: экспорт памяти в релизной сборке имеет сокращённое имя — ищем по типу.
let wasmMemory = null;
for (const name of ['instantiate', 'instantiateStreaming']) {
  const original = WebAssembly[name];
  if (typeof original !== 'function') continue;
  WebAssembly[name] = async function (...args) {
    const out = await original.apply(this, args);
    const instance = out.instance ?? out;
    for (const value of Object.values(instance?.exports ?? {})) {
      if (value instanceof WebAssembly.Memory && !wasmMemory) wasmMemory = value;
    }
    return out;
  };
}
const wasmMiB = () => (wasmMemory ? wasmMemory.buffer.byteLength / MiB : 0);

function report(step, seconds, extra = {}) {
  const row = {
    time: new Date().toISOString().replace(/\.\d+Z$/, 'Z'),
    test: 'import_large_wasm',
    path: importPath,
    input,
    step,
    seconds: Number(seconds.toFixed(3)),
    wasm_memory_mib: Math.round(wasmMiB()),
    rss_mib: Math.round(statusMiB('VmRSS')),
    peak_rss_mib: Math.round(statusMiB('VmHWM')),
    ...extra,
  };
  console.log(`[stress] ${JSON.stringify(row)}`);
  if (reportFile) appendFileSync(reportFile, `${JSON.stringify(row)}\n`);
}

const expect = JSON.parse(readFileSync(`${file}.json`, 'utf8'));
const fileMiB = statSync(file).size / MiB;
const factory = (await import(pathToFileURL(path.join(moduleDir, 'bendcore_assembly.mjs')).href)).default;
const { loadAssembly } = await import(pathToFileURL(path.join(moduleDir, 'bendcore_assembly_api.mjs')).href);
const assembly = await loadAssembly(factory);
console.log(`module ${moduleDir}; file ${fileMiB.toFixed(1)} MiB, ${expect.solids} solids; ` +
            `wasm memory at start ${wasmMiB().toFixed(0)} MiB`);

let t0 = performance.now();
let data = input === 'bytes' ? new Uint8Array(readFileSync(file)) : readFileSync(file, 'latin1');
report('read_file', (performance.now() - t0) / 1000, { file_mib: Number(fileMiB.toFixed(1)) });

const format = importPath.endsWith('Iges') ? 'iges' : 'step';
let doc;
t0 = performance.now();
try {
  if (importPath === 'importStep') doc = assembly.importStep(data);
  else if (importPath === 'importIges') doc = assembly.importIges(data);
  else {
    doc = assembly.createDocument();
    doc.insertPart({ name: 'Large', format, data, fixed: true });
  }
} catch (e) {
  report('import', (performance.now() - t0) / 1000, {
    outcome: 'error',
    error_code: e?.code,
    error_message: String(e?.detail ?? e?.message ?? e).slice(0, 300),
  });
  process.exit(3);
}
const importSeconds = (performance.now() - t0) / 1000;
data = null;
const mass = doc.massProperties();
const failures = [];
if (!(Math.abs(mass.volume - expect.volume) <= expect.volume * expect.volume_rel_tol)) {
  failures.push(`volume ${mass.volume} vs ${expect.volume}`);
}
report('import', importSeconds, {
  outcome: failures.length ? 'mismatch' : 'ok',
  volume: mass.volume,
  parts: mass.parts,
  definitions: doc.state().definitions.length,
});
doc.dispose();
for (const f of failures) console.error(`FAIL ${f}`);
process.exit(failures.length ? 1 : 0);
