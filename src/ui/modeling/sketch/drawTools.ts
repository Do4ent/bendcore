// Drawing tools of the sketch editor (docs/ui/SKETCH_EDITOR.md, "Инструменты рисования"): each
// tool turns a sequence of snapped picks into additions to the SketchData — points at their
// initial positions, curve definitions and the automatic constraints (coincidence through the
// snap, horizontal/vertical, tangency of the tangent arc). The curves themselves are computed
// by the kernel when the data is solved; nothing here is drawn.

import type { SketchData, SketchTool } from '../../../wasm/bendcore_modeling_api.mjs';
import { addConstraint, addGeometry, addPoint, cloneSketch, originPoint } from './sketchModel';
import type { Snap } from './snap';
import { translate } from '../../app/i18n';
import type { MessageKey } from '../../app/i18n';

export type DrawTool =
  | 'line'
  | 'centerline'
  | 'rectangle'
  | 'rectangle-center'
  | 'rectangle-3'
  | 'rectangle-3-center'
  | 'parallelogram'
  | 'slot'
  | 'slot-ends'
  | 'slot-arc-3'
  | 'slot-arc'
  | 'circle'
  | 'circle-3'
  | 'arc'
  | 'arc-3'
  | 'arc-tangent'
  | 'ellipse'
  | 'elliptical-arc'
  | 'spline'
  | 'spline-fit'
  | 'conic'
  | 'parabola'
  | 'polygon'
  | 'point'
  | 'text';

/** Tools drawn by the kernel (editSketch) from their picks: the regular polygon. */
export type KernelDrawTool = 'polygon';
export type ShapeTool = Exclude<DrawTool, KernelDrawTool>;

/** Tools that take any number of picks (>= 2) and end with Enter or a double click. */
export const VARIABLE_PICKS: DrawTool[] = ['spline', 'spline-fit'];

/** Drawing tools in toolbar order; captions are messages sketch.tool.<tool>. */
export const DRAW_TOOLS: DrawTool[] = [
  'line',
  'centerline',
  'rectangle',
  'rectangle-center',
  'rectangle-3',
  'rectangle-3-center',
  'parallelogram',
  'slot',
  'slot-ends',
  'slot-arc-3',
  'slot-arc',
  'circle',
  'circle-3',
  'arc',
  'arc-3',
  'arc-tangent',
  'ellipse',
  'elliptical-arc',
  'spline',
  'spline-fit',
  'conic',
  'parabola',
  'polygon',
  'point',
  'text',
];

/** Picks a tool needs; the spline takes any number >= 2 and is finished explicitly. */
export const PICK_COUNT: Record<DrawTool, number> = {
  line: 2,
  centerline: 2,
  rectangle: 2,
  'rectangle-center': 2,
  'rectangle-3': 3,
  'rectangle-3-center': 3,
  parallelogram: 3,
  slot: 3,
  'slot-ends': 3,
  'slot-arc-3': 4,
  'slot-arc': 4,
  circle: 2,
  'circle-3': 3,
  arc: 3,
  'arc-3': 3,
  'arc-tangent': 2,
  ellipse: 3,
  'elliptical-arc': 5,
  spline: Infinity,
  'spline-fit': Infinity,
  conic: 3,
  parabola: 3,
  polygon: 2,
  point: 1,
  text: 1,
};

