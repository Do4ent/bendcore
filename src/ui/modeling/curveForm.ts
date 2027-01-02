// Panels of the curves of level 2 (docs/modeling/CURVES_LEVEL2.md, B2a): Helix, CurveThroughPoints,
// ProjectedCurve, IntersectionCurve, CompositeCurve, EquationCurve, SplitLine, Spring, ModeledThread, and
// the curve choice of Sweep and CurvePattern. The kernel catalog lists every parameter, option, slot, link
// and table of a type; this module says which of them belong to the modes chosen in the form, which inputs
// are still missing and which link slot a curve picked in the viewport goes to.

import type { FeatureTypeSpec, FeatureView } from '../../wasm/bendcore_modeling_api.mjs';
import type { FeatureForm } from './featureForm';
import type { Translate } from '../app/i18n';

export const CURVE_NODE_TYPES = ['Helix', 'CurveThroughPoints', 'ProjectedCurve', 'IntersectionCurve', 'CompositeCurve', 'EquationCurve'] as const;
export const CURVE_OPERATION_TYPES = ['SplitLine', 'Spring', 'ModeledThread'] as const;
export const CURVE_LEVEL2_TYPES = [...CURVE_NODE_TYPES, ...CURVE_OPERATION_TYPES] as const;

export const isCurveNodeType = (type: string): boolean => (CURVE_NODE_TYPES as readonly string[]).includes(type);

export interface CurveHidden {
  parameters: ReadonlySet<string>;
  options: ReadonlySet<string>;
  references: ReadonlySet<string>;
  links: ReadonlySet<string>;
  tables: ReadonlySet<string>;
}

const opt = (form: FeatureForm, name: string, fallback: string): string => form.options[name] ?? fallback;

/** Axis choice of Helix and Spring: the reference and the link that the option needs. */
function axisHidden(form: FeatureForm, references: Set<string>, links: Set<string>): void {
  const axis = opt(form, 'axis', 'Z');
  if (axis !== 'face') references.add('axisFace');
  if (axis !== 'edge') references.add('axisEdge');
  if (axis !== 'datum') links.add('axisDatum');
  if (axis !== 'sketch') links.add('axisSketch');
}

/** Fields of the form's modes to hide; null for a type that has no modes of curves. */
export function curveHidden(type: string, form: FeatureForm): CurveHidden | null {
  const parameters = new Set<string>();
  const options = new Set<string>();
  const references = new Set<string>();
  const links = new Set<string>();
  const tables = new Set<string>();
  const done = (): CurveHidden => ({ parameters, options, references, links, tables });
  if (type === 'Helix' || type === 'Spring') {
    const definition = opt(form, 'definition', 'pitchTurns');
    if (definition === 'pitchTurns' || definition === 'spiral') parameters.add('height');
    if (definition === 'heightPitch') parameters.add('turns');
    if (definition === 'heightTurns') parameters.add('pitch');
    if (definition === 'spiral') parameters.add('taperAngle');
    axisHidden(form, references, links);
    if (type === 'Helix') {
      if (opt(form, 'start', 'angle') !== 'vertex') {
        references.add('startVertex');
      } else {
        parameters.add('radius');
        parameters.add('startAngle');
      }
    }
    return done();
  }
  if (type === 'CurveThroughPoints') {
    const source = opt(form, 'source', 'table');
    if (source === 'vertices') tables.add('curvePoints');
    if (source === 'table') references.add('vertices');
    return done();
  }
  if (type === 'ProjectedCurve') {
    const source = opt(form, 'source', 'sketch');
    const target = opt(form, 'target', 'faces');
    if (source !== 'sketch') links.add('sourceSketch');
    if (source !== 'curve') links.add('sourceCurve');
    if (source !== 'edges') references.add('sourceEdges');
    if (target !== 'faces') references.add('targetFaces');
    if (target !== 'sketch') links.add('targetSketch');
    if (target !== 'plane') {
      options.add('plane');
      parameters.add('offset');
    }
    if (target !== 'plane' || opt(form, 'plane', 'XY') !== 'face') references.add('planeFace');
    if (target !== 'plane' || opt(form, 'plane', 'XY') !== 'datum') links.add('planeDatum');
    if (opt(form, 'direction', 'auto') !== 'datum') links.add('directionAxis');
    return done();
  }
  if (type === 'IntersectionCurve') {
    const faces = opt(form, 'mode', 'faces') === 'faces';
    if (!faces) {
      references.add('faces1');
      references.add('faces2');
    } else {
      options.add('plane');
      parameters.add('offset');
    }
    if (faces || opt(form, 'plane', 'XY') !== 'face') references.add('planeFace');
    if (faces || opt(form, 'plane', 'XY') !== 'datum') links.add('planeDatum');
    return done();
  }
  if (type === 'Sweep') {
    if (opt(form, 'path', 'sketch') !== 'sketch') links.add('pathSketch');
    if (opt(form, 'path', 'sketch') !== 'curve') links.add('pathCurve');
    if (opt(form, 'guide', 'sketch') !== 'sketch') links.add('guideSketch');
    if (opt(form, 'guide', 'sketch') !== 'curve') links.add('guideCurve');
    return done();
  }
  if (type === 'CurvePattern') {
    if (opt(form, 'path', 'sketch') !== 'curve') links.add('pathCurve');
    return done();
  }
  return null;
}

