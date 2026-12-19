// Modes of the body operations of level 2 (PART_LEVEL2_PLAN A6; docs/modeling/BODIES_LEVEL2.md):
// split, move, scale, mirror part, derived part. The kernel catalog lists every parameter, option,
// reference slot and link slot; this module says which of them belong to the mode chosen in the
// form and which inputs are still missing. The panel shows only the fields of the mode.

import type { FieldVisibility } from './dressUpForm';
import type { FeatureForm } from './featureForm';

const opt = (form: FeatureForm, name: string, fallback: string): string => form.options[name] ?? fallback;
const set = (...names: string[]): ReadonlySet<string> => new Set(names);

export const BODY_TYPES: readonly string[] = ['SplitBody', 'MoveBody', 'ScaleBody', 'MirrorPart', 'DerivedPart'];

/** Fields of the form's mode, or null for a feature type that is not a body operation. */
export function bodiesVisibility(type: string, form: FeatureForm): FieldVisibility | null {
  if (type === 'SplitBody') {
    const tool = opt(form, 'tool', 'XY');
    const references = ['bodies'];
    if (tool === 'planeFace' || tool === 'faces' || tool === 'surface') references.push('toolFaces');
    if (opt(form, 'keep', 'all') === 'faces') references.push('keepFaces');
    return {
      parameters: tool === 'faces' ? set() : set('offset'),
      options: set('tool', 'keep'),
      references,
      links: tool === 'datum' ? set('plane') : set(),
    };
  }
  if (type === 'MoveBody') {
    const mode = opt(form, 'mode', 'translate');
    const axis = opt(form, 'axis', 'Z');
    const references = ['bodies'];
    const parameters: string[] = [];
    const options = ['mode', 'copy'];
    const links: string[] = [];
    if (mode === 'translate') parameters.push('dx', 'dy', 'dz');
    if (mode === 'rotate') {
      parameters.push('angle');
      options.push('axis');
      if (axis === 'edge') references.push('axisEdge');
      if (axis === 'datum') links.push('axis');
    }
    if (mode === 'points') references.push('from', 'to');
    if (mode === 'mate') {
      parameters.push('distance');
      options.push('mate');
      references.push('moveFace', 'targetFace');
    }
    return { parameters: new Set(parameters), options: new Set(options), references, links: new Set(links) };
  }
  if (type === 'ScaleBody') {
    const uniform = opt(form, 'mode', 'uniform') === 'uniform';
    return {
      parameters: uniform ? set('factor') : set('kx', 'ky', 'kz'),
      options: set('mode', 'center', 'copy'),
      references: opt(form, 'center', 'origin') === 'point' ? ['bodies', 'point'] : ['bodies'],
      links: set(),
    };
  }
  if (type === 'MirrorPart') {
    const plane = opt(form, 'plane', 'YZ');
    return {
      parameters: set(),
      options: set('plane'),
      references: plane === 'face' ? ['face'] : [],
      links: plane === 'datum' ? set('plane') : set(),
    };
  }
  if (type === 'DerivedPart') {
    return {
      parameters: set('scale', 'dx', 'dy', 'dz'),
      options: set('sourcePart', 'bodies', 'mirror', 'mode'),
      references: [],
      links: set(),
    };
  }
  return null;
}

/** Inputs the mode needs, as groups of slots of which one must be filled ("link:<slot>" is a link). */
export function bodiesRequiredGroups(type: string, form: FeatureForm): string[][] | null {
  if (type === 'SplitBody') {
    const tool = opt(form, 'tool', 'XY');
    const groups: string[][] = [['bodies']];
    if (tool === 'planeFace' || tool === 'faces' || tool === 'surface') groups.push(['toolFaces']);
    if (tool === 'datum') groups.push(['link:plane']);
    if (opt(form, 'keep', 'all') === 'faces') groups.push(['keepFaces']);
    return groups;
  }
  if (type === 'MoveBody') {
    const mode = opt(form, 'mode', 'translate');
    const groups: string[][] = [['bodies']];
    if (mode === 'rotate' && opt(form, 'axis', 'Z') === 'edge') groups.push(['axisEdge']);
    if (mode === 'rotate' && opt(form, 'axis', 'Z') === 'datum') groups.push(['link:axis']);
    if (mode === 'points') groups.push(['from'], ['to']);
    if (mode === 'mate') groups.push(['moveFace'], ['targetFace']);
    return groups;
  }
  if (type === 'ScaleBody') {
    const groups: string[][] = [['bodies']];
    if (opt(form, 'center', 'origin') === 'point') groups.push(['point']);
    return groups;
  }
  if (type === 'MirrorPart') {
    const plane = opt(form, 'plane', 'YZ');
    return plane === 'face' ? [['face']] : plane === 'datum' ? [['link:plane']] : [];
  }
  return null;
}
