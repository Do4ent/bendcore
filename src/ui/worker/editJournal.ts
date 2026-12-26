/**
 * Edit journal of an editor document (docs/ui/APP_SHELL.md, «Восстановление после прерывания и
 * сбоя»).
 *
 * The undo history of a document lives in the WASM module: when the worker is terminated
 * (cancel) or the module fails, the history is gone with it, and a document loaded from its
 * saved text starts with an empty history. The journal keeps what is needed to rebuild it in a
 * new worker:
 *
 *   base       document text the history starts from (the first snapshot after the document
 *              was created or opened; loading it gives the same document with an empty history);
 *   entries    every changing call made on the document since then (method, arguments, whether
 *              it succeeded), in call order, including undo/redo and transactions;
 *   snapshot   document text after the last completed operation, with its history key.
 *
 * Replaying the entries on the loaded base runs the same kernel calls again, so the kernel builds
 * the same document and the same undo/redo stacks. The result is checked against the snapshot
 * (text and history); on any difference the editor loads the snapshot instead (no history).
 *
 * Calls are grouped by the editor's operations: they are recorded as pending and become entries
 * only at commit() — when the editor takes its snapshot after a completed operation. Calls of an
 * operation that was cancelled or failed with the module (and the call in flight) are never
 * committed: they are the culprit, reported by lost() and not replayed.
 */

import { KernelError } from '../../wasm/bendcore_kernel_api.mjs';

export interface JournalEntry {
  method: string;
  args: unknown[];
  /** The call succeeded; a failed call is replayed too and must fail again. */
  ok: boolean;
}

/** The committed journal: serializable (structured clone), kept in IndexedDB with the draft. */
export interface JournalRecord {
  version: 1;
  /** Document text the history starts from. */
  base: string;
  entries: JournalEntry[];
  /** Document text after the last commit (what the replay must reproduce). */
  snapshot: string;
  /** History key after the last commit (undo/redo labels, from the editor). */
  history: string;
  /**
   * The journal was started again at `base` because it outgrew its limits: the history before
   * `base` cannot be rebuilt.
   */
  truncated: boolean;
  /** Estimated size of the entries' arguments, bytes. */
  bytes: number;
  /**
   * Calls on the module object (not the document) the document depends on, e.g. the sources an
   * assembly registers for its subassemblies: replayed on the new module before the base is
   * loaded. One per method and first argument (the latest), kept across documents.
   */
  module: JournalEntry[];
}

export interface JournalLimits {
  /** Most entries kept; at commit beyond it the journal restarts at the snapshot. */
  maxEntries: number;
  /** Most estimated bytes of arguments kept (same rule). */
  maxBytes: number;
}

export const DEFAULT_JOURNAL_LIMITS: JournalLimits = { maxEntries: 2000, maxBytes: 8 * 1024 * 1024 };

/**
 * Methods of the document classes that do not change the document (queries, exports,
 * tessellation, saving): not journaled. Every other method is journaled. A changing method
 * listed here by mistake makes the replay differ from the snapshot, which is detected (the
 * editor then loads the snapshot): the list costs history, never a wrong document.
 */
export const READ_ONLY_METHODS = {
  part: new Set([
    'save', 'configurations', 'documentProperties', 'checkConfigurations', 'exportConfigurationsCsv',
    'variables', 'features', 'feature', 'state', 'element', 'tessellate', 'properties', 'exportFile',
    'massProperties', 'measure', 'section', 'meshes', 'meshGeometry', 'meshSection', 'meshSectionSketch',
    'sections', 'measurements', 'solveSketch', 'editSketch', 'projectToSketch', 'makeReference',
    'solveSketch3D', 'sheetMetal', 'flatPattern', 'exportConfigurationsXlsx', 'measureVariables', 'rules', 'violations', 'projectVariables',
    'derivedSources', 'saveBodiesAsPart', 'saveBodiesAsPartText', 'cutList', 'exportCutListCsv', 'moldCheck',
    'meshRegionTriangles', 'meshRegionArea', 'meshPointDistance', 'meshDistance', 'weldList',
  ]),
  assembly: new Set([
    'state', 'save', 'exportStep', 'exportStepSet', 'exportStepSetReport', 'exportFile', 'massProperties', 'tessellate', 'placements', 'element', 'pendingSources', 'externalChanges',
    'measure', 'section', 'meshGeometry', 'meshSection', 'interference', 'clearance', 'minimumDistance', 'coaxiality', 'bom',
    'configurationTable', 'compare', 'visualization', 'sensors', 'collisions',
    'configurationsToCsv', 'configurationBom', 'findHoles', 'externalLinks', 'outdatedStandardParts',
  ]),
  drawing: new Set([
    'describe', 'save', 'saveModel', 'variables', 'configurations', 'checkModel', 'sheetPicture',
    'specification', 'exportPdf', 'exportSheet',
  ]),
} as const satisfies Record<string, ReadonlySet<string>>;

