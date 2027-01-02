/**
 * Rebuilding an editor document in a new worker after the old one was cancelled or failed
 * (docs/ui/APP_SHELL.md, «Восстановление после прерывания и сбоя»).
 *
 *   1. a new worker (start());
 *   2. with a journal that has entries: the base is loaded, the entries are replayed and the
 *      document is compared with the snapshot (text and history key) — outcome 'history';
 *   3. without entries, or when the replay differs or fails: the snapshot is loaded — outcome
 *      'snapshot' (the history is lost, `reason` says why); a module failure during the replay
 *      starts one more worker for this;
 *   4. without a snapshot: outcome 'empty' (no document; the editor makes a new one).
 *
 * The editor supplies how a document is loaded from text in a client and how its snapshot text
 * and history key are read, so the same procedure serves the part, the assembly and the drawing.
 */

import { KernelError } from '../../wasm/bendcore_kernel_api.mjs';
import { JournalEntry, JournalRecord, replayEntries, sameDocument } from './editJournal';

export interface RecoveryClient {
  readonly terminated: boolean;
  /** The module object: JournalRecord.module calls are replayed on it. */
  readonly root: object;
  dispose(): void;
}

export interface RecoveryEditor<C extends RecoveryClient, D> {
  start(): Promise<C>;
  /** Loads a document from its snapshot text (and sets the editor's side state of that text). */
  load(client: C, text: string): Promise<D>;
  /**
   * Snapshot text and history key of `doc` as the editor commits them; `target` is the snapshot
   * the replay must reproduce (its side state, e.g. the part material, is applied first).
   */
  current(doc: D, target: string): Promise<{ snapshot: string; history: string }>;
  dispose(doc: D): Promise<void>;
}

export type RecoveryOutcome =
  /** Document and undo history rebuilt; `historyMatches` false: the history key differs. */
  | { kind: 'history'; steps: number; historyMatches: boolean; truncated: boolean }
  /** Document loaded from the snapshot; `reason` is why the history was not rebuilt (null: there was none). */
  | { kind: 'snapshot'; reason: string | null; truncated: boolean }
  | { kind: 'empty' };

export interface Recovered<C, D> {
  client: C;
  doc: D | null;
  outcome: RecoveryOutcome;
}

function message(e: unknown): string {
  if (e instanceof KernelError) return `${e.code}: ${e.detail}`;
  return e instanceof Error ? e.message : String(e);
}

export async function recoverDocument<C extends RecoveryClient, D>(
  record: JournalRecord | null,
  snapshot: string | null,
  editor: RecoveryEditor<C, D>,
  moduleCalls: readonly JournalEntry[] = record?.module ?? [],
): Promise<Recovered<C, D>> {
  const start = async () => {
    const c = await editor.start();
    // Failures of these calls show up when the document that needs them is loaded.
    if (moduleCalls.length > 0) await replayEntries(c.root, moduleCalls);
    return c;
  };
  let client = await start();
  const target = record?.snapshot ?? snapshot;
  if (target === null) return { client, doc: null, outcome: { kind: 'empty' } };
  const truncated = record?.truncated ?? false;
  let reason: string | null = null;
  if (record && record.entries.length > 0 && record.snapshot === target) {
    let doc: D | null = null;
    try {
      doc = await editor.load(client, record.base);
      const replay = await replayEntries(doc as unknown as object, record.entries);
      if (!replay.ok) reason = `step ${replay.step + 1} of ${record.entries.length}: ${replay.reason}`;
      else {
        const now = await editor.current(doc, target);
        if (sameDocument(now.snapshot, target)) {
          return { client, doc, outcome: { kind: 'history', steps: record.entries.length, historyMatches: now.history === record.history, truncated } };
        }
        reason = 'the replayed document differs from the snapshot';
      }
    } catch (e) {
      // A failed load of the base, or the module failed during the replay (the client is then
      // terminated and replaced below).
      reason = message(e);
    }
    if (doc !== null && !client.terminated) await editor.dispose(doc).catch(() => undefined);
    if (client.terminated) {
      client.dispose();
      client = await start();
    }
  }
  const doc = await editor.load(client, target);
  return { client, doc, outcome: { kind: 'snapshot', reason, truncated } };
}
