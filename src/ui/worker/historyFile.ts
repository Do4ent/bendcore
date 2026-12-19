/**
 * Undo history kept in a document file (docs/ui/APP_SHELL.md, «История отмены в файле»).
 *
 * The edit journal (editJournal.ts) rebuilds the undo history by replaying the kernel calls on the
 * document text the history started from. The same record can travel inside the saved file: the
 * file is the kernel's document text with one more top-level field, `undoHistory`, appended after
 * the kernel's own fields:
 *
 *   {"format":"bendcore-part","version":6, ... ,"undoHistory":{"version":1,"base":"...","entries":[...],...}}
 *
 * The kernel's text is not changed: the shell and the editors split the field off before the
 * text reaches the kernel (splitHistory), so a file with history loads as the same document, and
 * the kernel loaders, which ignore unknown top-level fields (as they do the part material), open
 * the file in an older program without history. The record is the stored journal of a draft
 * without `snapshot` (it equals the text of the file).
 *
 * Values that JSON cannot carry (typed arrays: the bytes of an inserted STL) are written as
 * { "$bytes": base64, "type": "Uint8Array" }; a value that cannot be written (NaN, Infinity,
 * undefined inside an object) makes the journal unwritable and the file is saved without history.
 */

import { StoredJournal, JournalRecord, asJournalRecord, estimateBytes, sameDocument } from './editJournal';

export const HISTORY_FIELD = 'undoHistory';
/** Version of the `undoHistory` field. A newer version is ignored (the file opens without history). */
export const HISTORY_FILE_VERSION = 1;

export const MIB = 1024 * 1024;

/** The user's choice of what a saved file carries (the shell's setting, docs/ui/APP_SHELL.md). */
export interface HistorySettings {
  enabled: boolean;
  /** Most characters of the `undoHistory` field; a larger history is not written. */
  maxBytes: number;
}

export const DEFAULT_HISTORY_SETTINGS: HistorySettings = { enabled: true, maxBytes: 4 * MIB };
export const HISTORY_SIZE_CHOICES_MIB = [1, 4, 16, 64] as const;

const SETTINGS_KEY = 'bendcore.fileHistory';

/** The setting kept in the browser (localStorage may be missing or blocked: then the default). */
export function readHistorySettings(): HistorySettings {
  try {
    const raw = typeof localStorage === 'undefined' ? null : localStorage.getItem(SETTINGS_KEY);
    if (!raw) return DEFAULT_HISTORY_SETTINGS;
    const v = JSON.parse(raw) as Partial<HistorySettings>;
    const maxBytes = typeof v.maxBytes === 'number' && v.maxBytes >= MIB ? v.maxBytes : DEFAULT_HISTORY_SETTINGS.maxBytes;
    return { enabled: v.enabled !== false, maxBytes };
  } catch {
    return DEFAULT_HISTORY_SETTINGS;
  }
}

let current: HistorySettings | null = null;

/** Saves the choice; when the browser refuses storage it lasts until the page is closed. */
export function writeHistorySettings(s: HistorySettings): void {
  current = s;
  try {
    localStorage.setItem(SETTINGS_KEY, JSON.stringify(s));
  } catch {
    // Kept in memory above.
  }
}

/** The setting in force (read once, changed by writeHistorySettings). */
export function historySettings(): HistorySettings {
  if (!current) current = readHistorySettings();
  return current;
}

// ---------------------------------------------------------------------------- JSON carrier

const TYPED: Record<string, new (b: ArrayBuffer) => ArrayBufferView> = {
  Uint8Array,
  Int8Array,
  Uint16Array,
  Int16Array,
  Uint32Array,
  Int32Array,
  Float32Array,
  Float64Array,
} as never;

function toBase64(bytes: Uint8Array): string {
  let s = '';
  const step = 0x8000;
  for (let i = 0; i < bytes.length; i += step) s += String.fromCharCode(...bytes.subarray(i, i + step));
  return btoa(s);
}

function fromBase64(text: string): Uint8Array {
  const s = atob(text);
  const out = new Uint8Array(s.length);
  for (let i = 0; i < s.length; i++) out[i] = s.charCodeAt(i);
  return out;
}

class Unwritable extends Error {}

/** A value as JSON-safe data: typed arrays become { $bytes, type }; anything else JSON loses is refused. */
export function encodeValue(v: unknown): unknown {
  if (v === null || typeof v === 'string' || typeof v === 'boolean') return v;
  if (typeof v === 'number') {
    if (!Number.isFinite(v)) throw new Unwritable(`number ${String(v)}`);
    return v;
  }
  if (v === undefined) return null;
  if (typeof v !== 'object') throw new Unwritable(typeof v);
  if (ArrayBuffer.isView(v)) {
    const name = v.constructor.name;
    if (!(name in TYPED)) throw new Unwritable(name);
    return { $bytes: toBase64(new Uint8Array(v.buffer, v.byteOffset, v.byteLength)), type: name };
  }
  if (v instanceof ArrayBuffer) return { $bytes: toBase64(new Uint8Array(v)), type: 'ArrayBuffer' };
  if (Array.isArray(v)) return v.map(encodeValue);
  const out: Record<string, unknown> = {};
  for (const [k, x] of Object.entries(v)) {
    if (x === undefined) continue;
    out[k] = encodeValue(x);
  }
  return out;
}