/**
 * Codes of a call that did not complete because the worker or the module stopped: such a call
 * is the culprit of a recovery, not a journal entry.
 */
export const INTERRUPT_CODES: readonly string[] = ['Cancelled', 'Disposed', 'WorkerFailed', 'ModuleFault', 'Fault'];

export function isInterrupt(e: unknown): boolean {
  return e instanceof KernelError && INTERRUPT_CODES.includes(e.code);
}

/** Rough size of a value in bytes (strings: 2 per character, typed arrays: their bytes). */
export function estimateBytes(v: unknown): number {
  if (v === null || v === undefined) return 1;
  if (typeof v === 'string') return 2 * v.length;
  if (typeof v !== 'object') return 8;
  if (ArrayBuffer.isView(v)) return v.byteLength;
  if (v instanceof ArrayBuffer) return v.byteLength;
  let n = 8;
  if (Array.isArray(v)) for (const x of v) n += estimateBytes(x);
  else for (const [k, x] of Object.entries(v)) n += 2 * k.length + estimateBytes(x);
  return n;
}

/** Deep copy of call arguments (plain data, arrays, typed arrays): the caller may change its own. */
export function cloneArgs<T>(v: T): T {
  if (v === null || typeof v !== 'object') return v;
  if (ArrayBuffer.isView(v)) return (v as unknown as { slice(): T }).slice();
  if (v instanceof ArrayBuffer) return v.slice(0) as unknown as T;
  if (Array.isArray(v)) return v.map((x) => cloneArgs(x)) as unknown as T;
  const out: Record<string, unknown> = {};
  for (const [k, x] of Object.entries(v as Record<string, unknown>)) out[k] = cloneArgs(x);
  return out as T;
}

export class EditJournal {
  private base: string | null = null;
  private entries: JournalEntry[] = [];
  private bytes = 0;
  private snapshot: string | null = null;
  private history = '';
  private truncated = false;
  /** Calls since the last commit (the operation in progress). */
  private pending: { entry: JournalEntry; bytes: number }[] = [];
  /** Calls in flight: id → method. */
  private readonly inflight = new Map<number, string>();
  /** Calls that ended with an interruption since the last commit. */
  private interrupted: string[] = [];
  private nextCall = 1;
  /** Proxies of an earlier document stop recording when the document is replaced. */
  private generation = 0;
  private readonly moduleCalls = new Map<string, JournalEntry>();

  constructor(readonly limits: JournalLimits = DEFAULT_JOURNAL_LIMITS) {}

  /**
   * A new document (created or opened): the journal is emptied; its next commit() becomes the
   * base. Proxies made by track() before stop recording.
   */
  restart(): void {
    this.generation++;
    this.base = null;
    this.entries = [];
    this.bytes = 0;
    this.snapshot = null;
    this.history = '';
    this.truncated = false;
    this.clearOperation();
  }

  /** Continues a journal after its document was rebuilt in a new worker (or restored from a draft). */
  adopt(record: JournalRecord): void {
    this.generation++;
    for (const e of record.module) this.noteModuleCall(e.method, e.args);
    this.base = record.base;
    this.entries = record.entries.slice();
    this.bytes = record.bytes;
    this.snapshot = record.snapshot;
    this.history = record.history;
    this.truncated = record.truncated;
    this.clearOperation();
  }

  /**
   * Starts the journal of the same document again at `snapshot` (its first commit, or the limits
   * were exceeded): tracked proxies keep recording.
   */
  private startAt(snapshot: string, history: string, truncated: boolean): void {
    this.base = snapshot;
    this.entries = [];
    this.bytes = 0;
    this.snapshot = snapshot;
    this.history = history;
    this.truncated = truncated;
    this.pending = [];
    this.interrupted = [];
  }