/** Prompt (message key) for pick number `n` (0-based); the last one repeats. */
export const PICK_HINTS: Record<DrawTool, MessageKey[]> = {
  line: ['sketch.pick.lineStart', 'sketch.pick.lineEnd'],
  centerline: ['sketch.pick.lineStart', 'sketch.pick.lineEnd'],
  rectangle: ['sketch.pick.firstCorner', 'sketch.pick.oppositeCorner'],
  'rectangle-center': ['sketch.pick.center', 'sketch.pick.corner'],
  'rectangle-3': ['sketch.pick.sideStart', 'sketch.pick.sideEnd', 'sketch.pick.sideWidth'],
  'rectangle-3-center': ['sketch.pick.center', 'sketch.pick.sideMiddle', 'sketch.pick.sideWidth'],
  parallelogram: ['sketch.pick.firstCorner', 'sketch.pick.sideEnd', 'sketch.pick.parallelogramThird'],
  slot: ['sketch.pick.slotCenter1', 'sketch.pick.slotCenter2', 'sketch.pick.slotWidth'],
  'slot-ends': ['sketch.pick.slotEnd1', 'sketch.pick.slotEnd2', 'sketch.pick.slotWidth'],
  'slot-arc-3': ['sketch.pick.arcStart', 'sketch.pick.arcEnd', 'sketch.pick.onArc', 'sketch.pick.slotWidth'],
  'slot-arc': ['sketch.pick.center', 'sketch.pick.arcStart', 'sketch.pick.arcEnd', 'sketch.pick.slotWidth'],
  circle: ['sketch.pick.center', 'sketch.pick.onCircle'],
  'circle-3': ['sketch.pick.first', 'sketch.pick.second', 'sketch.pick.third'],
  arc: ['sketch.pick.center', 'sketch.pick.arcStart', 'sketch.pick.arcEnd'],
  'arc-3': ['sketch.pick.arcStart', 'sketch.pick.arcEnd', 'sketch.pick.onArc'],
  'arc-tangent': ['sketch.pick.tangentFrom', 'sketch.pick.tangentEnd'],
  ellipse: ['sketch.pick.center', 'sketch.pick.majorAxis', 'sketch.pick.onEllipse'],
  'elliptical-arc': ['sketch.pick.center', 'sketch.pick.majorAxis', 'sketch.pick.onEllipse', 'sketch.pick.arcStart', 'sketch.pick.arcEnd'],
  spline: ['sketch.pick.pole', 'sketch.pick.nextPole'],
  'spline-fit': ['sketch.pick.through', 'sketch.pick.nextThrough'],
  conic: ['sketch.pick.arcStart', 'sketch.pick.arcEnd', 'sketch.pick.conicControl'],
  parabola: ['sketch.pick.arcStart', 'sketch.pick.arcEnd', 'sketch.pick.conicControl'],
  polygon: ['sketch.pick.center', 'sketch.pick.polygonRim'],
  point: ['sketch.pick.point'],
  text: ['sketch.pick.textAnchor'],
};

/** Fields of a text of the sketch (docs/modeling/TEXT_WRAP.md); numbers are expressions. */
export interface TextOptions {
  text: string;
  font?: string;
  height: string;
  slant?: string;
  spacing?: string;
  angle?: string;
  alignH?: 'left' | 'center' | 'right';
  alignV?: 'bottom' | 'middle' | 'top';
}

export interface DrawOptions {
  construction?: boolean;
  /** Text tool: the string and its layout. */
  text?: TextOptions;
  /** Conic: weight parameter rho of the middle pole, 0 < rho < 1 (default 0.4: an ellipse arc). */
  rho?: number;
  /** Angle (degrees) within which a drawn line gets a horizontal / vertical constraint. */
  axisAngle?: number;
  /** Slots: the full width typed by the user; it replaces the width taken from the last pick. */
  slotWidth?: number;
}

export interface DrawResult {
  data: SketchData;
  /** entity ids created */
  created: number[];
  /** the line tool continues its chain from this pick */
  next?: Snap;
}

/** A shape that cannot be drawn from the picks: `key` is the message for the user. */
export class DrawError extends Error {
  constructor(
    readonly key: MessageKey,
    readonly params: Record<string, string | number> = {},
  ) {
    super(translate('ru', key, params));
  }
}

type V = { x: number; y: number };
const sub = (a: V, b: V): V => ({ x: a.x - b.x, y: a.y - b.y });
const len = (a: V) => Math.hypot(a.x, a.y);
const cross = (a: V, b: V) => a.x * b.y - a.y * b.x;
const TWO_PI = 2 * Math.PI;
const norm = (a: number) => ((a % TWO_PI) + TWO_PI) % TWO_PI;

/** Centre of the circle through three points; null when they are collinear. */
export function circumcenter(a: V, b: V, c: V): V | null {
  const d = 2 * (a.x * (b.y - c.y) + b.x * (c.y - a.y) + c.x * (a.y - b.y));
  const scale = Math.max(len(sub(b, a)), len(sub(c, a)), len(sub(c, b)));
  if (Math.abs(d) <= 1e-9 * scale * scale) return null;
  const a2 = a.x * a.x + a.y * a.y;
  const b2 = b.x * b.x + b.y * b.y;
  const c2 = c.x * c.x + c.y * c.y;
  return {
    x: (a2 * (b.y - c.y) + b2 * (c.y - a.y) + c2 * (a.y - b.y)) / d,
    y: (a2 * (c.x - b.x) + b2 * (a.x - c.x) + c2 * (b.x - a.x)) / d,
  };
}

/** True when going counter-clockwise from `start` around `center` meets `mid` before `end`. */
export function isCounterClockwise(center: V, start: V, mid: V, end: V): boolean {
  const a0 = Math.atan2(start.y - center.y, start.x - center.x);
  const am = norm(Math.atan2(mid.y - center.y, mid.x - center.x) - a0);
  const ae = norm(Math.atan2(end.y - center.y, end.x - center.x) - a0);
  return am < ae;
}

