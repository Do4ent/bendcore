/**
 * Form of the geometry analyses (docs/modeling/ANALYSIS_LEVEL2.md): the values of the panel as text,
 * their conversion to the spec of the kernel (AnalysisSpec) and back from a saved analysis. Pure: tested by
 * src/ui/modeling/__tests__/analysisForm.test.ts.
 */

import type { AnalysisKind, AnalysisSpec, SavedAnalysisInfo } from '../../wasm/bendcore_modeling_api.mjs';
import { DEFAULT_ZEBRA, zebraProblem } from '../kernel/zebra';
import type { ZebraParams } from '../kernel/zebra';

export const ANALYSIS_KINDS: readonly AnalysisKind[] = ['draft', 'thickness', 'curvature', 'comb', 'zebra', 'check', 'compare', 'undercut'];

export type DirectionMode = 'axis' | 'vector' | 'face' | 'edge' | 'datum';
export type Quality = 'coarse' | 'normal' | 'fine';

/** Deflections of the mesh the map is drawn on, mm and radians. */
export const QUALITY: Record<Quality, { linearDeflection: number; angularDeflection: number }> = {
  coarse: { linearDeflection: 0.5, angularDeflection: 0.7 },
  normal: { linearDeflection: 0.1, angularDeflection: 0.5 },
  fine: { linearDeflection: 0.03, angularDeflection: 0.3 },
};

export interface AnalysisForm {
  kind: AnalysisKind;
  quality: Quality;
  // draft and undercut
  directionMode: DirectionMode;
  axis: string;
  vector: [string, string, string];
  datum: string;
  thresholdDeg: string;
  bothSides: boolean;
  // thickness
  thinBelow: string;
  thickAbove: string;
  maxDistance: string;
  selectedFacesOnly: boolean;
  // curvature
  quantity: 'gaussian' | 'mean';
  range: string;
  // comb
  scale: string;
  density: string;
  selectedEdgesOnly: boolean;
  // zebra
  zebra: ZebraParams;
  // check
  smallEdge: string;
  smallFaceArea: string;
  gapTolerance: string;
  selfIntersection: boolean;
  // compare
  against: string;
  bins: string;
}

export function defaultForm(kind: AnalysisKind): AnalysisForm {
  return {
    kind,
    quality: 'normal',
    directionMode: 'axis',
    axis: '+Z',
    vector: ['0', '0', '1'],
    datum: '',
    thresholdDeg: '3',
    bothSides: true,
    thinBelow: '1',
    thickAbove: '0',
    maxDistance: '0',
    selectedFacesOnly: false,
    quantity: 'gaussian',
    range: '0',
    scale: '20',
    density: '60',
    selectedEdgesOnly: false,
    zebra: { ...DEFAULT_ZEBRA },
    smallEdge: '0.1',
    smallFaceArea: '0.01',
    gapTolerance: '0.1',
    selfIntersection: true,
    against: '',
    bins: '10',
  };
}

/** A number typed with a decimal point or comma; null when it is not one. */
export function parseNumber(text: string): number | null {
  const normalized = text.trim().replace(',', '.');
  if (normalized === '') return null;
  const v = Number(normalized);
  return Number.isFinite(v) ? v : null;
}

/** Problem of the form: a message key of part.analysis.error.* and the field, or a spec. */
export type BuildResult = { spec: AnalysisSpec; error?: undefined } | { spec?: undefined; error: { key: string; field: string } };

export interface SelectionIndices {
  faces: readonly number[];
  edges: readonly number[];
}

function bad(field: string, key = 'part.analysis.error.number'): BuildResult {
  return { error: { key, field } };
}

