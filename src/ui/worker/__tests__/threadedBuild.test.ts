/**
 * @jest-environment node
 */
// Choice of the WASM build with pthreads (docs/ui/APP_SHELL.md, «Многопоточность»): the URL of
// the -mt build next to the single-threaded one, the page option ?wasm-threads=, and the init
// message / ready variant that go through WasmClient.start.

import { threadedBaseUrlOf, threadedBuildFor } from '../startWorker';
import { WasmClient } from '../wasmClient';
import type { WorkerLike } from '../wasmClient';
import type { ModuleVariant, Request, Response } from '../protocol';

describe('threadedBaseUrlOf', () => {
  it('appends -mt to the last directory of the module URL', () => {
    expect(threadedBaseUrlOf('http://127.0.0.1:3200/kernel/')).toBe('http://127.0.0.1:3200/kernel-mt/');
    expect(threadedBaseUrlOf('http://127.0.0.1:3200/assembly-wasm/')).toBe('http://127.0.0.1:3200/assembly-wasm-mt/');
    expect(threadedBaseUrlOf('https://host/app/drawing-wasm')).toBe('https://host/app/drawing-wasm-mt/');
  });
});

describe('threadedBuildFor', () => {
  const base = 'http://h/modeling/';
  it('offers the -mt build with the default thread count by default', () => {
    expect(threadedBuildFor(base, '')).toEqual({ baseUrl: 'http://h/modeling-mt/', threads: null });
  });
  it('turns the build off with wasm-threads=off or 0', () => {
    expect(threadedBuildFor(base, '?wasm-threads=off')).toEqual({ baseUrl: null, threads: null });
    expect(threadedBuildFor(base, '?a=1&wasm-threads=0')).toEqual({ baseUrl: null, threads: null });
  });
  it('takes a thread count 1..16 and ignores anything else', () => {
    expect(threadedBuildFor(base, '?wasm-threads=2')).toEqual({ baseUrl: 'http://h/modeling-mt/', threads: 2 });
    expect(threadedBuildFor(base, '?wasm-threads=16').threads).toBe(16);
    expect(threadedBuildFor(base, '?wasm-threads=17').threads).toBeNull();
    expect(threadedBuildFor(base, '?wasm-threads=2.5').threads).toBeNull();
    expect(threadedBuildFor(base, '?wasm-threads=many').threads).toBeNull();
  });
});

/** A worker that answers init at once with `variant` and records the init message. */
function fakeWorker(variant: ModuleVariant | undefined, inits: Request[]): WorkerLike {
  const w: WorkerLike = {
    onmessage: null,
    onerror: null,
    terminate: () => undefined,
    postMessage: (m: Request) => {
      inits.push(m);
      const ready: Response = variant ? { type: 'ready', info: { threads: variant.threads }, variant } : { type: 'ready', info: {} };
      setTimeout(() => w.onmessage?.({ data: ready }), 0);
    },
  };
  return w;
}

describe('WasmClient.start and the module variant', () => {
  it('sends the -mt URL and thread count, keeps the variant, tells the start listeners', async () => {
    const inits: Request[] = [];
    const seen: string[] = [];
    const off = WasmClient.onStart((module, v) => seen.push(`${module}:${v.kind}:${v.threads}`));
    const variant: ModuleVariant = { kind: 'threads', threads: 4, baseUrl: 'http://h/kernel-mt/', detail: '' };
    const client = await WasmClient.start(fakeWorker(variant, inits), 'kernel', 'http://h/kernel/', {
      baseUrl: 'http://h/kernel-mt/',
      threads: 4,
    });
    off();
    expect(inits[0]).toEqual({ type: 'init', module: 'kernel', baseUrl: 'http://h/kernel/', threadedBaseUrl: 'http://h/kernel-mt/', threads: 4, testFaults: false, lockName: null });
    expect(client.variant).toEqual(variant);
    expect(seen).toEqual(['kernel:threads:4']);
    client.cancel();
  });

  it('takes a worker without a variant as single-threaded, and replays the last start to a new listener', async () => {
    const inits: Request[] = [];
    const client = await WasmClient.start(fakeWorker(undefined, inits), 'drawing', 'http://h/drawing-wasm/');
    expect(inits[0]).toMatchObject({ threadedBaseUrl: null, threads: null });
    expect(client.variant).toEqual({ kind: 'disabled', threads: 1, baseUrl: 'http://h/drawing-wasm/', detail: '' });
    const seen: string[] = [];
    WasmClient.onStart((module, v) => seen.push(`${module}:${v.kind}`))();
    expect(seen).toEqual(['drawing:disabled']);
    client.cancel();
  });
});
