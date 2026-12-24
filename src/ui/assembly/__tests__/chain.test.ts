import { applyForm, chainForm, lawOf, parseNumber } from '../chain';
import type { ToleranceChain } from '../../../wasm/bendcore_assembly_api.mjs';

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
