// Model of the 3D sketch editor (docs/modeling/SKETCH3D.md, "Редактор"): pure functions over the kernel's
// Sketch3DData. The editor keeps the data, the references the attached points use and the state of the
// drawing tool; every click, coordinate input, constraint or deletion is a function here, the kernel
// (solveSketch3D) does the solving. Tested by src/ui/modeling/sketch3d/__tests__/sketch3dModel.test.ts.

import type { Sketch3DConstraint, Sketch3DConstraintType, Sketch3DData, Sketch3DGeometry, Sketch3DPoint, Sketch3DSolution } from '../../../wasm/bendcore_modeling_api.mjs';
import { planeAxes, planePoint } from '../../kernel/sketch3dOverlay';
import type { DefinitionState, DrawPlane, Sketch3DCurveGlyph, Sketch3DOverlay, Sketch3DPointGlyph, Vec3 } from '../../kernel/sketch3dOverlay';

export type Sketch3DTool = 'select' | 'line' | 'arc3' | 'arcCenter' | 'spline';

export const SKETCH3D_TOOLS: readonly Sketch3DTool[] = ['select', 'line', 'arc3', 'arcCenter', 'spline'];

/** Points a tool takes before it creates its curve (a spline takes points until it is finished). */
export const TOOL_POINTS: Record<Exclude<Sketch3DTool, 'select' | 'spline'>, number> = { line: 2, arc3: 3, arcCenter: 3 };

/** The least points of a finished spline. */
export const SPLINE_MIN_POINTS = 3;

/** The kernel's reference slots to which attached points refer by index. */
export interface Sketch3DRefs<R> {
  vertices: R[];
  edges: R[];
  faces: R[];
}

export const emptyRefs = <R>(): Sketch3DRefs<R> => ({ vertices: [], edges: [], faces: [] });

export const emptySketch3D = (): Sketch3DData => ({ points: [], geometry: [], constraints: [] });

export interface Selection {
  points: number[];
  geometry: number[];
}

export interface EditorState<R> {
  data: Sketch3DData;
  refs: Sketch3DRefs<R>;
  tool: Sketch3DTool;
  /** Points of the curve being drawn (indices into data.points). */
  pending: number[];
  selection: Selection;
}

export const initialState = <R>(data: Sketch3DData = emptySketch3D(), refs: Sketch3DRefs<R> = emptyRefs<R>()): EditorState<R> => ({
  data,
  refs,
  tool: 'line',
  pending: [],
  selection: { points: [], geometry: [] },
});

/** Where the user pointed, after the app resolved the picked model elements to references. */
export interface Hit<R> {
  /** An existing point of the sketch. */
  sketchPoint?: number | null;
  vertex?: { ref: R; point: Vec3 };
  edge?: { ref: R; point: Vec3 };
  face?: { ref: R; point: Vec3 };
  /** Point of the drawing plane. */
  plane?: Vec3 | null;
  shift?: boolean;
}

/** Coordinate as an expression text: the shortest decimal with at most 6 digits after the point. */
export function formatCoord(x: number): string {
  if (!Number.isFinite(x)) return '0';
  const text = x.toFixed(6).replace(/\.?0+$/, '');
  return text === '' || text === '-0' ? '0' : text;
}

const sameRef = (a: unknown, b: unknown): boolean => JSON.stringify(a) === JSON.stringify(b);

/** Index of `ref` in the slot list; the reference is added when the list does not have it yet. */
export function useReference<R>(refs: Sketch3DRefs<R>, slot: keyof Sketch3DRefs<R>, ref: R): { refs: Sketch3DRefs<R>; index: number } {
  const found = refs[slot].findIndex((r) => sameRef(r, ref));
  if (found >= 0) return { refs, index: found };
  return { refs: { ...refs, [slot]: [...refs[slot], ref] }, index: refs[slot].length };
}

const pointAt = (p: Vec3, extra: Partial<Sketch3DPoint> = {}): Sketch3DPoint => ({ x: formatCoord(p[0]), y: formatCoord(p[1]), z: formatCoord(p[2]), ...extra });

