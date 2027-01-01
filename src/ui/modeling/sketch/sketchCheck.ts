// Check of a sketch for a feature (docs/modeling/SKETCH_EDIT_TOOLS.md, "Проверка эскиза для элемента"):
// a pure function over the kernel solution of the sketch that lists what would make the chosen
// operation refuse the sketch. Every rule repeats a check of the kernel, with the place it comes from:
//   extrude   Extrude / Cut, also thin-walled: the sketch node builds a profile (SketchProfile::build: any
//             profile issue is an error; regions must be selectable) and the operation needs a closed
//             profile face (FEATURES.md: the thin wall needs a closed profile face, "незамкнутый контур");
//   revolve   the same, plus the axis (a line of the sketch, option axis = entity) and the profile on one
//             side of it: "profile crosses the revolve axis", "profile lies on the revolve axis"
//             (revolve.cpp: 33 samples per edge, tolerance 1e-6 mm);
//   sweep-path   buildSketchPath: one chain in strict mode (crossing, branching, overlap and degenerate
//             curves are errors, an open end is allowed), and the sketch node of an open contour takes no
//             selected regions ("an open-contour sketch has no regions to select");
//   loft-section   a closed profile with exactly one face of the selected regions (loft: "must have
//             exactly one region").
// Other operations are not listed: their rules were not confirmed in the kernel code.

import type { SketchProfileIssue, SketchSolution, SketchSolvedCurve, SketchSolvedRegion } from '../../../wasm/bendcore_modeling_api.mjs';

export const CHECK_FEATURES = ['extrude', 'revolve', 'sweep-path', 'loft-section'] as const;
export type CheckFeature = (typeof CHECK_FEATURES)[number];

export type CheckCode =
  | 'unsolved'
  | 'no-curves'
  | 'open-contour'
  | 'degenerate'
  | 'duplicate-id'
  | 'overlap'
  | 'self-intersection'
  | 'branching'
  | 'intersection'
  | 'profile-error'
  | 'axis-missing'
  | 'axis-crossed'
  | 'axis-on-profile'
  | 'path-regions'
  | 'path-chains'
  | 'path-error'
  | 'loft-regions';

export interface CheckIssue {
  code: CheckCode;
  /** curves to highlight (entity ids of the sketch) */
  entities: number[];
  /** where to look at, in sketch coordinates (null: no single place) */
  location: [number, number] | null;
  /** text of the kernel or a number (count of faces) for the message */
  detail: string;
}

export interface CheckOptions {
  /** revolve: entity id of the axis line */
  axisEntity?: number;
}

const KIND_CODES: Record<string, CheckCode> = {
  'duplicate id': 'duplicate-id',
  'degenerate curve': 'degenerate',
  'open contour': 'open-contour',
  branching: 'branching',
  intersection: 'intersection',
  overlap: 'overlap',
  'self-intersection': 'self-intersection',
  'empty profile': 'no-curves',
};

const fromProfileIssue = (i: SketchProfileIssue): CheckIssue => ({
  code: KIND_CODES[i.kind] ?? 'profile-error',
  entities: [...i.entities],
  location: i.location ?? null,
  detail: i.detail || i.kind,
});

/** A problem the kernel named by its profile issue kind (repair-sketch lists what it could not repair this way). */
export const checkIssueOfKind = (kind: string, entities: number[], x: number, y: number, detail = ''): CheckIssue => ({
  code: KIND_CODES[kind] ?? 'profile-error',
  entities: [...entities],
  location: [x, y],
  detail: detail || kind,
});

/** Issues of the closed profile (the sketch node: SketchProfile::build) or the reason there is none. */
function closedIssues(sol: SketchSolution): CheckIssue[] {
  const p = sol.profile;
  if (!p) return [{ code: 'unsolved', entities: [], location: null, detail: sol.status }];
  if (!p.hasProfile) return [{ code: 'no-curves', entities: [], location: null, detail: '' }];
  const out = p.issues.map(fromProfileIssue);
  if (p.error) out.push({ code: 'profile-error', entities: [], location: null, detail: p.error });
  return out;
}

/** Entities of the selected regions (outer contours and holes). */
function selectedEntities(regions: SketchSolvedRegion[]): Set<number> {
  const out = new Set<number>();
  for (const r of regions) {
    if (!r.selected) continue;
    for (const e of r.entities) out.add(e);
    for (const loop of r.holes) for (const e of loop) out.add(e);
  }
  return out;
}

