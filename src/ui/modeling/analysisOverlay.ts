/**
 * What the viewport draws of an analysis result (docs/modeling/ANALYSIS_LEVEL2.md): the colour map over
 * the vertices of the analysis mesh, the comb, the dots of the extremes and of the findings. Pure:
 * tested by src/ui/modeling/__tests__/analysisOverlay.test.ts.
 */

import type { AnalysisResult } from '../../wasm/bendcore_modeling_api.mjs';
import type { AnalysisOverlay } from '../kernel/KernelViewport';
import {
  curvatureColors,
  deviationColors,
  draftColors,
  faceHighlightColors,
  thicknessColors,
  undercutColors,
} from './analysisColors';

/** Values the user can change after the run without a new call to the kernel. */
export interface OverlaySettings {
  /** curvature: shown quantity and the range of the scale (0: automatic) */
  quantity: 'gaussian' | 'mean';
  range: number;
  /** thickness limits, mm (0: off) */
  thinBelow: number;
  thickAbove: number;
  /** faces drawn in colour on a grey model: findings of the check */
  highlightFaces: readonly number[];
}

export const COMB_COLOR = 0xd62828;
export const COMB_ENVELOPE_COLOR = 0x7a3fd1;
export const POINT_COLOR = 0xff3b30;

export function overlayOf(result: AnalysisResult | null, s: OverlaySettings): AnalysisOverlay | null {
  if (!result) return null;
  switch (result.kind) {
    case 'draft':
      return { mesh: result.mesh, colors: draftColors(result.vertexClass) };
    case 'thickness': {
      const extremes = result.min === null || result.max === null ? [] : [...result.minPoint, ...result.maxPoint];
      return {
        mesh: result.mesh,
        colors: thicknessColors(result.thickness, result.min ?? 0, result.max ?? 1, s.thinBelow, s.thickAbove),
        points: extremes.length > 0 ? [{ points: extremes, color: POINT_COLOR, size: 10 }] : [],
      };
    }
    case 'curvature':
      return { mesh: result.mesh, colors: curvatureColors(s.quantity === 'gaussian' ? result.gaussian : result.mean, s.range) };
    case 'compare': {
      return { mesh: result.mesh, colors: deviationColors(result.deviation, result.max, result.signed), points: [{ points: [...result.maxPoint], color: POINT_COLOR, size: 10 }] };
    }
    case 'undercut':
      return { mesh: result.mesh, colors: undercutColors(result.blocked) };
    case 'comb': {
      const teeth: number[] = [];
      const envelope: number[] = [];
      for (const edge of result.edges) {
        const h = edge.hairs;
        for (let i = 0; i < h.length; i += 6) teeth.push(h[i], h[i + 1], h[i + 2], h[i + 3], h[i + 4], h[i + 5]);
        // The tips joined: the envelope of the comb as segment pairs.
        for (let i = 6; i < h.length; i += 6) envelope.push(h[i - 3], h[i - 2], h[i - 1], h[i + 3], h[i + 4], h[i + 5]);
      }
      return { lines: [{ points: teeth, color: COMB_COLOR }, { points: envelope, color: COMB_ENVELOPE_COLOR }] };
    }
    case 'check': {
      const dots = result.items.flatMap((i) => [...i.point]);
      return { points: dots.length > 0 ? [{ points: dots, color: POINT_COLOR, size: 10 }] : [] };
    }
    case 'zebra':
      return null;
  }
}

/** Faces of the model painted over the grey base: the faces of a check finding or a face row of a list. */
export function highlightColors(vertexFace: ArrayLike<number>, faces: readonly number[]): Float32Array {
  return faceHighlightColors(vertexFace, faces, [0.95, 0.45, 0.1], [0.72, 0.76, 0.82]);
}
