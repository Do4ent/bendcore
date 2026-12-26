// Logic of the "skeleton and layout" panel (docs/assembly/SKELETON.md, docs/ui/ASSEMBLY_UI.md): the publications
// that can be used by an operation, the specification of a part from the skeleton, the sweep summary. Tested by
// src/ui/assembly/__tests__/skeleton.test.tsx.

import type {
  AssemblyState,
  LayoutInfo,
  LayoutSweepResult,
  OccurrenceInfo,
  PartFromSkeletonSpec,
  PublicationSummaryInfo,
  PublicationViolationInfo,
} from '../../wasm/bendcore_assembly_api.mjs';

export interface SkeletonSource {
  occurrence: number;
  name: string;
  skeleton: boolean;
  publications: PublicationSummaryInfo[];
}

/** Top-level components whose part publishes geometry; skeletons first. */
export function publishingSources(state: AssemblyState): SkeletonSource[] {
  const out: SkeletonSource[] = [];
  for (const o of state.occurrences as OccurrenceInfo[]) {
    const def = state.definitions.find((d) => d.id === o.definition);
    if (!def || def.publications.length === 0) continue;
    out.push({ occurrence: o.id, name: o.name, skeleton: def.skeleton, publications: def.publications });
  }
  return out.sort((a, b) => Number(b.skeleton) - Number(a.skeleton));
}

export function publicationsOfKind(source: SkeletonSource | undefined, kinds: readonly string[]): PublicationSummaryInfo[] {
  return source?.publications.filter((p) => kinds.includes(p.kind)) ?? [];
}

export interface SkeletonPartForm {
  name: string;
  source: number | null;
  sketch: string;
  upTo: string;
  distance: string;
  linked: boolean;
}

export const DEFAULT_SKELETON_PART: SkeletonPartForm = { name: '', source: null, sketch: '', upTo: '', distance: '10', linked: true };

/** The request for a new part; null while a required field is missing or the distance is not positive. */
export function partFromSkeletonSpec(form: SkeletonPartForm): PartFromSkeletonSpec | null {
  if (form.source === null || !form.sketch) return null;
  const spec: PartFromSkeletonSpec = { name: form.name.trim(), skeleton: form.source, sketch: form.sketch, linked: form.linked };
  if (form.upTo) return { ...spec, upTo: form.upTo };
  const distance = Number(form.distance.replace(',', '.'));
  if (!Number.isFinite(distance) || distance <= 0) return null;
  return { ...spec, distance };
}

export interface SweepForm {
  from: string;
  to: string;
  steps: string;
}

export function sweepArgs(form: SweepForm): { from: number; to: number; steps: number } | null {
  const num = (s: string) => Number(s.replace(',', '.'));
  const from = num(form.from);
  const to = num(form.to);
  const steps = num(form.steps);
  if (!Number.isFinite(from) || !Number.isFinite(to) || !Number.isInteger(steps) || steps < 1 || steps > 720) return null;
  return { from, to, steps };
}

export function sweepSummary(sweep: LayoutSweepResult): { key: 'complete' | 'locked'; steps: number; at: string } {
  return sweep.complete
    ? { key: 'complete', steps: sweep.steps.length, at: '' }
    : { key: 'locked', steps: sweep.steps.length, at: (sweep.failedAt ?? 0).toFixed(2) };
}

/** Size of the planes and axes of a skeleton definition, mm; null for a part that is not a skeleton. */
export function skeletonSizeOf(definition: { skeleton: boolean; skeletonSize: number | null }): number | null {
  return definition.skeleton ? (definition.skeletonSize ?? 100) : null;
}

/** Violations that have one covering publication: "rebind all" takes these. */
export function rebindable(violations: readonly PublicationViolationInfo[]): (PublicationViolationInfo & { suggested: string })[] {
  return violations.filter((v): v is PublicationViolationInfo & { suggested: string } => v.category === 'direct' && v.suggested !== '');
}

/**
 * "instance:level" pairs of the field of levels, separated by commas or spaces ("2:1, 3:-1"); an empty text is no
 * levels, a text that does not parse is null (the button stays off).
 */
export function levelsFromText(text: string): Record<number, number> | null {
  const out: Record<number, number> = {};
  for (const item of text.split(/[,;\s]+/).filter((x) => x !== '')) {
    const m = /^(\d+):(-?\d+)$/.exec(item);
    if (!m) return null;
    out[Number(m[1])] = Number(m[2]);
  }
  return out;
}

/** Components of the layout that stand outside the top level: the layout does not drive them. */
export function outsideBindings(layout: LayoutInfo): LayoutInfo['bindings'] {
  return layout.bindings.filter((b) => b.outside);
}
