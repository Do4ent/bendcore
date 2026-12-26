// WASM threads benchmark (docs/qa/PERFORMANCE.md, раздел 6; docs/ui/APP_SHELL.md, «Многопоточность»).
//
// Measures, on the gearbox of examples/gearbox, the single-threaded modules against the modules
// built with pthreads (BENDCORE_WASM_THREADS=ON) on several thread counts:
//   tess_step      tessellation of the whole gearbox STEP (bendcore_kernel, KernelShape.tessellate)
//   tess_housing   tessellation of the housing part (bendcore_modeling, PartDocument.tessellate)
//   interference   interference check of the gearbox assembly (bendcore_assembly)
//   drawing        load and full rebuild of the gearbox assembly drawing (bendcore_drawing)
//   interference_seq  the same interference check with parallelPairs: false (pairs one after
//                  another in the calling thread, the algorithm before pairs went to threads)
//   import_step    importModel of the gearbox STEP with its XCAF structure (bendcore_kernel)
//   validity       checkValidity (BRepCheck_Analyzer) of the whole gearbox STEP (bendcore_kernel)
//   part_rebuild   load of every gearbox part document = full rebuild of its feature tree
//                  (bendcore_modeling; no BRep cache in the files)
// and checks that every configuration gives the same results (triangle counts, mesh areas,
// interference pairs and volume, views computed and sheet primitives).
//
//   node scripts/wasm_threads_benchmark.mjs --st build-wasm-st --mt build-wasm-mt \
//        [--threads 2,4] [--runs 3] [--warmup 1] [--only tess_step,drawing] [--json out.json]
//
// --st / --mt: build directories holding wasm_kernel, wasm_modeling, wasm_assembly, wasm_drawing.
// Every configuration runs in its own node process (one module instance and one worker pool);
// a step's time is the median of --runs runs after --warmup warm-up runs (default 1). Exit code 1 when the
// results of two configurations differ.
import { spawnSync } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { performance } from 'node:perf_hooks';
import { fileURLToPath, pathToFileURL } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const root = path.resolve(here, '..');
const gearbox = path.join(root, 'examples/gearbox');

function arg(name, fallback = null) {
  const i = process.argv.indexOf(`--${name}`);
  return i >= 0 && i + 1 < process.argv.length ? process.argv[i + 1] : fallback;
}

const STEPS = ['tess_step', 'tess_housing', 'interference', 'drawing'];
// Steps run only when named in --only.
const EXTRA_STEPS = ['interference_seq', 'import_step', 'validity', 'part_rebuild'];

function median(xs) {
  const s = [...xs].sort((a, b) => a - b);
  return s.length % 2 ? s[(s.length - 1) / 2] : (s[s.length / 2 - 1] + s[s.length / 2]) / 2;
}

function timed(runs, fn) {
  // Warm-up: module code compiled, pools started, caches of the JS engine filled.
  for (let i = 0; i < Number(arg('warmup', '1')); ++i) fn();
  const times = [];
  let last = null;
  for (let i = 0; i < runs; ++i) {
    const t0 = performance.now();
    last = fn();
    times.push((performance.now() - t0) / 1000);
  }
  return { seconds: median(times), runs: times, result: last };
}

function meshArea(m) {
  const p = m.positions;
  const ix = m.indices;
  let area = 0;
  for (let i = 0; i < ix.length; i += 3) {
    const a = 3 * ix[i],
      b = 3 * ix[i + 1],
      c = 3 * ix[i + 2];
    const ux = p[b] - p[a],
      uy = p[b + 1] - p[a + 1],
      uz = p[b + 2] - p[a + 2];
    const vx = p[c] - p[a],
      vy = p[c + 1] - p[a + 1],
      vz = p[c + 2] - p[a + 2];
    const x = uy * vz - uz * vy,
      y = uz * vx - ux * vz,
      z = ux * vy - uy * vx;
    area += 0.5 * Math.sqrt(x * x + y * y + z * z);
  }
  return area;
}