/** Adds the point of `hit` (a new one, or the sketch point it is on) and returns its index; null when the hit has no position. */
export function pointOfHit<R>(state: EditorState<R>, hit: Hit<R>): { state: EditorState<R>; index: number } | null {
  if (hit.sketchPoint !== undefined && hit.sketchPoint !== null) return { state, index: hit.sketchPoint };
  let refs = state.refs;
  let point: Sketch3DPoint | null = null;
  if (hit.vertex) {
    const u = useReference(refs, 'vertices', hit.vertex.ref);
    refs = u.refs;
    // The same vertex twice is the same point.
    const same = state.data.points.findIndex((p) => p.attach === 'vertex' && p.ref === u.index);
    if (same >= 0) return { state, index: same };
    point = pointAt(hit.vertex.point, { attach: 'vertex', ref: u.index });
  } else if (hit.edge) {
    const u = useReference(refs, 'edges', hit.edge.ref);
    refs = u.refs;
    point = pointAt(hit.edge.point, { attach: 'edge', ref: u.index, slide: true });
  } else if (hit.face) {
    const u = useReference(refs, 'faces', hit.face.ref);
    refs = u.refs;
    point = pointAt(hit.face.point, { attach: 'face', ref: u.index });
  } else if (hit.plane) {
    point = pointAt(hit.plane);
  }
  if (!point) return null;
  return { state: { ...state, refs, data: { ...state.data, points: [...state.data.points, point] } }, index: state.data.points.length };
}

const geometryOf = (tool: Exclude<Sketch3DTool, 'select'>, points: number[]): Sketch3DGeometry => ({
  type: tool,
  points,
  construction: false,
});

/** A click of the drawing tool or of the selection tool. */
export function applyHit<R>(state: EditorState<R>, hit: Hit<R>): EditorState<R> {
  if (state.tool === 'select') {
    if (hit.sketchPoint === undefined || hit.sketchPoint === null) {
      return hit.shift ? state : { ...state, selection: { points: [], geometry: [] } };
    }
    const i = hit.sketchPoint;
    const has = state.selection.points.includes(i);
    const points = hit.shift ? (has ? state.selection.points.filter((p) => p !== i) : [...state.selection.points, i]) : [i];
    return { ...state, selection: { points, geometry: hit.shift ? state.selection.geometry : [] } };
  }
  const made = pointOfHit(state, hit);
  if (!made) return state;
  let next = made.state;
  // A point set twice in a row is one point, not a degenerate curve.
  if (next.pending[next.pending.length - 1] === made.index) return next;
  const tool = next.tool;
  if (tool === 'select') return next;
  const pending = [...next.pending, made.index];
  if (tool === 'spline') return { ...next, pending };
  if (pending.length < TOOL_POINTS[tool]) return { ...next, pending };
  const geometry = [...next.data.geometry, geometryOf(tool, pending)];
  next = { ...next, data: { ...next.data, geometry } };
  // A segment goes on from its end point (a polyline); an arc starts afresh.
  return { ...next, pending: tool === 'line' ? [made.index] : [] };
}

/** Enter or a double click: the spline of the points set so far (fewer than SPLINE_MIN_POINTS: nothing is made). */
export function finishSpline<R>(state: EditorState<R>): EditorState<R> {
  if (state.tool !== 'spline') return { ...state, pending: [] };
  if (state.pending.length < SPLINE_MIN_POINTS) return { ...state, pending: [] };
  return { ...state, data: { ...state.data, geometry: [...state.data.geometry, geometryOf('spline', state.pending)] }, pending: [] };
}

/** Esc: the curve being drawn is dropped (its points set so far stay as sketch points). */
export const cancelDrawing = <R>(state: EditorState<R>): EditorState<R> => ({ ...state, pending: [] });

export const setTool = <R>(state: EditorState<R>, tool: Sketch3DTool): EditorState<R> => ({ ...state, tool, pending: [] });

