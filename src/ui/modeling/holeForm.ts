// Panels of the hole wizard, the stepped hole and the cosmetic thread (docs/modeling/HOLES.md). The
// kernel catalog lists every parameter and option of the type; this module says which of them belong
// to the hole kind chosen in the form, which thread sizes belong to the chosen standard (the series
// come from ModelingKernel.holeStandards) and which inputs are still missing. The panel shows only
// the fields of the kind, the document keeps the rest at its defaults.

import type { HoleStandards, OptionSpec } from '../../wasm/bendcore_modeling_api.mjs';
import type { FeatureForm } from './featureForm';
import type { FieldVisibility } from './dressUpForm';

export const HOLE_TYPES = ['HoleWizard', 'SteppedHole', 'CosmeticThread'] as const;

export const isHoleType = (type: string): boolean => (HOLE_TYPES as readonly string[]).includes(type);

const opt = (form: FeatureForm, name: string, fallback: string): string => form.options[name] ?? fallback;

/** Thread families whose size is a number (the nominal diameter), not a label of the series. */
const NUMERIC_FAMILIES = new Set(['metric', 'metricTaper']);

/** Number of steps typed in the form, clamped to the kernel's 1..16 (an unreadable value shows one step). */
export function stepCountOf(form: FeatureForm): number {
  const n = Math.floor(Number(form.parameters.stepCount ?? '3'));
  return Number.isFinite(n) ? Math.max(1, Math.min(16, n)) : 1;
}

function wizardVisibility(form: FeatureForm): FieldVisibility {
  const kind = opt(form, 'kind', 'clearance');
  const blind = opt(form, 'end', 'through') === 'blind';
  const table = opt(form, 'source', 'table') === 'table';
  const head = opt(form, 'head', 'none');
  const parameters = new Set<string>();
  const options = new Set<string>(['kind']);
  const endFields = (drill: boolean) => {
    options.add('end');
    if (blind) {
      parameters.add('depth');
      if (drill) {
        options.add('drillPoint');
        if (opt(form, 'drillPoint', 'true') === 'true') parameters.add('drillAngle');
      }
    }
  };
  const headFields = () => {
    options.add('head');
    if (head === 'counterbore' && !(kind === 'clearance' && table)) ['cbDiameter', 'cbDepth'].forEach((p) => parameters.add(p));
    if (head === 'countersink' && !(kind === 'clearance' && table)) ['csDiameter', 'csAngle'].forEach((p) => parameters.add(p));
  };
  if (kind === 'clearance') {
    options.add('source');
    if (table) {
      ['thread'].forEach((p) => parameters.add(p));
      ['clearanceStandard', 'clearanceRow'].forEach((o) => options.add(o));
    } else parameters.add('diameter');
    headFields();
    endFields(true);
  } else if (kind === 'plain') {
    parameters.add('diameter');
    headFields();
    endFields(true);
  } else if (kind === 'pin') {
    options.add('source');
    if (table) {
      parameters.add('pinDiameter');
      options.add('pinStandard');
    } else parameters.add('diameter');
    endFields(true);
  } else if (kind === 'conical') {
    parameters.add('diameter');
    options.add('taperBy');
    const by = opt(form, 'taperBy', 'ratio');
    parameters.add(by === 'ratio' ? 'taperRatio' : by === 'angle' ? 'taperAngle' : 'endDiameter');
    endFields(true);
  } else {
    // tapped
    const family = opt(form, 'threadStandard', 'metric');
    options.add('threadStandard');
    if (NUMERIC_FAMILIES.has(family)) parameters.add('thread');
    else options.add('size');
    if (family === 'metric') parameters.add('pitch');
    options.add('hand');
    options.add('end');
    ['threadLength', 'drillDepth', 'drillDiameter'].forEach((p) => parameters.add(p));
    options.add('drillPoint');
  }
  if (!form.links.sketch) ['x', 'y', 'z'].forEach((p) => parameters.add(p));
  return { parameters, options, references: ['face'], links: new Set(['sketch']) };
}

