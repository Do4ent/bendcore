// Multithreaded WASM modules for the page configurations (docs/ui/APP_SHELL.md, раздел
// «Многопоточность»). A page serves the single-threaded build of a module under its URL
// (/kernel/, /modeling/, /assembly-wasm/, /drawing-wasm/) and, when it is built, the build with
// pthreads (BENDCORE_WASM_THREADS=ON) next to it with the suffix -mt (/kernel-mt/, ...). The
// worker (src/ui/worker/wasmWorker.ts) takes the -mt one only when the page is cross-origin
// isolated and the -mt glue answers.
//
//   BENDCORE_<MODULE>_WASM_MT_DIR   build output of the module with pthreads
//                                   (default <repository>/build-wasm-mt/wasm_<module>)
//   BENDCORE_WASM_MT=off            serve no build with pthreads (the pages run single-threaded)
//
// Cross-origin isolation (SharedArrayBuffer, the memory of a module with pthreads) needs both
// headers on every response of the page, the worker scripts included.
const fs = require('fs');
const path = require('path');

const root = path.resolve(__dirname, '..');

const CROSS_ORIGIN_ISOLATION_HEADERS = {
  'Cross-Origin-Opener-Policy': 'same-origin',
  'Cross-Origin-Embedder-Policy': 'require-corp',
};

const MODULES = {
  kernel: { env: 'BENDCORE_KERNEL_WASM_MT_DIR', dir: 'wasm_kernel', publicPath: '/kernel-mt' },
  modeling: { env: 'BENDCORE_MODELING_WASM_MT_DIR', dir: 'wasm_modeling', publicPath: '/modeling-mt' },
  assembly: { env: 'BENDCORE_ASSEMBLY_WASM_MT_DIR', dir: 'wasm_assembly', publicPath: '/assembly-wasm-mt' },
  drawing: { env: 'BENDCORE_DRAWING_WASM_MT_DIR', dir: 'wasm_drawing', publicPath: '/drawing-wasm-mt' },
};

/** devServer.static entries of the -mt builds that exist (a missing build is simply not served). */
function threadedStatic(modules) {
  const out = [];
  if (process.env.BENDCORE_WASM_MT === 'off') return out;
  for (const name of modules) {
    const m = MODULES[name];
    if (!m) throw new Error(`unknown WASM module ${name}`);
    const directory = path.resolve(process.env[m.env] || path.join(root, 'build-wasm-mt', m.dir));
    if (fs.existsSync(directory)) out.push({ directory, publicPath: m.publicPath });
  }
  return out;
}

module.exports = { CROSS_ORIGIN_ISOLATION_HEADERS, threadedStatic };
