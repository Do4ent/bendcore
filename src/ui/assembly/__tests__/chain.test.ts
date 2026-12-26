import { applyForm, applyProposal, chainForm, distributeForm, distributeSpec, lawOf, parseNumber } from '../chain';
import type { ChainDistribution, ToleranceChain } from '../../../wasm/bendcore_assembly_api.mjs';

const ref = { path: [1], kind: 'face' as const, index: 0 };
const chain: ToleranceChain = {
  id: 'Chain001',
  a: ref,
  b: ref,
  risk: 3,
  links: [{ name: 'L', kind: 'part', dimension: '', from: ref, to: ref, tolerance: { kind: 'none' }, lambda: 1 / 9, alpha: 0 }],
};

test('numbers with a dot, a comma and a minus sign', () => {
  expect(parseNumber('-0,15')).toBe(-0.15);
  expect(parseNumber('−2.5')).toBe(-2.5);
  expect(parseNumber('1e-3')).toBe(0.001);
  expect(parseNumber('')).toBeNaN();
  expect(parseNumber('3x')).toBeNaN();
});

test('the form round-trips a chain and reports the bad field', () => {
  expect(applyForm(chain, chainForm(chain))).toEqual({ chain: { ...chain, name: '' } });
  const form = chainForm(chain);
  form.links[0] = { ...form.links[0], kind: 'limits', upper: '0,2', lower: '0' };
  form.requiredUpper = '0.5';
  form.requiredLower = '0';
  const r = applyForm(chain, form);
  expect('chain' in r && r.chain.links[0].tolerance).toEqual({ kind: 'limits', upper: 0.2, lower: 0 });
  expect('chain' in r && r.chain.required).toEqual({ upper: 0.5, lower: 0 });
  form.links[0].upper = 'q';
  expect(applyForm(chain, form)).toEqual({ badField: '1' });
});

test('distribution laws', () => {
  expect(lawOf(1 / 3)).toBe('uniform');
  expect(lawOf(1 / 6)).toBe('triangular');
  expect(lawOf(0.2)).toBe('custom');
});

const planar: ToleranceChain = {
  ...chain,
  type: 'planar',
  links: [
    { ...chain.links[0], tolerance: { kind: 'limits', upper: 0.05, lower: -0.05 } },
    { ...chain.links[0], tolerance: { kind: 'contact' } },
  ],
};

test('the angular tolerance of a planar link is a form field and stays out of a linear chain', () => {
  const form = chainForm(planar);
  expect(form.links[0].angleUpper).toBe('');
  form.links[0] = { ...form.links[0], angleUpper: '0,1', angleLower: '-0.1' };
  const r = applyForm(planar, form);
  expect('chain' in r && r.chain.links[0].angle).toEqual({ kind: 'limits', upper: 0.1, lower: -0.1 });
  expect('chain' in r && 'angle' in r.chain.links[1]).toBe(false);
  expect(chainForm('chain' in r ? r.chain : planar).links[0].angleLower).toBe('-0.1');
  form.links[0].angleLower = 'x';
  expect(applyForm(planar, form)).toEqual({ badField: '1' });
  // A linear chain never takes an angle.
  const linear = chainForm(chain);
  linear.links[0] = { ...linear.links[0], angleUpper: '1', angleLower: '-1' };
  const l = applyForm(chain, linear);
  expect('chain' in l && 'angle' in l.chain.links[0]).toBe(false);
});

test('the request of the inverse problem keeps contact links and the field letters', () => {
  const form = distributeForm(planar);
  expect(form.fixed).toEqual([false, true]);
  form.rule = 'sameGrade';
  form.field = ['H', 'js'];
  const r = distributeSpec('Chain001', form);
  expect(r).toEqual({ spec: { id: 'Chain001', method: 'maxMin', rule: 'sameGrade', fixed: [2], fields: { '1': 'H', '2': 'js' } } });
  form.required = '0,45';
  expect('spec' in distributeSpec('Chain001', form) && (distributeSpec('Chain001', form) as { spec: { requiredT?: number } }).spec.requiredT).toBe(0.45);
  form.required = '-1';
  expect(distributeSpec('Chain001', form)).toEqual({ badField: 'requiredT' });
});

test('a proposal replaces the tolerances of the free links only', () => {
  const proposal: ChainDistribution = {
    grade: 10,
    unitCount: 84.3,
    achieved: 0.344,
    reserve: 0.106,
    requiredT: 0.45,
    links: [
      { fixed: false, nominal: 100, coefficient: 1, tolerance: 0.14, upper: 0.07, lower: -0.07, class: 'js10' },
      { fixed: true, nominal: 30, coefficient: 1, tolerance: 0, upper: 0, lower: 0, class: '' },
    ],
  };
  const out = applyProposal(planar, proposal);
  expect(out.links[0].tolerance).toEqual({ kind: 'class', class: 'js10' });
  expect(out.links[1].tolerance).toEqual({ kind: 'contact' });
  const equal = applyProposal(planar, { ...proposal, links: [{ ...proposal.links[0], class: '', upper: 0.075, lower: -0.075 }, proposal.links[1]] });
  expect(equal.links[0].tolerance).toEqual({ kind: 'limits', upper: 0.075, lower: -0.075 });
});
