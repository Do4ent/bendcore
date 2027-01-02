// Logic of the saved sections and measurements of a document (docs/ui/KERNEL_VIEWPORT.md,
// "Сохранённые сечения и измерения"): rows as the kernel returns them, which section cuts the
// model, the edits that keep one visible section, the specs sent to the kernel for saving, the
// overlay of a saved measurement. Nothing is computed here: values, planes and reasons come
// from the document of the kernel, which finds the elements again after every change.

import { measureSpec } from './viewTools';
import type { MeasurePick, MeasureResult, MeasureSpecOut, MeasureType, SectionState, Vec3 } from './viewTools';

export type SavedPlane = 'X' | 'Y' | 'Z' | 'datum';

/** Saved section as listed by the kernel (part: sections(), assembly: state.sections). */
export interface SavedSectionRow {
  id: string;
  name: string;
  plane: SavedPlane;
  /** datum plane feature of a part section */
  datum?: string;
  /** mm: along the axis, or along the normal of the datum plane */
  offset: number;
  flip: boolean;
  visible: boolean;
  dangling?: boolean;
  reason?: string;
  /** cutting plane, flip applied; absent while dangling */
  origin?: readonly number[];
  normal?: readonly number[];
}

/** Saved measurement as listed by the kernel. */
export interface SavedMeasureRow {
  id: string;
  label: string;
  type: MeasureType;
  unit: 'mm' | 'mm2' | 'deg';
  value: number;
  diameter: number;
  dangling: boolean;
  reason: string;
  points: readonly (readonly number[])[];
}

/** Spec of a new or edited section. */
export interface SavedSectionSpec {
  name?: string;
  plane?: SavedPlane;
  datum?: string;
  offset?: number;
  flip?: boolean;
  visible?: boolean;
}

function vec(v: readonly number[] | undefined): Vec3 | null {
  return v && v.length === 3 ? [v[0], v[1], v[2]] : null;
}

/** The section that cuts the model: the first visible one whose plane is known. */
export function activeSection(rows: readonly SavedSectionRow[]): SavedSectionRow | null {
  return rows.find((r) => r.visible && !r.dangling && vec(r.origin) !== null && vec(r.normal) !== null) ?? null;
}

/** Plane of a saved section for the viewport and the kernel's section (null while dangling). */
export function savedPlane(row: SavedSectionRow): { origin: Vec3; normal: Vec3; position: number } | null {
  const origin = vec(row.origin);
  const normal = vec(row.normal);
  if (row.dangling || !origin || !normal) return null;
  return { origin, normal, position: row.offset };
}

/**
 * Edits that turn a section on or off. One section cuts the model at a time: turning one on turns
 * the others off, so the file never holds two visible sections that the viewport could not both show.
 */
export function visibilityEdits(rows: readonly SavedSectionRow[], id: string, visible: boolean): { id: string; visible: boolean }[] {
  const current = rows.some((r) => r.id === id && r.visible);
  if (!visible) return current ? [{ id, visible: false }] : [];
  const edits = rows.filter((r) => r.id !== id && r.visible).map((r) => ({ id: r.id, visible: false }));
  if (!current) edits.push({ id, visible: true });
  return edits;
}

/** Spec for saving the live section of the viewport: its axis, position on it (mm) and side. */
export function liveSectionSpec(section: Pick<SectionState, 'axis' | 'flip'>, position: number, name?: string): SavedSectionSpec {
  const spec: SavedSectionSpec = { plane: section.axis, offset: Number(position.toFixed(6)), flip: section.flip, visible: true };
  if (name) spec.name = name;
  return spec;
}

/** Datum planes of a part for a section: features of type DatumPlane with a known plane. */
export function datumPlaneIds(features: readonly { id: string; type: string; datum?: { planeOrigin?: unknown; planeNormal?: unknown } }[]): string[] {
  return features.filter((f) => f.type === 'DatumPlane' && f.datum?.planeOrigin !== undefined && f.datum.planeNormal !== undefined).map((f) => f.id);
}

/** Short description of the plane of a section for the list. */
export function describeSection(row: Pick<SavedSectionRow, 'plane' | 'datum' | 'offset' | 'flip'>): string {
  const value = Number(row.offset.toFixed(3));
  const where = row.plane === 'datum' ? `${row.datum ?? ''} ${value >= 0 ? '+' : '−'} ${Math.abs(value)}` : `${row.plane} = ${value}`;
  return row.flip ? `${where} (⇄)` : where;
}

/** Number typed in a field: finite or null. */
export function parseOffset(text: string): number | null {
  const normalized = text.trim().replace(',', '.');
  if (normalized === '') return null;
  const v = Number(normalized);
  return Number.isFinite(v) ? v : null;
}

/**
 * Spec for saving the measurement being shown: the kernel's spec of the complete picks. Points on a
 * reference mesh cannot be saved (a mesh is not a model element that rebuilds).
 */
export function savableMeasure(type: MeasureType, picks: readonly MeasurePick[], withPath: boolean): MeasureSpecOut | null {
  if (picks.some((p) => p.kind === 'mesh')) return null;
  return measureSpec(type, picks, withPath);
}

/** A saved measurement as a result to draw and format; null while dangling (no current points). */
export function measureOfRow(row: SavedMeasureRow): MeasureResult | null {
  if (row.dangling || row.points.length === 0) return null;
  const points = row.points.map((p) => [p[0], p[1], p[2]] as Vec3);
  return { type: row.type, unit: row.unit, value: row.value, points, diameter: row.type === 'radius' ? row.diameter : undefined };
}

/** Number of dangling entries of a list (the panel warns). */
export function danglingCount(rows: readonly { dangling?: boolean }[]): number {
  return rows.filter((r) => r.dangling).length;
}
