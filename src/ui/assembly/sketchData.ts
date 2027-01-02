// Sketch data of the editors the assembly page opens (SketchHost): parsing of the JSON text the document gives.

import type { SketchData } from '../../wasm/bendcore_modeling_api.mjs';

/** The empty sketch of a new layout or contour. */
export const EMPTY_SKETCH: SketchData = { points: [], geometry: [], constraints: [], regions: [] };

/** Sketch data of a JSON text (null, or text that is not a sketch: the empty sketch). */
export function parseSketch(text: string | null | undefined): SketchData {
  if (!text) return EMPTY_SKETCH;
  try {
    const parsed = JSON.parse(text) as Partial<SketchData>;
    if (!parsed || !Array.isArray(parsed.points) || !Array.isArray(parsed.geometry)) return EMPTY_SKETCH;
    return { ...parsed, points: parsed.points, geometry: parsed.geometry, constraints: parsed.constraints ?? [], regions: parsed.regions ?? [] } as SketchData;
  } catch {
    return EMPTY_SKETCH;
  }
}
