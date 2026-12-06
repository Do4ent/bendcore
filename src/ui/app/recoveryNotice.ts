/**
 * Text of the editor notice after a document was rebuilt in a new worker (docs/ui/APP_SHELL.md,
 * «Восстановление после прерывания и сбоя»): what stopped the old worker, how the document came
 * back (journal replayed with its undo history, or the snapshot without it, and why), which calls
 * of the interrupted action were not replayed.
 */

import type { MessageKey, Translate } from './i18n';
import type { ModuleKind } from '../worker/protocol';
import type { RecoveryOutcome } from '../worker/recovery';
import type { HistorySkip } from '../worker/historyFile';

export const MODULE_KEY: Record<ModuleKind, MessageKey> = {
  kernel: 'module.kernel',
  modeling: 'module.modeling',
  assembly: 'module.assembly',
  drawing: 'module.drawing',
};

export type RecoveryCause = { kind: 'cancel' } | { kind: 'fault'; module: ModuleKind; code: string; detail: string };

export function recoveryCauseText(t: Translate, cause: RecoveryCause): string {
  if (cause.kind === 'cancel') return t('recovery.cancelled');
  return t('recovery.fault', { module: t(MODULE_KEY[cause.module]), code: cause.code, detail: cause.detail });
}

/** Calls of the interrupted action, each once, in order. */
export function lostCalls(lost: readonly string[]): string {
  return [...new Set(lost)].join(', ');
}

export function recoveryNotice(t: Translate, cause: RecoveryCause, outcome: RecoveryOutcome, lost: readonly string[]): string {
  const parts = [recoveryCauseText(t, cause)];
  switch (outcome.kind) {
    case 'history':
      parts.push(t(outcome.historyMatches ? 'recovery.history' : 'recovery.historyDiffers', { steps: outcome.steps }));
      break;
    case 'snapshot':
      parts.push(outcome.reason === null ? t('recovery.snapshot') : t('recovery.snapshotReason', { reason: outcome.reason }));
      break;
    case 'empty':
      parts.push(t('recovery.empty'));
      break;
  }
  if (outcome.kind !== 'empty' && outcome.truncated) parts.push(t('recovery.truncated'));
  if (lost.length > 0) parts.push(t('recovery.lost', { calls: lostCalls(lost) }));
  return parts.join(' ');
}

export function recoveryFailedNotice(t: Translate, cause: RecoveryCause, reason: string): string {
  return t('recovery.failed', { cause: recoveryCauseText(t, cause), reason });
}

/** Notice after a draft with its edit journal was opened (the page was reloaded or had crashed). */
export function draftRestoreNotice(t: Translate, outcome: RecoveryOutcome, source: 'draft' | 'file' = 'draft'): string {
  const parts: string[] = [];
  const key = (name: 'History' | 'HistoryDiffers' | 'Snapshot') => `recovery.${source === 'file' ? 'file' : 'draft'}${name}` as MessageKey;
  if (outcome.kind === 'history') parts.push(t(key(outcome.historyMatches ? 'History' : 'HistoryDiffers'), { steps: outcome.steps }));
  else if (outcome.kind === 'snapshot') parts.push(t(key('Snapshot'), { reason: outcome.reason ?? t('recovery.journalEmpty') }));
  if (outcome.kind !== 'empty' && outcome.truncated) parts.push(t('recovery.truncated'));
  return parts.join(' ');
}

/** Notice when a saved file was written without its undo history for a reason the user should know; null otherwise. */
export function historySkipNotice(t: Translate, skip: HistorySkip | null): string | null {
  if (!skip) return null;
  const mib = (n: number) => (n / (1024 * 1024)).toFixed(1);
  switch (skip.reason) {
    case 'tooLarge':
      return t('history.skipTooLarge', { size: mib(skip.bytes), limit: mib(skip.limit) });
    case 'stale':
      return t('history.skipStale');
    case 'unwritable':
      return t('history.skipUnwritable', { detail: skip.detail });
    default:
      return null;
  }
}
