/**
 * Starts a WASM worker in the browser (docs/ui/APP_SHELL.md). The page configurations bundle
 * src/ui/worker/wasmWorker.ts as wasm-worker.js next to the page; the module build output is
 * served under `baseUrl`.
 */

import type { ModuleKind, TestFaultSpec } from './protocol';
import { newLockName, webLocksLiveness } from './liveness';
import { WasmClient } from './wasmClient';
import type { ThreadedBuild, WorkerLike } from './wasmClient';

export const WORKER_SCRIPT = 'wasm-worker.js';

/**
 * URL of the build with pthreads next to the single-threaded one: the same directory with the
 * suffix -mt (…/kernel/ → …/kernel-mt/, web/wasm-threads.config.js).
 */
export function threadedBaseUrlOf(baseUrl: string): string {
  const u = new URL(baseUrl);
  u.pathname = u.pathname.replace(/\/?$/, '').concat('-mt/');
  return u.href;
}

/**
 * The page's choice from its URL (`?wasm-threads=`): `off` — only the single-threaded build;
 * a number 1..16 — that many threads in the build with pthreads; absent — the build with
 * pthreads with its default thread count, when the worker can use it.
 */
export function threadedBuildFor(baseUrl: string, search: string): ThreadedBuild {
  const asked = new URLSearchParams(search).get('wasm-threads');
  if (asked === 'off' || asked === '0') return { baseUrl: null, threads: null };
  const n = asked === null ? NaN : Number(asked);
  const threads = Number.isInteger(n) && n >= 1 && n <= 16 ? n : null;
  return { baseUrl: threadedBaseUrlOf(baseUrl), threads };
}

/** True when the page URL enables the test fault hook (`?bendcore-test-faults=1`). */
export function testFaultsEnabled(search: string): boolean {
  return new URLSearchParams(search).get('bendcore-test-faults') === '1';
}

export interface TestFaultHooks {
  /** Arms `spec` in every running worker of `module`; returns how many were armed. */
  arm(module: ModuleKind, spec: TestFaultSpec): number;
}

/**
 * window.bendcoreTestFaults (docs/ui/APP_SHELL.md, «Тестовый хук сбоя»): installed only when the
 * page was opened with ?bendcore-test-faults=1; the workers are then started with the hook.
 */
function installTestFaultHooks(): void {
  const w = window as unknown as { bendcoreTestFaults?: TestFaultHooks };
  if (w.bendcoreTestFaults) return;
  w.bendcoreTestFaults = {
    arm(module, spec) {
      const clients = WasmClient.live().filter((c) => c.module === module && !c.terminated);
      for (const c of clients) c.armTestFault(spec);
      return clients.length;
    },
  };
}

export function startWasmWorker<Root>(module: ModuleKind, baseUrl: string): Promise<WasmClient<Root>> {
  const worker = new Worker(new URL(WORKER_SCRIPT, document.baseURI).href, { name: `bendcore-${module}` });
  const search = typeof location === 'undefined' ? '' : location.search;
  const threaded = { ...threadedBuildFor(baseUrl, search), testFaults: testFaultsEnabled(search), liveness: webLocksLiveness(typeof navigator === 'undefined' ? undefined : navigator.locks, newLockName(module)) };
  if (threaded.testFaults) installTestFaultHooks();
  return WasmClient.start<Root>(worker as unknown as WorkerLike, module, baseUrl, threaded);
}
