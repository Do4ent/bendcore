import type { FeatureTypeSpec, PartMesh, SurfaceBodyInfo } from '../../../wasm/bendcore_modeling_api.mjs';
import { missingGroups, visibleSpec } from '../dressUpForm';
import { newFeatureForm } from '../featureForm';
import type { FeatureForm } from '../featureForm';
import { SURFACE_TYPES, surfaceHidden, surfaceRequiredGroups } from '../surfaceForm';
import { freeEdgeNames, hiddenSurfaceIndices, hideSurfaceBodies, problemFaceNames } from '../surfaceView';

const slot = (name: string, kind: 'face' | 'edge', optional = false) => ({ name, kind, multiple: true, optional });

const PLANAR: FeatureTypeSpec = {
  type: 'PlanarSurface',
  parameters: [],
  references: [slot('edges', 'edge', true)],
  options: [{ name: 'source', allowed: ['sketch', 'edges'] }],
  links: [{ name: 'sketch', types: ['Sketch'], optional: true }],
  tables: [],
  hasSketch: false,
};
const FILL: FeatureTypeSpec = {
  type: 'FillSurface',
  parameters: [],
  references: [slot('edges', 'edge'), slot('supports', 'face', true)],
  options: [{ name: 'continuity', allowed: ['G0', 'G1', 'G2'] }],
  links: [{ name: 'constraint', types: ['Sketch'], optional: true }],
  tables: [],
  hasSketch: false,
};
const KNIT: FeatureTypeSpec = {
  type: 'KnitSurface',
  parameters: [{ name: 'tolerance', defaultExpression: '0.001' }],
  references: [slot('faces', 'face')],
  options: [
    { name: 'solid', allowed: ['false', 'true'] },
    { name: 'mode', allowed: ['newBody', 'boss', 'cut'] },
  ],
  links: [],
  tables: [],
  hasSketch: false,
};
const EXTRUDE: FeatureTypeSpec = {
  type: 'Extrude',
  parameters: [{ name: 'distance', defaultExpression: '10' }],
  references: [],
  options: [
    { name: 'mode', allowed: ['boss', 'cut', 'newBody'] },
    { name: 'result', allowed: ['solid', 'surface'] },
    { name: 'caps', allowed: ['false', 'true'] },
  ],
  links: [{ name: 'sketch', types: ['Sketch'], optional: false }],
  tables: [],
  hasSketch: false,
};

const TRIM: FeatureTypeSpec = {
  type: 'TrimSurface',
  parameters: [{ name: 'offset', defaultExpression: '0' }],
  references: [slot('faces', 'face'), slot('tools', 'face', true)],
  options: [
    { name: 'trim', allowed: ['byTool', 'mutual'] },
    { name: 'tool', allowed: ['surface', 'XY', 'XZ', 'YZ', 'planeFace', 'datum', 'sketch'] },
    { name: 'keep', allowed: ['positive', 'negative', 'all'] },
    { name: 'keepTool', allowed: ['positive', 'negative', 'all'] },
    { name: 'extend', allowed: ['false', 'true'] },
  ],
  links: [
    { name: 'sketch', types: ['Sketch'], optional: true },
    { name: 'plane', types: ['DatumPlane', 'DatumCsys'], optional: true },
  ],
  tables: [],
  hasSketch: false,
};
const CUT: FeatureTypeSpec = {
  type: 'CutWithSurface',
  parameters: [],
  references: [slot('bodies', 'face', true), slot('tools', 'face')],
  options: [
    { name: 'flip', allowed: ['false', 'true'] },
    { name: 'extend', allowed: ['false', 'true'] },
    { name: 'keepSurface', allowed: ['true', 'false'] },
  ],
  links: [],
  tables: [],
  hasSketch: false,
};
const REPLACE: FeatureTypeSpec = {
  type: 'ReplaceFace',
  parameters: [],
  references: [slot('faces', 'face'), slot('tools', 'face')],
  options: [{ name: 'keepSurface', allowed: ['false', 'true'] }],
  links: [],
  tables: [],
  hasSketch: false,
};
const RULED: FeatureTypeSpec = {
  type: 'RuledSurface',
  parameters: [
    { name: 'length', defaultExpression: '10' },
    { name: 'angle', defaultExpression: '45' },
  ],
  references: [slot('edges', 'edge'), slot('supports', 'face', true)],
  options: [
    { name: 'ruling', allowed: ['normal', 'tangent', 'angle'] },
    { name: 'flip', allowed: ['false', 'true'] },
  ],
  links: [],
  tables: [],
  hasSketch: false,
};
const DELETE: FeatureTypeSpec = {
  type: 'DeleteFace',
  parameters: [],
  references: [slot('faces', 'face')],
  options: [
    { name: 'hole', allowed: ['patch', 'open'] },
    { name: 'continuity', allowed: ['G0', 'G1', 'G2'] },
  ],
  links: [],
  tables: [],
  hasSketch: false,
};
const MID: FeatureTypeSpec = {
  type: 'MidSurface',
  parameters: [{ name: 'threshold', defaultExpression: '10' }],
  references: [slot('bodies', 'face', true), slot('faces', 'face', true), slot('faces2', 'face', true)],
  options: [{ name: 'pairs', allowed: ['auto', 'manual'] }],
  links: [],
  tables: [],
  hasSketch: false,
};

