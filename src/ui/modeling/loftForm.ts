// Fields of the loft of level 2 and of the boundary operation (PART_LEVEL2_PLAN B3;
// docs/modeling/LOFT_BOUNDARY.md). The kernel catalog lists every parameter, option, reference slot and
// link slot; this module says which of them belong to the choices made in the form (the source of the
// guides, the end conditions, the continuity of a boundary curve) and which inputs are still missing.

import type { FeatureForm } from './featureForm';

const opt = (form: FeatureForm, name: string, fallback: string): string => form.options[name] ?? fallback;

/** Guide curves of a loft (link slots guide1..guide6 and guideCurve1..guideCurve6, reference slots guideEdges1..guideEdges6). */
export const LOFT_GUIDES = 6;
/** Curves of a boundary operation (link slots curve1..curve8, reference slots curve1Edges.., curve1Face..). */
export const BOUNDARY_CURVES = 8;

export interface LoftHidden {
  parameters: Set<string>;
  options: Set<string>;
  references: Set<string>;
  links: Set<string>;
}

const numbered = (prefix: string, count: number, suffix = ''): string[] =>
  Array.from({ length: count }, (_, i) => `${prefix}${i + 1}${suffix}`);

/** Fields of the form to hide, or null for a feature type that is not a loft or a boundary. */
export function loftHidden(type: string, form: FeatureForm): LoftHidden | null {
  const parameters = new Set<string>();
  const options = new Set<string>();
  const references = new Set<string>();
  const links = new Set<string>();
  if (type === 'Loft') {
    const guides = opt(form, 'guides', 'sketch');
    const centre = opt(form, 'centerline', 'none');
    for (const name of numbered('guideEdges', LOFT_GUIDES)) if (guides !== 'edges') references.add(name);
    for (const name of numbered('guide', LOFT_GUIDES)) if (guides !== 'sketch') links.add(name);
    // Curve nodes (3D sketch, helix, ...) as guides and centre line (B2b).
    for (const name of numbered('guideCurve', LOFT_GUIDES)) if (guides !== 'curve') links.add(name);
    if (centre !== 'edges') references.add('centerEdges');
    if (centre !== 'sketch') links.add('centerSketch');
    if (centre !== 'curve') links.add('centerCurve');
    for (const end of ['start', 'end']) {
      const condition = opt(form, `${end}Condition`, 'none');
      if (condition === 'none') parameters.add(`${end}Weight`);
      if (condition !== 'tangentFace' && condition !== 'curvatureFace') references.add(`${end}Support`);
    }
    return { parameters, options, references, links };
  }
  if (type === 'Boundary') {
    const loop = opt(form, 'boundaryLayout', 'network') === 'loop';
    if (opt(form, 'result', 'surface') === 'surface') options.add('mode');
    for (let i = 1; i <= BOUNDARY_CURVES; ++i) {
      const c = `curve${i}`;
      if (opt(form, `${c}Source`, 'sketch') !== 'edges') references.add(`${c}Edges`);
      if (opt(form, `${c}Source`, 'sketch') !== 'sketch') links.add(c);
      if (opt(form, `${c}Continuity`, 'G0') === 'G0') references.add(`${c}Face`);
      // The inner constraint curves of a loop have no condition to a face.
      if (loop && opt(form, `${c}Direction`, '1') === '2') {
        options.add(`${c}Continuity`);
        references.add(`${c}Face`);
      }
    }
    return { parameters, options, references, links };
  }
  return null;
}

/** Inputs the form's choices need, as groups of slots of which one must be filled ("link:<slot>" is a link). */
export function loftRequiredGroups(type: string, form: FeatureForm): string[][] | null {
  if (type === 'Loft') {
    const groups: string[][] = [];
    for (const end of ['start', 'end']) {
      const condition = opt(form, `${end}Condition`, 'none');
      if (condition === 'tangentFace' || condition === 'curvatureFace') groups.push([`${end}Support`]);
    }
    const centre = opt(form, 'centerline', 'none');
    if (centre === 'edges') groups.push(['centerEdges']);
    if (centre === 'sketch') groups.push(['link:centerSketch']);
    if (centre === 'curve') groups.push(['link:centerCurve']);
    return groups;
  }
  if (type === 'Boundary') {
    const loop = opt(form, 'boundaryLayout', 'network') === 'loop';
    const groups: string[][] = [
      [...numbered('link:curve', BOUNDARY_CURVES), ...numbered('curve', BOUNDARY_CURVES, 'Edges')],
    ];
    for (let i = 1; i <= BOUNDARY_CURVES; ++i) {
      const c = `curve${i}`;
      const inner = loop && opt(form, `${c}Direction`, '1') === '2';
      if (!inner && opt(form, `${c}Continuity`, 'G0') !== 'G0') groups.push([`${c}Face`]);
    }
    return groups;
  }
  return null;
}
