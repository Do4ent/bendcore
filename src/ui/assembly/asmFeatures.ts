// Logic of the "assembly features" and "hole series" panels (docs/assembly/ASSEMBLY_FEATURES.md): the list of
// parts that can be machined, the specifications sent to the assembly module. Tested by
// src/ui/assembly/__tests__/asmFeatures.test.tsx.

import type {
  AssemblyFeatureInfo,
  AssemblyFeatureKind,
  AssemblyFeatureSpec,
  FeaturePlacement,
  FastenerStandardInfo,
  GeometryRef,
  HoleSeriesSpec,
  OccurrenceInfo,
  SeriesFastenerSpec,
} from '../../wasm/bendcore_assembly_api.mjs';

export interface PartTarget {
  path: number[];
  name: string;
}

/** Parts of the assembly by path, subassemblies expanded; suppressed components are left out. */
export function partTargets(list: readonly OccurrenceInfo[], prefix: number[] = [], names = ''): PartTarget[] {
  const out: PartTarget[] = [];
  for (const o of list) {
    if (o.suppressed) continue;
    const path = [...prefix, o.id];
    const name = names ? `${names} / ${o.name}` : o.name;
    if (o.kind === 'part') out.push({ path, name });
    else out.push(...partTargets(o.children ?? [], path, name));
  }
  return out;
}

export const pathKey = (path: readonly number[]) => path.join('.');

export interface OpsPick {
  path: number[];
  kind: 'face' | 'edge';
  index: number;
  label: string;
}

export const pickRef = (p: OpsPick): GeometryRef => ({ path: p.path, kind: p.kind, index: p.index, use: 'auto' });

/** Contour of a cut "by a sketch": one closed polyline of vertices and any number of circles. */
export interface Contour {
  vertices: { x: string; y: string }[];
  circles: { x: string; y: string; r: string }[];
}

export const EMPTY_CONTOUR: Contour = { vertices: [], circles: [] };

/** Where a cut or hole starts: on the picked face, or a plane of the assembly with an offset along its axis. */
export type FeaturePlane = 'face' | 'xy' | 'xz' | 'yz' | 'kept';

/** Frames of the assembly planes: the tool goes against the normal; X and Y = normal x X are the profile axes. */
export const PLANES: Record<'xy' | 'xz' | 'yz', { normal: [number, number, number]; x: [number, number, number]; axis: 0 | 1 | 2 }> = {
  xy: { normal: [0, 0, 1], x: [1, 0, 0], axis: 2 },
  xz: { normal: [0, -1, 0], x: [1, 0, 0], axis: 1 },
  yz: { normal: [1, 0, 0], x: [0, 1, 0], axis: 0 },
};

export interface FeatureForm {
  kind: AssemblyFeatureKind;
  plane: FeaturePlane;
  offset: string;
  contour: Contour;
  /** Edited feature: its face, edges, placement or sketch, kept until the user picks or types new ones. */
  keptFace: GeometryRef | null;
  keptEdges: GeometryRef[];
  keptPlacement: FeaturePlacement | null;
  keptSketch: string | null;
  /** Edited feature: its name and suppression (sent back with the changes). */
  name: string | null;
  suppressed: boolean;
  targets: string[];
  face: OpsPick | null;
  edges: OpsPick[];
  u: string;
  v: string;
  profile: 'rectangle' | 'circle' | 'sketch';
  width: string;
  height: string;
  diameter: string;
  depth: string;
  holeType: 'simple' | 'counterbore' | 'countersink';
  headDiameter: string;
  headDepth: string;
  headAngle: string;
  radius: string;
  distance: string;
}

export const DEFAULT_FEATURE: FeatureForm = {
  kind: 'cut',
  plane: 'face',
  offset: '0',
  contour: EMPTY_CONTOUR,
  keptFace: null,
  keptEdges: [],
  keptPlacement: null,
  keptSketch: null,
  name: null,
  suppressed: false,
  targets: [],
  face: null,
  edges: [],
  u: '0',
  v: '0',
  profile: 'rectangle',
  width: '10',
  height: '10',
  diameter: '10',
  depth: '0',
  holeType: 'simple',
  headDiameter: '16',
  headDepth: '4',
  headAngle: '90',
  radius: '2',
  distance: '2',
};

