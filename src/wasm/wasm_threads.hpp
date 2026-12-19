// Threads of a bendcore WebAssembly module (docs/ui/APP_SHELL.md, раздел «Многопоточность»).
//
// One source for all four modules (kernel, modeling, assembly, drawing). The single-threaded
// build (default, BENDCORE_WASM_THREADS=OFF) computes everything in the calling thread:
// threadCount() is 1 and threaded() is false. The build with Emscripten pthreads
// (BENDCORE_WASM_THREADS=ON, OCCT from third_party/occt-install-wasm-mt) computes with
// threadCount() threads:
//   - OCCT's default OSD_ThreadPool gets threadCount() threads (threadCount() - 1 workers plus
//     the calling thread); BRepMesh (isInParallel), the Boolean operations (SetRunParallel),
//     BRepAlgoAPI_Splitter and BRepExtrema_DistShapeShape (SetMultiThread) run on it;
//   - a ViewCache of the drawing module gets threadCount() workers (views in parallel).
// The count comes from the module option `bendcoreThreads` (src/wasm/wasm_threads_pre.js:
// default min(4, navigator.hardwareConcurrency), clamped to 1..16); the pre-js sizes the
// Emscripten worker pool from it, so that every thread here starts synchronously.
#pragma once

namespace bendcore::wasm {

/// Threads a computation of this module may use (1 without pthreads).
unsigned threadCount();

/// True in the build with pthreads and more than one thread.
bool threaded();

/// Workers for a drawing ViewCache: threadCount() with pthreads (a ViewCache started with
/// 0 would take std::thread::hardware_concurrency()); without pthreads the argument is
/// ignored and the ViewCache computes in the calling thread.
unsigned viewCacheThreads();

}  // namespace bendcore::wasm