// One instance of each module per process: a second instance of the same glue fails to register
// its embind functions again.
const instances = new Map();
function once(name, load) {
  if (!instances.has(name)) instances.set(name, load());
  return instances.get(name);
}

async function importModule(dir, glue, api) {
  const g = await import(pathToFileURL(path.join(dir, glue)).href);
  const a = await import(pathToFileURL(path.join(dir, api)).href);
  return { factory: g.default, api: a };
}

// ------------------------------------------------------------------ child: one configuration

async function child() {
  const build = path.resolve(arg('build'));
  const threads = Number(arg('threads', '0'));
  const runs = Number(arg('runs', '3'));
  const only = (arg('only', STEPS.join(',')) || '').split(',');
  for (const o of only) if (!STEPS.includes(o) && !EXTRA_STEPS.includes(o)) throw new Error(`unknown step ${o}`);
  const options = threads > 0 ? { bendcoreThreads: threads } : {};
  const out = { build, threads: null, steps: {} };

  if (only.includes('tess_step')) {
    const { factory, api } = await importModule(path.join(build, 'wasm_kernel'), 'bendcore_kernel.mjs', 'bendcore_kernel_api.mjs');
    const kernel = await once('kernel', () => api.loadKernel(factory, options));
    out.threads = kernel.info().threads;
    const t0 = performance.now();
    const shape = kernel.readStep(new Uint8Array(fs.readFileSync(path.join(gearbox, 'gearbox.step'))));
    const readSeconds = (performance.now() - t0) / 1000;
    const params = { linearDeflection: 0.02, angularDeflection: 0.1 };
    const r = timed(runs, () => {
      const m = shape.tessellate(params);
      return { triangles: m.indices.length / 3, faces: m.faceSpans.length / 3, area: meshArea(m) };
    });
    out.steps.tess_step = { seconds: r.seconds, runs: r.runs, readStepSeconds: readSeconds, check: r.result };
    shape.dispose();
  }

  if (only.includes('import_step') || only.includes('validity')) {
    const { factory, api } = await importModule(path.join(build, 'wasm_kernel'), 'bendcore_kernel.mjs', 'bendcore_kernel_api.mjs');
    const kernel = await once('kernel', () => api.loadKernel(factory, options));
    out.threads = kernel.info().threads;
    const bytes = new Uint8Array(fs.readFileSync(path.join(gearbox, 'gearbox.step')));
    if (only.includes('import_step')) {
      const r = timed(runs, () => {
        const { shape, structure } = kernel.importModel(bytes, 'step');
        const counts = shape.counts();
        shape.dispose();
        return { roots: structure.roots ? structure.roots.length : 0, solids: counts.solids, faces: counts.faces };
      });
      out.steps.import_step = { seconds: r.seconds, runs: r.runs, check: r.result };
    }
    if (only.includes('validity')) {
      const shape = kernel.readStep(bytes);
      const r = timed(runs, () => {
        const v = shape.checkValidity();
        return { valid: v.valid ? 1 : 0, issues: v.issues.length };
      });
      out.steps.validity = { seconds: r.seconds, runs: r.runs, check: r.result };
      shape.dispose();
    }
  }

  if (only.includes('part_rebuild')) {
    const { factory, api } = await importModule(path.join(build, 'wasm_modeling'), 'bendcore_modeling.mjs', 'bendcore_modeling_api.mjs');
    const kernel = await once('modeling', () => api.loadModeling(factory, options));
    out.threads = kernel.info().threads;
    const files = fs.readdirSync(gearbox).filter((n) => n.endsWith('.bcpart.json')).sort();
    const texts = files.map((f) => fs.readFileSync(path.join(gearbox, f), 'utf8'));
    const r = timed(runs, () => {
      let features = 0,
        volume = 0;
      for (const text of texts) {
        const { document } = kernel.loadDocument(text);
        features += document.features().length;
        volume += document.massProperties(1000).volume ?? 0;
        document.dispose();
      }
      return { parts: texts.length, features, volume };
    });
    out.steps.part_rebuild = { seconds: r.seconds, runs: r.runs, check: r.result };
  }

  if (only.includes('tess_housing')) {
    const { factory, api } = await importModule(path.join(build, 'wasm_modeling'), 'bendcore_modeling.mjs', 'bendcore_modeling_api.mjs');
    const kernel = await once('modeling', () => api.loadModeling(factory, options));
    out.threads = kernel.info().threads;
    const { document } = kernel.loadDocument(fs.readFileSync(path.join(gearbox, 'housing.bcpart.json'), 'utf8'));
    const params = { linearDeflection: 0.01, angularDeflection: 0.05 };
    const r = timed(runs, () => {
      const m = document.tessellate('final', params);
      return { triangles: m.indices.length / 3, faces: m.faceSpans.length / 3, area: meshArea(m) };
    });
    out.steps.tess_housing = { seconds: r.seconds, runs: r.runs, check: r.result };
    document.dispose();
  }

  // The gearbox assembly with its 13 part documents registered (the standard parts carry their
  // BRep); the drawing gets the same assembly saved with embedded geometry.
  let assemblyEmbedded = null;
  if (only.includes('interference') || only.includes('interference_seq') || only.includes('drawing')) {
    const { factory, api } = await importModule(path.join(build, 'wasm_assembly'), 'bendcore_assembly.mjs', 'bendcore_assembly_api.mjs');
    const kernel = await api.loadAssembly(factory, options);
    out.threads = kernel.info().threads;
    for (const f of fs.readdirSync(gearbox).filter((n) => n.endsWith('.bcpart.json'))) {
      kernel.registerPartSource(f, fs.readFileSync(path.join(gearbox, f), 'utf8'));
    }
    const { document, report } = kernel.loadDocument(fs.readFileSync(path.join(gearbox, 'gearbox.bcasm.json'), 'utf8'));
    const unresolved = report.sources.filter((x) => x.status !== 'Loaded' && x.status !== 'Embedded');
    if (unresolved.length) throw new Error(`gearbox sources not loaded: ${JSON.stringify(unresolved)}`);
    assemblyEmbedded = document.save({ embedGeometry: true });
    if (only.includes('interference')) {
      const r = timed(runs, () => {
        const rep = document.interference();
        return {
          parts: rep.parts.length,
          totalPairs: rep.totalPairs,
          candidatePairs: rep.candidatePairs,
          interference: rep.pairs.filter((p) => p.kind === 'interference').length,
          touching: rep.pairs.filter((p) => p.kind === 'touching').length,
          totalVolume: rep.totalVolume,
        };
      });
      out.steps.interference = { seconds: r.seconds, runs: r.runs, check: r.result };
    }
    if (only.includes('interference_seq')) {
      const r = timed(runs, () => {
        const rep = document.interference({ parallelPairs: false });
        return {
          parts: rep.parts.length,
          totalPairs: rep.totalPairs,
          candidatePairs: rep.candidatePairs,
          interference: rep.pairs.filter((p) => p.kind === 'interference').length,
          touching: rep.pairs.filter((p) => p.kind === 'touching').length,
          totalVolume: rep.totalVolume,
        };
      });
      out.steps.interference_seq = { seconds: r.seconds, runs: r.runs, check: r.result };
    }
    document.dispose();
  }

  if (only.includes('drawing')) {
    const dir = path.join(build, 'wasm_drawing');
    const { factory, api } = await importModule(dir, 'bendcore_drawing.mjs', 'bendcore_drawing_api.mjs');
    const kernel = await api.loadDrawingKernel(factory, options);
    kernel.setFont(new Uint8Array(fs.readFileSync(path.join(dir, 'DejaVuSans.ttf'))), 'DejaVuSans.ttf');
    out.threads = kernel.info().threads;
    const drawingJson = fs.readFileSync(path.join(gearbox, 'gearbox.bcdrw.json'), 'utf8');
    const r = timed(runs, () => {
      // A new drawing every run: its ViewCache is empty, every view is computed (cold rebuild).
      const { drawing, report } = kernel.load(drawingJson, assemblyEmbedded);
      const sheets = drawing.describe().sheets;
      let primitives = 0;
      for (const s of sheets) {
        const pic = drawing.sheetPicture(s.id);
        for (const v of pic.views) primitives += v.edges ? v.edges.length : 0;
      }
      drawing.dispose();
      return { viewsComputed: report.viewsComputed, viewsFromCache: report.viewsFromCache, sheets: sheets.length, viewEdges: primitives };
    });
    out.steps.drawing = { seconds: r.seconds, runs: r.runs, check: r.result };
  }
  process.stdout.write(`${JSON.stringify(out)}\n`);
  // The worker pool of a module with pthreads keeps node alive.
  process.exit(0);
}