/** Decimal field with a comma or a point; null when it is not a number. */
export function parseNumber(text: string): number | null {
  const value = Number(text.trim().replace(',', '.'));
  return text.trim() !== '' && Number.isFinite(value) ? value : null;
}

const pathOf = (key: string) => key.split('.').map(Number);

/**
 * Sketch data (the JSON of the part module) of a contour: fixed points, lines of the closed polyline and
 * circles; null while a number is missing or the contour is empty or degenerate.
 */
export function contourSketch(c: Contour): string | null {
  if (c.vertices.length === 1 || c.vertices.length === 2 || (c.vertices.length === 0 && c.circles.length === 0)) return null;
  const points: { x: string; y: string; fixed: boolean }[] = [];
  const geometry: Record<string, unknown>[] = [];
  const point = (x: number, y: number) => points.push({ x: String(x), y: String(y), fixed: true }) - 1;
  const ids: number[] = [];
  for (const v of c.vertices) {
    const x = parseNumber(v.x);
    const y = parseNumber(v.y);
    if (x === null || y === null) return null;
    ids.push(point(x, y));
  }
  ids.forEach((start, i) => geometry.push({ type: 'line', start, end: ids[(i + 1) % ids.length] }));
  for (const circle of c.circles) {
    const x = parseNumber(circle.x);
    const y = parseNumber(circle.y);
    const r = parseNumber(circle.r);
    if (x === null || y === null || r === null || r <= 0) return null;
    geometry.push({ type: 'circle', center: point(x, y), radius: String(r) });
  }
  return JSON.stringify({ points, geometry, constraints: [], regions: [] });
}

/**
 * The contour of a sketch that the vertex editor can show (fixed numbers, one polyline, circles, no
 * constraints); null for any other sketch (arcs, dimensions, ...), which is then kept as it is.
 */
export function sketchContour(text: string): Contour | null {
  try {
    const s = JSON.parse(text) as {
      points: { x: string; y: string }[];
      geometry: { type: string; start?: number; end?: number; center?: number; radius?: string; construction?: boolean }[];
      constraints: unknown[];
      regions: unknown[];
      blocks?: unknown[];
    };
    if (s.constraints.length || s.regions.length || s.blocks?.length) return null;
    if (s.geometry.some((g) => g.construction || (g.type !== 'line' && g.type !== 'circle'))) return null;
    const number = (value: string | undefined) => (value !== undefined && parseNumber(value) !== null ? value : null);
    const circles: Contour['circles'] = [];
    for (const g of s.geometry.filter((x) => x.type === 'circle')) {
      const p = s.points[g.center ?? -1];
      if (!p || number(p.x) === null || number(p.y) === null || number(g.radius) === null) return null;
      circles.push({ x: p.x, y: p.y, r: g.radius! });
    }
    const lines = s.geometry.filter((x) => x.type === 'line');
    // The lines must be one chain that closes on itself in the order they are written.
    const closed = lines.every((l, i) => l.end === lines[(i + 1) % lines.length]!.start);
    if (!closed) return null;
    const vertices: Contour['vertices'] = [];
    for (const l of lines) {
      const p = s.points[l.start ?? -1];
      if (!p || number(p.x) === null || number(p.y) === null) return null;
      vertices.push({ x: p.x, y: p.y });
    }
    return { vertices, circles };
  } catch {
    return null;
  }
}

/** The placement of a cut or hole, or null while it is incomplete. */
function placementOf(f: FeatureForm): FeaturePlacement | null {
  const u = parseNumber(f.u);
  const v = parseNumber(f.v);
  if (u === null || v === null) return null;
  if (f.plane === 'face') {
    const face = f.face ? pickRef(f.face) : f.keptFace;
    return face ? { face, u, v } : null;
  }
  if (f.plane === 'kept') return f.keptPlacement ? { ...f.keptPlacement, face: null, u, v } : null;
  const offset = parseNumber(f.offset);
  if (offset === null) return null;
  const frame = PLANES[f.plane];
  const origin: [number, number, number] = [0, 0, 0];
  origin[frame.axis] = offset;
  return { origin, normal: frame.normal, x: frame.x, u, v };
}