/**
 * Arc that leaves `start` along the unit direction `dir` and ends at `end`: its centre lies on
 * the normal at `start`, equidistant from both points. Null when `end` is on the tangent line.
 */
export function tangentArc(start: V, dir: V, end: V): { center: V; counterClockwise: boolean } | null {
  const n = { x: -dir.y, y: dir.x };
  const e = sub(end, start);
  const dot = n.x * e.x + n.y * e.y;
  if (Math.abs(dot) <= 1e-9 * len(e)) return null;
  const t = (e.x * e.x + e.y * e.y) / (2 * dot);
  return { center: { x: start.x + n.x * t, y: start.y + n.y * t }, counterClockwise: t > 0 };
}

/**
 * Ellipse from its centre, an end of one axis and a point on it: the longer semi-axis becomes the
 * major one. Returns the focus (direction of the major axis) and the semi-axes.
 */
export function ellipseFrom(center: V, axisEnd: V, onCurve: V): { focus: V; major: number; minor: number } | null {
  const u0 = sub(axisEnd, center);
  const a0 = len(u0);
  if (a0 <= 0) return null;
  const u = { x: u0.x / a0, y: u0.y / a0 };
  const r = sub(onCurve, center);
  const along = r.x * u.x + r.y * u.y;
  const across = Math.abs(cross(u, r));
  // (along / a0)^2 + (across / b)^2 = 1
  const k = 1 - (along * along) / (a0 * a0);
  if (k <= 1e-12 || across <= 0) return null;
  const b0 = across / Math.sqrt(k);
  let major = a0;
  let minor = b0;
  let dir = u;
  if (b0 > a0) {
    major = b0;
    minor = a0;
    dir = { x: -u.y, y: u.x };
  }
  if (major - minor <= 1e-6 * major) return null;
  const f = Math.sqrt(major * major - minor * minor);
  return { focus: { x: center.x + dir.x * f, y: center.y + dir.y * f }, major, minor };
}

/** Clamped uniform knots of a B-spline with `poles` poles: degree min(3, poles - 1). */
export function clampedKnots(poles: number): { degree: number; knots: number[]; multiplicities: number[] } {
  const degree = Math.min(3, poles - 1);
  const spans = poles - degree;
  const knots = Array.from({ length: spans + 1 }, (_, i) => i);
  const multiplicities = knots.map((_, i) => (i === 0 || i === spans ? degree + 1 : 1));
  return { degree, knots, multiplicities };
}

/**
 * Sketch point for a pick: an existing point when the snap hit one, the origin (fixed point at
 * (0, 0), created once), otherwise a new point. Snaps to a midpoint, a curve or an intersection
 * give the new point its constraint.
 */
export function pointForSnap(data: SketchData, snap: Snap): number {
  if (snap.point !== undefined && snap.point < data.points.length) return snap.point;
  if (snap.kind === 'origin') {
    const existing = originPoint(data);
    return existing >= 0 ? existing : addPoint(data, 0, 0, true);
  }
  const p = addPoint(data, snap.x, snap.y);
  if (snap.kind === 'midpoint' && snap.entity) addConstraint(data, 'midpoint', p, snap.entity);
  if (snap.kind === 'on-curve' && snap.entity && data.geometry[snap.entity - 1]?.type !== 'bspline') {
    addConstraint(data, 'point-on', p, snap.entity);
  }
  if (snap.kind === 'intersection' && snap.entities) {
    for (const e of snap.entities) {
      if (data.geometry[e - 1]?.type !== 'bspline') addConstraint(data, 'point-on', p, e);
    }
  }
  return p;
}


/** Perpendicular distance from q to the line through a and b (the line must not be degenerate). */
export function lineDistance(a: V, b: V, q: V): number {
  const d = sub(b, a);
  return Math.abs(cross(d, sub(q, a))) / len(d);
}

/** Corners of the rectangle with the side a-b and the width given by c (signed: c's side of a-b). Null when degenerate. */
export function rectangleThrough(a: V, b: V, c: V): V[] | null {
  const l = len(sub(b, a));
  if (l <= 1e-9) return null;
  const n = { x: -(b.y - a.y) / l, y: (b.x - a.x) / l };
  const w = (c.x - a.x) * n.x + (c.y - a.y) * n.y;
  if (Math.abs(w) <= 1e-9) return null;
  return [a, b, { x: b.x + n.x * w, y: b.y + n.y * w }, { x: a.x + n.x * w, y: a.y + n.y * w }];
}

/**
 * Corners of the rectangle about `center`: `mid` is the middle of one side (it gives the direction
 * and the half length), `q` fixes the half width (its distance from the axis centre-mid). Null when degenerate.
 */