const formOf = (spec: FeatureTypeSpec, options: Record<string, string> = {}): FeatureForm => {
  const form = newFeatureForm(spec, [], 0);
  return { ...form, options: { ...form.options, ...options } };
};
const names = (xs: readonly { name: string }[]) => xs.map((x) => x.name);

describe('fields of the surface features', () => {
  test('the twelve commands of the group', () => {
    expect([...SURFACE_TYPES]).toEqual([
      'PlanarSurface',
      'FillSurface',
      'OffsetSurface',
      'ExtendSurface',
      'KnitSurface',
      'ThickenSurface',
      'TrimSurface',
      'CutWithSurface',
      'ReplaceFace',
      'RuledSurface',
      'DeleteFace',
      'MidSurface',
    ]);
  });

  test('trim: the tool decides the inputs, the mutual mode takes surfaces only', () => {
    const byTool = (options: Record<string, string>) => formOf(TRIM, options);
    const surface = visibleSpec(TRIM, byTool({ trim: 'byTool', tool: 'surface' }));
    expect(names(surface.references)).toEqual(['faces', 'tools']);
    expect(names(surface.options)).toEqual(['trim', 'tool', 'keep', 'extend']);
    expect(names(surface.parameters)).toEqual([]);
    expect(names(surface.links)).toEqual([]);
    const plane = visibleSpec(TRIM, byTool({ trim: 'byTool', tool: 'XY' }));
    expect(names(plane.references)).toEqual(['faces']);
    expect(names(plane.parameters)).toEqual(['offset']);
    expect(names(visibleSpec(TRIM, byTool({ trim: 'byTool', tool: 'sketch' })).links)).toEqual(['sketch']);
    expect(names(visibleSpec(TRIM, byTool({ trim: 'byTool', tool: 'datum' })).links)).toEqual(['plane']);
    const mutual = visibleSpec(TRIM, byTool({ trim: 'mutual' }));
    expect(names(mutual.options)).toEqual(['trim', 'keep', 'keepTool', 'extend']);
    expect(names(mutual.references)).toEqual(['faces', 'tools']);
    expect(missingGroups('TrimSurface', byTool({ trim: 'byTool', tool: 'XY' }))).toEqual(['faces']);
    expect(missingGroups('TrimSurface', byTool({ trim: 'byTool', tool: 'sketch' }))).toEqual(['faces', 'sketch']);
    expect(missingGroups('TrimSurface', byTool({ trim: 'mutual' }))).toEqual(['faces', 'tools']);
  });

  test('cut, replace face, ruled surface, delete face: required inputs and mode fields', () => {
    expect(missingGroups('CutWithSurface', formOf(CUT))).toEqual(['tools']);
    expect(missingGroups('ReplaceFace', formOf(REPLACE))).toEqual(['faces', 'tools']);
    expect(missingGroups('RuledSurface', formOf(RULED))).toEqual(['edges']);
    expect(names(visibleSpec(RULED, formOf(RULED, { ruling: 'normal' })).parameters)).toEqual(['length']);
    expect(names(visibleSpec(RULED, formOf(RULED, { ruling: 'angle' })).parameters)).toEqual(['length', 'angle']);
    expect(missingGroups('DeleteFace', formOf(DELETE))).toEqual(['faces']);
    expect(names(visibleSpec(DELETE, formOf(DELETE, { hole: 'patch' })).options)).toEqual(['hole', 'continuity']);
    expect(names(visibleSpec(DELETE, formOf(DELETE, { hole: 'open' })).options)).toEqual(['hole']);
  });

  test('mid surface: the automatic search takes bodies and a threshold, the manual one takes pairs', () => {
    const auto = visibleSpec(MID, formOf(MID, { pairs: 'auto' }));
    expect(names(auto.references)).toEqual(['bodies']);
    expect(names(auto.parameters)).toEqual(['threshold']);
    expect(missingGroups('MidSurface', formOf(MID, { pairs: 'auto' }))).toEqual([]);
    const manual = visibleSpec(MID, formOf(MID, { pairs: 'manual' }));
    expect(names(manual.references)).toEqual(['faces', 'faces2']);
    expect(names(manual.parameters)).toEqual([]);
    expect(missingGroups('MidSurface', formOf(MID, { pairs: 'manual' }))).toEqual(['faces', 'faces2']);
  });

  test('planar surface: the contour source decides the sketch link or the edges', () => {
    const sketch = visibleSpec(PLANAR, formOf(PLANAR, { source: 'sketch' }));
    expect(names(sketch.references)).toEqual([]);
    expect(names(sketch.links)).toEqual(['sketch']);
    const edges = visibleSpec(PLANAR, formOf(PLANAR, { source: 'edges' }));
    expect(names(edges.references)).toEqual(['edges']);
    expect(names(edges.links)).toEqual([]);
    expect(missingGroups('PlanarSurface', formOf(PLANAR, { source: 'sketch' }))).toEqual(['sketch']);
    expect(missingGroups('PlanarSurface', formOf(PLANAR, { source: 'edges' }))).toEqual(['edges']);
  });

  test('fill: the support faces are asked only for G1 and G2', () => {
    expect(names(visibleSpec(FILL, formOf(FILL, { continuity: 'G0' })).references)).toEqual(['edges']);
    expect(names(visibleSpec(FILL, formOf(FILL, { continuity: 'G1' })).references)).toEqual(['edges', 'supports']);
    expect(missingGroups('FillSurface', formOf(FILL))).toEqual(['edges']);
  });

  test('knit: the mode belongs to the solid result', () => {
    expect(names(visibleSpec(KNIT, formOf(KNIT, { solid: 'false' })).options)).toEqual(['solid']);
    expect(names(visibleSpec(KNIT, formOf(KNIT, { solid: 'true' })).options)).toEqual(['solid', 'mode']);
    expect(missingGroups('KnitSurface', formOf(KNIT))).toEqual(['faces']);
  });

  test('extrude: the result decides the caps and the mode', () => {
    expect(names(visibleSpec(EXTRUDE, formOf(EXTRUDE, { result: 'solid' })).options)).toEqual(['mode', 'result']);
    expect(names(visibleSpec(EXTRUDE, formOf(EXTRUDE, { result: 'surface' })).options)).toEqual(['result', 'caps']);
  });

  test('other types have no surface fields', () => {
    expect(surfaceHidden('Fillet', formOf(EXTRUDE))).toBeNull();
    expect(surfaceRequiredGroups('Fillet', formOf(EXTRUDE))).toBeNull();
    expect(surfaceRequiredGroups('OffsetSurface', formOf(EXTRUDE))).toEqual([['faces']]);
    expect(surfaceRequiredGroups('ExtendSurface', formOf(EXTRUDE))).toEqual([['edges']]);
    expect(surfaceRequiredGroups('ThickenSurface', formOf(EXTRUDE))).toEqual([['faces']]);
  });
});