/**
 * Coordinates typed into the editor: "x y z" or "x, y, z" (expressions of the document, mm) take all three; "u v"
 * takes the two coordinates of the drawing plane and the plane's offset for the third. Null: not a coordinate input.
 */
export function parseCoordinateInput(text: string, plane: DrawPlane, offset: number): Vec3 | null {
  const parts = text
    .trim()
    .split(/[\s;]+|,(?!\d)/)
    .map((s) => s.trim())
    .filter((s) => s !== '');
  const num = (s: string): number | null => {
    const v = Number(s.replace(',', '.'));
    return Number.isFinite(v) && s !== '' ? v : null;
  };
  const values = parts.map(num);
  if (values.some((v) => v === null)) return null;
  const v = values as number[];
  if (v.length === 3) return [v[0], v[1], v[2]];
  if (v.length === 2) return planePoint(plane, offset, v[0], v[1]);
  return null;
}

/** Numeric position of point `i`: the solution when there is one, else its coordinate texts when they are numbers. */
export function pointPosition(data: Sketch3DData, solution: Sketch3DSolution | null, i: number): Vec3 | null {
  const solved = solution?.points[i];
  if (solved) return [solved[0], solved[1], solved[2]];
  const p = data.points[i];
  if (!p) return null;
  const v = [Number(p.x), Number(p.y), Number(p.z)];
  return v.every(Number.isFinite) ? (v as Vec3) : null;
}

// ------------------------------------------------------------------------------------------- constraints

type Operand = 'point' | 'curve' | 'axis' | 'none';

/** What the operands a and b of each constraint type are (docs/modeling/SKETCH3D.md, table of constraints). */
export const OPERANDS: Record<Sketch3DConstraintType, [Operand, Operand]> = {
  coincident: ['point', 'point'],
  fix: ['point', 'none'],
  parallelAxis: ['curve', 'axis'],
  parallel: ['curve', 'curve'],
  perpendicular: ['curve', 'curve'],
  pointOnCurve: ['point', 'curve'],
  tangent: ['curve', 'curve'],
  equalLength: ['curve', 'curve'],
  distance: ['point', 'point'],
  length: ['curve', 'none'],
  angle: ['curve', 'curve'],
  radius: ['curve', 'none'],
};

/** Dimensions have a value (an expression); the others are relations. */
export const DIMENSION_TYPES: readonly Sketch3DConstraintType[] = ['distance', 'length', 'angle', 'radius'];

export const isDimension = (type: Sketch3DConstraintType): boolean => DIMENSION_TYPES.includes(type);

export interface ConstraintProposal {
  type: Sketch3DConstraintType;
  a: number;
  b: number;
  /** Axis for 'parallelAxis': 0 X, 1 Y, 2 Z. */
  axis?: 0 | 1 | 2;
}

const isLine = (g: Sketch3DGeometry | undefined): boolean => g?.type === 'line';
const isArc = (g: Sketch3DGeometry | undefined): boolean => g?.type === 'arc3' || g?.type === 'arcCenter';

/** Constraints the selection can take, each with its operands. */
export function proposals(data: Sketch3DData, sel: Selection): ConstraintProposal[] {
  const out: ConstraintProposal[] = [];
  const P = sel.points;
  const G = sel.geometry;
  const g = (i: number) => data.geometry[i];
  if (P.length === 2 && G.length === 0) {
    out.push({ type: 'coincident', a: P[0], b: P[1] }, { type: 'distance', a: P[0], b: P[1] });
  }
  if (P.length === 1 && G.length === 0) out.push({ type: 'fix', a: P[0], b: -1 });
  if (P.length === 1 && G.length === 1) out.push({ type: 'pointOnCurve', a: P[0], b: G[0] });
  if (P.length === 0 && G.length === 1) {
    if (isLine(g(G[0]))) {
      for (const axis of [0, 1, 2] as const) out.push({ type: 'parallelAxis', a: G[0], b: axis, axis });
    }
    if (isLine(g(G[0])) || isArc(g(G[0]))) out.push({ type: 'length', a: G[0], b: -1 });
    if (isArc(g(G[0]))) out.push({ type: 'radius', a: G[0], b: -1 });
  }
  if (P.length === 0 && G.length === 2) {
    const [a, b] = G;
    if (isLine(g(a)) && isLine(g(b))) {
      out.push({ type: 'parallel', a, b }, { type: 'perpendicular', a, b }, { type: 'equalLength', a, b }, { type: 'angle', a, b });
    }
    if (isArc(g(a)) && isArc(g(b))) out.push({ type: 'equalLength', a, b });
    if (!(isLine(g(a)) && isLine(g(b)))) out.push({ type: 'tangent', a, b });
  }
  return out;
}

