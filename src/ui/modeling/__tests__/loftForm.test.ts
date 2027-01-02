import type { FeatureTypeSpec } from '../../../wasm/bendcore_modeling_api.mjs';
import { missingGroups, visibleSpec } from '../dressUpForm';
import { newFeatureForm } from '../featureForm';
import type { FeatureForm } from '../featureForm';
import { loftHidden, loftRequiredGroups } from '../loftForm';

const slot = (name: string, kind: 'face' | 'edge') => ({ name, kind, multiple: kind === 'edge', optional: true });
const numbered = (prefix: string, n: number, suffix = ''): string[] => Array.from({ length: n }, (_, i) => `${prefix}${i + 1}${suffix}`);

const LOFT: FeatureTypeSpec = {
  type: 'Loft',
  parameters: [
    { name: 'startWeight', defaultExpression: '1' },
    { name: 'endWeight', defaultExpression: '1' },
  ],
  references: [
    ...numbered('guideEdges', 6).map((n) => slot(n, 'edge')),
    slot('centerEdges', 'edge'),
    slot('startSupport', 'face'),
    slot('endSupport', 'face'),
  ],
  options: [
    { name: 'mode', allowed: ['boss', 'cut', 'newBody'] },
    { name: 'guides', allowed: ['sketch', 'edges', 'curve'] },
    { name: 'centerline', allowed: ['none', 'sketch', 'edges', 'curve'] },
    { name: 'startCondition', allowed: ['none', 'normal', 'tangentFace', 'curvatureFace'] },
    { name: 'endCondition', allowed: ['none', 'normal', 'tangentFace', 'curvatureFace'] },
  ],
  links: [
    { name: 'section1', types: ['Sketch'], optional: false },
    ...numbered('guide', 6).map((name) => ({ name, types: ['Sketch'], optional: true })),
    { name: 'centerSketch', types: ['Sketch'], optional: true },
    ...numbered('guideCurve', 6).map((name) => ({ name, types: ['Sketch3D', 'Helix'], optional: true })),
    { name: 'centerCurve', types: ['Sketch3D', 'Helix'], optional: true },
  ],
  tables: [{ name: 'sync', columns: ['section', 'vertex'], freeColumns: false, maxRows: 256 }],
  hasSketch: false,
};

const BOUNDARY: FeatureTypeSpec = {
  type: 'Boundary',
  parameters: [],
  references: numbered('curve', 8).flatMap((c) => [slot(`${c}Edges`, 'edge'), slot(`${c}Face`, 'face')]),
  options: [
    { name: 'mode', allowed: ['boss', 'cut', 'newBody'] },
    { name: 'boundaryLayout', allowed: ['network', 'loop'] },
    { name: 'result', allowed: ['surface', 'solid'] },
    ...numbered('curve', 8).flatMap((c) => [
      { name: `${c}Source`, allowed: ['sketch', 'edges', 'curve'] },
      { name: `${c}Direction`, allowed: ['1', '2'] },
      { name: `${c}Continuity`, allowed: ['G0', 'G1', 'G2'] },
    ]),
  ],
  links: numbered('curve', 8).map((name) => ({ name, types: ['Sketch'], optional: true })),
  tables: [],
  hasSketch: false,
};

const form = (spec: FeatureTypeSpec, options: Record<string, string> = {}): FeatureForm => ({ ...newFeatureForm(spec, [], 0), options });
const names = (xs: ReadonlySet<string>) => [...xs].sort();

