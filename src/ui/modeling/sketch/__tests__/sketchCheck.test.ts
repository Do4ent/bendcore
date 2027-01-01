// Check of a sketch for a feature (sketchCheck.ts): the matrix "sketch x operation" on hand-made kernel
// solutions whose answers follow from the geometry (a 40 x 20 rectangle, crossing diagonals, a revolve
// axis with the profile on one and on both sides).

import type { SketchProfileIssue, SketchSolution, SketchSolvedCurve, SketchSolvedRegion } from '../../../../wasm/bendcore_modeling_api.mjs';
import { CHECK_FEATURES, checkSketchForFeature } from '../sketchCheck';

const line = (entity: number, x0: number, y0: number, x1: number, y1: number, construction = false): SketchSolvedCurve => ({
  entity,
  type: 'line',
  construction,
  projection: -1,
  defined: true,
  polyline: new Float64Array([x0, y0, x1, y1]),
  midpoint: [(x0 + x1) / 2, (y0 + y1) / 2],
});

/** Closed rectangle x0..x1, y0..y1: lines 1 (bottom), 2 (right), 3 (top), 4 (left). */
function rect(x0: number, y0: number, x1: number, y1: number, first = 1): SketchSolvedCurve[] {
  return [line(first, x0, y0, x1, y0), line(first + 1, x1, y0, x1, y1), line(first + 2, x1, y1, x0, y1), line(first + 3, x0, y1, x0, y0)];
}

const region = (entities: number[], selected = true, holes: number[][] = []): SketchSolvedRegion =>
  ({ index: 0, entities, holes, area: 1, depth: 0, material: true, selected, selector: entities[0], positions: new Float32Array(), indices: new Uint32Array() }) as SketchSolvedRegion;

const issue = (kind: string, entities: number[], x: number, y: number): SketchProfileIssue => ({ kind, entities, location: [x, y], detail: kind });

interface Spec {
  curves: SketchSolvedCurve[];
  regions?: SketchSolvedRegion[];
  issues?: SketchProfileIssue[];
  pathIssues?: SketchProfileIssue[];
  pathError?: string | null;
  error?: string | null;
  selectedRegions?: number[];
  solved?: boolean;
}

function solution(s: Spec): SketchSolution {
  const hasProfile = s.curves.some((c) => !c.construction);
  return {
    converged: s.solved !== false,
    status: s.solved === false ? 'conflict' : 'solved',
    curves: s.curves,
    profile:
      s.solved === false
        ? null
        : { hasProfile, issues: s.issues ?? [], regions: s.regions ?? [], error: s.error ?? null, pathIssues: s.pathIssues ?? s.issues ?? [], pathError: s.pathError ?? null },
    sketch: { points: [], geometry: [], constraints: [], regions: s.selectedRegions ?? [] },
  } as unknown as SketchSolution;
}

const closedRect = (): Spec => ({ curves: rect(0, 0, 40, 20), regions: [region([1, 2, 3, 4])] });
/** The rectangle without its top side: one chain with two free ends. */
const openRect = (): Spec => ({
  curves: [rect(0, 0, 40, 20)[0], rect(0, 0, 40, 20)[1], rect(0, 0, 40, 20)[3]],
  issues: [issue('open contour', [1, 2, 4], 0, 20)],
  pathIssues: [issue('open contour', [1, 2, 4], 0, 20)],
});
const crossing = (): Spec => ({
  curves: [line(1, 0, 0, 10, 10), line(2, 0, 10, 10, 0)],
  issues: [issue('open contour', [1], 0, 0), issue('open contour', [2], 0, 10)],
  pathIssues: [issue('intersection', [1, 2], 5, 5)],
  pathError: 'two curves cross',
});

