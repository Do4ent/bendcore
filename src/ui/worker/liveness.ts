/**
 * Detection of a worker that ended without an `error` event (docs/ui/APP_SHELL.md,
 * «Обнаружение выхода воркера»): self.close() inside the module, a browser that killed the
 * worker, a crash of its thread.
 *
 * Mechanism: Web Locks. The worker takes an exclusive lock with a name unique to it and never
 * releases it; the browser releases a lock when its holder (agent) ends, however it ends. The page
 * asks for the same lock and the request is granted only then. Nothing is sent between the two
 * threads, so a call that keeps the worker busy for a minute cannot look like a death: the lock
 * does not depend on whether the worker answers, only on whether it exists.
 *
 * Why not a heartbeat: a synchronous WASM call blocks the worker's event loop, so a ping cannot
 * be answered while a long call (HLR, tessellation of a large STEP) runs; any timeout short
 * enough to be useful would fire on a live worker.
 */

/** What WasmClient needs from a mechanism; tests supply their own. */
export interface WorkerLiveness {
  /** Name the worker takes the lock under (sent in the init message). */
  readonly lockName: string;
  /**
   * Starts watching a worker that has reported the lock held (ReadyResponse.lockHeld): calls
   * `onGone` once when the lock is released. Returns the function that stops watching (the
   * page ended the worker itself).
   */
  watch(onGone: () => void): () => void;
}

/** The part of navigator.locks that is used. */
export interface LockManagerLike {
  request(name: string, callback: () => Promise<void> | void): Promise<unknown>;
}

/** Worker side: takes the lock and resolves once it is held; it is never released. */
export function holdLock(locks: LockManagerLike, name: string): Promise<void> {
  return new Promise<void>((held, failed) => {
    locks
      .request(name, () => {
        held();
        return new Promise<void>(() => {
          // Held until the worker ends.
        });
      })
      .catch(failed);
  });
}

/** Page side: the liveness of one worker over Web Locks, or null when the page has no locks. */
export function webLocksLiveness(locks: LockManagerLike | undefined, name: string): WorkerLiveness | null {
  if (!locks) return null;
  return {
    lockName: name,
    watch(onGone) {
      let stopped = false;
      locks
        .request(name, () => {
          // Granted: the holder is gone (or the page itself ended it: then stopped is set).
          if (!stopped) onGone();
        })
        .catch(() => {
          // The lock manager refused: no detection for this worker.
        });
      return () => {
        stopped = true;
      };
    },
  };
}

/** A fresh lock name for one worker. */
export function newLockName(module: string): string {
  const id = typeof crypto !== 'undefined' && 'randomUUID' in crypto ? crypto.randomUUID() : `${Date.now()}-${Math.random().toString(36).slice(2)}`;
  return `bendcore-worker-${module}-${id}`;
}
