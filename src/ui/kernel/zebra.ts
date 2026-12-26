/**
 * Zebra stripes and isophotes of the viewport (docs/modeling/ANALYSIS_LEVEL2.md, "Зебра и изофоты").
 *
 * The stripes are a function of the normal of the surface alone, so a surface joint shows its
 * continuity: with G0 (the surfaces only touch) the stripes break at the joint, with G1 (a common
 * tangent plane) they are continuous but bend, with G2 (a common curvature) they run on smoothly.
 * The functions here are the reference of the shader: `zebraFragmentGlsl()` builds the fragment code
 * from the same formulas and constants, and the Jest test checks both.
 *
 * Vectors are in view space (x right, y up, z towards the eye). The zebra reflects the view direction
 * in the surface and cuts the reflected ray with parallel planes; the isophotes cut the normal with
 * planes perpendicular to a light direction (lines of equal angle between the normal and the light).
 */

export type Vec3 = readonly [number, number, number];

export type ZebraMode = 'zebra' | 'isophote';

export interface ZebraParams {
  mode: ZebraMode;
  /** stripes over the half turn of the direction (>= 1) */
  count: number;
  /** share of the period that is dark, 0..1 (exclusive) */
  width: number;
  /** direction of the stripe pattern in the view plane, degrees from the x axis */
  angleDeg: number;
}

export const DEFAULT_ZEBRA: ZebraParams = { mode: 'zebra', count: 12, width: 0.5, angleDeg: 0 };

/** Polar angle of the isophote light from the view axis, degrees. */
export const ISOPHOTE_TILT_DEG = 60;

const RAD = Math.PI / 180;

function normalize(v: Vec3): Vec3 {
  const l = Math.hypot(v[0], v[1], v[2]);
  return l > 0 ? [v[0] / l, v[1] / l, v[2] / l] : [0, 0, 1];
}

const dot = (a: Vec3, b: Vec3) => a[0] * b[0] + a[1] * b[1] + a[2] * b[2];

/** Reflection of the unit view vector `view` (surface to eye) in the unit normal. */
export function reflect(normal: Vec3, view: Vec3): Vec3 {
  const d = 2 * dot(normal, view);
  return [d * normal[0] - view[0], d * normal[1] - view[1], d * normal[2] - view[2]];
}

/** Unit direction of the pattern: the stripe direction of the zebra, the light of the isophotes. */
export function patternDirection(p: ZebraParams): Vec3 {
  const a = p.angleDeg * RAD;
  if (p.mode === 'zebra') return [Math.cos(a), Math.sin(a), 0];
  const tilt = ISOPHOTE_TILT_DEG * RAD;
  return [Math.cos(a) * Math.sin(tilt), Math.sin(a) * Math.sin(tilt), Math.cos(tilt)];
}

/**
 * Continuous coordinate of the pattern at a surface point with the unit normal `normal` seen along
 * `view`: whole numbers are the boundaries between a stripe and its neighbour.
 */
export function stripeCoordinate(normal: Vec3, view: Vec3, p: ZebraParams): number {
  const n = normalize(normal);
  const dir = patternDirection(p);
  const source = p.mode === 'zebra' ? reflect(n, normalize(view)) : n;
  return (dot(source, dir) * p.count) / 2;
}

/** 0 inside a dark stripe, 1 in a light one: the fraction `width` of every period is dark. */
export function stripeShade(coordinate: number, width: number): number {
  const f = coordinate - Math.floor(coordinate);
  return f < width ? 0 : 1;
}

/** Shade of a surface point (the two functions above). */
export function zebraShade(normal: Vec3, view: Vec3, p: ZebraParams): number {
  return stripeShade(stripeCoordinate(normal, view, p), p.width);
}

/** Checks the parameters; returns the problem or null. */
export function zebraProblem(p: ZebraParams): string | null {
  if (p.mode !== 'zebra' && p.mode !== 'isophote') return 'mode';
  if (!Number.isFinite(p.count) || p.count < 1 || p.count > 200) return 'count';
  if (!Number.isFinite(p.width) || p.width <= 0 || p.width >= 1) return 'width';
  if (!Number.isFinite(p.angleDeg)) return 'angle';
  return null;
}

export const ZEBRA_VERTEX_GLSL = `
varying vec3 vNormalView;
varying vec3 vViewPosition;
void main() {
  vNormalView = normalize(normalMatrix * normal);
  vec4 mv = modelViewMatrix * vec4(position, 1.0);
  vViewPosition = -mv.xyz;
  gl_Position = projectionMatrix * mv;
}`;

/** Fragment shader: the formulas of stripeCoordinate and stripeShade for the uniforms uCount, uWidth, uDir, uMode. */
export function zebraFragmentGlsl(): string {
  return `
varying vec3 vNormalView;
varying vec3 vViewPosition;
uniform float uCount;
uniform float uWidth;
uniform vec3 uDir;
uniform float uMode;
void main() {
  vec3 n = normalize(vNormalView);
  vec3 v = normalize(vViewPosition);
  vec3 source = uMode < 0.5 ? (2.0 * dot(n, v) * n - v) : n;
  float t = dot(source, uDir) * uCount / 2.0;
  float f = t - floor(t);
  float shade = f < uWidth ? 0.0 : 1.0;
  gl_FragColor = vec4(vec3(0.08 + 0.9 * shade), 1.0);
}`;
}

/** Uniform values of a parameter set (uMode: 0 zebra, 1 isophote). */
export function zebraUniforms(p: ZebraParams): { count: number; width: number; dir: Vec3; mode: number } {
  return { count: p.count, width: p.width, dir: patternDirection(p), mode: p.mode === 'zebra' ? 0 : 1 };
}
