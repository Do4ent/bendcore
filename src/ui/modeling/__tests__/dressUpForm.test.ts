// Modes of the fillet, chamfer and shell panels: the fields shown per mode, the required picks, the
// slots and links sent to the document (src/ui/modeling/dressUpForm.ts, featureForm.ts).

import type { FeatureTypeSpec, TopoReference } from '../../../wasm/bendcore_modeling_api.mjs';
import { dressUpVisibility, firstPickSlot, missingGroups, visibleSpec } from '../dressUpForm';
import { missingInputs, newFeatureForm, toFeatureSpec } from '../featureForm';

const ref = (name: string, kind: 'edge' | 'face' | 'vertex'): TopoReference => ({ name, kind, signature: {} as TopoReference['signature'] });

const slot = (name: string, kind: 'edge' | 'face' | 'vertex', multiple = true) => ({ name, kind, multiple, optional: true });

const FILLET: FeatureTypeSpec = {
  type: 'Fillet',
  parameters: ['radius', 'endRadius', 't1', 'r1', 't2', 'r2', 'rho', 'setback'].map((name) => ({ name, defaultExpression: '1' })),
  references: [
    slot('edges', 'edge'),
    slot('faces', 'face'),
    slot('vertices', 'vertex'),
    slot('facesA', 'face'),
    slot('facesB', 'face'),
    slot('side1', 'face', false),
    slot('middle', 'face', false),
    slot('side2', 'face', false),
  ],
  options: [
    { name: 'type', allowed: ['edges', 'faceFace', 'fullRound'] },
    { name: 'radiusType', allowed: ['constant', 'variable'] },
    { name: 'law', allowed: ['linear', 'smooth'] },
    { name: 'interior', allowed: ['0', '1', '2'] },
    { name: 'reverseLaw', allowed: ['false', 'true'] },
    { name: 'profile', allowed: ['circular', 'conic', 'curvatureContinuous'] },
    { name: 'ballSide', allowed: ['inside', 'outside'] },
  ],
  links: [{ name: 'feature', types: [], optional: true }],
  hasSketch: false,
};

const CHAMFER: FeatureTypeSpec = {
  type: 'Chamfer',
  parameters: ['distance', 'distance2', 'angle', 'distance3'].map((name) => ({ name, defaultExpression: '1' })),
  references: [slot('edges', 'edge'), slot('face', 'face', false), slot('faces', 'face'), slot('vertices', 'vertex')],
  options: [
    { name: 'type', allowed: ['equal', 'twoDistances', 'distanceAngle'] },
    { name: 'target', allowed: ['edges', 'vertices'] },
    { name: 'flip', allowed: ['false', 'true'] },
  ],
  links: [{ name: 'feature', types: [], optional: true }],
  hasSketch: false,
};

const SHELL: FeatureTypeSpec = {
  type: 'Shell',
  parameters: ['thickness', 'faceThickness'].map((name) => ({ name, defaultExpression: '1' })),
  references: [slot('faces', 'face'), slot('thickFaces', 'face')],
  options: [{ name: 'direction', allowed: ['inward', 'outward'] }],
  links: [],
  hasSketch: false,
};

const label = (s: string) => s;
const names = (xs: { name: string }[]) => xs.map((x) => x.name);

