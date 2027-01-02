// Pure helpers of the ribbon editing commands of the sketch editor (offset, mirror, linear and
// circular pattern; docs/ui/SKETCH_EDITOR.md, "Команды правки в ленте"). The kernel tools take
// ordered chains, an axis entity and a centre point; these functions prepare them from the
// selection, so the editor only wires them to the panel.

import type { SketchData, SketchGeometryDef, SketchTool } from '../../../wasm/bendcore_modeling_api.mjs';
import { addGeometry, addPoint, cloneSketch, originPoint } from './sketchModel';

/** Editing commands that are modes of the ribbon (a parameter block shows while the mode is on). */
export const EDIT_COMMANDS = ['offset', 'mirror', 'linear', 'circular'] as const;
export type SketchEditCommand = (typeof EDIT_COMMANDS)[number];

/** Curves with two distinct ends: they can be links of a chain. */
function ends(g: SketchGeometryDef | undefined): [number, number] | null {
  if (!g || g.start < 0 || g.end < 0) return null;
  return [g.start, g.end];
}

/**
 * Orders the entities as a chain by their shared points. The chain starts at an entity with a free
 * end (an open chain) or, when every end is shared (a closed contour), at the first entity of the list.
 * Returns null when the entities do not form one chain (a branch, a gap, a closed curve among several).
 */
export function orderChain(data: SketchData, ids: number[]): number[] | null {
  if (ids.length === 0) return null;
  if (ids.length === 1) return [...ids];
  const pts = new Map<number, [number, number]>();
  for (const id of ids) {
    const e = ends(data.geometry[id - 1]);
    if (!e) return null;
    pts.set(id, e);
  }
  const uses = new Map<number, number>();
  for (const [a, b] of pts.values()) {
    uses.set(a, (uses.get(a) ?? 0) + 1);
    uses.set(b, (uses.get(b) ?? 0) + 1);
  }
  for (const n of uses.values()) if (n > 2) return null;
  const startId = ids.find((id) => {
    const [a, b] = pts.get(id)!;
    return uses.get(a) === 1 || uses.get(b) === 1;
  });
  const first = startId ?? ids[0];
  const [fa, fb] = pts.get(first)!;
  // Walk away from the free end (an open chain) or from the end of the first entity (a closed one).
  let tail = startId === undefined ? fb : uses.get(fa) === 1 ? fb : fa;
  const out = [first];
  const left = new Set(ids.filter((id) => id !== first));
  while (left.size > 0) {
    let next = -1;
    for (const id of left) {
      const [a, b] = pts.get(id)!;
      if (a === tail || b === tail) {
        next = id;
        break;
      }
    }
    if (next < 0) return null;
    const [a, b] = pts.get(next)!;
    tail = a === tail ? b : a;
    out.push(next);
    left.delete(next);
  }
  return out;
}

/**
 * The chain of curves joined to the entity through points shared by exactly two curves (a junction of
 * three or more stops the walk). A closed curve (circle, ellipse) and a curve without ends are their own chain.
 */
export function chainFrom(data: SketchData, id: number): number[] {
  const g = data.geometry[id - 1];
  if (!ends(g)) return [id];
  const byPoint = new Map<number, number[]>();
  data.geometry.forEach((c, i) => {
    const e = ends(c);
    if (!e || c.type === 'text' || c.type === 'block-instance') return;
    for (const p of e) byPoint.set(p, [...(byPoint.get(p) ?? []), i + 1]);
  });
  const chain = [id];
  const seen = new Set(chain);
  const grow = (from: number, side: 'push' | 'unshift') => {
    let cur = from;
    let come = -1;
    for (;;) {
      const [a, b] = ends(data.geometry[cur - 1])!;
      const p = a === come ? b : b === come ? a : side === 'push' ? b : a;
      const joined = (byPoint.get(p) ?? []).filter((c) => c !== cur);
      if (joined.length !== 1 || seen.has(joined[0])) return;
      const nxt = joined[0];
      seen.add(nxt);
      if (side === 'push') chain.push(nxt);
      else chain.unshift(nxt);
      come = p;
      cur = nxt;
    }
  };
  grow(id, 'push');
  grow(id, 'unshift');
  return orderChain(data, chain) ?? [id];
}

/** Index of the point at the sketch origin; a fixed origin point is added when there is none. */
export function ensureOrigin(data: SketchData): { data: SketchData; index: number } {
  const found = originPoint(data);
  if (found >= 0) return { data, index: found };
  const out = cloneSketch(data);
  return { data: out, index: addPoint(out, 0, 0, true) };
}

/** Length of the helper axis line added to the sketch by {@link ensureAxisLine}, mm. */
export const AXIS_LINE_LENGTH = 10;

