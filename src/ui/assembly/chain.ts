// Editing of dimension chains (docs/assembly/TOLERANCE_CHAINS.md): text form of a link and of a chain.

import type { ChainLink, ChainTolerance, ToleranceChain } from '../../wasm/bendcore_assembly_api.mjs';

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
    out.links.push({ ...chain.links[i], tolerance, lambda, alpha });
  }
  return { chain: out };
}
