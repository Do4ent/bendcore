// What the viewport draws and reports while a 3D sketch is edited (docs/modeling/SKETCH3D.md, "Редактор").
// Pure data and geometry without three.js: the glyph types handed to KernelViewport, the drawing planes
// XY / YZ / XZ and the intersection of a view ray with such a plane. Tested by
// src/ui/kernel/__tests__/sketch3dOverlay.test.ts.

export type Vec3 = [number, number, number];

/** Drawing plane of the editor: the plane through the point `offset` on its normal axis. */
export type DrawPlane = 'XY' | 'YZ' | 'XZ';

export const DRAW_PLANES: readonly DrawPlane[] = ['XY', 'YZ', 'XZ'];

/** How well a point or a curve is defined by the constraints (colour of the glyph). */
export type DefinitionState = 'defined' | 'free' | 'conflict';

export interface Sketch3DPointGlyph {
  point: Vec3;
  state: DefinitionState;
  /** The point is attached to a vertex, an edge or a face of the model. */
  attached: boolean;
  selected: boolean;
}

export interface Sketch3DCurveGlyph {
  polyline: readonly Vec3[];
  state: DefinitionState;
  selected: boolean;
  construction: boolean;
}

export interface Sketch3DOverlay {
  points: readonly Sketch3DPointGlyph[];
  curves: readonly Sketch3DCurveGlyph[];
  plane: { axis: DrawPlane; offset: number } | null;
  /** Rubber band of the object being drawn: from the last point to the cursor. */
  preview: readonly Vec3[] | null;
  /** The cursor point on the drawing plane or on a snap (a small cross is drawn there). */
  cursor: Vec3 | null;
}

/** What a click in the viewport hit, in the order of the editor's use. */
export interface Sketch3DClick {
  /** Index of a sketch point under the cursor. */
  sketchPoint: number | null;
  /** Model element under the cursor in the viewport's pick mode (vertex snap, edge or face). */
  picked: { kind: 'vertex' | 'edge' | 'face'; index: number; point: Vec3 } | null;
  /** Point of the drawing plane under the cursor. */
  plane: Vec3 | null;
  shift: boolean;
}

/** Axes spanning a drawing plane (u, v) and its normal axis. */
export function planeAxes(plane: DrawPlane): { u: 0 | 1 | 2; v: 0 | 1 | 2; n: 0 | 1 | 2 } {
  switch (plane) {
    case 'XY':
      return { u: 0, v: 1, n: 2 };
    case 'YZ':
      return { u: 1, v: 2, n: 0 };
    default:
      return { u: 0, v: 2, n: 1 };
  }
}

/** The point with plane coordinates (u, v) on the plane shifted by `offset` along its normal. */
export function planePoint(plane: DrawPlane, offset: number, u: number, v: number): Vec3 {
  const a = planeAxes(plane);
  const p: Vec3 = [0, 0, 0];
  p[a.u] = u;
  p[a.v] = v;
  p[a.n] = offset;
  return p;
}

/** Where a ray meets the drawing plane (null: parallel to it or the plane lies behind the origin). */
export function rayPlane(origin: Vec3, direction: Vec3, plane: DrawPlane, offset: number): Vec3 | null {
  const n = planeAxes(plane).n;
  const d = direction[n];
  if (Math.abs(d) < 1e-12) return null;
  const s = (offset - origin[n]) / d;
  if (!(s > 0)) return null;
  return [origin[0] + s * direction[0], origin[1] + s * direction[1], origin[2] + s * direction[2]];
}

/** Tab of the editor: the next drawing plane in the order XY, YZ, XZ (Shift+Tab: the previous one). */
export function nextPlane(plane: DrawPlane, backwards = false): DrawPlane {
  const i = DRAW_PLANES.indexOf(plane);
  return DRAW_PLANES[(i + (backwards ? DRAW_PLANES.length - 1 : 1)) % DRAW_PLANES.length];
}