const text = (value: number) => String(value);

/** The assembly plane of a placement without a face, 'kept' for any other frame. */
function planeOf(p: FeaturePlacement): { plane: FeaturePlane; offset: string } {
  const same = (a: readonly number[] | undefined, b: readonly number[]) => !!a && a.every((x, i) => Math.abs(x - b[i]!) < 1e-9);
  for (const plane of ['xy', 'xz', 'yz'] as const) {
    const frame = PLANES[plane];
    const origin = p.origin ?? [0, 0, 0];
    if (same(p.normal, frame.normal) && same(p.x, frame.x) && origin.every((x, i) => i === frame.axis || Math.abs(x) < 1e-9))
      return { plane, offset: text(origin[frame.axis]!) };
  }
  return { plane: 'kept', offset: '0' };
}

/** The form of an existing feature, for editing: the inverse of featureSpec. */
export function featureForm(f: AssemblyFeatureInfo): FeatureForm {
  const onFace = !!f.placement.face;
  const contour = f.sketch ? sketchContour(f.sketch) : null;
  const { plane, offset } = onFace ? { plane: 'face' as const, offset: '0' } : planeOf(f.placement);
  return {
    ...DEFAULT_FEATURE,
    kind: f.kind,
    plane,
    offset,
    contour: contour ?? EMPTY_CONTOUR,
    keptFace: f.placement.face ?? null,
    keptEdges: f.edges,
    keptPlacement: onFace ? null : f.placement,
    keptSketch: f.sketch && !contour ? f.sketch : null,
    name: f.name,
    suppressed: f.suppressed,
    targets: f.targets.map(pathKey),
    u: text(f.placement.u ?? 0),
    v: text(f.placement.v ?? 0),
    profile: f.profile,
    width: text(f.width),
    height: text(f.height),
    diameter: text(f.diameter),
    depth: text(f.depth),
    holeType: f.holeType,
    headDiameter: text(f.headDiameter),
    headDepth: text(f.headDepth),
    headAngle: text(f.headAngle),
    radius: text(f.radius),
    distance: text(f.distance),
  };
}

/** The specification of an assembly feature, or null while the form is incomplete. */
export function featureSpec(f: FeatureForm): AssemblyFeatureSpec | null {
  // Name and suppression are sent only for an edited feature.
  const kept = f.name === null ? {} : { name: f.name, suppressed: f.suppressed };
  if (f.kind === 'fillet' || f.kind === 'chamfer') {
    const size = parseNumber(f.kind === 'fillet' ? f.radius : f.distance);
    const edges = [...f.keptEdges, ...f.edges.map(pickRef)];
    if (edges.length === 0 || size === null || size <= 0) return null;
    return f.kind === 'fillet' ? { ...kept, kind: f.kind, edges, radius: size } : { ...kept, kind: f.kind, edges, distance: size };
  }
  const placement = placementOf(f);
  const depth = parseNumber(f.depth);
  if (f.targets.length === 0 || !placement || depth === null || depth < 0) return null;
  const base: AssemblyFeatureSpec = { ...kept, kind: f.kind, targets: f.targets.map(pathOf), placement, depth };
  if (f.kind === 'cut') {
    if (f.profile === 'sketch') {
      const sketch = f.keptSketch ?? contourSketch(f.contour);
      return sketch ? { ...base, profile: 'sketch', sketch } : null;
    }
    if (f.profile === 'circle') {
      const diameter = parseNumber(f.diameter);
      return diameter !== null && diameter > 0 ? { ...base, profile: 'circle', diameter } : null;
    }
    const width = parseNumber(f.width);
    const height = parseNumber(f.height);
    return width !== null && width > 0 && height !== null && height > 0 ? { ...base, profile: 'rectangle', width, height } : null;
  }
  const diameter = parseNumber(f.diameter);
  if (diameter === null || diameter <= 0) return null;
  const spec: AssemblyFeatureSpec = { ...base, holeType: f.holeType, diameter };
  if (f.holeType === 'simple') return spec;
  const headDiameter = parseNumber(f.headDiameter);
  if (headDiameter === null || headDiameter <= diameter) return null;
  if (f.holeType === 'counterbore') {
    const headDepth = parseNumber(f.headDepth);
    return headDepth !== null && headDepth > 0 ? { ...spec, headDiameter, headDepth } : null;
  }
  const headAngle = parseNumber(f.headAngle);
  return headAngle !== null && headAngle > 0 && headAngle < 180 ? { ...spec, headDiameter, headAngle } : null;
}

