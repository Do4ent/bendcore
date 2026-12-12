// Modes of the body operations of level 2 (SplitBody, MoveBody, ScaleBody, MirrorPart, DerivedPart):
// the fields shown per mode and the required picks (src/ui/modeling/bodiesForm.ts, dressUpForm.ts).

import type { FeatureTypeSpec } from '../../../wasm/bendcore_modeling_api.mjs';
import { bodiesRequiredGroups, bodiesVisibility } from '../bodiesForm';
import { firstPickSlot, missingGroups, visibleSpec } from '../dressUpForm';
import type { FeatureForm } from '../featureForm';
import { newFeatureForm } from '../featureForm';

const slot = (name: string, kind: 'edge' | 'face' | 'vertex', optional = true) => ({ name, kind, multiple: true, optional });

const MOVE: FeatureTypeSpec = {
  type: 'MoveBody',
  parameters: ['dx', 'dy', 'dz', 'angle', 'distance'].map((name) => ({ name, defaultExpression: '0' })),
  references: [
    slot('bodies', 'face', false), slot('from', 'vertex'), slot('to', 'vertex'), slot('axisEdge', 'edge'),
    slot('moveFace', 'face'), slot('targetFace', 'face'),
  ],
  options: [
    { name: 'mode', allowed: ['translate', 'rotate', 'points', 'mate'] },
    { name: 'axis', allowed: ['Z', 'X', 'Y', 'edge', 'datum'] },
    { name: 'mate', allowed: ['coincident', 'aligned', 'concentric'] },
    { name: 'copy', allowed: ['false', 'true'] },
  ],
  links: [{ name: 'axis', types: ['DatumAxis'], optional: true }],
  hasSketch: false,
};

const SPLIT: FeatureTypeSpec = {
  type: 'SplitBody',
  parameters: [{ name: 'offset', defaultExpression: '0' }],
  references: [slot('bodies', 'face', false), slot('toolFaces', 'face'), slot('keepFaces', 'face')],
  options: [
    { name: 'tool', allowed: ['XY', 'XZ', 'YZ', 'planeFace', 'datum', 'faces', 'surface'] },
    { name: 'keep', allowed: ['all', 'positive', 'negative', 'faces'] },
  ],
  links: [{ name: 'plane', types: ['DatumPlane', 'DatumCsys'], optional: true }],
  hasSketch: false,
};

const form = (spec: FeatureTypeSpec, options: Record<string, string> = {}): FeatureForm => ({ ...newFeatureForm(spec, [], 0), options });

describe('body operations: fields of the mode', () => {
  test('move: translate, rotate, by points, mate', () => {
    const names = (f: FeatureForm) => {
      const v = bodiesVisibility('MoveBody', f)!;
      return [[...v.parameters], [...v.options], [...v.references], [...v.links]];
    };
    expect(names(form(MOVE))).toEqual([['dx', 'dy', 'dz'], ['mode', 'copy'], ['bodies'], []]);
    expect(names(form(MOVE, { mode: 'rotate', axis: 'edge' }))).toEqual([['angle'], ['mode', 'copy', 'axis'], ['bodies', 'axisEdge'], []]);
    expect(names(form(MOVE, { mode: 'rotate', axis: 'datum' }))[3]).toEqual(['axis']);
    expect(names(form(MOVE, { mode: 'points' }))[2]).toEqual(['bodies', 'from', 'to']);
    expect(names(form(MOVE, { mode: 'mate' }))).toEqual([['distance'], ['mode', 'copy', 'mate'], ['bodies', 'moveFace', 'targetFace'], []]);
  });

  test('move: the panel shows the reduced spec and asks for the slot of the mode', () => {
    const f = form(MOVE, { mode: 'points' });
    const spec = visibleSpec(MOVE, f);
    expect(spec.references.map((r) => r.name)).toEqual(['bodies', 'from', 'to']);
    expect(spec.parameters).toEqual([]);
    expect(missingGroups('MoveBody', f)).toEqual(['bodies', 'from', 'to']);
    expect(firstPickSlot(MOVE, f)).toBe('bodies');
    expect(bodiesRequiredGroups('MoveBody', form(MOVE, { mode: 'mate' }))).toEqual([['bodies'], ['moveFace'], ['targetFace']]);
  });

  test('split: tool decides the faces, the offset and the link; keep by faces adds its slot', () => {
    const v = (o: Record<string, string>) => {
      const x = bodiesVisibility('SplitBody', form(SPLIT, o))!;
      return [[...x.parameters], [...x.references], [...x.links]];
    };
    expect(v({})).toEqual([['offset'], ['bodies'], []]);
    expect(v({ tool: 'planeFace' })).toEqual([['offset'], ['bodies', 'toolFaces'], []]);
    expect(v({ tool: 'faces', keep: 'faces' })).toEqual([[], ['bodies', 'toolFaces', 'keepFaces'], []]);
    expect(v({ tool: 'datum' })).toEqual([['offset'], ['bodies'], ['plane']]);
    expect(bodiesRequiredGroups('SplitBody', form(SPLIT, { tool: 'datum' }))).toEqual([['bodies'], ['link:plane']]);
    expect(bodiesRequiredGroups('SplitBody', form(SPLIT, { tool: 'surface', keep: 'faces' }))).toEqual([['bodies'], ['toolFaces'], ['keepFaces']]);
  });

  test('scale, mirror part, derived part', () => {
    const scale = (o: Record<string, string>) => bodiesVisibility('ScaleBody', { ...form(SPLIT), options: o });
    expect([...scale({})!.parameters]).toEqual(['factor']);
    expect([...scale({ mode: 'nonUniform' })!.parameters]).toEqual(['kx', 'ky', 'kz']);
    expect(scale({ center: 'point' })!.references).toEqual(['bodies', 'point']);
    expect(bodiesRequiredGroups('ScaleBody', { ...form(SPLIT), options: { center: 'point' } })).toEqual([['bodies'], ['point']]);
    expect(bodiesRequiredGroups('MirrorPart', { ...form(SPLIT), options: {} })).toEqual([]);
    expect(bodiesRequiredGroups('MirrorPart', { ...form(SPLIT), options: { plane: 'face' } })).toEqual([['face']]);
    expect(bodiesRequiredGroups('MirrorPart', { ...form(SPLIT), options: { plane: 'datum' } })).toEqual([['link:plane']]);
    const derived = bodiesVisibility('DerivedPart', form(SPLIT))!;
    expect([...derived.options]).toEqual(['sourcePart', 'bodies', 'mirror', 'mode']);
    expect([...derived.parameters]).toEqual(['scale', 'dx', 'dy', 'dz']);
    expect(bodiesVisibility('Fillet', form(SPLIT))).toBeNull();
    expect(bodiesRequiredGroups('Fillet', form(SPLIT))).toBeNull();
  });
});