describe('checkSketchForFeature', () => {
  it('the closed rectangle 40 x 20 suits an extrude and a loft section', () => {
    expect(checkSketchForFeature(solution(closedRect()), 'extrude')).toEqual([]);
    expect(checkSketchForFeature(solution(closedRect()), 'loft-section')).toEqual([]);
  });

  it('without a side: exactly one open contour for the extrude, with the curves and the place of the free end', () => {
    const out = checkSketchForFeature(solution(openRect()), 'extrude');
    expect(out).toHaveLength(1);
    expect(out[0]).toMatchObject({ code: 'open-contour', entities: [1, 2, 4], location: [0, 20] });
    expect(checkSketchForFeature(solution(openRect()), 'loft-section')).toHaveLength(1);
  });

  it('the same open chain is a valid sweep path (an open end is allowed)', () => {
    expect(checkSketchForFeature(solution(openRect()), 'sweep-path')).toEqual([]);
  });

  it('crossing diagonals: no path (intersection at (5, 5)), no closed profile (open ends)', () => {
    const path = checkSketchForFeature(solution(crossing()), 'sweep-path');
    expect(path).toHaveLength(1);
    expect(path[0]).toMatchObject({ code: 'intersection', entities: [1, 2], location: [5, 5] });
    expect(checkSketchForFeature(solution(crossing()), 'extrude').map((i) => i.code)).toEqual(['open-contour', 'open-contour']);
  });

  it('a path of separate chains: the builder error is reported once the issues are clear', () => {
    const two: Spec = { curves: [line(1, 0, 0, 10, 0), line(2, 20, 0, 30, 0)], issues: [], pathError: 'the sketch path consists of several separate chains' };
    expect(checkSketchForFeature(solution(two), 'sweep-path').map((i) => i.code)).toEqual(['path-chains']);
    expect(checkSketchForFeature(solution({ ...two, pathError: 'something else' }), 'sweep-path').map((i) => i.code)).toEqual(['path-error']);
  });

  it('selected regions make a path sketch wrong', () => {
    const out = checkSketchForFeature(solution({ ...openRect(), selectedRegions: [4] }), 'sweep-path');
    expect(out.map((i) => i.code)).toEqual(['path-regions']);
    expect(out[0].entities).toEqual([4]);
  });

  it('an unsolved sketch and an empty sketch are reported for every operation', () => {
    for (const f of CHECK_FEATURES) {
      expect(checkSketchForFeature(solution({ ...closedRect(), solved: false }), f, { axisEntity: 5 }).map((i) => i.code)).toEqual(['unsolved']);
      expect(checkSketchForFeature(solution({ curves: [line(5, 0, 0, 0, 10, true)] }), f, { axisEntity: 5 }).map((i) => i.code)).toEqual(['no-curves']);
    }
  });

  it('a profile error of the kernel (a region that cannot be selected) is shown as it is', () => {
    const out = checkSketchForFeature(solution({ ...closedRect(), error: 'sketch entity 9 is not on the outer contour of any region' }), 'extrude');
    expect(out).toEqual([{ code: 'profile-error', entities: [], location: null, detail: 'sketch entity 9 is not on the outer contour of any region' }]);
  });

  describe('revolve', () => {
    const axis = line(5, 0, -10, 0, 40, true);
    it('the profile x in [5, 15] next to the axis x = 0: no problems', () => {
      const s = { curves: [...rect(5, 0, 15, 20), axis], regions: [region([1, 2, 3, 4])] };
      expect(checkSketchForFeature(solution(s), 'revolve', { axisEntity: 5 })).toEqual([]);
    });

    it('the profile x in [-3, 7] crosses the axis: the part that goes less far from the axis (3 against 7) is reported with its farthest place', () => {
      const s = { curves: [...rect(-3, 0, 7, 20), axis], regions: [region([1, 2, 3, 4])] };
      const out = checkSketchForFeature(solution(s), 'revolve', { axisEntity: 5 });
      expect(out).toHaveLength(1);
      expect(out[0].code).toBe('axis-crossed');
      // The intrusion to the left is 3, to the right 7: the left part is the one that crosses; it has vertices on lines 1, 3 and 4.
      expect(out[0].entities).toEqual([1, 3, 4]);
      expect(Math.abs(out[0].location![0])).toBe(3);
    });

    it('no axis, a curve that is not a line, and a profile lying on the axis', () => {
      const s = { curves: [...rect(5, 0, 15, 20), axis], regions: [region([1, 2, 3, 4])] };
      expect(checkSketchForFeature(solution(s), 'revolve').map((i) => i.code)).toEqual(['axis-missing']);
      expect(checkSketchForFeature(solution(s), 'revolve', { axisEntity: 99 }).map((i) => i.code)).toEqual(['axis-missing']);
      const onAxis = { curves: [line(1, 0, 0, 0, 10), line(2, 0, 10, 0, 20), axis], regions: [region([1, 2])] };
      expect(checkSketchForFeature(solution(onAxis), 'revolve', { axisEntity: 5 }).map((i) => i.code)).toEqual(['axis-on-profile']);
    });

    it('only the curves of the selected regions count', () => {
      const s = { curves: [...rect(5, 0, 15, 20), ...rect(-8, 0, -2, 20, 6), axis], regions: [region([1, 2, 3, 4], true), region([6, 7, 8, 9], false)] };
      // The second rectangle is on the other side but not selected: the selected one is on one side only.
      expect(checkSketchForFeature(solution(s), 'revolve', { axisEntity: 5 })).toEqual([]);
      const both = { ...s, regions: [region([1, 2, 3, 4], true), region([6, 7, 8, 9], true)] };
      expect(checkSketchForFeature(solution(both), 'revolve', { axisEntity: 5 }).map((i) => i.code)).toEqual(['axis-crossed']);
    });
  });

  describe('loft section: one face of the selected regions', () => {
    it('two separate selected regions are two faces, regions sharing a curve are one face, a hole does not add one', () => {
      const two = { curves: [...rect(0, 0, 10, 10), ...rect(20, 0, 30, 10, 5)], regions: [region([1, 2, 3, 4]), region([5, 6, 7, 8])] };
      const out = checkSketchForFeature(solution(two), 'loft-section');
      expect(out).toHaveLength(1);
      expect(out[0]).toMatchObject({ code: 'loft-regions', detail: '2' });
      const shared = { curves: [...rect(0, 0, 10, 10), line(5, 10, 0, 20, 0), line(6, 20, 0, 20, 10), line(7, 20, 10, 10, 10)], regions: [region([1, 2, 3, 4]), region([5, 6, 7, 2])] };
      expect(checkSketchForFeature(solution(shared), 'loft-section')).toEqual([]);
      const holed = { curves: [...rect(0, 0, 10, 10), ...rect(3, 3, 6, 6, 5)], regions: [region([1, 2, 3, 4], true, [[5, 6, 7, 8]]), region([5, 6, 7, 8], false)] };
      expect(checkSketchForFeature(solution(holed), 'loft-section')).toEqual([]);
    });

    it('no selected region at all is not one face', () => {
      const s = { ...closedRect(), regions: [region([1, 2, 3, 4], false)] };
      expect(checkSketchForFeature(solution(s), 'loft-section')).toMatchObject([{ code: 'loft-regions', detail: '0' }]);
    });
  });
});