export function rectangleAbout(center: V, mid: V, q: V): V[] | null {
  const a = len(sub(mid, center));
  if (a <= 1e-9) return null;
  const u = { x: (mid.x - center.x) / a, y: (mid.y - center.y) / a };
  const n = { x: -u.y, y: u.x };
  const b = Math.abs((q.x - center.x) * n.x + (q.y - center.y) * n.y);
  if (b <= 1e-9) return null;
  const at = (s: number, t: number): V => ({ x: center.x + u.x * a * s + n.x * b * t, y: center.y + u.y * a * s + n.y * b * t });
  return [at(-1, -1), at(1, -1), at(1, 1), at(-1, 1)];
}

/** The four end points of the sides of a straight slot (centres c1, c2, radius r): a1, b1 at c1 and a2, b2 at c2, a on the left of c1 -> c2. */
export function straightSlotPoints(c1: V, c2: V, r: number): { a1: V; b1: V; a2: V; b2: V } {
  const l = len(sub(c2, c1));
  const n = { x: (-(c2.y - c1.y) / l) * r, y: ((c2.x - c1.x) / l) * r };
  return {
    a1: { x: c1.x + n.x, y: c1.y + n.y },
    b1: { x: c1.x - n.x, y: c1.y - n.y },
    a2: { x: c2.x + n.x, y: c2.y + n.y },
    b2: { x: c2.x - n.x, y: c2.y - n.y },
  };
}

/**
 * Points of a slot along the arc of the centre `c` from `s` to `e` (counter-clockwise or not) with the
 * cap radius r: the cap centres s and e stay, `sOut/sIn/eOut/eIn` lie on the outer and inner arcs
 * (radii R + r and R - r, R = |s - c|). Null when the inner radius is not positive.
 */
export function arcSlotPoints(c: V, s: V, e: V, r: number): { sOut: V; sIn: V; eOut: V; eIn: V; radius: number } | null {
  const R = len(sub(s, c));
  if (R - r <= 1e-9) return null;
  const at = (p: V, k: number): V => {
    const d = sub(p, c);
    const l = len(d) || 1;
    return { x: p.x + (d.x / l) * k, y: p.y + (d.y / l) * k };
  };
  return { sOut: at(s, r), sIn: at(s, -r), eOut: at(e, r), eIn: at(e, -r), radius: R };
}

const free = (p: V): Snap => ({ x: p.x, y: p.y, kind: 'free' });


/**
 * Horizontal / vertical constraint of the side p -> q drawn between the picks a and b: only when at
 * least one end is a new point and the side lies within `angle` degrees (default 2) of an axis.
 */
function axisConstraint(data: SketchData, a: V & { kind?: string; point?: number }, b: V & { kind?: string; point?: number }, p: number, q: number, angle = 2, reusedBoth = a.point !== undefined && b.point !== undefined): void {
  if (reusedBoth) return;
  const limit = Math.tan((angle * Math.PI) / 180);
  const dx = Math.abs(b.x - a.x);
  const dy = Math.abs(b.y - a.y);
  if (b.kind === 'horizontal' || dy <= limit * dx) addConstraint(data, 'horizontal', p, q);
  else if (b.kind === 'vertical' || dx <= limit * dy) addConstraint(data, 'vertical', p, q);
}

/** Point-on constraint for a rim pick that hit an existing point. */
function rimConstraint(data: SketchData, snap: Snap, entity: number): void {
  if (snap.point !== undefined || snap.kind === 'origin') addConstraint(data, 'point-on', pointForSnap(data, snap), entity);
}

/** End of a line or arc at point p: the entity and its unit travel direction at p (leaving it). */
export function endDirection(data: SketchData, p: number, positions: V[]): { entity: number; dir: V } | null {
  for (let i = data.geometry.length - 1; i >= 0; --i) {
    const g = data.geometry[i];
    if (g.start !== p && g.end !== p) continue;
    const at = positions[p];
    if (g.type === 'line') {
      const other = positions[g.start === p ? g.end : g.start];
      const d = sub(at, other);
      const l = len(d);
      if (l > 0) return { entity: i + 1, dir: { x: d.x / l, y: d.y / l } };
    }
    if (g.type === 'arc') {
      const r = sub(at, positions[g.center]);
      const l = len(r);
      if (l <= 0) continue;
      // Travel direction of the arc at its end; leaving through the start reverses it.
      const forward = g.counterClockwise ? { x: -r.y / l, y: r.x / l } : { x: r.y / l, y: -r.x / l };
      return { entity: i + 1, dir: g.end === p ? forward : { x: -forward.x, y: -forward.y } };
    }
  }
  return null;
}

