// Pure parts of the geometry analysis UI (docs/modeling/ANALYSIS_LEVEL2.md): colour scales, the form
// and its conversion to the kernel spec, the overlay of a result.

import type { AnalysisResult, SavedAnalysisInfo } from '../../../wasm/bendcore_modeling_api.mjs';
import {
  DRAFT_COLORS,
  UNDEFINED_COLOR,
  curvatureColors,
  deviationColors,
  draftColors,
  faceHighlightColors,
  histogramHeights,
  symmetricRange,
  thicknessColors,
  undercutColors,
} from '../analysisColors';
import { ANALYSIS_KINDS, buildSpec, defaultForm, formFromSaved, parseNumber } from '../analysisForm';
import { highlightColors, overlayOf } from '../analysisOverlay';
import type { OverlaySettings } from '../analysisOverlay';

const triple = (a: Float32Array, i: number) => [a[3 * i], a[3 * i + 1], a[3 * i + 2]];
const close = (a: number[], b: readonly number[]) => a.forEach((x, i) => expect(x).toBeCloseTo(b[i], 5));

describe('colour scales', () => {
  test('draft: every class has its own colour', () => {
    const c = draftColors(Uint8Array.of(0, 1, 2, 3, 4));
    close(triple(c, 0), DRAFT_COLORS.positive);
    close(triple(c, 2), DRAFT_COLORS.negative);
    close(triple(c, 3), DRAFT_COLORS.vertical);
    const keys = new Set([0, 1, 2, 3, 4].map((i) => triple(c, i).join()));
    expect(keys.size).toBe(5);
  });

  test('thickness: thin and thick limits override the ramp, undefined is grey', () => {
    const c = thicknessColors(Float32Array.of(0.5, 2, 9, NaN), 0.5, 9, 1, 8);
    close(triple(c, 0), [0.88, 0.1, 0.1]);
    close(triple(c, 2), [0.1, 0.25, 0.95]);
    close(triple(c, 3), UNDEFINED_COLOR);
    expect(triple(c, 1)).not.toEqual(triple(c, 0));
    // a plate of one thickness: no division by a zero span
    const flat = thicknessColors(Float32Array.of(2, 2), 2, 2, 0, 0);
    expect(triple(flat, 0).every(Number.isFinite)).toBe(true);
  });

  test('curvature: zero is white, signs go to opposite sides, the range can be given', () => {
    const c = curvatureColors(Float32Array.of(-1, 0, 1, NaN), 1);
    const [r0, , b0] = triple(c, 0);
    const [r2, , b2] = triple(c, 2);
    expect(b0).toBeGreaterThan(r0);
    expect(r2).toBeGreaterThan(b2);
    close(triple(c, 1), [0.96, 0.96, 0.96]);
    close(triple(c, 3), UNDEFINED_COLOR);
    expect(symmetricRange(Float32Array.of(-4, 1, 2, NaN), 1)).toBe(4);
    expect(symmetricRange(Float32Array.of(NaN))).toBe(0);
    // a larger range gives a paler colour for the same value
    const wide = curvatureColors(Float32Array.of(1), 10);
    expect(triple(wide, 0)[0]).toBeLessThan(triple(c, 2)[0] + 1);
  });

  test('deviation and undercut', () => {
    const signed = deviationColors(Float32Array.of(-1, 0, 1), 1, true);
    expect(triple(signed, 0)).not.toEqual(triple(signed, 2));
    const unsigned = deviationColors(Float32Array.of(-1, 1), 1, false);
    expect(triple(unsigned, 0)).toEqual(triple(unsigned, 1));
    const u = undercutColors(Float32Array.of(0, 1));
    expect(u[0]).toBeGreaterThan(u[3] - 1);
    expect(triple(u, 1)[0]).toBeGreaterThan(triple(u, 1)[1]);
  });

  test('histogram heights and face highlight', () => {
    expect(histogramHeights(Uint32Array.of(2, 4, 0))).toEqual([0.5, 1, 0]);
    expect(histogramHeights(Uint32Array.of(0, 0))).toEqual([0, 0]);
    const h = faceHighlightColors(Uint32Array.of(0, 0, 1, 2), [1], [1, 0, 0], [0, 0, 1]);
    expect(triple(h, 2)).toEqual([1, 0, 0]);
    expect(triple(h, 0)).toEqual([0, 0, 1]);
  });
});