const norm = (v: Vec3) => Math.hypot(v[0], v[1], v[2]);
const sub = (a: Vec3, b: Vec3): Vec3 => [a[0] - b[0], a[1] - b[1], a[2] - b[2]];

/** Circle through three points: radius (null for collinear points). */
function circumradius(a: Vec3, b: Vec3, c: Vec3): number | null {
  const ab = sub(b, a);
  const ac = sub(c, a);
  const bc = sub(c, b);
  const cross: Vec3 = [ab[1] * ac[2] - ab[2] * ac[1], ab[2] * ac[0] - ab[0] * ac[2], ab[0] * ac[1] - ab[1] * ac[0]];
  const area2 = norm(cross);
  if (area2 < 1e-12) return null;
  return (norm(ab) * norm(ac) * norm(bc)) / (2 * area2);
}

/** Direction of a line curve from its two points. */
const lineDirection = (data: Sketch3DData, sol: Sketch3DSolution | null, g: number): Vec3 | null => {
  const geometry = data.geometry[g];
  if (!geometry || geometry.type !== 'line') return null;
  const a = pointPosition(data, sol, geometry.points[0]);
  const b = pointPosition(data, sol, geometry.points[1]);
  return a && b ? sub(b, a) : null;
};

/**
 * Current value of a dimension in the shown solution (mm, degrees), the default of the dimension typed in; null when the
 * geometry has no measurable value.
 */
export function measuredValue(data: Sketch3DData, sol: Sketch3DSolution | null, p: ConstraintProposal): number | null {
  const pos = (i: number) => pointPosition(data, sol, i);
  if (p.type === 'distance') {
    const a = pos(p.a);
    const b = pos(p.b);
    return a && b ? norm(sub(a, b)) : null;
  }
  const geometry = data.geometry[p.a];
  if (p.type === 'length') {
    if (!geometry) return null;
    if (geometry.type === 'line') {
      const a = pos(geometry.points[0]);
      const b = pos(geometry.points[1]);
      return a && b ? norm(sub(a, b)) : null;
    }
    return null;
  }
  if (p.type === 'radius') {
    if (!geometry) return null;
    if (geometry.type === 'arc3') {
      const [a, b, c] = geometry.points.map(pos);
      return a && b && c ? circumradius(a, b, c) : null;
    }
    if (geometry.type === 'arcCenter') {
      const c = pos(geometry.points[0]);
      const s = pos(geometry.points[1]);
      return c && s ? norm(sub(s, c)) : null;
    }
    return null;
  }
  if (p.type === 'angle') {
    const d1 = lineDirection(data, sol, p.a);
    const d2 = lineDirection(data, sol, p.b);
    if (!d1 || !d2 || norm(d1) < 1e-12 || norm(d2) < 1e-12) return null;
    const cos = (d1[0] * d2[0] + d1[1] * d2[1] + d1[2] * d2[2]) / (norm(d1) * norm(d2));
    return (Math.acos(Math.max(-1, Math.min(1, cos))) * 180) / Math.PI;
  }
  return null;
}

/** Appends a constraint; a dimension takes `value` (an expression) or, without one, its current value. */
export function addConstraint(data: Sketch3DData, proposal: ConstraintProposal, value: string | null, solution: Sketch3DSolution | null, name?: string): Sketch3DData {
  const dimension = isDimension(proposal.type);
  let text = '0';
  if (dimension) {
    const v = value ?? (() => {
      const m = measuredValue(data, solution, proposal);
      return m === null ? '1' : formatCoord(m);
    })();
    text = v;
  }
  const constraint: Sketch3DConstraint = { type: proposal.type, a: proposal.a, b: proposal.b, value: text, ...(name ? { name } : {}) };
  return { ...data, constraints: [...data.constraints, constraint] };
}

