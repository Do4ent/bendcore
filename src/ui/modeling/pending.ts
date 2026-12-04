/**
 * Unfinished work of the part editor that a document snapshot does not hold: an open operation
 * panel (its form, not yet applied) and a sketch being edited (its data and the sketch's own undo
 * steps). Both live in a kernel transaction, which a snapshot, the edit journal and a new worker do
 * not carry (docs/ui/APP_SHELL.md, «Незавершённая панель и эскиз»).
 *
 * The record is kept with the draft (DocumentFile.pending) and in memory across a worker restart;
 * restoring it opens a new transaction and puts the panel or the sketch editor back as they were.
 * It holds what the user typed and drew; changes the panel had already previewed in the lost
 * transaction are applied again by the next Preview or OK.
 */

import type { FeatureSpecInput, SketchData } from '../../wasm/bendcore_modeling_api.mjs';
import type { FeatureForm } from './featureForm';

export interface PendingPanel {
  mode: 'add' | 'edit';
  type: string;
  /** Node being edited; null for a new node (a node added by a preview died with its transaction). */
  featureId: string | null;
  position: number;
  form: FeatureForm;
  activeSlot: string | null;
}

export interface PendingSketch {
  /** Node of the sketch; for a new sketch it is re-created from `spec` at `position`. */
  featureId: string;
  isNew: boolean;
  /** New sketch: how the node was added (plane, face reference) and where. */
  spec: FeatureSpecInput | null;
  position: number;
  /** Sketch data as edited. */
  data: SketchData;
  /** Steps of the sketch editor's own undo, oldest first. */
  history: SketchData[];
}

export interface PartPending {
  version: 1;
  panel?: PendingPanel;
  sketch?: PendingSketch;
}

export const PENDING_VERSION = 1;

const isRecord = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null && !Array.isArray(v);

export function isSketchData(v: unknown): v is SketchData {
  return isRecord(v) && Array.isArray(v.points) && Array.isArray(v.geometry) && Array.isArray(v.constraints) && Array.isArray(v.regions);
}

function isForm(v: unknown): v is FeatureForm {
  return (
    isRecord(v) &&
    typeof v.type === 'string' &&
    typeof v.label === 'string' &&
    isRecord(v.parameters) &&
    isRecord(v.options) &&
    isRecord(v.links) &&
    isRecord(v.references)
  );
}

/** What a draft read back from storage holds, or null when it is not a usable record. */
export function asPending(v: unknown): PartPending | null {
  if (!isRecord(v) || v.version !== PENDING_VERSION) return null;
  const out: PartPending = { version: PENDING_VERSION };
  const p = v.panel;
  if (isRecord(p) && (p.mode === 'add' || p.mode === 'edit') && typeof p.type === 'string' && isForm(p.form) && typeof p.position === 'number') {
    out.panel = {
      mode: p.mode,
      type: p.type,
      featureId: typeof p.featureId === 'string' ? p.featureId : null,
      position: p.position,
      form: p.form,
      activeSlot: typeof p.activeSlot === 'string' ? p.activeSlot : null,
    };
  }
  const s = v.sketch;
  if (isRecord(s) && typeof s.featureId === 'string' && typeof s.isNew === 'boolean' && typeof s.position === 'number' && isSketchData(s.data)) {
    out.sketch = {
      featureId: s.featureId,
      isNew: s.isNew,
      spec: isRecord(s.spec) && typeof s.spec.type === 'string' ? (s.spec as unknown as FeatureSpecInput) : null,
      position: s.position,
      data: s.data,
      history: Array.isArray(s.history) ? s.history.filter(isSketchData) : [],
    };
    // A new sketch cannot be re-created without how it was added.
    if (s.isNew && !out.sketch.spec) delete out.sketch;
  }
  return out.panel || out.sketch ? out : null;
}

/** The record for the editor's current panel and sketch, or undefined when none is open. */
export function buildPending(
  panel: { mode: 'add' | 'edit'; type: string; featureId: string | null; position: number; form: FeatureForm; activeSlot: string | null } | null,
  sketch: { featureId: string; isNew: boolean; origin: { spec: FeatureSpecInput; position: number } | null; position: number } | null,
  draft: { data: SketchData; history: SketchData[] } | null,
): PartPending | undefined {
  const out: PartPending = { version: PENDING_VERSION };
  if (panel) {
    out.panel = {
      mode: panel.mode,
      type: panel.type,
      // A node a preview added to a new-node panel is inside the transaction that is not saved.
      featureId: panel.mode === 'add' ? null : panel.featureId,
      position: panel.position,
      form: panel.form,
      activeSlot: panel.activeSlot,
    };
  }
  if (sketch && draft) {
    out.sketch = {
      featureId: sketch.featureId,
      isNew: sketch.isNew,
      spec: sketch.origin?.spec ?? null,
      position: sketch.origin?.position ?? sketch.position,
      data: draft.data,
      history: draft.history,
    };
  }
  return out.panel || out.sketch ? out : undefined;
}