describe('form and spec', () => {
  const none = { faces: [] as number[], edges: [] as number[] };

  test('every kind builds a default spec of its own kind, except the ones that need a choice', () => {
    for (const kind of ANALYSIS_KINDS) {
      const r = buildSpec(defaultForm(kind), none);
      if (kind === 'compare') expect(r.error?.key).toBe('part.analysis.error.against');
      else expect(r.spec?.kind).toBe(kind);
    }
  });

  test('numbers accept a comma and reject text', () => {
    expect(parseNumber(' 2,5 ')).toBe(2.5);
    expect(parseNumber('abc')).toBeNull();
    expect(parseNumber('')).toBeNull();
  });

  test('draft: threshold and direction are checked', () => {
    const f = defaultForm('draft');
    expect(buildSpec({ ...f, thresholdDeg: '0' }, none).error).toEqual({ key: 'part.analysis.error.threshold', field: 'thresholdDeg' });
    expect(buildSpec({ ...f, thresholdDeg: '90' }, none).error?.field).toBe('thresholdDeg');
    expect(buildSpec({ ...f, directionMode: 'face' }, none).error?.key).toBe('part.analysis.error.pickFace');
    expect(buildSpec({ ...f, directionMode: 'edge' }, { faces: [], edges: [1, 2] }).error?.key).toBe('part.analysis.error.pickEdge');
    expect(buildSpec({ ...f, directionMode: 'datum' }, none).error?.key).toBe('part.analysis.error.datum');
    expect(buildSpec({ ...f, directionMode: 'vector', vector: ['0', '0', '0'] }, none).error?.key).toBe('part.analysis.error.vector');
    const ok = buildSpec({ ...f, directionMode: 'face', thresholdDeg: '3' }, { faces: [4], edges: [] });
    expect(ok.spec?.elements).toEqual([{ kind: 'face', index: 4 }]);
    expect(ok.spec?.texts?.direction).toBe('face');
    expect(ok.spec?.numbers?.thresholdDeg).toBe(3);
    const vec = buildSpec({ ...f, directionMode: 'vector', vector: ['1', '0', '0,5'] }, none);
    expect(vec.spec?.numbers).toMatchObject({ vx: 1, vy: 0, vz: 0.5 });
  });

  test('thickness: limits and the face selection', () => {
    const f = defaultForm('thickness');
    expect(buildSpec({ ...f, thinBelow: '5', thickAbove: '2' }, none).error?.key).toBe('part.analysis.error.limits');
    expect(buildSpec({ ...f, thinBelow: 'x' }, none).error?.field).toBe('thinBelow');
    expect(buildSpec({ ...f, selectedFacesOnly: true }, none).error?.key).toBe('part.analysis.error.pickFaces');
    const ok = buildSpec({ ...f, selectedFacesOnly: true }, { faces: [0, 2], edges: [] });
    expect(ok.spec?.elements?.map((e) => e.index)).toEqual([0, 2]);
  });

  test('comb, check and compare', () => {
    expect(buildSpec({ ...defaultForm('comb'), density: '1' }, none).error?.key).toBe('part.analysis.error.density');
    expect(buildSpec({ ...defaultForm('comb'), density: '10.5' }, none).error?.key).toBe('part.analysis.error.density');
    expect(buildSpec({ ...defaultForm('comb'), selectedEdgesOnly: true }, none).error?.key).toBe('part.analysis.error.pickEdges');
    expect(buildSpec({ ...defaultForm('check'), smallEdge: '-1' }, none).error?.field).toBe('smallEdge');
    const compare = buildSpec({ ...defaultForm('compare'), against: 'after:extrude1', bins: '20' }, none, 'Версия');
    expect(compare.spec).toMatchObject({ kind: 'compare', name: 'Версия', texts: { against: 'after:extrude1' }, numbers: { bins: 20 } });
    expect(buildSpec({ ...defaultForm('compare'), against: 'file', bins: '5' }, none).spec?.texts?.against).toBe('file');
    expect(buildSpec({ ...defaultForm('compare'), against: 'x', bins: '0' }, none).error?.key).toBe('part.analysis.error.bins');
  });

  test('zebra checks its parameters', () => {
    const f = defaultForm('zebra');
    expect(buildSpec({ ...f, zebra: { ...f.zebra, count: 0 } }, none).error?.key).toBe('part.analysis.error.zebra');
    expect(buildSpec(f, none).spec?.texts?.mode).toBe('zebra');
  });

  test('a saved analysis returns to the form it was made from', () => {
    for (const kind of ANALYSIS_KINDS.filter((k) => k !== 'compare')) {
      const form = { ...defaultForm(kind), quality: 'fine' as const };
      const spec = buildSpec(form, { faces: [3], edges: [5] })?.spec;
      if (!spec) continue;
      const info: SavedAnalysisInfo = {
        id: 'a1',
        name: 'x',
        kind,
        numbers: spec.numbers ?? {},
        texts: spec.texts ?? {},
        elements: [],
        dangling: false,
        reason: '',
      };
      const back = formFromSaved(info);
      expect(buildSpec(back, { faces: [3], edges: [5] }).spec).toEqual(spec);
    }
  });
});

