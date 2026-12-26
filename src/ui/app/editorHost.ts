/**
 * What the application shell (docs/ui/APP_SHELL.md) gives an editor and gets back from it.
 * The standalone pages (web/part-modeler, web/assembly, web/drawing) render the editors without
 * these props: then an editor is always active, starts with a new document and keeps everything
 * to itself.
 */

import type { ModuleFaultInfo } from './faultReport';
import type { StoredJournal } from '../worker/editJournal';
import type { PartPending } from '../modeling/pending';

export type DocKind ='part' | 'assembly' | 'drawing';

/** A document as text, the way it is saved, kept as a draft and passed between editors. */
export interface DocumentFile {
  kind: DocKind;
  /** File name shown in the tab and used for downloads. */
  name: string;
  /**
   * Document JSON: bendcore-part, bendcore-assembly, or the drawing file bendcore-drawing-file
   * with the drawing and its model (src/ui/drawing/drawingFile.ts).
   */
  text: string;
  /**
   * Drafts and recent files written by the earlier shell only: a drawing kept as the drawing
   * document in `text` and its model here. migrateDrawingDocument() packs them into one file.
   */
  model?: string;
  /**
   * Assembly only: part JSON of the definitions inserted from bendcore parts. The assembly file
   * keeps BRep only; this list (kept in drafts, not in the file) lets "open component part" find
   * the part document of a component.
   */
  parts?: PartSource[];
  /**
   * Edit journal of the document (src/ui/worker/editJournal.ts): the base text and the kernel calls
   * since it, so that a restored draft keeps its undo history (docs/ui/APP_SHELL.md,
   * «Восстановление после прерывания и сбоя»). Kept in drafts and recent files; a saved file
   * carries it as its `undoHistory` field (src/ui/worker/historyFile.ts), which the shell and the
   * editors split off when the file is opened.
   */
  journal?: StoredJournal;
  /**
   * Part only: the open operation panel and the sketch being edited (src/ui/modeling/pending.ts),
   * kept in drafts so that a reloaded page or a new worker gets them back.
   */
  pending?: PartPending;
  /** The journal came from the `undoHistory` field of an opened file (not from a draft). */
  journalFromFile?: boolean;
  /** An `undoHistory` field was found in the opened file but could not be used: why. */
  historyIgnored?: string;
}

export interface PartSource {
  /** Definition id in the assembly; -1 for a library entry not inserted yet. */
  definition: number;
  name: string;
  text: string;
}

export interface EditorHostProps {
  /** Shown tab: only the active editor handles keyboard shortcuts (default true). */
  active?: boolean;
  /** Document opened at start instead of a new one. */
  initial?: DocumentFile | null;
  /** True when `initial` is a restored draft: the document starts as modified. */
  initialDirty?: boolean;
  /**
   * After every completed change outside an open transaction: the document as it is now
   * (draft for autosave) and whether it differs from the last saved or opened file.
   */
  onChange?: (snapshot: DocumentFile, dirty: boolean) => void;
  /** A file was saved (downloaded) or opened in the editor: for the recent-files list. */
  onFile?: (file: DocumentFile) => void;
  /** Part editor: "create drawing" of the current part. */
  onCreateDrawing?: (part: DocumentFile) => void;
  /**
   * Assembly editor: the assembly files of the other open tabs. A file of an external subassembly
   * with the same name as one of them is read from that tab, so an edit made there is offered for
   * reload (docs/assembly/ASSEMBLY_DOCUMENT.md, section 17).
   */
  siblingFiles?: { name: string; text: string }[];
  /** Assembly editor: "open component part" of a component defined by a bendcore part. */
  onOpenPart?: (part: DocumentFile) => void;
  /**
   * The editor's kernel module failed (a trap in a call or the worker died: its state can no
   * longer be trusted). With `recovering` the editor is rebuilding the document in a new worker
   * itself: the shell writes the last document reported by onChange as a draft at once. Without
   * it the editor could not recover: the shell shows the failure and offers to restart the
   * module with the draft (docs/ui/APP_SHELL.md, "Сбой модуля").
   */
  onFault?: (info: ModuleFaultInfo) => void;
  /**
   * "Export…" of the shell (docs/ui/DATA_EXCHANGE.md): the shell increments the number, the
   * editor opens its export dialog when it changes.
   */
  exportRequest?: number;
}

export function downloadText(name: string, text: string | Uint8Array, type: string): void {
  const blob = new Blob([text as BlobPart], { type });
  const url = URL.createObjectURL(blob);
  const a = document.createElement('a');
  a.href = url;
  a.download = name;
  document.body.appendChild(a);
  a.click();
  a.remove();
  URL.revokeObjectURL(url);
}