export function buildSpec(form: AnalysisForm, selection: SelectionIndices, name?: string): BuildResult {
  const numbers: Record<string, number> = { ...QUALITY[form.quality] };
  const texts: Record<string, string> = {};
  const elements: NonNullable<AnalysisSpec['elements']> = [];
  const need = (field: keyof AnalysisForm, min: number, strict = false, max = Infinity): number | null => {
    const v = parseNumber(String(form[field]));
    if (v === null || (strict ? v <= min : v < min) || v > max) return null;
    return v;
  };
  const direction = (): BuildResult | null => {
    texts.direction = form.directionMode;
    if (form.directionMode === 'axis') {
      texts.axis = form.axis;
    } else if (form.directionMode === 'vector') {
      const v = form.vector.map(parseNumber);
      if (v.some((x) => x === null) || v.every((x) => x === 0)) return bad('vector', 'part.analysis.error.vector');
      [numbers.vx, numbers.vy, numbers.vz] = v as number[];
    } else if (form.directionMode === 'face') {
      if (selection.faces.length !== 1) return bad('direction', 'part.analysis.error.pickFace');
      elements.push({ kind: 'face', index: selection.faces[0] });
    } else if (form.directionMode === 'edge') {
      if (selection.edges.length !== 1) return bad('direction', 'part.analysis.error.pickEdge');
      elements.push({ kind: 'edge', index: selection.edges[0] });
    } else {
      if (!form.datum) return bad('datum', 'part.analysis.error.datum');
      texts.datum = form.datum;
    }
    return null;
  };
  switch (form.kind) {
    case 'draft': {
      const threshold = need('thresholdDeg', 0, true, 89.99);
      if (threshold === null) return bad('thresholdDeg', 'part.analysis.error.threshold');
      numbers.thresholdDeg = threshold;
      const problem = direction();
      if (problem) return problem;
      break;
    }
    case 'undercut': {
      numbers.bothSides = form.bothSides ? 1 : 0;
      const problem = direction();
      if (problem) return problem;
      break;
    }
    case 'thickness': {
      const thin = need('thinBelow', 0);
      const thick = need('thickAbove', 0);
      const far = need('maxDistance', 0);
      if (thin === null) return bad('thinBelow');
      if (thick === null) return bad('thickAbove');
      if (far === null) return bad('maxDistance');
      if (thin > 0 && thick > 0 && thin >= thick) return bad('thickAbove', 'part.analysis.error.limits');
      Object.assign(numbers, { thinBelow: thin, thickAbove: thick, maxDistance: far });
      if (form.selectedFacesOnly) {
        if (selection.faces.length === 0) return bad('faces', 'part.analysis.error.pickFaces');
        for (const index of selection.faces) elements.push({ kind: 'face', index });
      }
      break;
    }
    case 'curvature':
      texts.quantity = form.quantity;
      if (need('range', 0) === null) return bad('range');
      break;
    case 'comb': {
      const scale = need('scale', 0, true);
      const density = need('density', 2, false, 5000);
      if (scale === null) return bad('scale');
      if (density === null || !Number.isInteger(density)) return bad('density', 'part.analysis.error.density');
      Object.assign(numbers, { scale, density });
      if (form.selectedEdgesOnly) {
        if (selection.edges.length === 0) return bad('edges', 'part.analysis.error.pickEdges');
        for (const index of selection.edges) elements.push({ kind: 'edge', index });
      }
      break;
    }
    case 'zebra': {
      const problem = zebraProblem(form.zebra);
      if (problem) return bad(problem === 'mode' ? 'mode' : problem, 'part.analysis.error.zebra');
      Object.assign(numbers, { count: form.zebra.count, width: form.zebra.width, angleDeg: form.zebra.angleDeg });
      texts.mode = form.zebra.mode;
      break;
    }
    case 'check': {
      const edge = need('smallEdge', 0);
      const area = need('smallFaceArea', 0);
      const gap = need('gapTolerance', 0);
      if (edge === null) return bad('smallEdge');
      if (area === null) return bad('smallFaceArea');
      if (gap === null) return bad('gapTolerance');
      Object.assign(numbers, { smallEdge: edge, smallFaceArea: area, gapTolerance: gap, selfIntersection: form.selfIntersection ? 1 : 0 });
      break;
    }
    case 'compare': {
      const bins = need('bins', 1, false, 1000);
      if (bins === null || !Number.isInteger(bins)) return bad('bins', 'part.analysis.error.bins');
      numbers.bins = bins;
      if (!form.against) return bad('against', 'part.analysis.error.against');
      // 'file': an imported body replaces the reference at the run (the spec is not saved).
      texts.against = form.against;
      break;
    }
  }
  const spec: AnalysisSpec = { kind: form.kind, numbers, texts };
  if (elements.length > 0) spec.elements = elements;
  if (name) spec.name = name;
  return { spec };
}

/** Form values of a saved analysis (the elements are taken from the selection when they are shown again). */
export function formFromSaved(info: SavedAnalysisInfo): AnalysisForm {
  const f = defaultForm(info.kind);
  const n = info.numbers;
  const tx = info.texts;
  const text = (v: number | undefined, fallback: string) => (v === undefined ? fallback : String(v));
  const q = (Object.keys(QUALITY) as Quality[]).find((k) => QUALITY[k].linearDeflection === n.linearDeflection);
  if (q) f.quality = q;
  f.directionMode = (tx.direction as DirectionMode | undefined) ?? 'axis';
  f.axis = tx.axis ?? '+Z';
  f.vector = [text(n.vx, '0'), text(n.vy, '0'), text(n.vz, '1')];
  f.datum = tx.datum ?? '';
  f.thresholdDeg = text(n.thresholdDeg, f.thresholdDeg);
  f.bothSides = n.bothSides === undefined ? true : n.bothSides !== 0;
  f.thinBelow = text(n.thinBelow, f.thinBelow);
  f.thickAbove = text(n.thickAbove, f.thickAbove);
  f.maxDistance = text(n.maxDistance, f.maxDistance);
  f.selectedFacesOnly = info.kind === 'thickness' && info.elements.length > 0;
  f.quantity = tx.quantity === 'mean' ? 'mean' : 'gaussian';
  f.scale = text(n.scale, f.scale);
  f.density = text(n.density, f.density);
  f.selectedEdgesOnly = info.kind === 'comb' && info.elements.length > 0;
  f.zebra = {
    mode: tx.mode === 'isophote' ? 'isophote' : 'zebra',
    count: n.count ?? DEFAULT_ZEBRA.count,
    width: n.width ?? DEFAULT_ZEBRA.width,
    angleDeg: n.angleDeg ?? DEFAULT_ZEBRA.angleDeg,
  };
  f.smallEdge = text(n.smallEdge, f.smallEdge);
  f.smallFaceArea = text(n.smallFaceArea, f.smallFaceArea);
  f.gapTolerance = text(n.gapTolerance, f.gapTolerance);
  f.selfIntersection = n.selfIntersection === undefined ? true : n.selfIntersection !== 0;
  f.against = tx.against ?? '';
  f.bins = text(n.bins, f.bins);
  return f;
}