export function setConstraintValue(data: Sketch3DData, index: number, value: string): Sketch3DData {
  return { ...data, constraints: data.constraints.map((c, i) => (i === index ? { ...c, value } : c)) };
}

export function setConstraintDriven(data: Sketch3DData, index: number, driven: boolean): Sketch3DData {
  return { ...data, constraints: data.constraints.map((c, i) => (i === index ? { ...c, driven } : c)) };
}

export function removeConstraint(data: Sketch3DData, index: number): Sketch3DData {
  return { ...data, constraints: data.constraints.filter((_, i) => i !== index) };
}

export function setPointCoordinate(data: Sketch3DData, index: number, axis: 'x' | 'y' | 'z', value: string): Sketch3DData {
  return { ...data, points: data.points.map((p, i) => (i === index ? { ...p, [axis]: value } : p)) };
}

export function toggleConstruction(data: Sketch3DData, index: number): Sketch3DData {
  return { ...data, geometry: data.geometry.map((g, i) => (i === index ? { ...g, construction: !g.construction } : g)) };
}

export function toggleLarge(data: Sketch3DData, index: number): Sketch3DData {
  return { ...data, geometry: data.geometry.map((g, i) => (i === index && g.type === 'arcCenter' ? { ...g, large: !g.large } : g)) };
}

// ------------------------------------------------------------------------------------------- deletion

/**
 * Removes curves and points and every constraint that refers to them; the indices of the rest are renumbered. A point that
 * no curve uses and that is not asked for stays (it may carry constraints); the curves of a removed point go with it.
 */
export function deleteElements(data: Sketch3DData, sel: Selection): Sketch3DData {
  const dropPoint = new Set(sel.points);
  const dropGeometry = new Set(sel.geometry);
  data.geometry.forEach((g, i) => {
    if (g.points.some((p) => dropPoint.has(p))) dropGeometry.add(i);
  });
  const geometryMap = new Map<number, number>();
  const geometry: Sketch3DGeometry[] = [];
  data.geometry.forEach((g, i) => {
    if (dropGeometry.has(i)) return;
    geometryMap.set(i, geometry.length);
    geometry.push(g);
  });
  const pointMap = new Map<number, number>();
  const points: Sketch3DPoint[] = [];
  data.points.forEach((p, i) => {
    if (dropPoint.has(i)) return;
    pointMap.set(i, points.length);
    points.push(p);
  });
  const constraints: Sketch3DConstraint[] = [];
  for (const c of data.constraints) {
    const [ka, kb] = OPERANDS[c.type];
    const map = (k: Operand, v: number): number | null => {
      if (k === 'point') return pointMap.get(v) ?? null;
      if (k === 'curve') return geometryMap.get(v) ?? null;
      return v;
    };
    const a = map(ka, c.a);
    const b = map(kb, c.b);
    if (a === null || b === null) continue;
    constraints.push({ ...c, a, b });
  }
  return { points, geometry: geometry.map((g) => ({ ...g, points: g.points.map((p) => pointMap.get(p) as number) })), constraints };
}

/** Deleting also drops the references an attached point no longer uses, and renumbers the rest of the slot. */
export function pruneRefs<R>(data: Sketch3DData, refs: Sketch3DRefs<R>): { data: Sketch3DData; refs: Sketch3DRefs<R> } {
  const slots: [keyof Sketch3DRefs<R>, 'vertex' | 'edge' | 'face'][] = [
    ['vertices', 'vertex'],
    ['edges', 'edge'],
    ['faces', 'face'],
  ];
  let points = data.points;
  const out: Sketch3DRefs<R> = emptyRefs<R>();
  for (const [slot, kind] of slots) {
    const used = [...new Set(points.filter((p) => p.attach === kind && p.ref !== undefined).map((p) => p.ref as number))].sort((a, b) => a - b);
    const renumber = new Map(used.map((old, k) => [old, k]));
    out[slot] = used.map((old) => refs[slot][old]);
    points = points.map((p) => (p.attach === kind && p.ref !== undefined ? { ...p, ref: renumber.get(p.ref) } : p));
  }
  return { data: { ...data, points }, refs: out };
}