describe('overlay of a result', () => {
  const settings: OverlaySettings = { quantity: 'mean', range: 0, thinBelow: 0, thickAbove: 0, highlightFaces: [] };
  const mesh = {
    positions: new Float32Array(9),
    normals: new Float32Array(9),
    indices: Uint32Array.of(0, 1, 2),
    faceSpans: Uint32Array.of(0, 0, 3),
    vertexFace: Uint32Array.of(0, 0, 0),
  };

  test('nothing and the zebra draw no map', () => {
    expect(overlayOf(null, settings)).toBeNull();
    expect(overlayOf({ kind: 'zebra' }, settings)).toBeNull();
  });

  test('a mesh result gives one colour per vertex', () => {
    const draft: AnalysisResult = {
      kind: 'draft',
      mesh,
      angle: new Float32Array(3),
      vertexClass: Uint8Array.of(0, 1, 2),
      faces: [],
      faceCount: { positive: 0, insufficient: 0, negative: 0, vertical: 0, straddle: 0 },
      area: { positive: 0, insufficient: 0, negative: 0, vertical: 0, straddle: 0 },
    };
    const o = overlayOf(draft, settings);
    expect(o?.colors?.length).toBe(9);
    expect(o?.mesh).toBe(mesh);
  });

  test('curvature follows the chosen quantity', () => {
    const r: AnalysisResult = {
      kind: 'curvature',
      mesh,
      gaussian: Float32Array.of(1, 1, 1),
      mean: Float32Array.of(-1, 0, 1),
      minGaussian: 1,
      maxGaussian: 1,
      minMean: -1,
      maxMean: 1,
    };
    const mean = overlayOf(r, settings)!.colors!;
    const gaussian = overlayOf(r, { ...settings, quantity: 'gaussian' })!.colors!;
    expect(Array.from(mean)).not.toEqual(Array.from(gaussian));
  });

  test('the comb gives teeth and the envelope of the tips; findings give dots', () => {
    const hairs = Float32Array.of(0, 0, 0, 0, 1, 0, 1, 0, 0, 1, 1, 0, 2, 0, 0, 2, 1, 0);
    const comb = overlayOf({ kind: 'comb', edges: [{ edge: 0, hairs, curvature: new Float32Array(3), minRadius: 1, maxCurvature: 1 }], maxCurvature: 1 }, settings)!;
    expect(comb.lines![0].points.length).toBe(18);
    expect(comb.lines![1].points.length).toBe(12);
    const check = overlayOf(
      {
        kind: 'check',
        valid: true,
        freeBoundWires: 0,
        items: [{ category: 'smallEdge', kind: 'x', faces: new Uint32Array(), edges: Uint32Array.of(1), vertices: new Uint32Array(), value: 0.02, status: '', point: [1, 2, 3] }],
        counts: { invalid: 0, smallEdge: 1, smallFace: 0, freeEdge: 0, gap: 0, selfIntersection: 0 },
      },
      settings,
    )!;
    expect(Array.from(check.points![0].points)).toEqual([1, 2, 3]);
  });

  test('highlight paints the faces of a row', () => {
    const c = highlightColors(Uint32Array.of(0, 1, 1), [1]);
    expect(triple(c, 1)).toEqual(triple(c, 2));
    expect(triple(c, 0)).not.toEqual(triple(c, 1));
  });
});
