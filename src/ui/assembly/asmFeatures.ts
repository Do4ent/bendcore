// Logic of the "assembly features" and "hole series" panels (docs/assembly/ASSEMBLY_FEATURES.md): the list of
// parts that can be machined, the specifications sent to the assembly module. Tested by
// src/ui/assembly/__tests__/asmFeatures.test.tsx.

import type {
  AssemblyFeatureKind,
  AssemblyFeatureSpec,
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

export interface FeatureForm {
  kind: AssemblyFeatureKind;
  targets: string[];
  face: OpsPick | null;
  edges: OpsPick[];
  u: string;
  v: string;
  profile: 'rectangle' | 'circle';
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

/** The specification of an assembly feature, or null while the form is incomplete. */
export function featureSpec(f: FeatureForm): AssemblyFeatureSpec | null {
  if (f.kind === 'fillet' || f.kind === 'chamfer') {
    const size = parseNumber(f.kind === 'fillet' ? f.radius : f.distance);
    if (f.edges.length === 0 || size === null || size <= 0) return null;
    const edges = f.edges.map(pickRef);
    return f.kind === 'fillet' ? { kind: f.kind, edges, radius: size } : { kind: f.kind, edges, distance: size };
  }
  const u = parseNumber(f.u);
  const v = parseNumber(f.v);
  const depth = parseNumber(f.depth);
  if (f.targets.length === 0 || !f.face || u === null || v === null || depth === null || depth < 0) return null;
  const base: AssemblyFeatureSpec = {
    kind: f.kind,
    targets: f.targets.map(pathOf),
    placement: { face: pickRef(f.face), u, v },
    depth,
  };
  if (f.kind === 'cut') {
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
