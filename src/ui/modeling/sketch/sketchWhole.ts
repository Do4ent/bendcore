// Pure helpers of the two commands that act on the whole sketch (docs/modeling/SKETCH_EDIT_TOOLS.md, E4.5 and E4.6):
// "Исправление эскиза" (kernel tool repair-sketch) and "Изменить эскиз" (scale, rotate and move every curve by numbers).
// The panels collect the numbers; these functions check them and build the kernel tools, so the editor only wires them up.

import type { SketchData, SketchEditOutcome, SketchRepairReport, SketchTool } from '../../../wasm/bendcore_modeling_api.mjs';
import { transformableEntities } from './sketchTransform';
import type { SketchTransformCommand } from './sketchTransform';

// ------------------------------------------------------------------------------------------------ repair

export interface RepairInput {
  /** text of the tolerance field; empty: the kernel default (1e-3 of the sketch size, at most 0.1 mm) */
  tolerance: string;
  dropDegenerate: boolean;
  mergeDuplicates: boolean;
  closeGaps: boolean;
}

export type RepairBuild = { tool: SketchTool } | { error: string; values?: Record<string, string> };

/** The tool of the repair panel; a tolerance outside 1e-6 ... 1 mm is refused here, before the kernel. */
export function buildRepairTool(input: RepairInput): RepairBuild {
  if (!input.dropDegenerate && !input.mergeDuplicates && !input.closeGaps) return { error: 'sketch.repair.err.nothing' };
  const text = input.tolerance.trim().replace(',', '.');
  const tool: SketchTool = { name: 'repair-sketch', dropDegenerate: input.dropDegenerate, mergeDuplicates: input.mergeDuplicates, closeGaps: input.closeGaps };
  if (text !== '') {
    const tolerance = Number(text);
    if (!Number.isFinite(tolerance) || tolerance < 1e-6 || tolerance > 1) return { error: 'sketch.repair.err.tolerance' };
    tool.tolerance = tolerance;
  }
  return { tool };
}

/** Number of changes a repair made. */
export function repairChanges(r: SketchRepairReport): number {
  return r.degenerate + r.merged + r.closed;
}

// ------------------------------------------------------------------------------------------------ modify sketch

export interface ModifyInput {
  /** translation (mm) */
  dx: number | null;
  dy: number | null;
  /** rotation, degrees counter-clockwise */
  angle: number | null;
  /** scale factor, > 0 */
  factor: number | null;
  /** the centre of the rotation and the scale (null: none given) */
  center: [number, number] | null;
  keepRelations: boolean;
}

export type ModifyBuild =
  | { tools: SketchTool[]; entities: number[]; points: number[] }
  | { error: string; values?: Record<string, string> };

/** The fields of the panel "Изменить эскиз" as typed. An empty number field is the identity (0 or 1). */
export interface ModifyFields {
  dx: string;
  dy: string;
  angle: string;
  factor: string;
  center: 'origin' | 'point' | 'values';
  cx: string;
  cy: string;
  keep: boolean;
}

export const DEFAULT_MODIFY_FIELDS: ModifyFields = { dx: '0', dy: '0', angle: '0', factor: '1', center: 'origin', cx: '0', cy: '0', keep: true };

/** The typed fields as numbers; `field` names the field that is not a number. `point`: the selected sketch point (centre "point"). */
export function modifyInputOf(f: ModifyFields, point: { x: number; y: number } | null): ModifyInput | { error: string; field?: keyof ModifyFields } {
  const num = (text: string, empty: number): number => (text.trim() === '' ? empty : Number(text.trim().replace(',', '.')));
  const [dx, dy, angle, factor] = [num(f.dx, 0), num(f.dy, 0), num(f.angle, 0), num(f.factor, 1)];
  for (const [field, v] of [['dx', dx], ['dy', dy], ['angle', angle], ['factor', factor]] as const) {
    if (!Number.isFinite(v)) return { error: 'sketch.modify.err.number', field };
  }
  let center: [number, number] | null = [0, 0];
  if (f.center === 'point') {
    if (!point) return { error: 'sketch.modify.needPoint' };
    center = [point.x, point.y];
  } else if (f.center === 'values') {
    const [cx, cy] = [num(f.cx, 0), num(f.cy, 0)];
    if (!Number.isFinite(cx)) return { error: 'sketch.modify.err.number', field: 'cx' };
    if (!Number.isFinite(cy)) return { error: 'sketch.modify.err.number', field: 'cy' };
    center = [cx, cy];
  }
  return { dx, dy, angle, factor, center, keepRelations: f.keep };
}