  private clearOperation() {
    this.pending = [];
    this.interrupted = [];
    this.inflight.clear();
  }

  /**
   * The document object with its calls recorded: a method not in `readOnly` is recorded when it
   * settles (an interrupted call is not, see lost()). Remote documents only: every method
   * returns a Promise.
   */
  track<T extends object>(doc: T, readOnly: ReadonlySet<string>): T {
    const generation = this.generation;
    const cache = new Map<PropertyKey, unknown>();
    return new Proxy(doc, {
      get: (target, prop, receiver) => {
        const value = Reflect.get(target, prop, receiver);
        if (typeof prop !== 'string' || typeof value !== 'function' || readOnly.has(prop) || prop === 'dispose') return value;
        let fn = cache.get(prop);
        if (!fn) {
          fn = (...args: unknown[]) => this.call(generation, prop, args, () => (value as (...a: unknown[]) => unknown).apply(target, args));
          cache.set(prop, fn);
        }
        return fn;
      },
    });
  }

  private call(generation: number, method: string, args: unknown[], invoke: () => unknown): Promise<unknown> {
    const copy = cloneArgs(args);
    const id = this.nextCall++;
    const live = () => generation === this.generation;
    this.inflight.set(id, method);
    const settle = (ok: boolean) => {
      if (!live()) return;
      this.inflight.delete(id);
      this.pending.push({ entry: { method, args: copy, ok }, bytes: estimateBytes(copy) + 2 * method.length });
    };
    return Promise.resolve()
      .then(invoke)
      .then(
        (v) => {
          settle(true);
          return v;
        },
        (e: unknown) => {
          if (isInterrupt(e)) {
            if (live()) {
              this.inflight.delete(id);
              this.interrupted.push(method);
            }
          } else settle(false);
          throw e;
        },
      );
  }

  /**
   * The editor took the snapshot after a completed operation: the operation's calls become
   * entries. The first commit after restart() sets the base (calls made while the document was
   * being created are part of it). Beyond the limits the journal restarts at `snapshot`.
   */
  commit(snapshot: string, history: string): void {
    if (this.base === null) {
      this.startAt(snapshot, history, false);
      return;
    }
    const added = this.pending.reduce((n, p) => n + p.bytes, 0);
    if (this.entries.length + this.pending.length > this.limits.maxEntries || this.bytes + added > this.limits.maxBytes) {
      this.startAt(snapshot, history, true);
      return;
    }
    for (const p of this.pending) this.entries.push(p.entry);
    this.bytes += added;
    this.snapshot = snapshot;
    this.history = history;
    this.pending = [];
    this.interrupted = [];
  }

  /**
   * A call on the module object that succeeded and that a document may need (noted by the
   * editor; see JournalRecord.module).
   */
  noteModuleCall(method: string, args: unknown[]): void {
    const key = `${method}\u0000${String(args[0])}`;
    this.moduleCalls.delete(key);
    this.moduleCalls.set(key, { method, args: cloneArgs(args), ok: true });
  }

  moduleEntries(): JournalEntry[] {
    return [...this.moduleCalls.values()];
  }

  /** The committed journal, or null before the first commit. */
  record(): JournalRecord | null {
    if (this.base === null || this.snapshot === null) return null;
    return {
      version: 1,
      base: this.base,
      entries: this.entries.slice(),
      snapshot: this.snapshot,
      history: this.history,
      truncated: this.truncated,
      bytes: this.bytes,
      module: this.moduleEntries(),
    };
  }

  /** Changing calls since the last commit that will not be replayed: done, in flight, interrupted. */
  lost(): string[] {
    const out: string[] = [];
    for (const p of this.pending) out.push(p.entry.method);
    for (const m of this.interrupted) out.push(m);
    for (const m of this.inflight.values()) out.push(m);
    return out;
  }

  get size(): { entries: number; bytes: number } {
    return { entries: this.entries.length, bytes: this.bytes };
  }
}