// ------------------------------------------------------------------ driver

function sameCheck(a, b) {
  const keys = new Set([...Object.keys(a), ...Object.keys(b)]);
  for (const k of keys) {
    const x = a[k],
      y = b[k];
    if (typeof x === 'number' && typeof y === 'number') {
      // Integers exactly; areas and volumes to 1e-9 relative (float sums in another order).
      if (Number.isInteger(x) && Number.isInteger(y) ? x !== y : Math.abs(x - y) > 1e-9 * Math.max(1, Math.abs(x)))
        return `${k}: ${x} vs ${y}`;
    } else if (x !== y) return `${k}: ${x} vs ${y}`;
  }
  return null;
}

function driver() {
  const st = arg('st');
  const mt = arg('mt');
  if (!st) throw new Error('--st <build dir> is required');
  const threads = (arg('threads', '2,4') || '')
    .split(',')
    .map(Number)
    .filter((n) => n > 0);
  const runs = arg('runs', '3');
  const only = arg('only', STEPS.join(','));
  const configs = [{ label: 'single', build: st, threads: 0 }];
  if (mt) for (const n of threads) configs.push({ label: `pthreads ${n}`, build: mt, threads: n });
  const results = [];
  for (const c of configs) {
    const p = spawnSync(
      process.execPath,
      [fileURLToPath(import.meta.url), '--child', '--build', c.build, '--threads', String(c.threads), '--runs', runs, '--warmup', arg('warmup', '1'), '--only', only],
      {
        encoding: 'utf8',
        maxBuffer: 64 << 20,
        stdio: ['ignore', 'pipe', 'inherit'],
      },
    );
    if (p.status !== 0) throw new Error(`${c.label}: child exited with ${p.status}`);
    const line = p.stdout.trim().split('\n').pop();
    results.push({ ...c, ...JSON.parse(line), label: c.label });
    process.stderr.write(`done: ${c.label}\n`);
  }
  const cpus = os.cpus();
  console.log(`machine: ${cpus.length} x ${cpus[0]?.model ?? '?'}, node ${process.version}; runs ${runs} (median, after a warm-up)`);
  const header = ['step', ...results.map((r) => `${r.label} (${r.threads ?? '?'})`)];
  console.log(header.join(' | '));
  let mismatch = false;
  for (const step of only.split(',')) {
    const base = results[0].steps[step];
    if (!base) continue;
    const cells = results.map((r) => {
      const s = r.steps[step];
      const speedup = r === results[0] ? '' : ` (×${(base.seconds / s.seconds).toFixed(2)})`;
      return `${s.seconds.toFixed(3)} s${speedup}`;
    });
    console.log([step, ...cells].join(' | '));
    for (const r of results.slice(1)) {
      const d = sameCheck(base.check, r.steps[step].check);
      if (d) {
        mismatch = true;
        console.log(`  MISMATCH ${step} ${r.label}: ${d}`);
      }
    }
    console.log(`  results: ${JSON.stringify(base.check)}${base.readStepSeconds ? `; readStep ${base.readStepSeconds.toFixed(2)} s` : ''}`);
  }
  const json = arg('json');
  if (json)
    fs.writeFileSync(
      json,
      JSON.stringify({ machine: { cpus: cpus.length, model: cpus[0]?.model, node: process.version }, results }, null, 2),
    );
  if (mismatch) process.exit(1);
}

if (process.argv.includes('--child')) await child();
else driver();