describe('display of the surface bodies', () => {
  // Three faces of one triangle each: face 0 and 2 belong to surface 0, face 1 to surface 1 (hidden).
  const mesh = {
    positions: new Float32Array(27),
    normals: new Float32Array(27),
    indices: Uint32Array.from([0, 1, 2, 3, 4, 5, 6, 7, 8]),
    faceSpans: Uint32Array.from([0, 0, 3, 1, 3, 3, 2, 6, 3]),
    edges: [
      { edgeIndex: 0, points: new Float32Array(6) },
      { edgeIndex: 1, points: new Float32Array(6) },
    ],
    missingFaces: new Uint32Array(0),
    missingEdges: new Uint32Array(0),
    vertices: new Float32Array(0),
    faceSurfaces: Uint32Array.from([0, 1, 0xffffffff]),
    edgeSurfaces: Uint32Array.from([0xffffffff, 1]),
  } as unknown as PartMesh;
  const bodies: SurfaceBodyInfo[] = [
    { name: 'Wall', area: 1, faces: 1, freeEdges: 4, closed: false, visible: true },
    { name: 'Cap', area: 2, faces: 1, freeEdges: 0, closed: true, visible: false },
  ];

  test('hidden indices follow the visibility flags', () => {
    expect([...hiddenSurfaceIndices(bodies)]).toEqual([1]);
  });

  test('a hidden body leaves the mesh, the face and edge indices stay', () => {
    const shown = hideSurfaceBodies(mesh, hiddenSurfaceIndices(bodies));
    expect([...shown.faceSpans]).toEqual([0, 0, 3, 2, 3, 3]);
    expect([...shown.indices]).toEqual([0, 1, 2, 6, 7, 8]);
    expect(shown.edges.map((e) => e.edgeIndex)).toEqual([0]);
  });

  test('nothing hidden: the mesh itself', () => {
    expect(hideSurfaceBodies(mesh, new Set())).toBe(mesh);
  });

  test('faces of a failed replace face message', () => {
    expect(problemFaceNames(['replace face: the surface does not overlap the faces; faces: Block.F3, Slope.F1'])).toEqual(['Block.F3', 'Slope.F1']);
    expect(problemFaceNames(['something else'])).toEqual([]);
  });

  test('free edges of a knit message', () => {
    expect(freeEdgeNames(['knit: not closed; free edges: Tube.E3, Tube.E7'])).toEqual(['Tube.E3', 'Tube.E7']);
    expect(freeEdgeNames(['something else'])).toEqual([]);
  });
});
