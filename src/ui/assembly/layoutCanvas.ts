// Geometry of the layout canvas (docs/assembly/SKELETON.md, "Холст компоновки"): the outlines of the block instances at
// the poses of the layout solution, the frame of the view, the grab point of a drag. Tested by
// src/ui/assembly/__tests__/layoutCanvas.test.tsx.

import type { SketchBlockDef, SketchData } from '../../wasm/bendcore_modeling_api.mjs';
import type { LayoutPoseInfo } from '../../wasm/bendcore_assembly_api.mjs';

export interface Vec2 {
  x: number;
  y: number;
}

/** A number of a sketch field (an expression such as "20" or "1.5"); NaN when it is not a plain number. */
export function plainNumber(text: string | number | undefined): number {
  if (typeof text === 'number') return text;
  if (text === undefined || text.trim() === '') return NaN;
  return Number(text.replace(',', '.'));
}

export interface BlockOutline {
  instance: number;
  block: SketchBlockDef;
  pose: LayoutPoseInfo;
  scale: number;
  /** SVG path data in sketch coordinates (the view flips Y) */
  path: string;
  /** the points of the block in sketch coordinates */
  points: Vec2[];
}

/** Position of a point of the frame of a block instance in the frame of the sketch. */
export function toSketch(pose: LayoutPoseInfo, scale: number, local: Vec2): Vec2 {
  const a = (pose.angle * Math.PI) / 180;
  const c = Math.cos(a);
  const s = Math.sin(a);
  const x = local.x * scale;
  const y = local.y * scale;
  return { x: pose.x + c * x - s * y, y: pose.y + s * x + c * y };
}

/** The inverse: the point of the sketch in the frame of the block (unscaled). */
export function toLocal(pose: LayoutPoseInfo, scale: number, point: Vec2): Vec2 {
  const a = (pose.angle * Math.PI) / 180;
  const c = Math.cos(a);
  const s = Math.sin(a);
  const dx = point.x - pose.x;
  const dy = point.y - pose.y;
  return { x: (c * dx + s * dy) / scale, y: (-s * dx + c * dy) / scale };
}

const fmt = (v: number) => (Math.abs(v) < 1e-9 ? 0 : v).toFixed(4);

/** Outline of every instance of the sketch at the poses; instances that have no pose or a broken block are skipped. */
export function blockOutlines(sketch: SketchData | null, poses: readonly LayoutPoseInfo[]): BlockOutline[] {
  if (!sketch?.blocks) return [];
  const out: BlockOutline[] = [];
  for (const pose of poses) {
    const instance = sketch.geometry[pose.instance - 1];
    const block = sketch.blocks[pose.block];
    if (!instance || !block) continue;
    const scale = instance.scale === undefined ? 1 : plainNumber(instance.scale);
    if (!(scale > 0)) continue;
    const pts = block.points.map((p) => ({ x: plainNumber(p.x), y: plainNumber(p.y) }));
    const at = (k: number): Vec2 | null => {
      const p = pts[k];
      return p && Number.isFinite(p.x) && Number.isFinite(p.y) ? toSketch(pose, scale, p) : null;
    };
    let path = '';
    for (const g of block.geometry) {
      if (g.type === 'line') {
        const a = at(g.start);
        const b = at(g.end);
        if (a && b) path += `M${fmt(a.x)} ${fmt(a.y)}L${fmt(b.x)} ${fmt(b.y)}`;
      } else if (g.type === 'circle') {
        const c = at(g.center);
        const r = plainNumber(g.radius) * scale;
        if (c && r > 0) path += `M${fmt(c.x + r)} ${fmt(c.y)}A${fmt(r)} ${fmt(r)} 0 1 0 ${fmt(c.x - r)} ${fmt(c.y)}A${fmt(r)} ${fmt(r)} 0 1 0 ${fmt(c.x + r)} ${fmt(c.y)}`;
      } else if (g.type === 'arc') {
        const c = at(g.center);
        const a = at(g.start);
        const b = at(g.end);
        if (c && a && b) {
          const r = Math.hypot(a.x - c.x, a.y - c.y);
          // The sweep flag follows the direction of the arc in the sketch frame (Y up); the view flips Y itself.
          path += `M${fmt(a.x)} ${fmt(a.y)}A${fmt(r)} ${fmt(r)} 0 0 ${g.counterClockwise ? 1 : 0} ${fmt(b.x)} ${fmt(b.y)}`;
        }
      }
    }
    out.push({
      instance: pose.instance,
      block,
      pose,
      scale,
      path,
      points: pts.map((_, k) => at(k)).filter((p): p is Vec2 => p !== null),
    });
  }
  return out;
}

