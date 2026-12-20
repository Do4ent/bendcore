/**
 * Entry of the WASM worker (docs/ui/APP_SHELL.md), bundled as wasm-worker.js by the page
 * configurations. The first message names the module and the URL its build output is served
 * from; the worker imports the Emscripten glue from there (it finds the .wasm next to itself),
 * wraps it in the JS API of src/wasm and answers calls with WorkerHost.
 *
 * Two builds of a module may be served (docs/ui/APP_SHELL.md, «Многопоточность»): the
 * single-threaded one at baseUrl and the one with pthreads at threadedBaseUrl. The worker takes
 * the latter when it is itself cross-origin isolated (SharedArrayBuffer available) and the glue
 * is there; the module then starts its own nested workers (Emscripten pthreads) from this worker.
 * Otherwise, or when the threaded build fails to start, it loads the single-threaded one. The
 * choice goes back in the ready message (ModuleVariant).
 */

import { loadKernel } from '../../wasm/bendcore_kernel_api.mjs';
import { loadModeling } from '../../wasm/bendcore_modeling_api.mjs';
import { loadAssembly } from '../../wasm/bendcore_assembly_api.mjs';
import { loadDrawingKernel } from '../../wasm/bendcore_drawing_api.mjs';
import { InitRequest, ModuleVariant, ModuleVariantKind, Request, Response, serializeError } from './protocol';
import { WorkerHost } from './workerHost';
import { holdLock } from './liveness';

interface WorkerScope {
  onmessage: ((e: MessageEvent<Request>) => void) | null;
  postMessage(message: Response, transfer: ArrayBuffer[]): void;
  close(): void;
}

const scope = self as unknown as WorkerScope;

const GLUE: Record<InitRequest['module'], string> = {
  kernel: 'bendcore_kernel.mjs',
  modeling: 'bendcore_modeling.mjs',
  assembly: 'bendcore_assembly.mjs',
  drawing: 'bendcore_drawing.mjs',
};

export const DRAWING_FONT_FILE = 'DejaVuSans.ttf';

type Factory = (options?: Record<string, unknown>) => Promise<unknown>;

async function loadFrom(
  module: InitRequest['module'],
  baseUrl: string,
  options: Record<string, unknown>,
): Promise<{ root: object; info: unknown }> {
  const glueUrl = new URL(GLUE[module], baseUrl).href;
  const glue = (await import(/* webpackIgnore: true */ glueUrl)) as { default: Factory };
  switch (module) {
    case 'kernel': {
      const k = await loadKernel(glue.default, options);
      return { root: k, info: k.info() };
    }
    case 'modeling': {
      const k = await loadModeling(glue.default, options);
      // The font of the texts of sketches (docs/modeling/TEXT_WRAP.md) is served next to the module. Without it
      // the module still works; a text then reports that no font is loaded.
      try {
        const response = await fetch(new URL(DRAWING_FONT_FILE, baseUrl).href);
        if (response.ok) k.registerTextFont(new Uint8Array(await response.arrayBuffer()), DRAWING_FONT_FILE);
      } catch {
        // see above
      }
      return { root: k, info: k.info() };
    }
    case 'assembly': {
      const k = await loadAssembly(glue.default, options);
      return { root: k, info: k.info() };
    }
    case 'drawing': {
      const fontUrl = new URL(DRAWING_FONT_FILE, baseUrl).href;
      const response = await fetch(fontUrl);
      if (!response.ok) throw new Error(`font ${fontUrl}: HTTP ${response.status}`);
      const k = await loadDrawingKernel(glue.default, options);
      k.setFont(new Uint8Array(await response.arrayBuffer()), DRAWING_FONT_FILE);
      return { root: k, info: k.info() };
    }
  }
}

/**
 * Whether the build with pthreads is served at `baseUrl`: its glue answers a HEAD request as
 * JavaScript (a server that answers unknown paths with the page's HTML has no such build).
 */
async function threadedBuildServed(module: InitRequest['module'], baseUrl: string): Promise<boolean> {
  try {
    const response = await fetch(new URL(GLUE[module], baseUrl).href, { method: 'HEAD', cache: 'no-store' });
    return response.ok && /javascript/i.test(response.headers.get('content-type') ?? '');
  } catch {
    return false;
  }
}

function threadsOf(info: unknown): number {
  const n = (info as { threads?: unknown } | null)?.threads;
  return typeof n === 'number' && n >= 1 ? n : 1;
}

async function load(req: InitRequest): Promise<{ root: object; info: unknown; variant: ModuleVariant }> {
  let kind: ModuleVariantKind = 'disabled';
  let detail = '';
  if (req.threadedBaseUrl) {
    // The isolation of this worker, not of the page: the worker script carries its own COEP.
    const isolated = (self as unknown as { crossOriginIsolated?: boolean }).crossOriginIsolated === true;
    if (!isolated) kind = 'not-isolated';
    else if (!(await threadedBuildServed(req.module, req.threadedBaseUrl))) kind = 'not-built';
    else {
      const options: Record<string, unknown> = req.threads ? { bendcoreThreads: req.threads } : {};
      try {
        const loaded = await loadFrom(req.module, req.threadedBaseUrl, options);
        return { ...loaded, variant: { kind: 'threads', threads: threadsOf(loaded.info), baseUrl: req.threadedBaseUrl, detail: '' } };
      } catch (err: unknown) {
        kind = 'failed';
        detail = err instanceof Error ? err.message : String(err);
      }
    }
  }
  const loaded = await loadFrom(req.module, req.baseUrl, {});
  return { ...loaded, variant: { kind, threads: threadsOf(loaded.info), baseUrl: req.baseUrl, detail } };
}

let host: WorkerHost | null = null;
let testFaults = false;

scope.onmessage = (e: MessageEvent<Request>) => {
  const msg = e.data;
  if (msg.type === 'init') {
    testFaults = msg.testFaults === true;
    // The lock is taken before the module loads and kept until the worker ends (liveness.ts).
    const locks = (self as unknown as { navigator?: { locks?: LockManager } }).navigator?.locks;
    const lock = msg.lockName && locks ? holdLock(locks, msg.lockName).then(() => true, () => false) : Promise.resolve(false);
    lock.then((lockHeld) => load(msg).then(({ root, info, variant }) => ({ root, info, variant, lockHeld }))).then(
      ({ root, info, variant, lockHeld }) => {
        host = new WorkerHost(root, (m, t) => scope.postMessage(m, t));
        scope.postMessage({ type: 'ready', info, variant, lockHeld }, []);
      },
      (err: unknown) => scope.postMessage({ type: 'init-failed', error: serializeError(err) }, []),
    );
    return;
  }
  if (msg.type === 'test-fault') {
    // Test hook (protocol.ts TestFaultRequest): ignored unless the page asked for it at init.
    if (testFaults && host) {
      host.armTestFault(msg, (mode) => {
        if (mode === 'exit') {
          // Ends the worker with no error event and no answer (the page sees the lock go).
          scope.close();
          return;
        }
        setTimeout(() => {
          throw new Error(`worker crashed in ${msg.method} (test fault hook)`);
        }, 0);
      });
    }
    return;
  }
  if (!host) {
    scope.postMessage({ type: 'error', id: msg.id, error: { name: 'KernelError', code: 'InvalidInput', detail: 'the module is not loaded yet' } }, []);
    return;
  }
  host.handle(msg);
};
