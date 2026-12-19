// Modes of the fillet, chamfer and shell panels (docs/modeling/FEATURES.md, «Скругление уровня 2»,
// «Фаска уровня 2», «Оболочка уровня 2»). The kernel catalog lists every parameter, option and
// reference slot of the feature type; this module says which of them belong to the mode chosen in
// the form, which slot is picked first and which inputs are still missing. The panel shows only the
// fields of the mode, the document keeps the rest at its defaults.

import type { FeatureTypeSpec } from '../../wasm/bendcore_modeling_api.mjs';
import type { FeatureForm } from './featureForm';
import { bodiesRequiredGroups, bodiesVisibility } from './bodiesForm';
import { loftHidden, loftRequiredGroups } from './loftForm';
import { surfaceHidden, surfaceRequiredGroups } from './surfaceForm';
import { directEditHidden, directEditRequiredGroups } from './directEditForm';
import { moldHidden, moldRequiredGroups } from './moldForm';
import { holeRequiredGroups, holeVisibility } from './holeForm';
import { curveVisibleSpec } from './curveForm';
import { patternVisibleSpec } from './patternForm';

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
  return bodiesVisibility(type, form) ?? holeVisibility(type, form);
}

/**
 * Fields of the base operations of level 2 (PART_LEVEL2_PLAN A3) that do not belong to the form's
 * mode: names of parameters, options and reference slots to hide. The fields of earlier releases
 * stay as they were; only the new ones follow the mode (extent, start, second direction, twist,
 * orientation).
 */
export interface HiddenFields {
  parameters: ReadonlySet<string>;
  options: ReadonlySet<string>;
  references: ReadonlySet<string>;
  /** Link slots to hide (the loft of level 2 and the boundary operation); absent: none. */
  links?: ReadonlySet<string>;
}

export function baseLevel2Hidden(type: string, form: FeatureForm): HiddenFields | null {
  const core = baseLevel2HiddenCore(type, form);
  const surface = surfaceHidden(type, form) ?? directEditHidden(type, form) ?? moldHidden(type, form);
  if (!surface) return core;
  if (!core) return surface;
  const union = <T,>(a: ReadonlySet<T> | undefined, b: ReadonlySet<T>): Set<T> => new Set([...(a ?? []), ...b]);
  return {
    parameters: union(core.parameters, surface.parameters),
    options: union(core.options, surface.options),
    references: union(core.references, surface.references),
    links: union(core.links, surface.links),
  };
}

function baseLevel2HiddenCore(type: string, form: FeatureForm): HiddenFields | null {
  const parameters = new Set<string>();
  const options = new Set<string>();
  const references = new Set<string>();
  if (type === 'Extrude') {
    const extent = opt(form, 'extent', 'blind');
    const start = opt(form, 'start', 'sketchPlane');
    if (extent !== 'twoSided' && extent !== 'throughAllBoth') {
      parameters.add('draftAngle2');
      options.add('draftDirection2');
    }
    if (start !== 'offset') parameters.add('startOffset');
    if (extent !== 'offsetFromFace') parameters.add('endOffset');
    if (start !== 'vertex') references.add('startVertex');
    if (start !== 'surface') references.add('startFace');
    if (extent !== 'upToVertex') references.add('endVertex');
    return { parameters, options, references };
  }
  if (type === 'Revolve') {
    const extent = opt(form, 'extent', 'full');
    const extent2 = opt(form, 'extent2', 'none');
    if (extent !== 'angle' && extent !== 'upToVertex' && extent !== 'upToSurface') options.add('extent2');
    if (extent !== 'upToSurface') references.add('limit');
    if (extent !== 'upToVertex') references.add('vertex');
    if (extent2 !== 'upToSurface') references.add('limit2');
    if (extent2 !== 'upToVertex') references.add('vertex2');
    return { parameters, options, references };
  }
  if (type === 'Sweep') {
    const twist = opt(form, 'twist', 'none');
    if (twist === 'none') parameters.add('twistAngle');
    if (twist !== 'perLength') parameters.add('twistLength');
    if (opt(form, 'orientation', 'correctedFrenet') !== 'support') references.add('supportFace');
    return { parameters, options, references };
  }
  return loftHidden(type, form);
}

/** The spec of the feature type reduced to the fields of the form's mode (other types are unchanged). */
export function visibleSpec(spec: FeatureTypeSpec, form: FeatureForm): FeatureTypeSpec {
  // Curves of level 2 (B2a) hide the fields of the other modes of their own types and of the curve
  // choice of Sweep and CurvePattern on top of the reduction of those types.
  return curveVisibleSpec(modeVisibleSpec(spec, form), form);
}

function modeVisibleSpec(spec: FeatureTypeSpec, form: FeatureForm): FeatureTypeSpec {
  const pattern = patternVisibleSpec(spec, form);
  if (pattern !== spec) return pattern;
  const hidden = baseLevel2Hidden(spec.type, form);
  if (hidden) {
    return {
      ...spec,
      parameters: spec.parameters.filter((p) => !hidden.parameters.has(p.name)),
      options: spec.options.filter((o) => !hidden.options.has(o.name)),
      references: spec.references.filter((r) => !hidden.references.has(r.name)),
      links: hidden.links ? spec.links.filter((l) => !hidden.links?.has(l.name)) : spec.links,
    };
  }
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
  // Base operations: the slot the mode asks for (vertex, face), else the first required slot.
  if (baseLevel2Hidden(spec.type, form)) {
    const missing = missingGroups(spec.type, form);
    return missing[0] ?? spec.references.find((r) => !r.optional)?.name ?? null;
  }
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
  if (type === 'Extrude') {
    const extent = opt(form, 'extent', 'blind');
    const groups: string[][] = [];
    if (opt(form, 'start', 'sketchPlane') === 'vertex') groups.push(['startVertex']);
    if (opt(form, 'start', 'sketchPlane') === 'surface') groups.push(['startFace']);
    if (extent === 'upToVertex') groups.push(['endVertex']);
    if (['upToFace', 'upToSurface', 'upToBody', 'offsetFromFace'].includes(extent)) groups.push(['limit']);
    return groups;
  }
  if (type === 'Revolve') {
    const groups: string[][] = [];
    const extent = opt(form, 'extent', 'full');
    const extent2 = opt(form, 'extent2', 'none');
    if (extent === 'upToVertex') groups.push(['vertex']);
    if (extent === 'upToSurface') groups.push(['limit']);
    if (extent2 === 'upToVertex') groups.push(['vertex2']);
    if (extent2 === 'upToSurface') groups.push(['limit2']);
    return groups;
  }
  if (type === 'Sweep') return opt(form, 'orientation', 'correctedFrenet') === 'support' ? [['supportFace']] : [];
  const loft = loftRequiredGroups(type, form);
  if (loft) return loft;
  if (type === 'Wrap') return [['face'], ['link:sketch']];
  if (type === 'Emboss') return [['link:source']];
  const surface = surfaceRequiredGroups(type, form) ?? directEditRequiredGroups(type, form) ?? moldRequiredGroups(type, form);
  if (surface) return surface;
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
  const bodies = bodiesRequiredGroups(type, form);
  if (bodies) return bodies;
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
