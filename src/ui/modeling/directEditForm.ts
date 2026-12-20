// Fields of the direct editing features (PART_LEVEL2_PLAN B5; docs/modeling/DIRECT_EDIT.md): which fields of the
// panel belong to the mode chosen in the form (translate or rotate a face, a hole to the end or through) and
// which inputs are still missing.

import type { FeatureForm } from './featureForm';

const opt = (form: FeatureForm, name: string, fallback: string): string => form.options[name] ?? fallback;

/** Types of the ribbon group "Прямое редактирование" in the order of the group. */
export const DIRECT_EDIT_TYPES = [
  'DeleteFaceHeal',
  'OffsetFaces',
  'MoveFace',
  'FaceDimension',
  'ChangeFilletRadius',
  'ChangeChamfer',
  'EditHole',
  'EditBoss',
] as const;

/** Types that edit a recognised element (the panel of recognised elements adds them). */
export const RECOGNIZED_EDIT_TYPES = ['EditHole', 'EditBoss', 'ChangeFilletRadius', 'ChangeChamfer'] as const;

export interface DirectEditHidden {
  parameters: Set<string>;
  options: Set<string>;
  references: Set<string>;
  links: Set<string>;
}

/** Fields of the form to hide, or null for a feature type that has no direct editing fields. */
export function directEditHidden(type: string, form: FeatureForm): DirectEditHidden | null {
  const parameters = new Set<string>();
  const options = new Set<string>();
  const references = new Set<string>();
  const links = new Set<string>();
  if (type === 'MoveFace') {
    if (opt(form, 'kind', 'translate') === 'rotate') {
      for (const p of ['distance', 'dx', 'dy', 'dz']) parameters.add(p);
      options.add('direction');
      const axis = opt(form, 'axis', 'edge');
      if (axis !== 'edge') references.add('axisEdge');
      if (axis !== 'datum') links.add('axis');
    } else {
      parameters.add('angle');
      options.add('axis');
      references.add('axisEdge');
      links.add('axis');
      if (opt(form, 'direction', 'normal') === 'vector') parameters.add('distance');
      else for (const p of ['dx', 'dy', 'dz']) parameters.add(p);
    }
    return { parameters, options, references, links };
  }
  if (type === 'EditHole') {
    if (opt(form, 'end', 'blind') === 'through') parameters.add('depth');
    return { parameters, options, references, links };
  }
  if ((DIRECT_EDIT_TYPES as readonly string[]).includes(type)) return { parameters, options, references, links };
  return null;
}

/** Required inputs as groups of slots of which one must be filled ("link:<slot>" is a link). */
export function directEditRequiredGroups(type: string, form: FeatureForm): string[][] | null {
  switch (type) {
    case 'MoveFace': {
      const groups = [['faces']];
      if (opt(form, 'kind', 'translate') === 'rotate') {
        const axis = opt(form, 'axis', 'edge');
        if (axis === 'edge') groups.push(['axisEdge']);
        if (axis === 'datum') groups.push(['link:axis']);
      }
      return groups;
    }
    case 'FaceDimension':
      return [['fixed'], ['moved']];
    case 'DeleteFaceHeal':
    case 'OffsetFaces':
    case 'ChangeFilletRadius':
    case 'ChangeChamfer':
    case 'EditHole':
    case 'EditBoss':
      return [['faces']];
    default:
      return null;
  }
}

/** Element of a body recognised by the kernel (PartDocument.recognizedElements). */
export interface RecognizedLike {
  id: string;
  kind: string;
  faces: readonly string[];
  diameter: number;
  depth: number;
  through: boolean;
  bottom: string;
  radius: number;
  length: number;
  distance1: number;
  distance2: number;
  convex: boolean;
  editType: string;
}

const round = (v: number): string => String(Number(v.toFixed(3)));

/** Message key and parameters of the description line of a recognised element. */
export function describeRecognized(e: RecognizedLike): { key: string; params: Record<string, string> } {
  switch (e.kind) {
    case 'hole':
      return {
        key: e.through ? 'part.direct.hole.through' : `part.direct.hole.blind.${e.bottom === 'cone' ? 'cone' : 'flat'}`,
        params: { diameter: round(e.diameter), depth: round(e.depth) },
      };
    case 'boss':
      return { key: 'part.direct.boss', params: { diameter: round(e.diameter), height: round(e.depth) } };
    case 'fillet':
      return { key: e.convex ? 'part.direct.fillet.convex' : 'part.direct.fillet.concave', params: { radius: round(e.radius), length: round(e.length) } };
    default:
      return { key: 'part.direct.chamfer', params: { distance1: round(e.distance1), distance2: round(e.distance2), length: round(e.length) } };
  }
}

/** Names of the faces of the elements that stay highlighted, unique, in the order of the list. */
export function faceNamesOf(elements: readonly RecognizedLike[]): string[] {
  return [...new Set(elements.flatMap((e) => e.faces))];
}
