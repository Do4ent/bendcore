// Panels of the patterns of level 2 (docs/modeling/PATTERNS_LEVEL2.md): by curve, by sketch points,
// by table, region fill, variational; and the skip / mirror fields of every pattern. The kernel
// catalog lists every parameter, option, slot, link and table of the type; this module says which of
// them belong to the modes chosen in the form and which inputs are still missing. The panel shows
// only the fields of the modes, the document keeps the rest at its defaults.

import type { FeatureTypeSpec } from '../../wasm/bendcore_modeling_api.mjs';
import type { FeatureForm } from './featureForm';
import type { Translate } from '../app/i18n';

export const PATTERN_LEVEL2_TYPES = ['CurvePattern', 'SketchPointPattern', 'TablePattern', 'FillPattern', 'VariationalPattern'] as const;

/** Every pattern type that carries the skip / mirror tables (the old ones and the new ones). */
export const INSTANCE_TYPES = ['LinearPattern', 'CircularPattern', 'BodyLinearPattern', 'BodyCircularPattern', ...PATTERN_LEVEL2_TYPES] as const;

export const isInstanceType = (type: string): boolean => (INSTANCE_TYPES as readonly string[]).includes(type);

export interface PatternHidden {
  parameters: ReadonlySet<string>;
  options: ReadonlySet<string>;
  references: ReadonlySet<string>;
  links: ReadonlySet<string>;
  tables: ReadonlySet<string>;
}

const opt = (form: FeatureForm, name: string, fallback: string): string => form.options[name] ?? fallback;

/** Fields that do not belong to the modes of the form; null for a type that is not a pattern. */
export function patternHidden(type: string, form: FeatureForm): PatternHidden | null {
  if (!isInstanceType(type)) return null;
  const parameters = new Set<string>();
  const options = new Set<string>();
  const references = new Set<string>();
  const links = new Set<string>();
  const tables = new Set<string>();
  const mirror = opt(form, 'mirror', 'none');
  if (mirror !== 'listed') tables.add('mirrorList');
  if (mirror === 'none') options.add('mirrorAxis');
  if ((PATTERN_LEVEL2_TYPES as readonly string[]).includes(type)) {
    if (type !== 'VariationalPattern') {
      if (opt(form, 'what', 'feature') !== 'body') {
        references.add('bodies');
        options.add('merge');
      }
      if (opt(form, 'anchor', type === 'CurvePattern' ? 'first' : 'centroid') !== 'vertex') references.add('anchorVertex');
    } else {
      references.add('bodies');
      references.add('anchorVertex');
    }
  }
  if (type === 'CurvePattern') {
    if (opt(form, 'path', 'sketch') === 'sketch') references.add('pathEdges');
    else links.add('pathSketch');
    if (opt(form, 'spacing', 'count') === 'count') parameters.add('distance');
    else parameters.add('count');
    if (opt(form, 'orientation', 'translate') !== 'faceNormal') references.add('normalFace');
  }
  if (type === 'FillPattern' && opt(form, 'layout', 'square') !== 'concentric') options.add('orientation');
  if (type === 'FillPattern' && opt(form, 'layout', 'square') === 'concentric') parameters.add('pitch2');
  return { parameters, options, references, links, tables };
}

/** The spec of a pattern type reduced to the fields of the form's modes (other types are unchanged). */
export function patternVisibleSpec(spec: FeatureTypeSpec, form: FeatureForm): FeatureTypeSpec {
  const h = patternHidden(spec.type, form);
  if (!h) return spec;
  return {
    ...spec,
    parameters: spec.parameters.filter((p) => !h.parameters.has(p.name)),
    options: spec.options.filter((o) => !h.options.has(o.name)),
    references: spec.references.filter((r) => !h.references.has(r.name)),
    links: spec.links.filter((l) => !h.links.has(l.name)),
    tables: (spec.tables ?? []).filter((x) => !h.tables.has(x.name)),
  };
}

/** Inputs the modes need that are still empty, as messages of the panel. */
export function patternMissing(type: string, form: FeatureForm, slotLabel: (s: string) => string, t: Translate): string[] {
  const out: string[] = [];
  if (!isInstanceType(type)) return out;
  const need = (slot: string) => {
    if ((form.references[slot] ?? []).length === 0) out.push(t('part.panel.missingLink', { slot: slotLabel(slot) }));
  };
  const hidden = patternHidden(type, form);
  const shown = (slot: string) => slot in form.references && !hidden?.references.has(slot);
  if (shown('anchorVertex')) need('anchorVertex');
  if (type !== 'VariationalPattern' && shown('bodies')) need('bodies');
  if (type === 'CurvePattern') {
    if (opt(form, 'path', 'sketch') === 'sketch' && !form.links.pathSketch) out.push(t('part.panel.missingLink', { slot: slotLabel('pathSketch') }));
    if (shown('pathEdges')) need('pathEdges');
    if (shown('normalFace')) need('normalFace');
  }
  const rowsOf = (name: string) => form.tables?.[name]?.rows.length ?? 0;
  if (type === 'TablePattern' && rowsOf('points') === 0) out.push(t('part.pattern.needRows', { table: slotLabel('points') }));
  if (type === 'VariationalPattern' && rowsOf('instances') === 0) out.push(t('part.pattern.needRows', { table: slotLabel('instances') }));
  return out;
}