function steppedVisibility(form: FeatureForm): FieldVisibility {
  const parameters = new Set<string>(['stepCount']);
  const n = stepCountOf(form);
  for (let k = 1; k <= n; ++k) {
    parameters.add(`step${k}Diameter`);
    parameters.add(`step${k}Length`);
  }
  const options = new Set<string>(['end']);
  if (opt(form, 'end', 'through') === 'blind') {
    options.add('drillPoint');
    if (opt(form, 'drillPoint', 'true') === 'true') parameters.add('drillAngle');
  }
  if (!form.links.sketch) ['x', 'y', 'z'].forEach((p) => parameters.add(p));
  return { parameters, options, references: ['face'], links: new Set(['sketch']) };
}

function cosmeticVisibility(form: FeatureForm): FieldVisibility {
  const family = opt(form, 'threadStandard', 'metric');
  const parameters = new Set<string>(['length']);
  const options = new Set<string>(['threadStandard', 'hand', 'reversed']);
  if (NUMERIC_FAMILIES.has(family)) parameters.add('thread');
  else options.add('size');
  if (family === 'metric') parameters.add('pitch');
  return { parameters, options, references: ['faces'], links: new Set() };
}

/** Fields of the form's hole kind, or null when the type is not a hole type. */
export function holeVisibility(type: string, form: FeatureForm): FieldVisibility | null {
  if (type === 'HoleWizard') return wizardVisibility(form);
  if (type === 'SteppedHole') return steppedVisibility(form);
  if (type === 'CosmeticThread') return cosmeticVisibility(form);
  return null;
}

/** Required inputs of a hole type: the face (several faces) to drill or to thread. */
export function holeRequiredGroups(type: string): string[][] {
  if (type === 'HoleWizard' || type === 'SteppedHole') return [['face']];
  if (type === 'CosmeticThread') return [['faces']];
  return [];
}

/** Labels of the thread series of a standard family; empty when the family is numeric or unknown. */
export function sizeLabelsOf(standards: HoleStandards | null, family: string): string[] {
  if (!standards || NUMERIC_FAMILIES.has(family)) return [];
  return (standards.threads[family] ?? []).map((r) => r.label);
}

/** The option with its allowed values limited to the chosen thread standard (size only). */
export function limitOption(o: OptionSpec, form: FeatureForm, standards: HoleStandards | null): OptionSpec {
  if (o.name !== 'size') return o;
  const labels = sizeLabelsOf(standards, opt(form, 'threadStandard', 'metric'));
  return labels.length > 0 ? { ...o, allowed: labels } : o;
}

/** Value of an option as the select shows it: a stored size outside the chosen series falls back to its first size. */
export function optionValue(o: OptionSpec, form: FeatureForm): string {
  const v = form.options[o.name];
  return v !== undefined && o.allowed.includes(v) ? v : o.allowed[0];
}

/**
 * Option change of a hole type: a new thread standard takes the first size of its series (the old
 * label does not exist there). Other changes are the plain assignment.
 */
export function withHoleOption(form: FeatureForm, name: string, value: string, standards: HoleStandards | null): FeatureForm {
  const options = { ...form.options, [name]: value };
  if (name === 'threadStandard') {
    const labels = sizeLabelsOf(standards, value);
    if (labels.length > 0) options.size = labels[0];
  }
  return { ...form, options };
}

/**
 * Dimensions the tables give for the form (clearance diameter, bearing surface), as numbers for a
 * hint under the options; null when the hole is not taken from a table or the size is not in it.
 */
export function tableDimensions(
  form: FeatureForm,
  standards: HoleStandards | null,
): { diameter: number; head: { diameter: number; depth: number } | null } | null {
  if (!standards || form.type !== 'HoleWizard') return null;
  if (opt(form, 'kind', 'clearance') !== 'clearance' || opt(form, 'source', 'table') !== 'table') return null;
  const thread = Number(form.parameters.thread);
  const row = Number(opt(form, 'clearanceRow', '2'));
  const entry = (standards.clearance[opt(form, 'clearanceStandard', 'GOST 11284')] ?? []).find((r) => r.thread === thread);
  const diameter = entry?.diameters[row - 1];
  if (diameter === undefined) return null;
  const head = opt(form, 'head', 'none');
  if (head === 'counterbore') {
    const cb = standards.counterbore.find((r) => r.thread === thread);
    return { diameter, head: cb ? { diameter: cb.diameter, depth: cb.depth } : null };
  }
  if (head === 'countersink') {
    const cs = standards.countersink.find((r) => r.thread === thread);
    return { diameter, head: cs ? { diameter: cs.diameter, depth: 0 } : null };
  }
  return { diameter, head: null };
}
