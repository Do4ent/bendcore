/**
 * Detection of a worker that ended without an error event (liveness.ts), with a fake lock manager
 * that behaves as the Web Locks API does: exclusive lock, requests queue, a lock is released when
 * its holder ends.
 */
import { holdLock, newLockName, webLocksLiveness } from '../liveness';
import type { LockManagerLike } from '../liveness';
import { WasmClient } from '../wasmClient';
import type { WorkerLike } from '../wasmClient';
import type { Request, Response } from '../protocol';
import { WorkerHost } from '../workerHost';

/** One agent's view of a shared lock table; end() releases what the agent holds (a worker ending). */
class FakeLocks {
  private readonly held = new Map<string, { agent: object }>();
  private readonly queue = new Map<string, (() => void)[]>();

  manager(agent: object): LockManagerLike & { end(): void } {
    const grant = (name: string, agent: object, cb: () => Promise<void> | void, done: (v?: unknown) => void) => {
      this.held.set(name, { agent });
      Promise.resolve(cb()).then(() => release(name), () => release(name)).then(done);
    };
    const release = (name: string) => {
      this.held.delete(name);
      this.queue.get(name)?.shift()?.();
    };
    return {
      request: (name, cb) =>
        new Promise((resolve) => {
          const run = () => grant(name, agent, cb, resolve);
          if (this.held.has(name)) this.queue.set(name, [...(this.queue.get(name) ?? []), run]);
          else run();
        }),
      end: () => {
        for (const [name, h] of [...this.held]) if (h.agent === agent) release(name);
      },
    };
  }
}

const tick = () => new Promise((r) => setTimeout(r, 0));

describe('liveness over Web Locks', () => {
  test('a lock held by the worker is granted to the page only after the worker ends', async () => {
    const table = new FakeLocks();
    const workerSide = table.manager({});
    const pageSide = table.manager({});
    await holdLock(workerSide, 'w1');
    const gone = jest.fn();
    webLocksLiveness(pageSide, 'w1')!.watch(gone);
    await tick();
    await tick();
    expect(gone).not.toHaveBeenCalled(); // the worker is busy for however long: still held
    workerSide.end();
    await tick();
    expect(gone).toHaveBeenCalledTimes(1);
  });

  test('stopping the watch (the page ended the worker) does not report a death', async () => {
    const table = new FakeLocks();
    const workerSide = table.manager({});
    await holdLock(workerSide, 'w2');
    const gone = jest.fn();
    const stop = webLocksLiveness(table.manager({}), 'w2')!.watch(gone);
    stop();
    workerSide.end();
    await tick();
    expect(gone).not.toHaveBeenCalled();
  });

  test('no lock manager: no detection', () => {
    expect(webLocksLiveness(undefined, 'x')).toBeNull();
  });

  test('lock names are unique per worker', () => {
    expect(newLockName('modeling')).not.toBe(newLockName('modeling'));
  });
});

describe('WasmClient with liveness', () => {
  /** A worker that answers ready (holding the lock) and then never answers a call. */
  async function start(lockHeld: boolean) {
    const table = new FakeLocks();
    const workerSide = table.manager({});
    const liveness = webLocksLiveness(table.manager({}), 'w3')!;
    const worker: WorkerLike & { terminated: boolean } = {
      terminated: false,
      postMessage: (m: Request) => {
        if (m.type === 'init') {
          void (lockHeld ? holdLock(workerSide, m.lockName!) : Promise.resolve()).then(() => worker.onmessage?.({ data: { type: 'ready', info: {}, lockHeld } as Response }));
        }
      },
      onmessage: null,
      onerror: null,
      terminate() {
        this.terminated = true;
      },
    };
    const client = await WasmClient.start<{ slow(): number }>(worker, 'modeling', 'http://test/', { baseUrl: null, threads: null, liveness: { ...liveness, lockName: 'w3' } });
    return { client, worker, workerSide };
  }

  test('a worker that ends mid-call fails the call with WorkerFailed and the client reports the fault', async () => {
    const { client, worker, workerSide } = await start(true);
    const faults: string[] = [];
    client.onFault((e) => faults.push(e.code));
    const call = client.root.slow();
    await tick();
    expect(client.terminated).toBe(false); // waiting: a long call is not a death
    workerSide.end();
    await expect(call).rejects.toMatchObject({ code: 'WorkerFailed' });
    expect(faults).toEqual(['WorkerFailed']);
    expect(client.fault?.code).toBe('WorkerFailed');
    expect(worker.terminated).toBe(true);
  });

  test('a worker without the lock is not watched (as before: only the error event)', async () => {
    const { client, workerSide } = await start(false);
    const call = client.root.slow();
    workerSide.end();
    await tick();
    expect(client.terminated).toBe(false);
    client.cancel();
    await expect(call).rejects.toMatchObject({ code: 'Cancelled' });
  });

  test('cancel() is not reported as a fault', async () => {
    const { client } = await start(true);
    const faults: string[] = [];
    client.onFault((e) => faults.push(e.code));
    client.cancel();
    await tick();
    expect(faults).toEqual([]);
  });
});

describe('test fault hook: exit', () => {
  test('the host hands the armed call to the caller as exit and answers nothing', () => {
    const posted: Response[] = [];
    const host = new WorkerHost({ f: () => 1 }, (m) => posted.push(m));
    const ended: string[] = [];
    host.armTestFault({ method: 'f', mode: 'exit' }, (mode) => ended.push(mode));
    host.handle({ type: 'call', id: 1, target: 0, method: 'f', args: [] });
    expect(ended).toEqual(['exit']);
    expect(posted).toEqual([]);
  });
});
