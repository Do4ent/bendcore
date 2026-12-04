/**
 * Worker side of the WASM protocol (protocol.ts): keeps the module API object and the objects
 * its calls return, executes calls in arrival order and posts the results.
 */

import { CallRequest, MODULE_FAULT_CODES, Response, TestFaultSpec, encodeResult, serializeError } from './protocol';

export type Post = (message: Response, transfer: ArrayBuffer[]) => void;

export class WorkerHost {
  private readonly objects = new Map<number, object>();
  private nextId = 1;

  constructor(root: object, private readonly post: Post) {
    this.objects.set(0, root);
  }

  /** Number of live objects besides the root (documents, shapes). */
  get liveObjects(): number {
    return this.objects.size - 1;
  }

  private register = (obj: object): number => {
    const id = this.nextId++;
    this.objects.set(id, obj);
    return id;
  };

  /**
   * Set after a call trapped in the module (protocol.ts, isWasmTrap) or the kernel reported a
   * caught native fault (code Fault): every later call fails.
   */
  private fault: string | null = null;

  get faulted(): boolean {
    return this.fault !== null;
  }

  /** Armed test fault (TestFaultRequest; only when the worker was started with testFaults). */
  private testFault: { spec: TestFaultSpec; end: (mode: 'crash' | 'exit') => void } | null = null;

  /**
   * Arms the test hook for the next call of spec.method. `end` is the caller's: the host only
   * tells it that the armed call arrived and how the worker is to end ('crash': an uncaught
   * exception outside the call; 'exit': self.close() with no event).
   */
  armTestFault(spec: TestFaultSpec, end: (mode: 'crash' | 'exit') => void): void {
    this.testFault = { spec, end };
  }

  handle(req: CallRequest): void {
    const hook = this.testFault && this.testFault.spec.method === req.method ? this.testFault : null;
    const armed = hook?.spec ?? null;
    if (hook && armed) {
      this.testFault = null;
      if (armed.mode === 'crash' || armed.mode === 'exit') {
        hook.end(armed.mode);
        return;
      }
      if (armed.mode === 'delay') {
        const until = Date.now() + Math.max(0, armed.ms ?? 0);
        while (Date.now() < until) {
          // Busy like a long kernel call: the worker answers nothing meanwhile.
        }
      }
    }
    if (this.fault !== null) {
      this.post({ type: 'error', id: req.id, error: { name: 'KernelError', code: 'ModuleFault', detail: `the module stopped at an earlier fault: ${this.fault}` } }, []);
      return;
    }
    const target = this.objects.get(req.target);
    try {
      if (!target) throw Object.assign(new Error(`object ${req.target} is not in the worker (disposed)`), { code: 'Disposed', detail: `object ${req.target} is not in the worker (disposed)` });
      const fn = (target as Record<string, unknown>)[req.method];
      if (typeof fn !== 'function' || req.method === 'constructor' || req.method.startsWith('_')) {
        throw Object.assign(new Error(`no method ${req.method}`), { code: 'InvalidInput', detail: `no method ${req.method}` });
      }
      if (armed?.mode === 'trap') {
        const RuntimeError = (globalThis as { WebAssembly?: { RuntimeError?: new (m: string) => Error } }).WebAssembly?.RuntimeError ?? Error;
        throw Object.assign(new RuntimeError(`unreachable executed (test fault hook, ${req.method})`), { name: 'RuntimeError' });
      }
      const raw = (fn as (...a: unknown[]) => unknown).apply(target, req.args);
      if (req.method === 'dispose' && req.target !== 0) this.objects.delete(req.target);
      const { value, transfer } = encodeResult(raw, this.register);
      this.post({ type: 'result', id: req.id, value }, transfer);
    } catch (e) {
      const error = serializeError(e);
      // A trap (or a native fault the kernel caught, code Fault) leaves the module's memory in
      // an unknown state (destructors, locks and the allocator were cut off): the host refuses
      // every further call.
      if (MODULE_FAULT_CODES.includes(error.code)) this.fault = `${error.code}: ${error.detail}`;
      this.post({ type: 'error', id: req.id, error }, []);
    }
  }
}
