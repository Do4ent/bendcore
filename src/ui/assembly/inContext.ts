// Logic of the "part in context" panel (docs/assembly/IN_CONTEXT.md, docs/ui/ASSEMBLY_UI.md): the specification of
// a new part from the form and the picked faces, the choice of the links of an operation. Tested by
// src/ui/assembly/__tests__/inContext.test.ts.

import type {
  AdaptiveParameterInfo,
  AssemblyState,
  ContextLinkInfo,
  DependencyCycleInfo,
  ExternalLinkInfo,
  GeometryRef,
  NewPartInContextSpec,
} from '../../wasm/bendcore_assembly_api.mjs';

export interface NewPartForm {
  name: string;
  profile: 'rectangle' | 'circle';
  /** Rectangle width / circle diameter, mm. */
  width: string;
  height: string;
  distance: string;
  outward: boolean;
  /** Build up to the picked face of another component instead of the distance. */
  upTo: boolean;
}

export const DEFAULT_NEW_PART: NewPartForm = {
  name: '',
  profile: 'rectangle',
  width: '20',
  height: '10',
  distance: '10',
  outward: true,
  upTo: false,
};

/** The element of a picked face as a mate-style reference. */
export function faceRef(ref: { path: number[]; kind?: string; index: number }): GeometryRef {
  return { path: ref.path, kind: 'face', index: ref.index } as GeometryRef;
}

function positive(text: string): number | null {
  const v = Number(text.replace(',', '.'));
  return Number.isFinite(v) && v > 0 ? v : null;
}

/**
 * The specification of the new part. null with a reason key when the form or the picks are not enough:
 * 'assembly.context.need.face', '.size', '.distance', '.limit'.
 */
export function newPartSpec(
  form: NewPartForm,
  base: { path: number[]; index: number } | null,
  limit: { path: number[]; index: number } | null,
): { spec: NewPartInContextSpec } | { missing: string } {
  if (!base) return { missing: 'assembly.context.need.face' };
  const width = positive(form.width);
  const height = form.profile === 'rectangle' ? positive(form.height) : 1;
  if (width === null || height === null) return { missing: 'assembly.context.need.size' };
  const spec: NewPartInContextSpec = {
    face: faceRef(base),
    profile: form.profile,
    width,
    outward: form.outward,
  };
  if (form.name.trim()) spec.name = form.name.trim();
  if (form.profile === 'rectangle') spec.height = height;
  if (form.upTo) {
    if (!limit) return { missing: 'assembly.context.need.limit' };
    spec.upTo = faceRef(limit);
  } else {
    const distance = positive(form.distance);
    if (distance === null) return { missing: 'assembly.context.need.distance' };
    spec.distance = distance;
  }
  return { spec };
}

/** Links of one part by their state: the order of the list (lost, stale, broken, frozen, current). */
const STATE_ORDER: Record<string, number> = { lost: 0, stale: 1, broken: 2, frozen: 3, current: 4 };

export function sortedLinks<T extends { state: string; reference: string }>(links: readonly T[]): T[] {
  return [...links].sort((a, b) => (STATE_ORDER[a.state] ?? 9) - (STATE_ORDER[b.state] ?? 9) || a.reference.localeCompare(b.reference));
}

/** Definitions whose rebuild is waiting (a stale link). */
export function staleDefinitions(state: Pick<AssemblyState, 'externalLinks'>): number[] {
  return [...new Set((state.externalLinks ?? []).filter((l) => l.state === 'stale').map((l) => l.definition))];
}

/** Which operations a link allows now: a locked link keeps its freeze / break / remove, a broken one cannot be frozen. */
export function linkActions(link: Pick<ContextLinkInfo | ExternalLinkInfo, 'frozen' | 'locked' | 'broken'>): {
  freeze: boolean;
  unfreeze: boolean;
  lock: boolean;
  unlock: boolean;
  break: boolean;
  remove: boolean;
} {
  return {
    freeze: !link.frozen && !link.broken && !link.locked,
    unfreeze: link.frozen && !link.locked,
    lock: !link.locked,
    unlock: link.locked,
    break: !link.broken && !link.locked,
    remove: !link.locked,
  };
}

/** The face links of a part (what "up to face" and the datum plane at an offset accept). */
export function faceLinks(links: readonly ContextLinkInfo[]): ContextLinkInfo[] {
  return links.filter((l) => l.kind === 'face' && !l.lost);
}

export function edgeLinks(links: readonly ContextLinkInfo[]): ContextLinkInfo[] {
  return links.filter((l) => l.kind === 'edges' && !l.lost);
}

/** A part with adaptive parameters (the assembly drives their values). */
export interface AdaptivePart {
  definition: number;
  name: string;
  parameters: AdaptiveParameterInfo[];
}

/** The parts of the assembly that have adaptive parameters, in the order of the definitions. */
export function adaptiveParts(state: Pick<AssemblyState, 'definitions'>): AdaptivePart[] {
  return (state.definitions ?? [])
    .filter((d) => (d.adaptive?.length ?? 0) > 0)
    .map((d) => ({ definition: d.id, name: d.name, parameters: d.adaptive ?? [] }));
}

/** The value of an adaptive parameter for the tree hint: "L = 50 mm", or only the name when it is not a number. */
export function adaptiveText(parameters: readonly AdaptiveParameterInfo[]): string {
  return parameters
    .map((a) => (a.value === null ? a.variable : `${a.variable} = ${Number(a.value.toFixed(4))}`))
    .join(', ');
}

/** The chain of a dependency cycle as text: "Rod → Lug → Rod". Empty without a cycle. */
export function cycleText(cycle: DependencyCycleInfo | null | undefined): string {
  if (!cycle || cycle.chain.length === 0) return '';
  return [cycle.chain[0]!.providerName, ...cycle.chain.map((e) => e.dependentName)].join(' → ');
}

/**
 * The bounds of an adaptive parameter from the two fields: an empty field is no bound. null: a field that is not a
 * number, or the lower bound above the upper one.
 */
export function adaptiveBounds(min: string, max: string): { min?: number; max?: number } | null {
  const read = (text: string): number | undefined | null => {
    const t = text.trim().replace(',', '.');
    if (t === '') return undefined;
    const v = Number(t);
    return Number.isFinite(v) ? v : null;
  };
  const lo = read(min);
  const hi = read(max);
  if (lo === null || hi === null) return null;
  if (lo !== undefined && hi !== undefined && lo > hi) return null;
  const out: { min?: number; max?: number } = {};
  if (lo !== undefined) out.min = lo;
  if (hi !== undefined) out.max = hi;
  return out;
}