/**
 * Adds the shape of `tool` defined by `picks` to a copy of `data`. `positions` are the solved
 * positions of the existing points (for the tangent arc). Throws DrawError when the picks do not
 * define the shape (coincident or collinear points).
 */
export function drawShape(
  data0: SketchData,
  tool: ShapeTool,
  picks: Snap[],
  positions: V[],
  options: DrawOptions = {},
): DrawResult {
  const data = cloneSketch(data0);
  const construction = options.construction ?? false;
  const created: number[] = [];
  const geo = (def: Parameters<typeof addGeometry>[1]) => {
    const id = addGeometry(data, { ...def, construction });
    created.push(id);
    return id;
  };
  const distinct = (a: V, b: V, what: MessageKey) => {
    if (len(sub(a, b)) <= 1e-9) throw new DrawError(what);
  };

  switch (tool) {
    case 'point': {
      const before = data.points.length;
      pointForSnap(data, picks[0]);
      if (data.points.length === before) throw new DrawError('sketch.err.pointExists');
      return { data, created };
    }
    case 'text': {
      const o = options.text;
      if (!o || o.text.trim() === '') throw new DrawError('sketch.err.textEmpty');
      const anchor = pointForSnap(data, picks[0]);
      geo({
        type: 'text',
        center: anchor,
        text: o.text,
        font: o.font ?? '',
        height: o.height,
        slant: o.slant ?? '0',
        spacing: o.spacing ?? '1',
        angle: o.angle ?? '0',
        alignH: o.alignH ?? 'left',
        alignV: o.alignV ?? 'bottom',
      });
      return { data, created };
    }
    case 'line': {
      const [a, b] = picks;
      distinct(a, b, 'sketch.err.sameLine');
      const reusedBoth = a.point !== undefined && b.point !== undefined;
      const pa = pointForSnap(data, a);
      const pb = pointForSnap(data, b);
      if (pa === pb) throw new DrawError('sketch.err.sameLine');
      geo({ type: 'line', start: pa, end: pb });
      if (!reusedBoth) {
        const limit = Math.tan(((options.axisAngle ?? 2) * Math.PI) / 180);
        const dx = Math.abs(b.x - a.x);
        const dy = Math.abs(b.y - a.y);
        if (b.kind === 'horizontal' || dy <= limit * dx) addConstraint(data, 'horizontal', pa, pb);
        else if (b.kind === 'vertical' || dx <= limit * dy) addConstraint(data, 'vertical', pa, pb);
      }
      return { data, created, next: { x: b.x, y: b.y, kind: 'endpoint', point: pb } };
    }
    case 'centerline': {
      const [a, b] = picks;
      distinct(a, b, 'sketch.err.sameLine');
      const pa = pointForSnap(data, a);
      const pb = pointForSnap(data, b);
      if (pa === pb) throw new DrawError('sketch.err.sameLine');
      // The centre line is always a construction line, as the axis of a mirror or a pattern.
      created.push(addGeometry(data, { type: 'line', start: pa, end: pb, construction: true }));
      return { data, created, next: { x: b.x, y: b.y, kind: 'endpoint', point: pb } };
    }
    case 'rectangle-3':
    case 'rectangle-3-center': {
      const centered = tool === 'rectangle-3-center';
      const corners = centered ? rectangleAbout(picks[0], picks[1], picks[2]) : rectangleThrough(picks[0], picks[1], picks[2]);
      if (!corners) throw new DrawError('sketch.err.rectangle');
      const reuse = centered ? [] : [0, 1];
      const p = corners.map((q, i) => (reuse.includes(i) ? pointForSnap(data, picks[i]) : addPoint(data, q.x, q.y)));
      const l = p.map((start, i) => geo({ type: 'line', start, end: p[(i + 1) % 4] }));
      addConstraint(data, 'perpendicular', l[0], l[1]);
      addConstraint(data, 'perpendicular', l[1], l[2]);
      addConstraint(data, 'perpendicular', l[2], l[3]);
      if (centered) addConstraint(data, 'symmetric-point', p[0], p[2], pointForSnap(data, picks[0]));
      else axisConstraint(data, picks[0], picks[1], p[0], p[1], options.axisAngle);
      return { data, created };
    }
    case 'parallelogram': {
      const [a, b, c] = picks;
      distinct(a, b, 'sketch.err.parallelogram');
      if (Math.abs(cross(sub(b, a), sub(c, b))) <= 1e-9 * Math.max(1, len(sub(b, a)) * len(sub(c, b)))) throw new DrawError('sketch.err.parallelogram');
      const p0 = pointForSnap(data, a);
      const p1 = pointForSnap(data, b);
      const p2 = pointForSnap(data, c);
      const p3 = addPoint(data, a.x + c.x - b.x, a.y + c.y - b.y);
      const l = [p0, p1, p2, p3].map((start, i) => geo({ type: 'line', start, end: [p1, p2, p3, p0][i] }));
      addConstraint(data, 'parallel', l[0], l[2]);
      addConstraint(data, 'parallel', l[1], l[3]);
      axisConstraint(data, a, b, p0, p1, options.axisAngle);
      return { data, created };
    }
    case 'slot':
    case 'slot-ends': {
      const [a, b, w] = picks;
      distinct(a, b, 'sketch.err.slot');
      const r = options.slotWidth !== undefined ? options.slotWidth / 2 : lineDistance(a, b, w);
      if (!(r > 1e-9)) throw new DrawError('sketch.err.slotWidth');
      let c1: V = a;
      let c2: V = b;
      if (tool === 'slot-ends') {
        // The picks are the extreme points of the slot: the centres are one radius inside.
        const l = len(sub(b, a));
        if (l <= 2 * r + 1e-9) throw new DrawError('sketch.err.slotShort');
        const u = { x: (b.x - a.x) / l, y: (b.y - a.y) / l };
        c1 = { x: a.x + u.x * r, y: a.y + u.y * r };
        c2 = { x: b.x - u.x * r, y: b.y - u.y * r };
      }
      const centred = tool === 'slot';
      const p1 = centred ? pointForSnap(data, a) : addPoint(data, c1.x, c1.y);
      const p2 = centred ? pointForSnap(data, b) : addPoint(data, c2.x, c2.y);
      if (p1 === p2) throw new DrawError('sketch.err.slot');
      const q = straightSlotPoints(c1, c2, r);
      const [a1, b1, a2, b2] = [q.a1, q.b1, q.a2, q.b2].map((v) => addPoint(data, v.x, v.y));
      const top = geo({ type: 'line', start: a1, end: a2 });
      const bottom = geo({ type: 'line', start: b1, end: b2 });
      const cap1 = geo({ type: 'arc', center: p1, start: a1, end: b1, counterClockwise: true });
      const cap2 = geo({ type: 'arc', center: p2, start: a2, end: b2, counterClockwise: false });
      addConstraint(data, 'tangent', top, cap1);
      addConstraint(data, 'tangent', top, cap2);
      addConstraint(data, 'tangent', bottom, cap1);
      addConstraint(data, 'tangent', bottom, cap2);
      addConstraint(data, 'equal', cap1, cap2);
      axisConstraint(data, c1, c2, p1, p2, options.axisAngle, centred ? a.point !== undefined && b.point !== undefined : false);
      return { data, created };
    }
    case 'slot-arc-3':
    case 'slot-arc': {
      let c: V;
      let s: V;
      let e: V;
      let ccw: boolean;
      let width: V;
      if (tool === 'slot-arc') {
        [c, s, e, width] = picks;
        distinct(c, s, 'sketch.err.sameArc');
        distinct(c, e, 'sketch.err.sameArc');
        ccw = cross(sub(s, c), sub(e, c)) >= 0;
      } else {
        [s, e, , width] = picks;
        const mid = picks[2];
        const cc = circumcenter(s, mid, e);
        if (!cc) throw new DrawError('sketch.err.arcCollinear');
        c = cc;
        ccw = isCounterClockwise(c, s, mid, e);
      }
      const R = len(sub(s, c));
      // The end of the centre arc is put on its circle; the width is the distance of the last pick from that circle.
      const de = sub(e, c);
      const eOn = { x: c.x + (de.x / len(de)) * R, y: c.y + (de.y / len(de)) * R };
      distinct(s, eOn, 'sketch.err.sameArc');
      const r = options.slotWidth !== undefined ? options.slotWidth / 2 : Math.abs(len(sub(width, c)) - R);
      if (!(r > 1e-9)) throw new DrawError('sketch.err.slotWidth');
      const q = arcSlotPoints(c, s, eOn, r);
      if (!q) throw new DrawError('sketch.err.slotWidth');
      const pc = tool === 'slot-arc' ? pointForSnap(data, picks[0]) : addPoint(data, c.x, c.y);
      const ps = pointForSnap(data, tool === 'slot-arc' ? picks[1] : picks[0]);
      const pe = addPoint(data, eOn.x, eOn.y);
      const [sOut, sIn, eOut, eIn] = [q.sOut, q.sIn, q.eOut, q.eIn].map((v) => addPoint(data, v.x, v.y));
      const outer = geo({ type: 'arc', center: pc, start: sOut, end: eOut, counterClockwise: ccw });
      const inner = geo({ type: 'arc', center: pc, start: sIn, end: eIn, counterClockwise: ccw });
      const capS = geo({ type: 'arc', center: ps, start: sIn, end: sOut, counterClockwise: ccw });
      const capE = geo({ type: 'arc', center: pe, start: eOut, end: eIn, counterClockwise: ccw });
      addConstraint(data, 'tangent', outer, capS);
      addConstraint(data, 'tangent', outer, capE);
      addConstraint(data, 'tangent', inner, capS);
      addConstraint(data, 'tangent', inner, capE);
      // No equal-radius constraint of the caps: the concentric arcs and the four tangencies already make them equal (it would be redundant).
      return { data, created };
    }
    case 'rectangle':
    case 'rectangle-center': {
      const centered = tool === 'rectangle-center';
      const c = picks[1];
      const a: Snap = centered ? free({ x: 2 * picks[0].x - c.x, y: 2 * picks[0].y - c.y }) : picks[0];
      if (Math.abs(c.x - a.x) <= 1e-9 || Math.abs(c.y - a.y) <= 1e-9) throw new DrawError('sketch.err.rectangle');
      const p0 = pointForSnap(data, a);
      const p1 = addPoint(data, c.x, a.y);
      const p2 = pointForSnap(data, c);
      const p3 = addPoint(data, a.x, c.y);
      geo({ type: 'line', start: p0, end: p1 });
      geo({ type: 'line', start: p1, end: p2 });
      geo({ type: 'line', start: p2, end: p3 });
      geo({ type: 'line', start: p3, end: p0 });
      addConstraint(data, 'horizontal', p0, p1);
      addConstraint(data, 'vertical', p1, p2);
      addConstraint(data, 'horizontal', p2, p3);
      addConstraint(data, 'vertical', p3, p0);
      if (centered) addConstraint(data, 'symmetric-point', p0, p2, pointForSnap(data, picks[0]));
      return { data, created };
    }
    case 'circle': {
      const [c, rim] = picks;
      distinct(c, rim, 'sketch.err.sameCircle');
      const pc = pointForSnap(data, c);
      const id = geo({ type: 'circle', center: pc, radius: String(len(sub(rim, c))) });
      rimConstraint(data, rim, id);
      return { data, created };
    }
    case 'circle-3': {
      const center = circumcenter(picks[0], picks[1], picks[2]);
      if (!center) throw new DrawError('sketch.err.circleCollinear');
      const pc = addPoint(data, center.x, center.y);
      const id = geo({ type: 'circle', center: pc, radius: String(len(sub(picks[0], center))) });
      for (const p of picks) rimConstraint(data, p, id);
      return { data, created };
    }
    case 'arc': {
      const [c, s, e0] = picks;
      distinct(c, s, 'sketch.err.sameArc');
      distinct(c, e0, 'sketch.err.sameArc');
      const r = len(sub(s, c));
      const d = sub(e0, c);
      const onCircle = { x: c.x + (d.x / len(d)) * r, y: c.y + (d.y / len(d)) * r };
      distinct(s, onCircle, 'sketch.err.sameArc');
      const pc = pointForSnap(data, c);
      const ps = pointForSnap(data, s);
      // The end is put on the circle; a snapped end keeps its snap (the solver moves the arc).
      const pe = pointForSnap(data, e0.kind === 'free' || e0.kind === 'grid' ? free(onCircle) : e0);
      geo({ type: 'arc', center: pc, start: ps, end: pe, counterClockwise: cross(sub(s, c), d) >= 0 });
      return { data, created };
    }
    case 'arc-3': {
      const [s, e, mid] = picks;
      const center = circumcenter(s, mid, e);
      if (!center) throw new DrawError('sketch.err.arcCollinear');
      const ps = pointForSnap(data, s);
      const pe = pointForSnap(data, e);
      const pc = addPoint(data, center.x, center.y);
      const id = geo({ type: 'arc', center: pc, start: ps, end: pe, counterClockwise: isCounterClockwise(center, s, mid, e) });
      rimConstraint(data, mid, id);
      return { data, created };
    }
    case 'arc-tangent': {
      const [s, e] = picks;
      if (s.point === undefined) throw new DrawError('sketch.err.tangentStart');
      const from = endDirection(data, s.point, positions);
      if (!from) throw new DrawError('sketch.err.tangentStart');
      const start = positions[s.point];
      distinct(start, e, 'sketch.err.sameArc');
      const arc = tangentArc(start, from.dir, e);
      if (!arc) throw new DrawError('sketch.err.tangentEnd');
      const pe = pointForSnap(data, e);
      const pc = addPoint(data, arc.center.x, arc.center.y);
      const id = geo({ type: 'arc', center: pc, start: s.point, end: pe, counterClockwise: arc.counterClockwise });
      addConstraint(data, 'tangent', from.entity, id);
      return { data, created };
    }
    case 'ellipse': {
      const el = ellipseFrom(picks[0], picks[1], picks[2]);
      if (!el) throw new DrawError('sketch.err.ellipse');
      const pc = pointForSnap(data, picks[0]);
      const pf = addPoint(data, el.focus.x, el.focus.y);
      geo({ type: 'ellipse', center: pc, focus: pf, radius: String(el.minor) });
      return { data, created };
    }
    case 'elliptical-arc': {
      const el = ellipseFrom(picks[0], picks[1], picks[2]);
      if (!el) throw new DrawError('sketch.err.ellipse');
      const [s, e] = [picks[3], picks[4]].map((q) => onEllipse(picks[0], el, q));
      distinct(s, e, 'sketch.err.sameArc');
      const pc = pointForSnap(data, picks[0]);
      const pf = addPoint(data, el.focus.x, el.focus.y);
      const ps = addPoint(data, s.x, s.y);
      const pe = addPoint(data, e.x, e.y);
      geo({ type: 'elliptical-arc', center: pc, focus: pf, radius: String(el.minor), start: ps, end: pe, counterClockwise: true });
      return { data, created };
    }
    case 'spline-fit': {
      if (picks.length < 2) throw new DrawError('sketch.err.splinePoles');
      for (let i = 1; i < picks.length; ++i) distinct(picks[i - 1], picks[i], 'sketch.err.sameSpline');
      const through = picks.map((p) => pointForSnap(data, p));
      if (new Set(through).size !== through.length) throw new DrawError('sketch.err.sameSpline');
      geo({ type: 'interpolated-spline', poles: through, tangents: [] });
      return { data, created };
    }
    case 'conic':
    case 'parabola': {
      const [s, e, c] = picks;
      distinct(s, e, 'sketch.err.sameConic');
      // The control point is the apex of the tangents at both ends: not on the chord.
      if (Math.abs(cross(sub(e, s), sub(c, s))) <= 1e-9 * Math.max(1, len(sub(e, s)) * len(sub(c, s)))) throw new DrawError('sketch.err.conicCollinear');
      const rho = options.rho ?? 0.4;
      if (tool === 'conic' && !(rho > 0 && rho < 1)) throw new DrawError('sketch.err.rho', { rho: String(rho) });
      const ps = pointForSnap(data, s);
      const pe = pointForSnap(data, e);
      const pc = addPoint(data, c.x, c.y);
      geo({ type: tool, start: ps, end: pe, control: pc, ...(tool === 'conic' ? { rho: String(rho) } : {}) });
      return { data, created };
    }
    case 'spline': {
      if (picks.length < 2) throw new DrawError('sketch.err.splinePoles');
      for (let i = 1; i < picks.length; ++i) distinct(picks[i - 1], picks[i], 'sketch.err.sameSpline');
      const poles = picks.map((p) => pointForSnap(data, p));
      geo({ type: 'bspline', poles, ...clampedKnots(poles.length), weights: [], periodic: false });
      return { data, created };
    }
  }
  throw new DrawError('sketch.err.unknownTool', { tool: String(tool) });
}

