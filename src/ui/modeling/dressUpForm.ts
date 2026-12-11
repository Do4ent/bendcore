// Modes of the fillet, chamfer and shell panels (docs/modeling/FEATURES.md, «Скругление уровня 2»,
// «Фаска уровня 2», «Оболочка уровня 2»). The kernel catalog lists every parameter, option and
// reference slot of the feature type; this module says which of them belong to the mode chosen in
// the form, which slot is picked first and which inputs are still missing. The panel shows only the
// fields of the mode, the document keeps the rest at its defaults.

import type { FeatureTypeSpec } from '../../wasm/bendcore_modeling_api.mjs';
import type { FeatureForm } from './featureForm';
import { holeRequiredGroups, holeVisibility } from './holeForm';

export interface FieldVisibility {
  parameters: ReadonlySet<string>;
  options: ReadonlySet<string>;
  references: readonly string[];
  links: ReadonlySet<string>;
}

const opt = (form: FeatureForm, name: string, fallback: string): string => form.options[name] ?? fallback;

function filletVisibility(form: FeatureForm): FieldVisibility {
  const type = opt(form, 'type', 'edges');
  if (type === 'fullRound') {
    return {
      parameters: new Set(),
      options: new Set(['type']),
      references: ['side1', 'middle', 'side2'],
      links: new Set(),
    };
  }
  if (type === 'faceFace') {
    return {
      parameters: new Set(['radius']),
      options: new Set(['type', 'ballSide']),
      references: ['facesA', 'facesB'],
      links: new Set(),
    };
  }
  const variable = opt(form, 'radiusType', 'constant') === 'variable';
  const interior = Math.min(2, Number(opt(form, 'interior', '0')) || 0);
  const parameters = new Set(['radius']);
  const options = new Set(['type', 'radiusType', 'profile']);
  if (variable) {
    parameters.add('endRadius');
    for (let k = 1; k <= interior; k++) {
      parameters.add(`t${k}`);
      parameters.add(`r${k}`);
    }
    for (const o of ['law', 'interior', 'reverseLaw']) options.add(o);
  }
  if (opt(form, 'profile', 'circular') === 'conic') parameters.add('rho');
  // Setbacks apply to a constant radius of the circular section at vertices of three filleted edges.
  const setbackPossible = !variable && opt(form, 'profile', 'circular') === 'circular';
  if (setbackPossible) parameters.add('setback');
  return {
    parameters,
    options,
    references: setbackPossible ? ['edges', 'faces', 'vertices'] : ['edges', 'faces'],
    links: new Set(['feature']),
  };
}

function chamferVisibility(form: FeatureForm): FieldVisibility {
  const kind = opt(form, 'type', 'equal');
  const vertices = opt(form, 'target', 'edges') === 'vertices';
  const parameters = new Set(['distance']);
  // At a vertex any kind but "equal" takes three distances (one per edge); at edges a kind takes its own parameters.
  if (kind === 'twoDistances' || (vertices && kind !== 'equal')) parameters.add('distance2');
  if (kind === 'distanceAngle' && !vertices) parameters.add('angle');
  if (vertices && kind !== 'equal') parameters.add('distance3');
  const options = new Set(['target', 'type']);
  if (!vertices && kind !== 'equal') options.add('flip');
  return {
    parameters,
    options,
    references: vertices ? ['vertices'] : kind === 'equal' ? ['edges', 'faces'] : ['edges', 'faces', 'face'],
    links: vertices ? new Set() : new Set(['feature']),
  };
}

function shellVisibility(form: FeatureForm): FieldVisibility {
  const own = (form.references.thickFaces ?? []).length > 0;
  return {
    parameters: new Set(own ? ['thickness', 'faceThickness'] : ['thickness']),
    options: new Set(['direction']),
    references: ['faces', 'thickFaces'],
    links: new Set(),
  };
}

/** Fields of the form's mode, or null for a feature type without modes (every field is shown). */
export function dressUpVisibility(type: string, form: FeatureForm): FieldVisibility | null {
  if (type === 'Fillet') return filletVisibility(form);
  if (type === 'Chamfer') return chamferVisibility(form);
  if (type === 'Shell') return shellVisibility(form);
  return holeVisibility(type, form);
}

/** The spec of the feature type reduced to the fields of the form's mode (other types are unchanged). */
export function visibleSpec(spec: FeatureTypeSpec, form: FeatureForm): FeatureTypeSpec {
  const v = dressUpVisibility(spec.type, form);
  if (!v) return spec;
  return {
    ...spec,
    parameters: spec.parameters.filter((p) => v.parameters.has(p.name)),
    options: spec.options.filter((o) => v.options.has(o.name)),
    references: v.references.flatMap((name) => spec.references.filter((r) => r.name === name)),
    links: spec.links.filter((l) => v.links.has(l.name)),
  };
}

/**
 * Slot to pick into when the panel opens or the mode changes: the first reference slot of the mode
 * (the order of the modes above), else the first mandatory slot of the catalog.
 */
export function firstPickSlot(spec: FeatureTypeSpec, form: FeatureForm): string | null {
  // Other feature types keep the rule of the panel: the first required slot.
  if (!dressUpVisibility(spec.type, form)) return spec.references.find((r) => !r.optional)?.name ?? null;
  const v = visibleSpec(spec, form);
  const first = v.references[0] ?? spec.references.find((r) => !r.optional);
  return first ? first.name : null;
}

/**
 * Required inputs of the mode as groups: a group is satisfied when one of its slots has a pick
 * (or, for `link:<slot>`, the link is set). The slots are optional in the catalog because the
 * kernel accepts several ways to select; the panel asks for one of them.
 */
export function requiredGroups(type: string, form: FeatureForm): string[][] {
  const v = dressUpVisibility(type, form);
  if (!v) return [];
  if (type === 'Fillet') {
    const kind = opt(form, 'type', 'edges');
    if (kind === 'fullRound') return [['side1'], ['middle'], ['side2']];
    if (kind === 'faceFace') return [['facesA'], ['facesB']];
    return [['edges', 'faces', 'link:feature']];
  }
  if (type === 'Chamfer') return opt(form, 'target', 'edges') === 'vertices' ? [['vertices']] : [['edges', 'faces', 'link:feature']];
  if (type === 'Shell') return [['faces']];
  return holeRequiredGroups(type);
}

/** Slot names of the unsatisfied required groups, one entry per group (the slot to name in the message). */
export function missingGroups(type: string, form: FeatureForm): string[] {
  const out: string[] = [];
  for (const group of requiredGroups(type, form)) {
    const filled = group.some((slot) =>
      slot.startsWith('link:') ? Boolean(form.links[slot.slice(5)]) : (form.references[slot] ?? []).length > 0,
    );
    if (!filled) out.push(group[0].replace(/^link:/, ''));
  }
  return out;
}
