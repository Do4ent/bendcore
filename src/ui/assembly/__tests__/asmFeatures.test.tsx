import type { AssemblyFeatureInfo, FastenerStandardInfo, OccurrenceInfo } from '../../../wasm/bendcore_assembly_api.mjs';
import {
  DEFAULT_FEATURE,
  DEFAULT_SERIES,
  DEFAULT_SMART,
  contourSketch,
  fastenerSpec,
  featureForm,
  featureSpec,
  sketchContour,
  partTargets,
  seriesSpec,
  smartScrews,
  type OpsPick,
} from '../asmFeatures';

const occurrence = (id: number, name: string, extra: Partial<OccurrenceInfo> = {}) =>
  ({ id, name, kind: 'part', suppressed: false, ...extra }) as OccurrenceInfo;
const face: OpsPick = { path: [1], kind: 'face', index: 5, label: 'Face 5' };
const edge: OpsPick = { path: [2], kind: 'edge', index: 3, label: 'Edge 3' };

test('parts are listed by path, subassemblies expanded, suppressed left out', () => {
  const list = [
    occurrence(1, 'A'),
    occurrence(2, 'S', { kind: 'assembly', children: [occurrence(1, 'B')] }),
    occurrence(3, 'C', { suppressed: true }),
  ];
  expect(partTargets(list)).toEqual([
    { path: [1], name: 'A' },
    { path: [2, 1], name: 'S / B' },
  ]);
});

test('a cut needs targets, a face and positive sizes; a comma is a decimal separator', () => {
  expect(featureSpec(DEFAULT_FEATURE)).toBeNull();
  const spec = featureSpec({ ...DEFAULT_FEATURE, targets: ['2.1'], face, u: '1,5', width: '4', height: '6', depth: '3' });
  expect(spec).toEqual({
    kind: 'cut',
    targets: [[2, 1]],
    placement: { face: { path: [1], kind: 'face', index: 5, use: 'auto' }, u: 1.5, v: 0 },
    depth: 3,
    profile: 'rectangle',
    width: 4,
    height: 6,
  });
  expect(featureSpec({ ...DEFAULT_FEATURE, targets: ['1'], face, width: '0' })).toBeNull();
});

test('a counterbore head is wider than the hole; a fillet takes edges', () => {
  const hole = { ...DEFAULT_FEATURE, kind: 'hole' as const, targets: ['1'], face, holeType: 'counterbore' as const };
  expect(featureSpec(hole)).toMatchObject({ holeType: 'counterbore', diameter: 10, headDiameter: 16, headDepth: 4 });
  expect(featureSpec({ ...hole, headDiameter: '8' })).toBeNull();
  expect(featureSpec({ ...DEFAULT_FEATURE, kind: 'fillet', edges: [edge], radius: '1' })).toEqual({
    kind: 'fillet',
    edges: [{ path: [2], kind: 'edge', index: 3, use: 'auto' }],
    radius: 1,
  });
  expect(featureSpec({ ...DEFAULT_FEATURE, kind: 'chamfer' })).toBeNull();
});

test('a series needs a face and parts; a tapped series takes no nut', () => {
  expect(seriesSpec(DEFAULT_SERIES)).toBeNull();
  expect(seriesSpec({ ...DEFAULT_SERIES, face, parts: ['2', '1'] })).toMatchObject({ thread: 8, row: 2, tappedLast: true, parts: [[2], [1]] });
  const standard = (designation: string, kind: string, gost: boolean) => ({ designation, kind, gost }) as FastenerStandardInfo;
  const catalog = [
    standard('ISO 4017', 'hex-bolt', false),
    standard('ISO 4032', 'hex-nut', false),
    standard('ISO 7089', 'plain-washer', false),
    standard('GOST-bolt', 'hex-bolt', true),
    standard('GOST-nut', 'hex-nut', true),
    standard('GOST-washer', 'plain-washer', true),
  ];
  expect(fastenerSpec(DEFAULT_SMART, false, catalog)).toMatchObject({ nut: 'ISO 4032', headWasher: 'ISO 7089', nutWasher: 'ISO 7089' });
  expect(fastenerSpec(DEFAULT_SMART, true, catalog)).toMatchObject({ nut: '', nutWasher: '' });
  expect(fastenerSpec({ ...DEFAULT_SMART, screw: 'GOST-bolt' }, false, catalog)).toMatchObject({ nut: 'GOST-nut', headWasher: 'GOST-washer' });
  expect(smartScrews(catalog)).toEqual(['ISO 4017', 'GOST-bolt']);
});