/** The spec of a type reduced to the fields of the form's modes (other types are unchanged). */
export function curveVisibleSpec(spec: FeatureTypeSpec, form: FeatureForm): FeatureTypeSpec {
  const h = curveHidden(spec.type, form);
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
export function curveMissing(type: string, form: FeatureForm, slotLabel: (s: string) => string, t: Translate): string[] {
  const out: string[] = [];
  const hidden = curveHidden(type, form);
  if (!hidden) return out;
  const link = (slot: string) => {
    if (!hidden.links.has(slot) && !form.links[slot]) out.push(t('part.panel.missingLink', { slot: slotLabel(slot) }));
  };
  const ref = (slot: string) => {
    if (slot in form.references && !hidden.references.has(slot) && (form.references[slot] ?? []).length === 0)
      out.push(t('part.panel.missingLink', { slot: slotLabel(slot) }));
  };
  const rows = form.tables?.curvePoints?.rows.length ?? 0;
  switch (type) {
    case 'Helix':
    case 'Spring':
      ref('axisFace');
      ref('axisEdge');
      link('axisDatum');
      link('axisSketch');
      ref('startVertex');
      break;
    case 'CurveThroughPoints':
      if (!hidden.tables.has('curvePoints') && rows === 0) out.push(t('part.pattern.needRows', { table: slotLabel('curvePoints') }));
      ref('vertices');
      break;
    case 'ProjectedCurve':
      link('sourceSketch');
      link('sourceCurve');
      ref('sourceEdges');
      ref('targetFaces');
      link('targetSketch');
      ref('planeFace');
      link('planeDatum');
      link('directionAxis');
      break;
    case 'IntersectionCurve':
      ref('faces1');
      ref('faces2');
      ref('planeFace');
      link('planeDatum');
      break;
    case 'CompositeCurve': {
      const hasLink = Object.entries(form.links).some(([slot, id]) => /^curve\d$/.test(slot) && id);
      if (!hasLink && (form.references.edges ?? []).length === 0) out.push(t('part.curves.needCurves'));
      break;
    }
    case 'Sweep':
      link('pathCurve');
      link('guideCurve');
      break;
    case 'CurvePattern':
      link('pathCurve');
      break;
    default:
      break;
  }
  return out;
}

/**
 * Link slot of the open panel that takes the curve node `id` picked in the viewport: the first
 * visible slot that accepts its type and is still empty (else the first visible one that accepts it).
 * null: no slot takes it, the pick only selects the node.
 */
export function linkSlotForCurve(spec: FeatureTypeSpec, form: FeatureForm, features: readonly FeatureView[], position: number, id: string): string | null {
  const node = features.find((f) => f.id === id);
  if (!node || node.index >= position) return null;
  const shown = curveVisibleSpec(spec, form).links.filter((l) => l.types.includes(node.type));
  const empty = shown.find((l) => !form.links[l.name]);
  return (empty ?? shown[0])?.name ?? null;
}