/** Revolve: the axis and the side of the profile (revolve.cpp). */
function axisIssues(sol: SketchSolution, axisEntity: number | undefined): CheckIssue[] {
  const axis = sol.curves.find((c) => c.entity === axisEntity);
  if (!axis || axis.type !== 'line' || axis.polyline.length < 4) {
    return [{ code: 'axis-missing', entities: [], location: null, detail: axisEntity === undefined ? '' : String(axisEntity) }];
  }
  const n = axis.polyline.length;
  const ax = axis.polyline[0];
  const ay = axis.polyline[1];
  const dx = axis.polyline[n - 2] - ax;
  const dy = axis.polyline[n - 1] - ay;
  const len = Math.hypot(dx, dy);
  if (len === 0) return [{ code: 'axis-missing', entities: [axis.entity], location: [ax, ay], detail: String(axis.entity) }];
  const side = (x: number, y: number) => (dx * (y - ay) - dy * (x - ax)) / len;
  const inProfile = selectedEntities(sol.profile?.regions ?? []);
  const curves: SketchSolvedCurve[] = sol.curves.filter((c) => !c.construction && (inProfile.size === 0 || inProfile.has(c.entity)));
  const tol = 1e-6;
  let dmin = 0;
  let dmax = 0;
  let first = true;
  for (const c of curves) {
    for (let i = 0; i + 1 < c.polyline.length; i += 2) {
      const d = side(c.polyline[i], c.polyline[i + 1]);
      if (first) dmin = dmax = d;
      first = false;
      dmin = Math.min(dmin, d);
      dmax = Math.max(dmax, d);
    }
  }
  if (first || Math.max(Math.abs(dmin), Math.abs(dmax)) <= tol) {
    return [{ code: 'axis-on-profile', entities: [axis.entity], location: [ax, ay], detail: '' }];
  }
  if (dmin < -tol && dmax > tol) {
    // The side that goes less far from the axis is the part that crosses it.
    const sides = { neg: { e: new Set<number>(), at: [0, 0] as [number, number], far: 0 }, pos: { e: new Set<number>(), at: [0, 0] as [number, number], far: 0 } };
    for (const c of curves) {
      for (let i = 0; i + 1 < c.polyline.length; i += 2) {
        const x = c.polyline[i];
        const y = c.polyline[i + 1];
        const d = side(x, y);
        if (Math.abs(d) <= tol) continue;
        const s = d < 0 ? sides.neg : sides.pos;
        s.e.add(c.entity);
        if (Math.abs(d) > s.far) {
          s.far = Math.abs(d);
          s.at = [x, y];
        }
      }
    }
    const minority = sides.neg.far <= sides.pos.far ? sides.neg : sides.pos;
    return [{ code: 'axis-crossed', entities: [...minority.e].sort((a, b) => a - b), location: minority.at, detail: String(axis.entity) }];
  }
  return [];
}

/** Number of faces the selected regions make: regions that share a curve merge into one face. */
function faceCount(regions: SketchSolvedRegion[]): number {
  const selected = regions.filter((r) => r.selected);
  const parent = selected.map((_, i) => i);
  const find = (i: number): number => (parent[i] === i ? i : (parent[i] = find(parent[i])));
  const owner = new Map<number, number>();
  selected.forEach((r, i) => {
    const all = [...r.entities, ...r.holes.flat()];
    for (const e of all) {
      const j = owner.get(e);
      if (j === undefined) owner.set(e, i);
      else parent[find(i)] = find(j);
    }
  });
  return new Set(selected.map((_, i) => find(i))).size;
}

/**
 * Problems of the sketch for the operation; empty: the sketch suits it. `solution` comes from
 * `solveSketch(..., { paths: true })` for 'sweep-path' (the strict path diagnostics).
 */
export function checkSketchForFeature(solution: SketchSolution, feature: CheckFeature, options: CheckOptions = {}): CheckIssue[] {
  if (feature === 'sweep-path') {
    const p = solution.profile;
    if (!p) return [{ code: 'unsolved', entities: [], location: null, detail: solution.status }];
    if (!p.hasProfile) return [{ code: 'no-curves', entities: [], location: null, detail: '' }];
    const out = (p.pathIssues ?? []).filter((i) => i.kind !== 'open contour').map(fromProfileIssue);
    if (solution.sketch.regions.length > 0) out.push({ code: 'path-regions', entities: [...solution.sketch.regions], location: null, detail: '' });
    if (out.length === 0 && p.pathError) {
      out.push({ code: /separate chains/.test(p.pathError) ? 'path-chains' : 'path-error', entities: [], location: null, detail: p.pathError });
    }
    return out;
  }
  const closed = closedIssues(solution);
  if (closed.length > 0) return closed;
  if (feature === 'revolve') return axisIssues(solution, options.axisEntity);
  if (feature === 'loft-section') {
    const count = faceCount(solution.profile?.regions ?? []);
    if (count !== 1) {
      const entities = [...selectedEntities(solution.profile?.regions ?? [])].sort((a, b) => a - b);
      return [{ code: 'loft-regions', entities, location: null, detail: String(count) }];
    }
  }
  return [];
}