export interface ViewBox {
  x: number;
  y: number;
  width: number;
  height: number;
}

/** The view that shows the outlines with a margin; a minimal size when there is nothing to show. */
export function fitView(outlines: readonly BlockOutline[], margin = 0.35): ViewBox {
  const xs: number[] = [];
  const ys: number[] = [];
  for (const o of outlines)
    for (const p of o.points) {
      xs.push(p.x);
      ys.push(p.y);
    }
  if (xs.length === 0) return { x: -50, y: -50, width: 100, height: 100 };
  const lo = { x: Math.min(...xs), y: Math.min(...ys) };
  const hi = { x: Math.max(...xs), y: Math.max(...ys) };
  const size = Math.max(hi.x - lo.x, hi.y - lo.y, 20);
  const pad = size * margin;
  return { x: lo.x - pad, y: lo.y - pad, width: hi.x - lo.x + 2 * pad, height: hi.y - lo.y + 2 * pad };
}

/**
 * The block under the point of the sketch, by the distance to its points and curves taken as the polyline of its
 * points (the contour of a bar is a closed loop of lines): the nearest instance within `tolerance`, else null.
 */
export function pickInstance(outlines: readonly BlockOutline[], point: Vec2, tolerance: number): BlockOutline | null {
  let best: { o: BlockOutline; d: number } | null = null;
  for (const o of outlines) {
    const d = distanceToOutline(o, point);
    if (d <= tolerance && (!best || d < best.d)) best = { o, d };
  }
  return best ? best.o : null;
}

function distanceToOutline(o: BlockOutline, p: Vec2): number {
  let best = Infinity;
  const pts = o.block.points.map((q) => ({ x: plainNumber(q.x), y: plainNumber(q.y) }));
  const seg = (a: Vec2, b: Vec2) => {
    const dx = b.x - a.x;
    const dy = b.y - a.y;
    const len2 = dx * dx + dy * dy;
    const t = len2 === 0 ? 0 : Math.max(0, Math.min(1, ((p.x - a.x) * dx + (p.y - a.y) * dy) / len2));
    best = Math.min(best, Math.hypot(p.x - (a.x + t * dx), p.y - (a.y + t * dy)));
  };
  let any = false;
  for (const g of o.block.geometry) {
    if (g.type === 'line' && pts[g.start] && pts[g.end]) {
      seg(toSketch(o.pose, o.scale, pts[g.start]), toSketch(o.pose, o.scale, pts[g.end]));
      any = true;
    } else if (g.type === 'circle' && pts[g.center]) {
      const c = toSketch(o.pose, o.scale, pts[g.center]);
      best = Math.min(best, Math.abs(Math.hypot(p.x - c.x, p.y - c.y) - plainNumber(g.radius) * o.scale));
      any = true;
    }
  }
  if (!any) for (const q of o.points) best = Math.min(best, Math.hypot(p.x - q.x, p.y - q.y));
  // Inside the closed contour of the lines counts as on the block.
  if (best > 0 && insideContour(o, p)) return 0;
  return best;
}

function insideContour(o: BlockOutline, p: Vec2): boolean {
  const pts = o.block.points.map((q) => ({ x: plainNumber(q.x), y: plainNumber(q.y) }));
  let crossings = 0;
  let lines = 0;
  for (const g of o.block.geometry) {
    if (g.type !== 'line' || g.construction || !pts[g.start] || !pts[g.end]) continue;
    lines += 1;
    const a = toSketch(o.pose, o.scale, pts[g.start]);
    const b = toSketch(o.pose, o.scale, pts[g.end]);
    if (a.y > p.y !== b.y > p.y && p.x < ((b.x - a.x) * (p.y - a.y)) / (b.y - a.y) + a.x) crossings += 1;
  }
  return lines >= 3 && crossings % 2 === 1;
}