/** Point of the ellipse (centre, major axis towards the focus, semi-axes) nearest in angle to q. */
function onEllipse(center: V, el: { focus: V; major: number; minor: number }, q: V): V {
  const u = sub(el.focus, center);
  const lu = len(u) || 1;
  const ux = { x: u.x / lu, y: u.y / lu };
  const uy = { x: -ux.y, y: ux.x };
  const r = sub(q, center);
  const th = Math.atan2((r.x * uy.x + r.y * uy.y) / el.minor, (r.x * ux.x + r.y * ux.y) / el.major);
  const a = el.major * Math.cos(th);
  const b = el.minor * Math.sin(th);
  return { x: center.x + ux.x * a + uy.x * b, y: center.y + ux.y * a + uy.y * b };
}

/**
 * Kernel tool of a regular polygon from the picks of the polygon tool: the centre and a point that
 * gives the radius and the rotation (inscribed: a vertex; circumscribed: the foot of a side).
 */
export function polygonSpec(picks: Snap[], sides: number, kind: 'inscribed' | 'circumscribed'): SketchTool {
  if (!Number.isInteger(sides) || sides < 3 || sides > 256) throw new DrawError('sketch.err.polygonSides', { n: String(sides) });
  const [c, rim] = picks;
  const radius = len(sub(rim, c));
  if (radius <= 1e-9) throw new DrawError('sketch.err.samePolygon');
  const rotation = (Math.atan2(rim.y - c.y, rim.x - c.x) * 180) / Math.PI;
  return { name: 'polygon', sides, center: [c.x, c.y], radius, rotation, kind, constrain: true };
}