// F7: cut by a sketch, plane of the assembly, editing an existing feature.

const contour = {
  vertices: [
    { x: '0', y: '0' },
    { x: '12', y: '0' },
    { x: '4,5', y: '9' },
  ],
  circles: [{ x: '5', y: '3', r: '1' }],
};

test('a contour is written as sketch data: fixed points, a closed chain of lines, circles', () => {
  const data = JSON.parse(contourSketch(contour)!);
  expect(data.points).toEqual([
    { x: '0', y: '0', fixed: true },
    { x: '12', y: '0', fixed: true },
    { x: '4.5', y: '9', fixed: true },
    { x: '5', y: '3', fixed: true },
  ]);
  expect(data.geometry.map((g: { type: string; start?: number; end?: number }) => [g.type, g.start, g.end])).toEqual([
    ['line', 0, 1],
    ['line', 1, 2],
    ['line', 2, 0],
    ['circle', undefined, undefined],
  ]);
  expect(sketchContour(contourSketch(contour)!)).toEqual({
    vertices: [contour.vertices[0], contour.vertices[1], { x: '4.5', y: '9' }],
    circles: contour.circles,
  });
  // Two vertices or nothing are not a contour; circles alone are.
  expect(contourSketch({ vertices: contour.vertices.slice(0, 2), circles: [] })).toBeNull();
  expect(contourSketch({ vertices: [], circles: [] })).toBeNull();
  expect(contourSketch({ vertices: [], circles: contour.circles })).not.toBeNull();
  // Arcs or dimensions are not shown in the vertex editor.
  expect(sketchContour(JSON.stringify({ points: [], geometry: [{ type: 'arc' }], constraints: [], regions: [] }))).toBeNull();
});

test('a cut by a sketch starts on a plane of the assembly with an offset', () => {
  const form = { ...DEFAULT_FEATURE, targets: ['1'], plane: 'xz' as const, offset: '7', profile: 'sketch' as const, contour, depth: '2' };
  expect(featureSpec(form)).toMatchObject({
    profile: 'sketch',
    sketch: contourSketch(contour),
    placement: { origin: [0, 7, 0], normal: [0, -1, 0], x: [1, 0, 0], u: 0, v: 0 },
    depth: 2,
  });
  expect(featureSpec({ ...form, contour: { vertices: [], circles: [] } })).toBeNull();
});

test('editing keeps the references, name and suppression of a feature', () => {
  const info = {
    id: 'AsmFeature001',
    name: 'Pocket',
    kind: 'cut',
    suppressed: true,
    targets: [[1]],
    placement: { face: { path: [1], kind: 'face', name: 'Cap', use: 'auto' }, u: 2, v: 3, origin: [0, 0, 0], normal: [0, 0, 1], x: [1, 0, 0] },
    profile: 'sketch',
    sketch: contourSketch(contour),
    holeType: 'simple',
    width: 10,
    height: 10,
    diameter: 10,
    depth: 4,
    headDiameter: 16,
    headDepth: 4,
    headAngle: 90,
    radius: 2,
    distance: 2,
    edges: [],
    messages: [],
    machined: 1,
  } as unknown as AssemblyFeatureInfo;
  const spec = featureSpec({ ...featureForm(info), depth: '6' })!;
  expect(spec).toMatchObject({ name: 'Pocket', suppressed: true, depth: 6, profile: 'sketch', targets: [[1]] });
  expect(spec.placement).toEqual({ face: info.placement.face, u: 2, v: 3 });
  // A fillet keeps the edges it has, new picks are added.
  const fillet = featureForm({ ...info, kind: 'fillet', edges: [{ path: [2], kind: 'edge', name: 'E', use: 'auto' }] } as AssemblyFeatureInfo);
  expect(featureSpec({ ...fillet, edges: [edge] })!.edges).toHaveLength(2);
  // A plane of the assembly is recognised, any other frame is kept as it is.
  const world = { ...info, placement: { face: null, u: 0, v: 0, origin: [5, 0, 0], normal: [1, 0, 0], x: [0, 1, 0] } } as AssemblyFeatureInfo;
  expect(featureForm(world)).toMatchObject({ plane: 'yz', offset: '5' });
  const skew = { ...info, placement: { ...world.placement, origin: [5, 1, 0] } } as AssemblyFeatureInfo;
  expect(featureForm(skew).plane).toBe('kept');
  expect(featureSpec(featureForm(skew))!.placement).toMatchObject({ origin: [5, 1, 0] });
});
