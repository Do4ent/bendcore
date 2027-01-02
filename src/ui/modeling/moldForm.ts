// Fields of the mould nodes (PART_LEVEL2_PLAN D1; docs/modeling/MOLDS.md): which fields of the panel belong to the
// choices made in the form (uniform or per-axis shrinkage, the pull direction as a vector) and which inputs are
// still missing.

import type { FeatureForm } from './featureForm';

const opt = (form: FeatureForm, name: string, fallback: string): string => form.options[name] ?? fallback;

/** Types of the ribbon group "Пресс-форма". */
export const MOLD_TYPES = ['MoldScale', 'PartingLine', 'PartingSurface', 'MoldSplit'] as const;

export interface MoldHidden {
  parameters: Set<string>;
  options: Set<string>;
  references: Set<string>;
  links: Set<string>;
}

/** Fields of the form to hide, or null for a feature type that has no mould fields. */
export function moldHidden(type: string, form: FeatureForm): MoldHidden | null {
  const parameters = new Set<string>();
  const options = new Set<string>();
  const references = new Set<string>();
  switch (type) {
    case 'MoldScale':
      if (opt(form, 'mode', 'uniform') === 'uniform') {
        parameters.add('shrinkX');
        parameters.add('shrinkY');
        parameters.add('shrinkZ');
      } else {
        parameters.add('shrink');
      }
      if (opt(form, 'center', 'origin') !== 'point') references.add('point');
      return { parameters, options, references, links: new Set<string>() };
    case 'PartingLine':
      if (opt(form, 'pull', '+Z') !== 'vector') {
        parameters.add('vx');
        parameters.add('vy');
        parameters.add('vz');
      }
      return { parameters, options, references, links: new Set<string>() };
    default:
      return null;
  }
}

/** Required inputs of the mould nodes as groups of slots of which one must be filled ("link:<slot>" is a link). */
export function moldRequiredGroups(type: string, form: FeatureForm): string[][] | null {
  switch (type) {
    case 'MoldScale':
      return opt(form, 'center', 'origin') === 'point' ? [['point']] : [];
    case 'PartingLine':
      return [];
    case 'PartingSurface':
    case 'MoldSplit':
      return [['link:line']];
    default:
      return null;
  }
}
