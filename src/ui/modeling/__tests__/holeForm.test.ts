import type { HoleStandards } from '../../../wasm/bendcore_modeling_api.mjs';
import type { FeatureForm } from '../featureForm';
import { dressUpVisibility, missingGroups, visibleSpec } from '../dressUpForm';
import { holeVisibility, limitOption, optionValue, stepCountOf, tableDimensions, withHoleOption } from '../holeForm';

const form = (type: string, options: Record<string, string> = {}, parameters: Record<string, string> = {}, extra: Partial<FeatureForm> = {}): FeatureForm => ({
  type,
  label: '',
  parameters,
  options,
  links: {},
  references: {},
  template: null,
  dimensions: null,
  ...extra,
});

const standards: HoleStandards = {
  tables: [],
  clearance: { 'GOST 11284': [{ thread: 8, diameters: [8.4, 9, 10] }] },
  counterbore: [{ thread: 8, diameter: 15, depth: 9 }],
  countersink: [{ thread: 8, diameter: 15.8, angle: 90 }],
  pins: {},
  threads: {
    pipeG: [
      { label: '1/8', designation: 'G1/8', nominal: 9.728, pitch: 0.907, minor: 8.566, drill: 8.8, taper: 0, standard: 'GOST 6357' },
      { label: '1/4', designation: 'G1/4', nominal: 13.157, pitch: 1.337, minor: 11.445, drill: 11.8, taper: 0, standard: 'GOST 6357' },
    ],
    pipeTaper: [{ label: '1/2', designation: 'Rc1/2', nominal: 20.955, pitch: 1.814, minor: 18.631, drill: 18.9, taper: 1 / 16, standard: 'GOST 6211' }],
  },
};

describe('hole wizard fields', () => {
  it('clearance from the table: standard, row, nominal; free size: diameter', () => {
    const v = holeVisibility('HoleWizard', form('HoleWizard', { kind: 'clearance' }))!;
    expect([...v.parameters].sort()).toEqual(['thread', 'x', 'y', 'z']);
    expect(v.options.has('clearanceRow')).toBe(true);
    const free = holeVisibility('HoleWizard', form('HoleWizard', { kind: 'clearance', source: 'free', head: 'counterbore' }))!;
    expect(free.parameters.has('diameter') && free.parameters.has('cbDepth')).toBe(true);
    expect(free.parameters.has('thread')).toBe(false);
  });

  it('blind end adds depth and the drill point; a sketch link hides the coordinates', () => {
    const v = holeVisibility('HoleWizard', form('HoleWizard', { kind: 'plain', end: 'blind' }, {}, { links: { sketch: 'S' } }))!;
    expect(v.parameters.has('depth') && v.parameters.has('drillAngle')).toBe(true);
    expect(v.parameters.has('x')).toBe(false);
    expect(v.links.has('sketch')).toBe(true);
  });

  it('tapped: metric shows nominal and pitch, pipe shows the size series', () => {
    const m = holeVisibility('HoleWizard', form('HoleWizard', { kind: 'tapped' }))!;
    expect(m.parameters.has('thread') && m.parameters.has('pitch')).toBe(true);
    expect(m.options.has('size')).toBe(false);
    const g = holeVisibility('HoleWizard', form('HoleWizard', { kind: 'tapped', threadStandard: 'pipeG' }))!;
    expect(g.options.has('size')).toBe(true);
    expect(g.parameters.has('thread')).toBe(false);
    const mk = holeVisibility('HoleWizard', form('HoleWizard', { kind: 'tapped', threadStandard: 'metricTaper' }))!;
    expect(mk.parameters.has('thread') && !mk.parameters.has('pitch')).toBe(true);
  });

  it('conical shows the field of the way the taper is given', () => {
    for (const [by, name] of [['ratio', 'taperRatio'], ['angle', 'taperAngle'], ['endDiameter', 'endDiameter']] as const) {
      const v = holeVisibility('HoleWizard', form('HoleWizard', { kind: 'conical', taperBy: by }))!;
      expect(v.parameters.has(name)).toBe(true);
      expect(['taperRatio', 'taperAngle', 'endDiameter'].filter((n) => v.parameters.has(n))).toEqual([name]);
    }
  });

  it('stepped hole shows only the first stepCount steps', () => {
    const v = holeVisibility('SteppedHole', form('SteppedHole', {}, { stepCount: '2' }))!;
    expect(['step1Diameter', 'step2Length', 'step3Diameter'].map((n) => v.parameters.has(n))).toEqual([true, true, false]);
    expect(stepCountOf(form('SteppedHole', {}, { stepCount: '40' }))).toBe(16);
    expect(stepCountOf(form('SteppedHole', {}, { stepCount: 'n' }))).toBe(1);
  });

  it('the face is required; a cosmetic thread needs faces', () => {
    expect(missingGroups('HoleWizard', form('HoleWizard'))).toEqual(['face']);
    expect(missingGroups('CosmeticThread', form('CosmeticThread'))).toEqual(['faces']);
    expect(dressUpVisibility('Extrude', form('Extrude'))).toBeNull();
    const spec = {
      type: 'HoleWizard',
      parameters: ['thread', 'diameter'].map((name) => ({ name, defaultExpression: '1' })),
      options: [],
      references: [{ name: 'face', kind: 'face', optional: false, multiple: false }],
      links: [],
    } as never;
    expect(visibleSpec(spec, form('HoleWizard', { kind: 'clearance' })).parameters.map((p) => p.name)).toEqual(['thread']);
  });
});

describe('sizes of the chosen standard', () => {
  const size = { name: 'size', allowed: ['1/8', '1/4', '1/2', '3'] };

  it('limits the series and falls back to the first size', () => {
    const f = form('HoleWizard', { threadStandard: 'pipeG', size: '1/2' });
    expect(limitOption(size as never, f, standards).allowed).toEqual(['1/8', '1/4']);
    expect(optionValue(limitOption(size as never, f, standards), f)).toBe('1/8');
  });

  it('a new standard takes the first size of its series', () => {
    const f = withHoleOption(form('HoleWizard', { threadStandard: 'pipeG', size: '1/4' }), 'threadStandard', 'pipeTaper', standards);
    expect(f.options).toMatchObject({ threadStandard: 'pipeTaper', size: '1/2' });
    expect(withHoleOption(form('HoleWizard'), 'hand', 'left', standards).options.hand).toBe('left');
  });

  it('table dimensions of a clearance hole with a counterbore', () => {
    const f = form('HoleWizard', { kind: 'clearance', head: 'counterbore', clearanceRow: '2' }, { thread: '8' });
    expect(tableDimensions(f, standards)).toEqual({ diameter: 9, head: { diameter: 15, depth: 9 } });
    expect(tableDimensions(form('HoleWizard', { kind: 'clearance' }, { thread: '7' }), standards)).toBeNull();
    expect(tableDimensions(form('HoleWizard', { kind: 'plain' }, { thread: '8' }), standards)).toBeNull();
  });
});
