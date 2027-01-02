// Fields of the surface features (PART_LEVEL2_PLAN B4a; docs/modeling/SURFACES.md): which fields of the
// panel belong to the choices made in the form (the contour of a planar surface, the continuity of a fill,
// the result of an extrusion, the result of a knit) and which inputs are still missing.

import type { FeatureForm } from './featureForm';

const opt = (form: FeatureForm, name: string, fallback: string): string => form.options[name] ?? fallback;

/** Types of the surface features of the ribbon group "Поверхности". */
export const SURFACE_TYPES = [
  'PlanarSurface',
  'FillSurface',
  'OffsetSurface',
  'ExtendSurface',
  'KnitSurface',
  'ThickenSurface',
  'TrimSurface',
  'CutWithSurface',
  'ReplaceFace',
  'RuledSurface',
  'DeleteFace',
  'MidSurface',
] as const;

/** Types that have the option "result" (solid or surface). */
export const RESULT_TYPES = ['Extrude', 'Revolve', 'Sweep', 'Loft'] as const;

export interface SurfaceHidden {
  parameters: Set<string>;
  options: Set<string>;
  references: Set<string>;
  links: Set<string>;
}

/** Fields of the form to hide, or null for a feature type that has no surface fields. */
export function surfaceHidden(type: string, form: FeatureForm): SurfaceHidden | null {
  const parameters = new Set<string>();
  const options = new Set<string>();
  const references = new Set<string>();
  const links = new Set<string>();
  if ((RESULT_TYPES as readonly string[]).includes(type)) {
    if (opt(form, 'result', 'solid') === 'surface') options.add('mode');
    else options.add('caps');
    return { parameters, options, references, links };
  }
  switch (type) {
    case 'PlanarSurface':
      if (opt(form, 'source', 'sketch') === 'edges') links.add('sketch');
      else references.add('edges');
      return { parameters, options, references, links };
    case 'FillSurface':
      if (opt(form, 'continuity', 'G0') === 'G0') references.add('supports');
      return { parameters, options, references, links };
    case 'KnitSurface':
      if (opt(form, 'solid', 'false') !== 'true') options.add('mode');
      return { parameters, options, references, links };
    case 'TrimSurface': {
      const mutual = opt(form, 'trim', 'byTool') === 'mutual';
      const tool = opt(form, 'tool', 'surface');
      if (mutual) {
        options.add('tool');
        parameters.add('offset');
        links.add('sketch');
        links.add('plane');
      } else {
        options.add('keepTool');
        if (tool !== 'surface' && tool !== 'planeFace') references.add('tools');
        if (tool === 'surface' || tool === 'planeFace') parameters.add('offset');
        if (tool !== 'sketch') links.add('sketch');
        if (tool !== 'datum') links.add('plane');
      }
      return { parameters, options, references, links };
    }
    case 'RuledSurface':
      if (opt(form, 'ruling', 'normal') !== 'angle') parameters.add('angle');
      return { parameters, options, references, links };
    case 'DeleteFace':
      if (opt(form, 'hole', 'patch') !== 'patch') options.add('continuity');
      return { parameters, options, references, links };
    case 'MidSurface':
      if (opt(form, 'pairs', 'auto') === 'manual') {
        references.add('bodies');
        parameters.add('threshold');
      } else {
        references.add('faces');
        references.add('faces2');
      }
      return { parameters, options, references, links };
    case 'OffsetSurface':
    case 'ExtendSurface':
    case 'ThickenSurface':
    case 'CutWithSurface':
    case 'ReplaceFace':
      return { parameters, options, references, links };
    default:
      return null;
  }
}

/** Required inputs of the surface features as groups of slots of which one must be filled ("link:<slot>" is a link). */
export function surfaceRequiredGroups(type: string, form: FeatureForm): string[][] | null {
  switch (type) {
    case 'PlanarSurface':
      return opt(form, 'source', 'sketch') === 'edges' ? [['edges']] : [['link:sketch']];
    case 'FillSurface':
    case 'ExtendSurface':
      return [['edges']];
    case 'OffsetSurface':
    case 'KnitSurface':
    case 'ThickenSurface':
    case 'DeleteFace':
      return [['faces']];
    case 'TrimSurface': {
      const tool = opt(form, 'tool', 'surface');
      if (opt(form, 'trim', 'byTool') === 'mutual') return [['faces'], ['tools']];
      if (tool === 'surface' || tool === 'planeFace') return [['faces'], ['tools']];
      if (tool === 'datum') return [['faces'], ['link:plane']];
      if (tool === 'sketch') return [['faces'], ['link:sketch']];
      return [['faces']];
    }
    case 'CutWithSurface':
      return [['tools']];
    case 'ReplaceFace':
      return [['faces'], ['tools']];
    case 'RuledSurface':
      return [['edges']];
    case 'MidSurface':
      return opt(form, 'pairs', 'auto') === 'manual' ? [['faces'], ['faces2']] : [];
    default:
      return null;
  }
}