export function decodeValue(v: unknown): unknown {
  if (v === null || typeof v !== 'object') return v;
  if (Array.isArray(v)) return v.map(decodeValue);
  const o = v as Record<string, unknown>;
  if (typeof o.$bytes === 'string' && typeof o.type === 'string' && Object.keys(o).length === 2) {
    const bytes = fromBase64(o.$bytes);
    if (o.type === 'ArrayBuffer') return bytes.buffer;
    const Ctor = TYPED[o.type];
    if (!Ctor) throw new Error(`unknown typed array ${o.type}`);
    if (bytes.byteLength % (Ctor as unknown as { BYTES_PER_ELEMENT: number }).BYTES_PER_ELEMENT !== 0) throw new Error('truncated typed array');
    return new Ctor(bytes.buffer as ArrayBuffer);
  }
  const out: Record<string, unknown> = {};
  for (const [k, x] of Object.entries(o)) out[k] = decodeValue(x);
  return out;
}

// ---------------------------------------------------------------------------- embed / split

/** Why a file was saved without its history. */
export type HistorySkip =
  /** The setting is off. */
  | { reason: 'disabled' }
  /** The document has no undoable edits yet (nothing to keep). */
  | { reason: 'empty' }
  /** The journal does not describe the text (a transaction is open, or the journal is not caught up). */
  | { reason: 'stale' }
  /** The history is larger than the limit of the setting. */
  | { reason: 'tooLarge'; bytes: number; limit: number }
  /** A call argument cannot be written as JSON. */
  | { reason: 'unwritable'; detail: string };

export type EmbedResult = { text: string; embedded: true; entries: number; bytes: number } | { text: string; embedded: false; skip: HistorySkip };

/** The file text of a document: `text` (the kernel's) plus its undo history when it can be kept. */
export function embedHistory(text: string, record: JournalRecord | null, settings: HistorySettings = historySettings()): EmbedResult {
  const none = (skip: HistorySkip): EmbedResult => ({ text, embedded: false, skip });
  if (!settings.enabled) return none({ reason: 'disabled' });
  if (!record || record.entries.length === 0) return none({ reason: 'empty' });
  if (!sameDocument(record.snapshot, text)) return none({ reason: 'stale' });
  const trimmed = text.trimEnd();
  if (!trimmed.endsWith('}')) return none({ reason: 'stale' });
  let field: string;
  try {
    field = JSON.stringify({
      version: HISTORY_FILE_VERSION,
      base: record.base,
      entries: record.entries.map((e) => ({ method: e.method, args: encodeValue(e.args), ok: e.ok })),
      history: record.history,
      truncated: record.truncated,
      module: record.module.map((e) => ({ method: e.method, args: encodeValue(e.args), ok: e.ok })),
    });
  } catch (e) {
    return none({ reason: 'unwritable', detail: e instanceof Unwritable ? e.message : String(e) });
  }
  if (field.length > settings.maxBytes) return none({ reason: 'tooLarge', bytes: field.length, limit: settings.maxBytes });
  const body = trimmed.slice(0, -1).trimEnd();
  const sep = body.endsWith('{') ? '' : ',';
  return { text: `${body}${sep}"${HISTORY_FIELD}":${field}}`, embedded: true, entries: record.entries.length, bytes: field.length };
}

export interface SplitResult {
  /** The text the kernel loads: the file without the `undoHistory` field. */
  text: string;
  /** The stored journal of the file (snapshot null: it is `text`), or undefined. */
  journal?: StoredJournal;
  /** The file has a history field that cannot be used (newer version, damaged): why. */
  ignored?: string;
}

const MARKER = `,"${HISTORY_FIELD}":`;

function storedOf(field: unknown): { journal?: StoredJournal; ignored?: string } {
  if (typeof field !== 'object' || field === null) return { ignored: 'not an object' };
  const f = field as Record<string, unknown>;
  if (typeof f.version !== 'number') return { ignored: 'no version' };
  if (f.version > HISTORY_FILE_VERSION) return { ignored: `version ${f.version} is newer than ${HISTORY_FILE_VERSION}` };
  try {
    const entries = (v: unknown) =>
      Array.isArray(v) ? v.map((e) => ({ method: (e as { method: string }).method, args: decodeValue((e as { args: unknown }).args), ok: (e as { ok: unknown }).ok })) : v;
    const record = asJournalRecord({
      version: 1,
      base: f.base,
      entries: entries(f.entries),
      snapshot: '',
      history: f.history,
      truncated: f.truncated,
      bytes: undefined,
      module: entries(f.module),
    });
    if (!record) return { ignored: 'malformed' };
    return { journal: { ...record, snapshot: null, bytes: estimateBytes(record.entries) } };
  } catch (e) {
    return { ignored: e instanceof Error ? e.message : String(e) };
  }
}

/** Splits a file into the kernel's text and its undo history; a file without one is returned as is. */
export function splitHistory(fileText: string): SplitResult {
  if (!fileText.includes(`"${HISTORY_FIELD}"`)) return { text: fileText };
  // Written by embedHistory: the field is the last one, so the kernel's text is the prefix.
  const at = fileText.lastIndexOf(MARKER);
  if (at >= 0) {
    const tail = fileText.slice(at + MARKER.length).trimEnd();
    if (tail.endsWith('}')) {
      try {
        const field = JSON.parse(tail.slice(0, -1)) as unknown;
        return { text: `${fileText.slice(0, at)}}`, ...storedOf(field) };
      } catch {
        // Not the tail written by embedHistory: the generic path below.
      }
    }
  }
  // A file rewritten by another tool (pretty-printed, fields reordered): parsed and written back.
  try {
    const parsed = JSON.parse(fileText) as Record<string, unknown>;
    if (typeof parsed !== 'object' || parsed === null || !(HISTORY_FIELD in parsed)) return { text: fileText };
    const field = parsed[HISTORY_FIELD];
    delete parsed[HISTORY_FIELD];
    return { text: JSON.stringify(parsed), ...storedOf(field) };
  } catch {
    return { text: fileText };
  }
}

/** The kernel's text of a file with its undo history split off, for readers that do not use the history. */
export function stripHistory(fileText: string): string {
  return splitHistory(fileText).text;
}
