/**
 * Colour scales of the geometry analyses (docs/modeling/ANALYSIS_LEVEL2.md). The kernel returns values per
 * vertex of the analysis mesh; the colours are made here, so a change of the scale or of a threshold needs
 * no new kernel call. Colours are sRGB triples in 0..1; a value that is not defined (NaN) is grey.
 */

export type Rgb = readonly [number, number, number];

export const UNDEFINED_COLOR: Rgb = [0.62, 0.64, 0.68];

const lerp = (a: Rgb, b: Rgb, t: number): Rgb => [a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t];

/** Piecewise linear ramp through the stops (positions 0..1 evenly spaced). */
function ramp(stops: readonly Rgb[], t: number): Rgb {
  const x = Math.min(1, Math.max(0, t)) * (stops.length - 1);
  const i = Math.min(stops.length - 2, Math.floor(x));
  return lerp(stops[i], stops[i + 1], x - i);
}

const SEQUENTIAL: readonly Rgb[] = [
  [0.19, 0.21, 0.65],
  [0.16, 0.55, 0.83],
  [0.2, 0.75, 0.55],
  [0.95, 0.85, 0.2],
  [0.88, 0.25, 0.17],
];
const DIVERGING: readonly Rgb[] = [
  [0.13, 0.31, 0.78],
  [0.55, 0.73, 0.93],
  [0.96, 0.96, 0.96],
  [0.96, 0.7, 0.55],
  [0.78, 0.15, 0.13],
];

/** Blue (low) to red (high). */
export function sequentialColor(t: number): Rgb {
  return ramp(SEQUENTIAL, t);
}

/** Blue (negative), white (0), red (positive); t in -1..1. */
export function divergingColor(t: number): Rgb {
  return ramp(DIVERGING, (Math.min(1, Math.max(-1, t)) + 1) / 2);
}

export const DRAFT_COLORS: Record<string, Rgb> = {
  positive: [0.25, 0.7, 0.35],
  insufficient: [0.95, 0.82, 0.2],
  negative: [0.85, 0.2, 0.18],
  vertical: [0.35, 0.5, 0.78],
  straddle: [0.95, 0.55, 0.15],
};
/** Class codes of the kernel (DraftClass). */
export const DRAFT_CLASS_NAMES = ['positive', 'insufficient', 'negative', 'vertical', 'straddle'] as const;

function fill(count: number, color: (i: number) => Rgb): Float32Array {
  const out = new Float32Array(count * 3);
  for (let i = 0; i < count; ++i) {
    const c = color(i);
    out[3 * i] = c[0];
    out[3 * i + 1] = c[1];
    out[3 * i + 2] = c[2];
  }
  return out;
}

/** Colour of every vertex by the draft class code of the kernel. */
export function draftColors(vertexClass: ArrayLike<number>): Float32Array {
  return fill(vertexClass.length, (i) => DRAFT_COLORS[DRAFT_CLASS_NAMES[vertexClass[i]] ?? 'vertical']);
}

/**
 * Thickness: a vertex thinner than `thin` is red, thicker than `thick` blue (a limit of 0 is off); between
 * them the sequential ramp over [min, max] (blue thin ... red thick is the ramp, the limits override it).
 */
export function thicknessColors(values: ArrayLike<number>, min: number, max: number, thin: number, thick: number): Float32Array {
  const span = max - min;
  return fill(values.length, (i) => {
    const v = values[i];
    if (!Number.isFinite(v)) return UNDEFINED_COLOR;
    if (thin > 0 && v < thin) return [0.88, 0.1, 0.1];
    if (thick > 0 && v > thick) return [0.1, 0.25, 0.95];
    return sequentialColor(span > 1e-12 ? (v - min) / span : 0.5);
  });
}

/** Symmetric range [-r, r] covering the given quantile of |value| (the extremes of a map are often poles). */
export function symmetricRange(values: ArrayLike<number>, quantile = 0.98): number {
  const a: number[] = [];
  for (let i = 0; i < values.length; ++i) if (Number.isFinite(values[i])) a.push(Math.abs(values[i]));
  if (a.length === 0) return 0;
  a.sort((x, y) => x - y);
  return a[Math.min(a.length - 1, Math.floor(quantile * (a.length - 1)))];
}

/** Curvature map: diverging scale over [-range, range]; range 0: the quantile of the values. */
export function curvatureColors(values: ArrayLike<number>, range = 0): Float32Array {
  const r = range > 0 ? range : symmetricRange(values);
  return fill(values.length, (i) => {
    const v = values[i];
    if (!Number.isFinite(v)) return UNDEFINED_COLOR;
    return divergingColor(r > 1e-15 ? v / r : 0);
  });
}

/** Deviation map: signed values blue-white-red over [-max, max], unsigned ones white-red over [0, max]. */
export function deviationColors(values: ArrayLike<number>, maxAbs: number, signed: boolean): Float32Array {
  return fill(values.length, (i) => {
    const v = values[i];
    if (!Number.isFinite(v)) return UNDEFINED_COLOR;
    const t = maxAbs > 1e-12 ? v / maxAbs : 0;
    return signed ? divergingColor(t) : divergingColor(Math.abs(t));
  });
}

/** Undercut: white where the vertex is free, red where it is blocked (0..1). */
export function undercutColors(blocked: ArrayLike<number>): Float32Array {
  return fill(blocked.length, (i) => {
    const v = Math.min(1, Math.max(0, blocked[i] ?? 0));
    return lerp([0.9, 0.92, 0.95], [0.86, 0.12, 0.1], v);
  });
}

/** Colours of the faces to highlight: every vertex of `faces` (vertexFace) in `color`, others in `base`. */
export function faceHighlightColors(vertexFace: ArrayLike<number>, faces: readonly number[], color: Rgb, base: Rgb): Float32Array {
  const set = new Set(faces);
  return fill(vertexFace.length, (i) => (set.has(vertexFace[i]) ? color : base));
}

/** Histogram bar heights 0..1 of the bins (the highest is 1). */
export function histogramHeights(bins: ArrayLike<number>): number[] {
  let top = 0;
  for (let i = 0; i < bins.length; ++i) top = Math.max(top, bins[i]);
  return Array.from({ length: bins.length }, (_, i) => (top > 0 ? bins[i] / top : 0));
}

/** CSS colour of a scale value for a legend bar. */
export function cssColor(c: Rgb): string {
  return `rgb(${Math.round(c[0] * 255)}, ${Math.round(c[1] * 255)}, ${Math.round(c[2] * 255)})`;
}
