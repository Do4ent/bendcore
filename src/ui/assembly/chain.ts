// Editing of dimension chains (docs/assembly/TOLERANCE_CHAINS.md): text form of a link and of a chain.

import type { ChainDistribution, ChainDistributeSpec, ChainLink, ChainTolerance, ToleranceChain } from '../../wasm/bendcore_assembly_api.mjs';

export type ChainLaw = 'normal' | 'triangular' | 'uniform' | 'custom';

/** Relative dispersion (2 sigma / T)^2 of the distribution laws. */
export const LAW_LAMBDA = { normal: 1 / 9, triangular: 1 / 6, uniform: 1 / 3 } as const;

export function lawOf(lambda: number): ChainLaw {
  for (const [law, value] of Object.entries(LAW_LAMBDA)) if (Math.abs(value - lambda) < 1e-12) return law as ChainLaw;
  return 'custom';
}

/** A number written with a dot or a comma; NaN for anything else. */
export function parseNumber(text: string): number {
  const s = text.trim().replace(',', '.').replace('−', '-');
  return /^[+-]?(\d+(\.\d*)?|\.\d+)([eE][+-]?\d+)?$/.test(s) ? Number(s) : NaN;
}

export interface LinkForm {
  kind: ChainTolerance['kind'];
  cls: string;
  upper: string;
  lower: string;
  lambda: string;
  alpha: string;
  /** Planar chains: angular tolerance of the direction of the link, degrees; both empty - none. */
  angleUpper: string;
  angleLower: string;
}

export function linkForm(link: ChainLink): LinkForm {
  const t = link.tolerance;
  return {
    kind: t.kind,
    cls: t.class ?? '',
    upper: t.upper === undefined ? '' : String(t.upper),
    lower: t.lower === undefined ? '' : String(t.lower),
    lambda: String(link.lambda),
    alpha: String(link.alpha),
    angleUpper: link.angle?.kind === 'limits' ? String(link.angle.upper ?? 0) : '',
    angleLower: link.angle?.kind === 'limits' ? String(link.angle.lower ?? 0) : '',
  };
}

export interface ChainForm {
  name: string;
  risk: string;
  requiredUpper: string;
  requiredLower: string;
  links: LinkForm[];
}

export function chainForm(chain: ToleranceChain): ChainForm {
  return {
    name: chain.name ?? '',
    risk: String(chain.risk),
    requiredUpper: chain.required ? String(chain.required.upper) : '',
    requiredLower: chain.required ? String(chain.required.lower) : '',
    links: chain.links.map(linkForm),
  };
}

/** The chain with the values of the form, or the field that is not a number. */
export function applyForm(chain: ToleranceChain, form: ChainForm): { chain: ToleranceChain } | { badField: string } {
  const risk = parseNumber(form.risk);
  if (!Number.isFinite(risk)) return { badField: 't' };
  const out: ToleranceChain = { ...chain, name: form.name, risk, links: [] };
  delete out.required;
  if (form.requiredUpper.trim() !== '' || form.requiredLower.trim() !== '') {
    const upper = parseNumber(form.requiredUpper);
    const lower = parseNumber(form.requiredLower);
    if (!Number.isFinite(upper) || !Number.isFinite(lower)) return { badField: 'required' };
    out.required = { upper, lower };
  }
  for (let i = 0; i < chain.links.length; ++i) {
    const f = form.links[i];
    const lambda = parseNumber(f.lambda);
    const alpha = parseNumber(f.alpha);
    if (!Number.isFinite(lambda) || !Number.isFinite(alpha)) return { badField: `${i + 1}` };
    let tolerance: ChainTolerance = { kind: f.kind };
    if (f.kind === 'class') tolerance = { kind: 'class', class: f.cls.trim() };
    if (f.kind === 'limits') {
      const upper = parseNumber(f.upper);
      const lower = parseNumber(f.lower);
      if (!Number.isFinite(upper) || !Number.isFinite(lower)) return { badField: `${i + 1}` };
      tolerance = { kind: 'limits', upper, lower };
    }
    const link: ChainLink = { ...chain.links[i], tolerance, lambda, alpha };
    delete link.angle;
    if (chain.type === 'planar' && (f.angleUpper.trim() !== '' || f.angleLower.trim() !== '')) {
      const upper = parseNumber(f.angleUpper);
      const lower = parseNumber(f.angleLower);
      if (!Number.isFinite(upper) || !Number.isFinite(lower)) return { badField: `${i + 1}` };
      link.angle = { kind: 'limits', upper, lower };
    }
    out.links.push(link);
  }
  return { chain: out };
}

export type DistributeMethodName = 'maxMin' | 'probabilistic';
export type DistributeRuleName = 'equal' | 'sameGrade';
export type FieldLetter = 'H' | 'h' | 'js';

export interface DistributeForm {
  method: DistributeMethodName;
  rule: DistributeRuleName;
  /** Tolerance of the closing link, mm; empty - the required one of the chain. */
  required: string;
  /** Per link: kept as it is. */
  fixed: boolean[];
  field: FieldLetter[];
}

export function distributeForm(chain: ToleranceChain): DistributeForm {
  return {
    method: 'maxMin',
    rule: 'equal',
    required: '',
    fixed: chain.links.map((l) => l.tolerance.kind === 'contact'),
    field: chain.links.map(() => 'js'),
  };
}

/** The request of asmChainDistribute, or the field that is not a number. */
export function distributeSpec(id: string, form: DistributeForm): { spec: ChainDistributeSpec } | { badField: string } {
  const spec: ChainDistributeSpec = { id, method: form.method, rule: form.rule };
  if (form.required.trim() !== '') {
    const t = parseNumber(form.required);
    if (!Number.isFinite(t) || t <= 0) return { badField: 'requiredT' };
    spec.requiredT = t;
  }
  spec.fixed = form.fixed.flatMap((f, i) => (f ? [i + 1] : []));
  spec.fields = Object.fromEntries(form.field.map((f, i) => [String(i + 1), f]));
  return { spec };
}

/** The chain with the proposed tolerances of the free links: a class when the proposal has one, else limits. */
export function applyProposal(chain: ToleranceChain, proposal: ChainDistribution): ToleranceChain {
  return {
    ...chain,
    links: chain.links.map((link, i) => {
      const p = proposal.links[i];
      if (!p || p.fixed) return link;
      const tolerance: ChainTolerance = p.class ? { kind: 'class', class: p.class } : { kind: 'limits', upper: p.upper, lower: p.lower };
      return { ...link, tolerance };
    }),
  };
}
