/**
 * Document files as the shell and the editors read and write them: the kernel's text plus the
 * optional undo history carried in the file (src/ui/worker/historyFile.ts, docs/ui/APP_SHELL.md,
 * «История отмены в файле»).
 */

import type { DocKind, DocumentFile } from './editorHost';
import type { EditJournal } from '../worker/editJournal';
import { packJournal } from '../worker/editJournal';
import { embedHistory, splitHistory } from '../worker/historyFile';
import type { EmbedResult, HistorySkip } from '../worker/historyFile';

/** A file read from disk: the kernel's text and, when the file carries one, its undo history. */
export function documentFromFileText(kind: DocKind, name: string, raw: string): DocumentFile {
  const split = splitHistory(raw);
  const file: DocumentFile = { kind, name, text: split.text };
  if (split.journal) {
    file.journal = split.journal;
    file.journalFromFile = true;
  }
  if (split.ignored !== undefined) file.historyIgnored = split.ignored;
  return file;
}

export interface SavedDocument {
  /** The text to write to the file (with the undo history when it was kept). */
  fileText: string;
  /** The document as the shell keeps it after the save (recent files, tab snapshot). */
  file: DocumentFile;
  /** Why the history was not written (null: it was, or there was none to write). */
  skip: HistorySkip | null;
  embed: EmbedResult;
}

/**
 * The file to write for `text` (the document as the kernel saved it) with the journal's history.
 * `extra` carries the editor's side data of the document (the assembly's part sources).
 */
export function saveDocument(kind: DocKind, name: string, text: string, journal: EditJournal, extra: Partial<DocumentFile> = {}): SavedDocument {
  const record = journal.record();
  const embed = embedHistory(text, record);
  const file: DocumentFile = { kind, name, text, ...extra };
  if (embed.embedded && record) {
    file.journal = packJournal(record, text);
    file.journalFromFile = true;
  }
  const skip = !embed.embedded && embed.skip.reason !== 'disabled' && embed.skip.reason !== 'empty' ? embed.skip : null;
  return { fileText: embed.text, file, skip, embed };
}