/** Indices of the points no curve uses (a point drawn on its own): they move with the sketch. */
export function freePoints(data: SketchData): number[] {
  const used = new Set<number>();
  for (const g of data.geometry) {
    for (const p of [g.start, g.end, g.center, g.focus, g.control]) if (p !== undefined && p >= 0) used.add(p);
    for (const p of g.poles ?? []) used.add(p);
  }
  return data.points.map((_, i) => i).filter((i) => !used.has(i));
}

/**
 * The kernel tools that modify the whole sketch: first the scale about the centre, then the rotation about the
 * centre, then the translation (each only when it is not the identity), all on every curve of the sketch and
 * every point that belongs to no curve. They are applied one after another as one step of the history.
 * Refused, with the list of the curves, when a curve cannot be transformed (text, block, derived curve, projected
 * edge, conic, parabola; a spline through points when the sketch is rotated or scaled).
 */
export function buildModifyTools(data: SketchData, input: ModifyInput): ModifyBuild {
  const scale = input.factor !== null && Math.abs(input.factor - 1) > 1e-12;
  const rotate = input.angle !== null && Math.abs(((input.angle % 360) + 360) % 360) > 1e-9;
  const move = input.dx !== null && input.dy !== null && Math.hypot(input.dx, input.dy) > 1e-9;
  if (input.factor !== null && (!(input.factor > 0) || !Number.isFinite(input.factor))) return { error: 'sketch.transform.err.factor' };
  if (input.angle !== null && !Number.isFinite(input.angle)) return { error: 'sketch.transform.err.angle' };
  if ((input.dx === null) !== (input.dy === null) || (input.dx !== null && (!Number.isFinite(input.dx) || !Number.isFinite(input.dy ?? NaN)))) {
    return { error: 'sketch.transform.err.vector' };
  }
  if (!scale && !rotate && !move) return { error: 'sketch.modify.err.nothing' };
  if ((scale || rotate) && !input.center) return { error: 'sketch.transform.err.center' };
  const entities = data.geometry.map((_, i) => i + 1);
  if (entities.length === 0) return { error: 'sketch.modify.err.empty' };
  const commands: SketchTransformCommand[] = [];
  if (scale) commands.push('scale');
  if (rotate) commands.push('rotate');
  if (move) commands.push('move');
  const refused = new Set<number>();
  for (const command of commands) for (const id of transformableEntities(data, entities, command, false).refused) refused.add(id);
  if (refused.size > 0) return { error: 'sketch.modify.err.refused', values: { list: [...refused].sort((a, b) => a - b).join(', ') } };
  const points = freePoints(data);
  const base = { entities, keepRelations: input.keepRelations, ...(points.length > 0 ? { points } : {}) };
  const tools: SketchTool[] = [];
  if (scale) tools.push({ name: 'scale', ...base, center: input.center as [number, number], factor: input.factor as number });
  if (rotate) tools.push({ name: 'rotate', ...base, center: input.center as [number, number], angle: input.angle as number });
  if (move) tools.push({ name: 'move', ...base, vector: [input.dx as number, input.dy as number] });
  return { tools, entities, points };
}

/** Runs the tools one after another on the data of the previous one; the outcome carries the sum of the dropped constraints. */
export async function applyTools(
  edit: (sketch: SketchData, tool: SketchTool) => Promise<SketchEditOutcome>,
  data: SketchData,
  tools: SketchTool[],
): Promise<{ sketch: SketchData; dropped: number }> {
  let sketch = data;
  let dropped = 0;
  for (const tool of tools) {
    const out = await edit(sketch, tool);
    sketch = out.sketch;
    dropped += out.droppedConstraints ?? 0;
  }
  return { sketch, dropped };
}