describe('fillet panel modes', () => {
  it('constant radius on edges: radius, section and setback; edges, faces, vertices and the operation link', () => {
    const form = newFeatureForm(FILLET, [], 0);
    const v = visibleSpec(FILLET, form);
    expect(names(v.parameters)).toEqual(['radius', 'setback']);
    expect(names(v.references)).toEqual(['edges', 'faces', 'vertices']);
    expect(names(v.options)).toEqual(['type', 'radiusType', 'profile']);
    expect(names(v.links)).toEqual(['feature']);
    expect(firstPickSlot(FILLET, form)).toBe('edges');
  });

  it('variable radius adds the end radius, the law and as many points as chosen; setback goes away', () => {
    const form = { ...newFeatureForm(FILLET, [], 0) };
    form.options = { ...form.options, radiusType: 'variable', interior: '2' };
    const v = visibleSpec(FILLET, form);
    expect(names(v.parameters)).toEqual(['radius', 'endRadius', 't1', 'r1', 't2', 'r2']);
    expect(names(v.options)).toEqual(['type', 'radiusType', 'law', 'interior', 'reverseLaw', 'profile']);
    expect(names(v.references)).toEqual(['edges', 'faces']);
    form.options = { ...form.options, interior: '1' };
    expect(names(visibleSpec(FILLET, form).parameters)).toEqual(['radius', 'endRadius', 't1', 'r1']);
  });

  it('conic section asks for rho', () => {
    const form = newFeatureForm(FILLET, [], 0);
    form.options = { ...form.options, profile: 'conic' };
    expect(names(visibleSpec(FILLET, form).parameters)).toEqual(['radius', 'rho']);
  });

  it('face-face and full round show their own slots; the first pick moves with the mode', () => {
    const form = newFeatureForm(FILLET, [], 0);
    form.options = { ...form.options, type: 'faceFace' };
    expect(names(visibleSpec(FILLET, form).references)).toEqual(['facesA', 'facesB']);
    expect(names(visibleSpec(FILLET, form).options)).toEqual(['type', 'ballSide']);
    expect(firstPickSlot(FILLET, form)).toBe('facesA');
    form.options = { ...form.options, type: 'fullRound' };
    expect(names(visibleSpec(FILLET, form).references)).toEqual(['side1', 'middle', 'side2']);
    expect(names(visibleSpec(FILLET, form).parameters)).toEqual([]);
    expect(firstPickSlot(FILLET, form)).toBe('side1');
  });

  it('asks for one of edges, faces or an operation; full round asks for all three faces', () => {
    const form = newFeatureForm(FILLET, [], 0);
    expect(missingGroups('Fillet', form)).toEqual(['edges']);
    expect(missingInputs(FILLET, form, label)).toHaveLength(1);
    form.references.faces = [{ ref: ref('F(a)', 'face'), index: 1 }];
    expect(missingGroups('Fillet', form)).toEqual([]);
    form.references.faces = [];
    form.links.feature = 'Rib';
    expect(missingGroups('Fillet', form)).toEqual([]);
    form.options = { ...form.options, type: 'fullRound' };
    expect(missingGroups('Fillet', form)).toEqual(['side1', 'middle', 'side2']);
  });

  it('does not send picks and links of the modes the user left', () => {
    const form = newFeatureForm(FILLET, [], 0);
    form.references.edges = [{ ref: ref('E(a)', 'edge'), index: 3 }];
    form.references.side1 = [{ ref: ref('F(b)', 'face'), index: 4 }];
    form.links.feature = 'Rib';
    const edges = toFeatureSpec(form);
    expect(edges.references?.edges).toHaveLength(1);
    expect(edges.references?.side1).toEqual([]);
    expect(edges.links).toEqual({ feature: 'Rib' });
    form.options = { ...form.options, type: 'fullRound' };
    const full = toFeatureSpec(form);
    expect(full.references?.edges).toEqual([]);
    expect(full.references?.side1).toHaveLength(1);
    expect(full.links).toEqual({});
  });
});

