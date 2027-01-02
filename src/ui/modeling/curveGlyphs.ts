// Spatial curves of the part shown in the viewport (docs/modeling/CURVES_LEVEL2.md): every built
// curve node (helix, curve through points, projected, intersection, composite and equation curve)
// gives one glyph made of the node's polylines; the node picked in the tree is drawn highlighted.

import type { FeatureView } from '../../wasm/bendcore_modeling_api.mjs';
import type { CurveGlyph } from '../kernel/KernelViewport';

const BUILT = new Set(['ok', 'warning']);

export function curveGlyphs(features: readonly FeatureView[], selectedId: string | null = null): CurveGlyph[] {
  const out: CurveGlyph[] = [];
  for (const f of features) {
    const c = f.curve;
    if (!c || !BUILT.has(f.state) || c.polylines.length === 0) continue;
    out.push({ id: f.id, polylines: c.polylines, selected: f.id === selectedId });
  }
  return out;
}