const fixedAt = (data: SketchData, p: number): { x: number; y: number } | null => {
  const pt = data.points[p];
  if (!pt || !pt.fixed) return null;
  const [x, y] = [Number(pt.x), Number(pt.y)];
  return Number.isFinite(x) && Number.isFinite(y) ? { x, y } : null;
};

/**
 * The line of the sketch axis X or Y as a mirror axis: a construction line between two fixed points
 * through the origin. An existing one is reused; otherwise it is added. Returns the entity id.
 */
export function ensureAxisLine(data: SketchData, axis: 'x' | 'y'): { data: SketchData; id: number } {
  const on = (a: { x: number; y: number }, b: { x: number; y: number }) =>
    axis === 'x' ? a.y === 0 && b.y === 0 && a.x !== b.x : a.x === 0 && b.x === 0 && a.y !== b.y;
  for (let i = 0; i < data.geometry.length; i++) {
    const g = data.geometry[i];
    if (g.type !== 'line' || !g.construction || g.start < 0 || g.end < 0) continue;
    const [a, b] = [fixedAt(data, g.start), fixedAt(data, g.end)];
    if (a && b && on(a, b)) return { data, id: i + 1 };
  }
  const out = cloneSketch(data);
  const o = ensureOrigin(out);
  const far = addPoint(o.data, axis === 'x' ? AXIS_LINE_LENGTH : 0, axis === 'x' ? 0 : AXIS_LINE_LENGTH, true);
  const id = addGeometry(o.data, { type: 'line', start: o.index, end: far, construction: true });
  return { data: o.data, id };
}

/** Offsets (in the plane of the sketch) of the copies of a grid: `n` steps `a` by `m` steps `b`, the original included. */
export function gridOffsets(a: [number, number], n: number, b: [number, number], m: number): [number, number][] {
  const out: [number, number][] = [];
  for (let j = 0; j < Math.max(1, m); j++) for (let i = 0; i < Math.max(1, n); i++) out.push([a[0] * i + b[0] * j, a[1] * i + b[1] * j]);
  return out;
}

/**
 * Angle between the neighbouring copies of a circular pattern. 'step': the angle itself. 'equal': the
 * angle is the whole span of the pattern: a full turn is shared by `count` copies, a smaller span by
 * `count - 1` gaps (the last copy lies at the end of the span).
 */
export function circularStep(count: number, angle: number, mode: 'step' | 'equal'): number {
  if (mode === 'step') return angle;
  const full = Math.abs(Math.abs(angle) - 360) < 1e-9;
  return full ? angle / count : angle / Math.max(1, count - 1);
}

/** Indices of the points inside the rectangle spanned by `a` and `b` (corners in any order, edges included). */
export function pointsInRect(points: readonly { x: number; y: number }[], a: { x: number; y: number }, b: { x: number; y: number }): number[] {
  const [x0, x1] = a.x <= b.x ? [a.x, b.x] : [b.x, a.x];
  const [y0, y1] = a.y <= b.y ? [a.y, b.y] : [b.y, a.y];
  const out: number[] = [];
  points.forEach((p, i) => {
    if (p.x >= x0 && p.x <= x1 && p.y >= y0 && p.y <= y1) out.push(i);
  });
  return out;
}

/** The selection after a marquee: the points inside are added to the current ones (`add`) or replace them. */
export function marqueeSelection(current: readonly number[], inside: readonly number[], add: boolean): number[] {
  return add ? [...current, ...inside.filter((i) => !current.includes(i))] : [...inside];
}

/** Points a split needs: a closed curve (circle, ellipse) is cut at two points, any other curve at one. */
export function splitPickCount(type: string | undefined): number {
  return type === 'circle' || type === 'ellipse' ? 2 : 1;
}

/** Curves the split tool cannot take (texts, blocks, derived curves, conics, splines through points, projections, closed splines). */
export function splittable(g: SketchGeometryDef | undefined): boolean {
  if (!g || g.projection >= 0) return false;
  const type: string = g.type;
  return !['text', 'block-instance', 'derived', 'conic', 'parabola', 'interpolated-spline', 'point'].includes(type);
}

/** The kernel tool of a split, or the message key of the reason it cannot be built. */
export function buildSplitTool(
  data: SketchData,
  entity: number,
  picks: [number, number][],
  dimension: boolean,
): { tool: SketchTool } | { error: string } {
  const g = data.geometry[entity - 1];
  if (!splittable(g)) return { error: 'sketch.split.err.kind' };
  if (picks.length !== splitPickCount(g.type)) return { error: 'sketch.split.err.picks' };
  if (picks.length === 2 && Math.hypot(picks[0][0] - picks[1][0], picks[0][1] - picks[1][1]) < 1e-9) return { error: 'sketch.split.err.same' };
  return { tool: { name: 'split', entity, picks, ...(dimension ? { dimension: true } : {}) } };
}