/** A JournalRecord read back from storage, or null when it is not one. */
export function asJournalRecord(v: unknown): JournalRecord | null {
  if (typeof v !== 'object' || v === null) return null;
  const r = v as Partial<JournalRecord>;
  if (r.version !== 1 || typeof r.base !== 'string' || typeof r.snapshot !== 'string' || !Array.isArray(r.entries)) return null;
  if (!r.entries.every((e) => e && typeof e.method === 'string' && Array.isArray(e.args) && typeof e.ok === 'boolean')) return null;
  return {
    version: 1,
    base: r.base,
    entries: r.entries,
    snapshot: r.snapshot,
    history: typeof r.history === 'string' ? r.history : '',
    truncated: r.truncated === true,
    bytes: typeof r.bytes === 'number' ? r.bytes : estimateBytes(r.entries),
    module: Array.isArray(r.module) ? r.module.filter((e) => e && typeof e.method === 'string' && Array.isArray(e.args)) : [],
  };
}

export type ReplayResult = { ok: true } | { ok: false; step: number; reason: string };

/**
 * Calls the entries on `doc` (the document loaded from the base, not tracked). A call must end
 * as it did when recorded; the first difference stops the replay. An interruption (the module
 * failed during the replay) is thrown.
 */
export async function replayEntries(doc: object, entries: readonly JournalEntry[]): Promise<ReplayResult> {
  for (let i = 0; i < entries.length; i++) {
    const { method, args, ok } = entries[i];
    const fn = (doc as Record<string, unknown>)[method];
    if (typeof fn !== 'function') return { ok: false, step: i, reason: `no method ${method}` };
    try {
      await (fn as (...a: unknown[]) => unknown).apply(doc, cloneArgs(args));
    } catch (e) {
      if (isInterrupt(e)) throw e;
      if (ok) {
        const detail = e instanceof KernelError ? `${e.code}: ${e.detail}` : e instanceof Error ? e.message : String(e);
        return { ok: false, step: i, reason: `${method}: ${detail}` };
      }
      continue;
    }
    if (!ok) return { ok: false, step: i, reason: `${method} succeeded, but failed when it was recorded` };
  }
  return { ok: true };
}

/**
 * A journal kept with a document file (draft in IndexedDB): its snapshot is the file text, so it
 * is left out (null) when equal, and packJournal / unpackJournal convert.
 */
export type StoredJournal = Omit<JournalRecord, 'snapshot'> & { snapshot: string | null };

export function packJournal(record: JournalRecord | null, text: string): StoredJournal | undefined {
  if (!record) return undefined;
  return { ...record, snapshot: record.snapshot === text ? null : record.snapshot };
}

export function unpackJournal(stored: unknown, text: string): JournalRecord | null {
  if (typeof stored !== 'object' || stored === null) return null;
  const s = stored as StoredJournal;
  return asJournalRecord({ ...s, snapshot: s.snapshot ?? text });
}

function sameValue(a: unknown, b: unknown): boolean {
  if (typeof a === 'string' && typeof b === 'string') return a === b || sameDocument(a, b);
  if (a === null || b === null || typeof a !== 'object' || typeof b !== 'object') return a === b;
  if (Array.isArray(a) !== Array.isArray(b)) return false;
  if (Array.isArray(a)) {
    const y = b as unknown[];
    return a.length === y.length && a.every((x, i) => sameValue(x, y[i]));
  }
  const ka = Object.keys(a);
  const kb = Object.keys(b);
  if (ka.length !== kb.length) return false;
  return ka.every((k) => Object.prototype.hasOwnProperty.call(b, k) && sameValue((a as Record<string, unknown>)[k], (b as Record<string, unknown>)[k]));
}

/**
 * Whether two document texts hold the same document: equal, or the same JSON up to the order of
 * object keys, also inside string fields that are themselves JSON documents (the model and the
 * drawing inside a drawing file). A document loaded from a file keeps the file's extra top-level
 * fields where the kernel writes them (the part material), so a replayed document can differ
 * from the original one in that order only.
 */
export function sameDocument(a: string, b: string): boolean {
  if (a === b) return true;
  const first = a.trimStart()[0];
  if ((first !== '{' && first !== '[') || b.trimStart()[0] !== first) return false;
  try {
    return sameValue(JSON.parse(a), JSON.parse(b));
  } catch {
    return false;
  }
}
