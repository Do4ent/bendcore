// --pre-js of the bendcore WebAssembly modules built with pthreads (BENDCORE_WASM_THREADS=ON,
// cmake/wasm_kernel.cmake; docs/ui/APP_SHELL.md, раздел «Многопоточность»).
//
// Runs inside the module factory before the runtime starts. Fixes the thread count of the
// module from the factory option `bendcoreThreads` (default: min(4, hardwareConcurrency)),
// clamped to 1..16, and sizes the Emscripten worker pool from it
// (-sPTHREAD_POOL_SIZE=bendcorePthreadPoolSize): OCCT's OSD_ThreadPool takes threads - 1
// workers, one drawing ViewCache takes `threads`, and one spare. The pool is loaded before the
// module starts, so a pthread_create from the module's thread never waits for the event loop
// (a blocked caller would deadlock); beyond the pool pthread_create fails with EAGAIN
// (-sPTHREAD_POOL_SIZE_STRICT=2) and the ViewCache keeps the workers it already has.
var bendcoreThreadCount = (function () {
  var asked = Number(Module['bendcoreThreads']);
  if (!(asked >= 1)) {
    var cores = typeof navigator !== 'undefined' && navigator.hardwareConcurrency ? navigator.hardwareConcurrency : 4;
    asked = Math.min(4, cores);
  }
  return Math.max(1, Math.min(16, Math.floor(asked)));
})();
Module['bendcoreThreads'] = bendcoreThreadCount;
var bendcorePthreadPoolSize = 2 * bendcoreThreadCount;
