// Small vector helpers of the assembly page (docs/ui/ASSEMBLY_UI.md): drag plane, fastener
// insertion direction, flattening of the occurrence tree and of the BOM.

import type { BomRow, OccurrenceInfo } from '../../wasm/bendcore_assembly_api.mjs';

export type V3 = [number, number, number];

export const dot = (a: V3, b: V3) => a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
export const sub = (a: V3, b: V3): V3 => [a[0] - b[0], a[1] - b[1], a[2] - b[2]];
export const add = (a: V3, b: V3): V3 => [a[0] + b[0], a[1] + b[1], a[2] + b[2]];
export const scale = (a: V3, s: number): V3 => [a[0] * s, a[1] * s, a[2] * s];

/** Intersection of the ray origin + t·dir (t ≥ 0) with a plane; null when parallel or behind. */
export function rayPlane(origin: V3, dir: V3, point: V3, normal: V3): V3 | null {
  const denom = dot(dir, normal);
  if (Math.abs(denom) < 1e-12) return null;
  const t = dot(sub(point, origin), normal) / denom;
  if (t < 0) return null;
  return add(origin, scale(dir, t));
}

/**
 * Fastener insertion direction (head → tip) for a hole axis seen along viewDir: the axis sign
 * that points away from the viewer, so the head sits on the visible side.
 */
export function insertionDirection(axis: V3, viewDir: V3): V3 {
  return dot(axis, viewDir) >= 0 ? axis : scale(axis, -1);
}

/** Occurrences depth first with their path and depth. */
export function flattenOccurrences(
  list: OccurrenceInfo[],
  prefix: number[] = [],
  depth = 0,
): { occurrence: OccurrenceInfo; path: number[]; depth: number }[] {
  const out: { occurrence: OccurrenceInfo; path: number[]; depth: number }[] = [];
  for (const o of list) {
    const path = [...prefix, o.id];
    out.push({ occurrence: o, path, depth });
    if (o.children) out.push(...flattenOccurrences(o.children, path, depth + 1));
  }
  return out;
}

/** BOM rows in table order (children after their assembly row). */
export function bomTableRows(rows: BomRow[]): BomRow[] {
  const out: BomRow[] = [];
  const walk = (list: BomRow[]) => {
    for (const r of list) {
      out.push(r);
      walk(r.children);
    }
  };
  walk(rows);
  return out;
}

/** Clamp of the exploded-view slider: 0 … number of steps. */
export function clampProgress(progress: number, steps: number): number {
  if (!Number.isFinite(progress)) return 0;
  return Math.min(Math.max(progress, 0), Math.max(steps, 0));
}

/** Quaternion [x, y, z, w] of the rotation R = Rz(c)·Ry(b)·Rx(a), angles in degrees (reference meshes). */
export function eulerToQuaternion(deg: V3): [number, number, number, number] {
  const [a, b, c] = deg.map((d) => (d * Math.PI) / 360);
  const [sa, ca, sb, cb, sc, cc] = [Math.sin(a), Math.cos(a), Math.sin(b), Math.cos(b), Math.sin(c), Math.cos(c)];
  return [
    sa * cb * cc - ca * sb * sc,
    ca * sb * cc + sa * cb * sc,
    ca * cb * sc - sa * sb * cc,
    ca * cb * cc + sa * sb * sc,
  ];
}

/** Angles [a, b, c] (degrees) with R = Rz(c)·Ry(b)·Rx(a) of a unit quaternion [x, y, z, w]. */
export function quaternionToEuler(q: readonly number[]): V3 {
  const [x, y, z, w] = q;
  const r00 = 1 - 2 * (y * y + z * z);
  const r10 = 2 * (x * y + z * w);
  const r20 = 2 * (x * z - y * w);
  const r21 = 2 * (y * z + x * w);
  const r22 = 1 - 2 * (x * x + y * y);
  const deg = (v: number) => {
    const d = (v * 180) / Math.PI;
    const r = Math.round(d * 1e9) / 1e9;
    return r === 0 ? 0 : r;
  };
  return [deg(Math.atan2(r21, r22)), deg(Math.asin(Math.max(-1, Math.min(1, -r20)))), deg(Math.atan2(r10, r00))];
}

/** A vector perpendicular to the axis with the given length (start point of a full circle). */
export function perpendicular(axis: V3, length: number): V3 {
  const n = Math.hypot(axis[0], axis[1], axis[2]);
  if (n === 0) return [length, 0, 0];
  const a: V3 = [axis[0] / n, axis[1] / n, axis[2] / n];
  const helper: V3 = Math.abs(a[0]) < 0.9 ? [1, 0, 0] : [0, 1, 0];
  const c: V3 = [a[1] * helper[2] - a[2] * helper[1], a[2] * helper[0] - a[0] * helper[2], a[0] * helper[1] - a[1] * helper[0]];
  const m = Math.hypot(c[0], c[1], c[2]);
  return [(c[0] / m) * length, (c[1] / m) * length, (c[2] / m) * length];
}

/** Segments of a pattern curve: a full circle with centre, axis and radius. */
export function circleCurve(center: V3, axis: V3, radius: number) {
  return { segments: [{ kind: 'arc' as const, center, axis, start: add(center, perpendicular(axis, radius)), sweep: 360 }] };
}

/** Rows of numbers: one row per line, values separated by commas, semicolons or spaces; empty lines are skipped. */
export function parseNumberRows(text: string): { numbers: number[]; text: string[] }[] {
  const rows: { numbers: number[]; text: string[] }[] = [];
  for (const line of text.split(/\r?\n/)) {
    const parts = line.split(/[;,\s]+/).filter(Boolean);
    if (!parts.length) continue;
    const numbers: number[] = [];
    const words: string[] = [];
    for (const part of parts) {
      const v = Number(part);
      if (Number.isFinite(v)) numbers.push(v);
      else words.push(part);
    }
    rows.push({ numbers, text: words });
  }
  return rows;
}

/** "x, y, z" (comma, semicolon or space separated) → vector; missing numbers are 0. */
export function parseVec3(text: string): V3 {
  const parts = text
    .split(/[;,\s]+/)
    .filter(Boolean)
    .map((s) => Number(s));
  const n = (i: number) => (Number.isFinite(parts[i]) ? parts[i] : 0);
  return [n(0), n(1), n(2)];
}

/** The multiple of `step` nearest to `value` (step <= 0: the value itself); mirrors snapToStep of the kernel. */
export function snapToStep(value: number, step: number): number {
  return step > 0 && Number.isFinite(step) ? Math.round(value / step) * step : value;
}