describe('loft of level 2: fields follow the choices', () => {
  test('by default only the sketches of guides are offered and no weights', () => {
    const h = loftHidden('Loft', form(LOFT))!;
    expect(names(h.parameters)).toEqual(['endWeight', 'startWeight']);
    expect(names(h.references)).toEqual([...numbered('guideEdges', 6), 'centerEdges', 'endSupport', 'startSupport'].sort());
    expect(names(h.links)).toEqual(['centerCurve', 'centerSketch', ...numbered('guideCurve', 6)].sort());
    const spec = visibleSpec(LOFT, form(LOFT));
    expect(spec.links.map((l) => l.name)).toEqual(['section1', ...numbered('guide', 6)]);
    expect(spec.parameters).toEqual([]);
  });

  test('guides from edges swap the slots; a centre line sketch or edges shows its slot', () => {
    const h = loftHidden('Loft', form(LOFT, { guides: 'edges', centerline: 'sketch' }))!;
    expect(names(h.links)).toEqual([...numbered('guide', 6), ...numbered('guideCurve', 6), 'centerCurve'].sort());
    expect(h.references.has('guideEdges1')).toBe(false);
    expect(h.links.has('centerSketch')).toBe(false);
    expect(loftHidden('Loft', form(LOFT, { centerline: 'edges' }))!.references.has('centerEdges')).toBe(false);
  });

  test('curve nodes as guides and as centre line (3D sketch): their link slots are shown and required', () => {
    const h = loftHidden('Loft', form(LOFT, { guides: 'curve', centerline: 'curve' }))!;
    expect(h.links.has('guideCurve1')).toBe(false);
    expect(h.links.has('guideCurve6')).toBe(false);
    expect(h.links.has('centerCurve')).toBe(false);
    expect(names(h.links)).toEqual([...numbered('guide', 6), 'centerSketch'].sort());
    expect(loftRequiredGroups('Loft', form(LOFT, { centerline: 'curve' }))).toEqual([['link:centerCurve']]);
  });

  test('an end condition shows its weight; a face is asked for tangency and curvature only', () => {
    const normal = loftHidden('Loft', form(LOFT, { startCondition: 'normal' }))!;
    expect(normal.parameters.has('startWeight')).toBe(false);
    expect(normal.parameters.has('endWeight')).toBe(true);
    expect(normal.references.has('startSupport')).toBe(true);
    const tangent = form(LOFT, { startCondition: 'tangentFace', endCondition: 'curvatureFace' });
    const h = loftHidden('Loft', tangent)!;
    expect(h.references.has('startSupport')).toBe(false);
    expect(h.references.has('endSupport')).toBe(false);
    expect(loftRequiredGroups('Loft', tangent)).toEqual([['startSupport'], ['endSupport']]);
    expect(missingGroups('Loft', tangent)).toEqual(['startSupport', 'endSupport']);
    expect(loftRequiredGroups('Loft', form(LOFT, { startCondition: 'normal' }))).toEqual([]);
  });

  test('a centre line needs its sketch or edges', () => {
    expect(loftRequiredGroups('Loft', form(LOFT, { centerline: 'sketch' }))).toEqual([['link:centerSketch']]);
    expect(loftRequiredGroups('Loft', form(LOFT, { centerline: 'edges' }))).toEqual([['centerEdges']]);
  });

  test('other feature types are not touched', () => {
    expect(loftHidden('Extrude', form(LOFT))).toBeNull();
    expect(loftRequiredGroups('Extrude', form(LOFT))).toBeNull();
  });
});

describe('boundary: fields follow the choices', () => {
  test('a curve from edges shows its edges, a tangent curve its support face', () => {
    const h = loftHidden('Boundary', form(BOUNDARY, { curve2Source: 'edges', curve1Continuity: 'G1' }))!;
    expect(h.references.has('curve2Edges')).toBe(false);
    expect(h.links.has('curve2')).toBe(true);
    expect(h.references.has('curve1Edges')).toBe(true);
    expect(h.references.has('curve1Face')).toBe(false);
    expect(h.references.has('curve3Face')).toBe(true);
    expect(h.options.has('mode')).toBe(true);
    expect(loftHidden('Boundary', form(BOUNDARY, { result: 'solid' }))!.options.has('mode')).toBe(false);
  });

  test('one curve is required; every curve with a condition needs its face', () => {
    const f = form(BOUNDARY, { curve1Continuity: 'G1', curve3Continuity: 'G2' });
    expect(loftRequiredGroups('Boundary', f)).toEqual([
      [...numbered('link:curve', 8), ...numbered('curve', 8, 'Edges')],
      ['curve1Face'],
      ['curve3Face'],
    ]);
    expect(missingGroups('Boundary', f)).toEqual(['curve1', 'curve1Face', 'curve3Face']);
  });

  test('the inner curves of a loop have no condition', () => {
    const f = form(BOUNDARY, { boundaryLayout: 'loop', curve5Direction: '2', curve5Continuity: 'G1' });
    const h = loftHidden('Boundary', f)!;
    expect(h.options.has('curve5Continuity')).toBe(true);
    expect(h.references.has('curve5Face')).toBe(true);
    expect(loftRequiredGroups('Boundary', f)!.some((g) => g[0] === 'curve5Face')).toBe(false);
  });
});
