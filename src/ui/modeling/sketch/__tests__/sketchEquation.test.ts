// Pure helpers of the command "Кривая по уравнению" (sketchEquation.ts): the tool of the panel, the refusals before the kernel, the numbers.

import type { SketchEquationReport } from '../../../../wasm/bendcore_modeling_api.mjs';
import { buildEquationTool, defaultEquationInput, equationReportKey, fieldLabel, modeDefaults, parseNumber } from '../sketchEquation';
import type { EquationInput } from '../sketchEquation';

const input = (over: Partial<EquationInput> = {}): EquationInput => ({ ...defaultEquationInput(), ...over });

describe('parseNumber', () => {
  it('reads points and commas, exponents and signs; refuses text, empty and non-finite values', () => {
    expect(parseNumber(' 12,5 ')).toBe(12.5);
    expect(parseNumber('-0.25')).toBe(-0.25);
    expect(parseNumber('1e-3')).toBe(0.001);
    expect(parseNumber('.5')).toBe(0.5);
    for (const bad of ['', ' ', 'abc', '1..2', '1 2', '2*pi', 'Infinity', '1e999', '--1']) expect(parseNumber(bad)).toBeNull();
  });
});

describe('buildEquationTool', () => {
  it('cartesian: y(x), limits, tolerance and segments go to the tool; the text is trimmed', () => {
    expect(buildEquationTool(input({ y: ' x^2/20 ', t0: '-10', t1: '10', tolerance: '0,001', segments: '64', closed: true }))).toEqual({
      tool: { name: 'equation-curve', mode: 'cartesian', y: 'x^2/20', t0: -10, t1: 10, tolerance: 0.001, segments: 64, closed: true },
    });
  });

  it('parametric carries x and y, polar carries r; an empty tolerance and segments are left to the kernel', () => {
    const p = buildEquationTool(input({ mode: 'parametric', x: '10*cos(t)', y: '10*sin(t)', t0: '0', t1: '360', tolerance: '', segments: '' }));
    expect(p).toEqual({ tool: { name: 'equation-curve', mode: 'parametric', x: '10*cos(t)', y: '10*sin(t)', t0: 0, t1: 360, closed: false } });
    const q = buildEquationTool(input({ mode: 'polar', r: 't*pi/180', t0: '0', t1: '360', tolerance: '' }));
    expect(q).toEqual({ tool: { name: 'equation-curve', mode: 'polar', r: 't*pi/180', t0: 0, t1: 360, closed: false } });
  });

  it('refuses an empty expression of the chosen mode only, naming it', () => {
    expect(buildEquationTool(input({ mode: 'cartesian', y: '  ' }))).toEqual({ error: 'sketch.equation.err.empty', values: { f: 'y(x)' } });
    expect(buildEquationTool(input({ mode: 'parametric', x: '', y: '1' }))).toEqual({ error: 'sketch.equation.err.empty', values: { f: 'x(t)' } });
    expect(buildEquationTool(input({ mode: 'parametric', x: '1', y: '' }))).toEqual({ error: 'sketch.equation.err.empty', values: { f: 'y(t)' } });
    expect(buildEquationTool(input({ mode: 'polar', r: '' }))).toEqual({ error: 'sketch.equation.err.empty', values: { f: 'r(t)' } });
    // the other modes' fields do not matter
    expect('tool' in buildEquationTool(input({ mode: 'polar', r: '5', x: '', y: '' }))).toBe(true);
  });

  it('refuses a long expression, limits that are not numbers, an upside-down range and a polar range over 3600 degrees', () => {
    expect(buildEquationTool(input({ y: 'x+'.repeat(300) }))).toMatchObject({ error: 'sketch.equation.err.long' });
    expect(buildEquationTool(input({ t0: 'a' }))).toEqual({ error: 'sketch.equation.err.range' });
    expect(buildEquationTool(input({ t1: '' }))).toEqual({ error: 'sketch.equation.err.range' });
    expect(buildEquationTool(input({ t0: '5', t1: '5' }))).toEqual({ error: 'sketch.equation.err.order' });
    expect(buildEquationTool(input({ t0: '5', t1: '1' }))).toEqual({ error: 'sketch.equation.err.order' });
    expect(buildEquationTool(input({ mode: 'polar', r: '1', t0: '0', t1: '3601' }))).toEqual({ error: 'sketch.equation.err.angle' });
  });

  it('the link to the document variables is on by default and is sent to the kernel only when it is switched off', () => {
    expect(defaultEquationInput().link).toBe(true);
    const on = buildEquationTool(input({ y: 'x^2/k' }));
    expect('tool' in on && 'link' in on.tool).toBe(false);
    expect(buildEquationTool(input({ y: 'x^2/k', link: false, closed: true, tolerance: '', segments: '' }))).toEqual({
      tool: { name: 'equation-curve', mode: 'cartesian', y: 'x^2/k', t0: -10, t1: 10, closed: true, link: false },
    });
  });

  it('refuses a tolerance under 1e-6 and a number of segments that is not a whole number from 4 to 256', () => {
    expect(buildEquationTool(input({ tolerance: '0' }))).toEqual({ error: 'sketch.equation.err.tolerance' });
    expect(buildEquationTool(input({ tolerance: '1e-7' }))).toEqual({ error: 'sketch.equation.err.tolerance' });
    expect(buildEquationTool(input({ tolerance: 'x' }))).toEqual({ error: 'sketch.equation.err.tolerance' });
    expect('tool' in buildEquationTool(input({ tolerance: '0.000001' }))).toBe(true);
    for (const bad of ['3', '257', '10.5', 'many']) {
      expect(buildEquationTool(input({ segments: bad }))).toEqual({ error: 'sketch.equation.err.segments', values: { min: '4', max: '256' } });
    }
    expect('tool' in buildEquationTool(input({ segments: '4' }))).toBe(true);
    expect('tool' in buildEquationTool(input({ segments: '256' }))).toBe(true);
  });
});

describe('labels and examples', () => {
  it('names the fields of each mode', () => {
    expect(fieldLabel('cartesian', 'y')).toBe('y(x)');
    expect(fieldLabel('parametric', 'y')).toBe('y(t)');
    expect(fieldLabel('parametric', 'x')).toBe('x(t)');
    expect(fieldLabel('polar', 'r')).toBe('r(t)');
  });

  it('every mode has an example range that the tool builder accepts', () => {
    for (const mode of ['cartesian', 'parametric', 'polar'] as const) {
      expect('tool' in buildEquationTool(input({ mode, ...modeDefaults(mode) }))).toBe(true);
    }
  });

  it('the message of the report follows the way the curve was closed', () => {
    const base: SketchEquationReport = { mode: 'cartesian', segments: 32, deviation: 0.001, length: 22.9, closed: 'none', linked: false, variables: [] };
    expect(equationReportKey(base)).toBe('sketch.equation.done.open');
    expect(equationReportKey({ ...base, closed: 'line' })).toBe('sketch.equation.done.line');
    expect(equationReportKey({ ...base, closed: 'curve' })).toBe('sketch.equation.done.curve');
  });
});
