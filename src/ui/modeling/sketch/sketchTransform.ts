// Pure helpers of the ribbon transformation commands of the sketch editor: move, copy, rotate,
// scale (docs/modeling/SKETCH_TRANSFORM.md) and stretch (docs/modeling/SKETCH_EDIT_TOOLS.md). The
// panel collects the numbers and points; these functions check them and build the kernel tool (SketchTool), so the editor only wires them up.

import type { SketchData, SketchTool } from '../../../wasm/bendcore_modeling_api.mjs';

export const TRANSFORM_COMMANDS = ['move', 'copy', 'rotate', 'scale', 'stretch'] as const;
export type SketchTransformCommand = (typeof TRANSFORM_COMMANDS)[number];

export function isTransformCommand(k: string | null): k is SketchTransformCommand {
  return k !== null && (TRANSFORM_COMMANDS as readonly string[]).includes(k);
}

/** Where the vector or the centre comes from: typed numbers, or points of the sketch. */
export type TransformSource = 'values' | 'points' | 'origin';

export interface TransformInput {
  command: SketchTransformCommand;
  entities: number[];
  /** stretch: the selected points (indices of the sketch data) */
  points?: number[];
  /** move, copy, stretch: the vector (typed), or the vector from the first selected point to the second */
  vector: [number, number] | null;
  /** rotate, scale: the centre */
  center: [number, number] | null;
  angle: number | null;
  factor: number | null;
  /** copies: number of copies for the copy command; rotate and scale make copies when `copy` is on */
  count: number | null;
  copy: boolean;
  keepRelations: boolean;
}

/** Message key of the first problem, or the tool. Parameters not used by the command are ignored. */
export type TransformBuild = { tool: SketchTool } | { error: string; values?: Record<string, string> };

export function buildTransformTool(input: TransformInput): TransformBuild {
  if (input.command === 'stretch') {
    if (!input.points || input.points.length === 0) return { error: 'sketch.cmd.needPoints' };
    if (!input.vector) return { error: 'sketch.transform.err.vector' };
    if (Math.hypot(input.vector[0], input.vector[1]) < 1e-9) return { error: 'sketch.transform.err.zeroVector' };
    return { tool: { name: 'stretch', points: [...new Set(input.points)], vector: input.vector, keepRelations: input.keepRelations } };
  }
  if (input.entities.length === 0) return { error: 'sketch.cmd.needCurves' };
  const count = input.command === 'copy' || input.copy ? input.count : 1;
  if (input.command === 'copy' || input.copy) {
    if (count === null || !Number.isInteger(count) || count < 1 || count > 500) return { error: 'sketch.transform.err.count' };
  }
  const base = { entities: input.entities, keepRelations: input.keepRelations };
  switch (input.command) {
    case 'move':
    case 'copy': {
      if (!input.vector) return { error: 'sketch.transform.err.vector' };
      if (Math.hypot(input.vector[0], input.vector[1]) < 1e-9) return { error: 'sketch.transform.err.zeroVector' };
      return input.command === 'move'
        ? { tool: { name: 'move', ...base, vector: input.vector } }
        : { tool: { name: 'copy', ...base, vector: input.vector, count: count ?? 1 } };
    }
    case 'rotate': {
      if (!input.center) return { error: 'sketch.transform.err.center' };
      if (input.angle === null || !Number.isFinite(input.angle)) return { error: 'sketch.transform.err.angle' };
      if (Math.abs(((input.angle % 360) + 360) % 360) < 1e-9) return { error: 'sketch.transform.err.fullTurn' };
      return { tool: { name: 'rotate', ...base, center: input.center, angle: input.angle, ...(input.copy ? { copy: true, count: count ?? 1 } : {}) } };
    }
    case 'scale': {
      if (!input.center) return { error: 'sketch.transform.err.center' };
      if (input.factor === null || !(input.factor > 0) || !Number.isFinite(input.factor)) return { error: 'sketch.transform.err.factor' };
      if (Math.abs(input.factor - 1) < 1e-12) return { error: 'sketch.transform.err.factorOne' };
      return { tool: { name: 'scale', ...base, center: input.center, factor: input.factor, ...(input.copy ? { copy: true, count: count ?? 1 } : {}) } };
    }
  }
}

/** Vector from the first point to the second (both given by their sketch coordinates). */
export function vectorBetween(a: { x: number; y: number }, b: { x: number; y: number }): [number, number] {
  return [b.x - a.x, b.y - a.y];
}

/** Default of "keep relations": copies are free, the others keep them (the SolidWorks defaults). */
export function defaultKeepRelations(command: SketchTransformCommand): boolean {
  return command !== 'copy';
}

/** Entities of the selection the transformation can take (not curves of blocks and groups, texts, derived curves, projections, conics). */
export function transformableEntities(data: SketchData, ids: number[], command: SketchTransformCommand, copy: boolean): { ok: number[]; refused: number[] } {
  const ok: number[] = [];
  const refused: number[] = [];
  for (const id of ids) {
    const g = data.geometry[id - 1];
    const type: string | undefined = g?.type;
    let can = g !== undefined && g.projection < 0;
    if (type === 'text' || type === 'block-instance' || type === 'derived' || type === 'conic' || type === 'parabola') can = false;
    // A spline through points only moves: no copy, rotation or scaling.
    if (type === 'interpolated-spline' && (command !== 'move' || copy)) can = false;
    (can ? ok : refused).push(id);
  }
  return { ok, refused };
}