export interface SeriesForm {
  thread: string;
  row: string;
  tappedLast: boolean;
  threadDepth: string;
  face: OpsPick | null;
  u: string;
  v: string;
  /** Parts of the stack, from the screw head to the tip. */
  parts: string[];
}

export const DEFAULT_SERIES: SeriesForm = {
  thread: '8',
  row: '2',
  tappedLast: true,
  threadDepth: '0',
  face: null,
  u: '0',
  v: '0',
  parts: [],
};

export const SERIES_THREADS = [3, 4, 5, 6, 8, 10, 12, 16, 20, 24];

export function seriesSpec(f: SeriesForm): HoleSeriesSpec | null {
  const thread = parseNumber(f.thread);
  const row = parseNumber(f.row);
  const threadDepth = parseNumber(f.threadDepth);
  const u = parseNumber(f.u);
  const v = parseNumber(f.v);
  if (thread === null || row === null || threadDepth === null || threadDepth < 0 || u === null || v === null) return null;
  if (!f.face || f.parts.length === 0) return null;
  return {
    thread,
    row,
    tappedLast: f.tappedLast,
    threadDepth,
    start: { face: pickRef(f.face), u, v },
    parts: f.parts.map(pathOf),
  };
}

export interface FastenerForm {
  screw: string;
  washers: boolean;
  nut: boolean;
  protrusion: string;
  engagement: string;
}

export const DEFAULT_SMART: FastenerForm = { screw: 'ISO 4017', washers: true, nut: true, protrusion: '2', engagement: '1' };

/** Bolts and screws of the fastener library; the names are the designations the assembly module takes. */
export function smartScrews(catalog: readonly FastenerStandardInfo[]): string[] {
  return catalog.filter((s) => s.kind === 'hex-bolt' || s.kind === 'socket-head-screw').map((s) => s.designation);
}

/** Washer or nut of the same family (GOST or ISO) as the screw. */
function companion(catalog: readonly FastenerStandardInfo[], screw: string, kind: 'plain-washer' | 'hex-nut'): string {
  const gost = catalog.find((s) => s.designation === screw)?.gost ?? false;
  return catalog.find((s) => s.kind === kind && s.gost === gost)?.designation ?? '';
}

/** A tapped series takes no nut: the screw is driven into the last part. */
export function fastenerSpec(f: FastenerForm, tapped: boolean, catalog: readonly FastenerStandardInfo[]): SeriesFastenerSpec | null {
  const protrusionPitches = parseNumber(f.protrusion);
  const engagement = parseNumber(f.engagement);
  if (protrusionPitches === null || engagement === null || !smartScrews(catalog).includes(f.screw)) return null;
  const washer = f.washers ? companion(catalog, f.screw, 'plain-washer') : '';
  const nut = !tapped && f.nut ? companion(catalog, f.screw, 'hex-nut') : '';
  return { screw: f.screw, nut, headWasher: washer, nutWasher: nut ? washer : '', protrusionPitches, engagement };
}

/**
 * Axes of the sketch of a cut on the plane of the operation (docs/assembly/ASSEMBLY_FEATURES.md, 1.1): the keys of the
 * words the editor hint names ('X', 'Y', 'Z' of the assembly, 'faceX', 'faceY' of the frame of a face).
 */
export function planeAxes(plane: FeaturePlane): { x: 'X' | 'Y' | 'faceX'; y: 'Y' | 'Z' | 'faceY' } {
  if (plane === 'xy') return { x: 'X', y: 'Y' };
  if (plane === 'xz') return { x: 'X', y: 'Z' };
  if (plane === 'yz') return { x: 'Y', y: 'Z' };
  return { x: 'faceX', y: 'faceY' };
}