describe('chamfer and shell panel modes', () => {
  it('chamfer: the second distance, the angle and the flip follow the kind; vertices take their own slot', () => {
    const form = newFeatureForm(CHAMFER, [], 0);
    expect(names(visibleSpec(CHAMFER, form).parameters)).toEqual(['distance']);
    expect(names(visibleSpec(CHAMFER, form).references)).toEqual(['edges', 'faces']);
    form.options = { ...form.options, type: 'twoDistances' };
    expect(names(visibleSpec(CHAMFER, form).parameters)).toEqual(['distance', 'distance2']);
    expect(names(visibleSpec(CHAMFER, form).options)).toEqual(['type', 'target', 'flip']);
    expect(names(visibleSpec(CHAMFER, form).references)).toEqual(['edges', 'faces', 'face']);
    form.options = { ...form.options, type: 'distanceAngle' };
    expect(names(visibleSpec(CHAMFER, form).parameters)).toEqual(['distance', 'angle']);
    form.options = { ...form.options, target: 'vertices', type: 'twoDistances' };
    expect(names(visibleSpec(CHAMFER, form).parameters)).toEqual(['distance', 'distance2', 'distance3']);
    expect(names(visibleSpec(CHAMFER, form).references)).toEqual(['vertices']);
    expect(missingGroups('Chamfer', form)).toEqual(['vertices']);
    expect(firstPickSlot(CHAMFER, form)).toBe('vertices');
  });

  it('shell: the own thickness shows once faces with their own thickness are picked', () => {
    const form = newFeatureForm(SHELL, [], 0);
    expect(names(visibleSpec(SHELL, form).parameters)).toEqual(['thickness']);
    form.references.thickFaces = [{ ref: ref('F(bottom)', 'face'), index: 0 }];
    expect(names(visibleSpec(SHELL, form).parameters)).toEqual(['thickness', 'faceThickness']);
    expect(missingGroups('Shell', form)).toEqual(['faces']);
  });

  it('other feature types are unchanged', () => {
    const spec: FeatureTypeSpec = { ...SHELL, type: 'Extrude' };
    const form = newFeatureForm(spec, [], 0);
    expect(dressUpVisibility('Extrude', form)).toBeNull();
    expect(visibleSpec(spec, form)).toEqual(spec);  // no field of the fake spec is a field of a mode
  });
});

describe('first pick slot of other feature types', () => {
  test('the first required slot is active, not an optional slot before it (sweep along a model edge)', () => {
    const SWEEP: FeatureTypeSpec = {
      type: 'Sweep',
      parameters: [],
      references: [slot('profileEdges', 'edge'), { name: 'pathEdges', kind: 'edge', multiple: true, optional: false }],
      options: [],
      links: [],
      hasSketch: false,
    };
    expect(firstPickSlot(SWEEP, newFeatureForm(SWEEP, [], 0))).toBe('pathEdges');
  });
});

