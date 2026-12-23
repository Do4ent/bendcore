import type { FastenerStandardInfo, OccurrenceInfo } from '../../../wasm/bendcore_assembly_api.mjs';
import {
  DEFAULT_FEATURE,
  DEFAULT_SERIES,
  DEFAULT_SMART,
  fastenerSpec,
  featureSpec,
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