// ------------------------------------------------------------------------------------------- display

/** Definition of a point in the solution: conflict when a conflicting constraint touches it, else defined or free. */
export function pointState(data: Sketch3DData, sol: Sketch3DSolution | null, i: number): DefinitionState {
  if (!sol) return 'free';
  const conflict = new Set(sol.conflicting);
  for (const k of conflict) {
    const c = data.constraints[k];
    if (!c) continue;
    const [ka, kb] = OPERANDS[c.type];
    if ((ka === 'point' && c.a === i) || (kb === 'point' && c.b === i)) return 'conflict';
    for (const [kind, v] of [[ka, c.a], [kb, c.b]] as [Operand, number][]) {
      if (kind === 'curve' && data.geometry[v]?.points.includes(i)) return 'conflict';
    }
  }
  return sol.pointDefined[i] ? 'defined' : 'free';
}

export function curveState(data: Sketch3DData, sol: Sketch3DSolution | null, g: number): DefinitionState {
  if (!sol) return 'free';
  const geometry = data.geometry[g];
  if (!geometry) return 'free';
  const states = geometry.points.map((p) => pointState(data, sol, p));
  if (states.includes('conflict')) return 'conflict';
  return sol.geometryDefined[g] ? 'defined' : 'free';
}

/** Short status of the sketch for the panel: 'fully-defined' | 'under-defined' | 'over-defined' | 'empty'. */
export const sketchDefinition = (data: Sketch3DData, sol: Sketch3DSolution | null): Sketch3DSolution['definition'] | 'empty' =>
  data.points.length === 0 ? 'empty' : sol ? sol.definition : 'under-defined';

export interface OverlayInput {
  data: Sketch3DData;
  solution: Sketch3DSolution | null;
  polylines: readonly (readonly Vec3[] | null)[];
  selection: Selection;
  pending: readonly number[];
  plane: DrawPlane;
  offset: number;
  cursor: Vec3 | null;
  tool: Sketch3DTool;
}

/** Glyphs of the viewport: curves and points in the colour of their definition, the plane and the rubber band. */
export function buildOverlay(input: OverlayInput): Sketch3DOverlay {
  const { data, solution, selection } = input;
  const points: Sketch3DPointGlyph[] = [];
  data.points.forEach((p, i) => {
    const at = pointPosition(data, solution, i);
    if (!at) return;
    points.push({ point: at, state: pointState(data, solution, i), attached: !!p.attach, selected: selection.points.includes(i) || input.pending.includes(i) });
  });
  const curves: Sketch3DCurveGlyph[] = [];
  data.geometry.forEach((g, k) => {
    const poly = input.polylines[k] ?? (g.points.map((i) => pointPosition(data, solution, i)).filter((q): q is Vec3 => q !== null) as Vec3[]);
    curves.push({ polyline: poly as Vec3[], state: curveState(data, solution, k), selected: selection.geometry.includes(k), construction: !!g.construction });
  });
  let preview: Vec3[] | null = null;
  if (input.tool !== 'select' && input.pending.length > 0 && input.cursor) {
    const through = input.pending.map((i) => pointPosition(data, solution, i)).filter((q): q is Vec3 => q !== null);
    preview = [...through, input.cursor];
  }
  return { points, curves, plane: { axis: input.plane, offset: input.offset }, preview, cursor: input.cursor };
}

/** The plane axis whose offset the editor shows: the normal of XY is Z, of YZ is X, of XZ is Y. */
export const offsetAxisName = (plane: DrawPlane): 'X' | 'Y' | 'Z' => (['X', 'Y', 'Z'] as const)[planeAxes(plane).n];