describe('base operations of level 2 (A3): fields follow the extent, start, second direction, twist', () => {
  const EXTRUDE: FeatureTypeSpec = {
    type: 'Extrude',
    parameters: ['distance', 'distance2', 'draftAngle', 'draftAngle2', 'startOffset', 'endOffset'].map((name) => ({ name, defaultExpression: '0' })),
    references: ['limit', 'startFace', 'startVertex', 'endVertex'].map((n) => slot(n, n.endsWith('Vertex') ? 'vertex' : 'face', false)),
    options: [
      { name: 'extent', allowed: ['blind', 'twoSided', 'upToVertex', 'upToBody', 'offsetFromFace'] },
      { name: 'start', allowed: ['sketchPlane', 'offset', 'vertex', 'surface'] },
      { name: 'draftDirection2', allowed: ['inward', 'outward'] },
    ],
    links: [],
    hasSketch: true,
  };
  const names = (spec: FeatureTypeSpec) => ({
    p: spec.parameters.map((x) => x.name),
    r: spec.references.map((x) => x.name),
    o: spec.options.map((x) => x.name),
  });

  test('extrude: the offset, the vertex and the second draft appear only with their mode', () => {
    const form = newFeatureForm(EXTRUDE, [], 0);
    let n = names(visibleSpec(EXTRUDE, form));
    expect(n.p).toEqual(['distance', 'distance2', 'draftAngle']);
    expect(n.r).toEqual(['limit']);
    expect(n.o).toEqual(['extent', 'start']);

    const twoSided = { ...form, options: { ...form.options, extent: 'twoSided' } };
    n = names(visibleSpec(EXTRUDE, twoSided));
    expect(n.p).toContain('draftAngle2');
    expect(n.o).toContain('draftDirection2');

    const vertices = { ...form, options: { ...form.options, extent: 'upToVertex', start: 'vertex' } };
    n = names(visibleSpec(EXTRUDE, vertices));
    expect(n.r).toEqual(['limit', 'startVertex', 'endVertex']);
    expect(missingGroups('Extrude', vertices)).toEqual(['startVertex', 'endVertex']);
    expect(firstPickSlot(EXTRUDE, vertices)).toBe('startVertex');
    const offsetFace = { ...form, options: { ...form.options, extent: 'offsetFromFace', start: 'offset' } };
    n = names(visibleSpec(EXTRUDE, offsetFace));
    expect(n.p).toEqual(['distance', 'distance2', 'draftAngle', 'startOffset', 'endOffset']);
    expect(missingGroups('Extrude', offsetFace)).toEqual(['limit']);
  });

  test('a missing vertex or face is named in the panel and filled slots satisfy it', () => {
    const form = newFeatureForm(EXTRUDE, [], 0);
    const surf = { ...form, options: { ...form.options, start: 'surface' } };
    expect(missingInputs(EXTRUDE, surf, (s) => s)).toEqual([expect.any(String)]);
    const filled = { ...surf, references: { startFace: [{ ref: ref('F1', 'face'), index: 1 }] } };
    expect(missingInputs(EXTRUDE, filled, (s) => s)).toEqual([]);
    expect(toFeatureSpec(filled).references?.startFace).toHaveLength(1);
  });

  const REVOLVE: FeatureTypeSpec = {
    type: 'Revolve',
    parameters: ['angle', 'angle2'].map((name) => ({ name, defaultExpression: '1' })),
    references: ['limit', 'vertex', 'limit2', 'vertex2'].map((n) => slot(n, n.startsWith('vertex') ? 'vertex' : 'face', false)),
    options: [
      { name: 'extent', allowed: ['full', 'angle', 'upToVertex', 'upToSurface'] },
      { name: 'extent2', allowed: ['none', 'angle', 'upToVertex', 'upToSurface'] },
    ],
    links: [],
    hasSketch: true,
  };

  test('revolve: the second direction needs a first end; slots follow the ends', () => {
    const form = newFeatureForm(REVOLVE, [], 0);
    expect(names(visibleSpec(REVOLVE, form))).toEqual({ p: ['angle', 'angle2'], r: [], o: ['extent'] });
    const toSurface = { ...form, options: { extent: 'upToSurface', extent2: 'upToVertex' } };
    expect(names(visibleSpec(REVOLVE, toSurface))).toEqual({ p: ['angle', 'angle2'], r: ['limit', 'vertex2'], o: ['extent', 'extent2'] });
    expect(missingGroups('Revolve', toSurface)).toEqual(['limit', 'vertex2']);
  });

  const SWEEP: FeatureTypeSpec = {
    type: 'Sweep',
    parameters: ['twistAngle', 'twistLength'].map((name) => ({ name, defaultExpression: '1' })),
    references: [slot('supportFace', 'face', false)],
    options: [
      { name: 'orientation', allowed: ['correctedFrenet', 'support'] },
      { name: 'twist', allowed: ['none', 'perLength', 'total'] },
    ],
    links: [],
    hasSketch: true,
  };

  test('sweep: twist fields and the support face follow the twist and orientation', () => {
    const form = newFeatureForm(SWEEP, [], 0);
    expect(names(visibleSpec(SWEEP, form))).toEqual({ p: [], r: [], o: ['orientation', 'twist'] });
    const perLength = { ...form, options: { ...form.options, twist: 'perLength' } };
    expect(names(visibleSpec(SWEEP, perLength)).p).toEqual(['twistAngle', 'twistLength']);
    const total = { ...form, options: { ...form.options, twist: 'total', orientation: 'support' } };
    const n = names(visibleSpec(SWEEP, total));
    expect(n.p).toEqual(['twistAngle']);
    expect(n.r).toEqual(['supportFace']);
    expect(missingGroups('Sweep', total)).toEqual(['supportFace']);
  });
});
