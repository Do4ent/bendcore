/**
 * @jest-environment node
 */
// Logic of the lists of saved sections and measurements (docs/ui/KERNEL_VIEWPORT.md,
// "Сохранённые сечения и измерения").
import {
  activeSection,
  danglingCount,
  datumPlaneIds,
  describeSection,
  liveSectionSpec,
  measureOfRow,
  parseOffset,
  savableMeasure,
  savedPlane,
  visibilityEdits,
} from '../savedViews';
import type { SavedMeasureRow, SavedSectionRow } from '../savedViews';
import type { MeasurePick } from '../viewTools';

const section = (id: string, over: Partial<SavedSectionRow> = {}): SavedSectionRow => ({
  id,
  name: id,
  plane: 'X',
  offset: 10,
  flip: false,
  visible: false,
  dangling: false,
  reason: '',
  origin: [10, 0, 0],
  normal: [1, 0, 0],
  ...over,
});

const measure = (over: Partial<SavedMeasureRow> = {}): SavedMeasureRow => ({
  id: 'Measure001',
  label: 'Width',
  type: 'distance',
  unit: 'mm',
  value: 40,
  diameter: 0,
  dangling: false,
  reason: '',
  points: [
    [0, 0, 0],
    [40, 0, 0],
  ],
  ...over,
});

describe('which section cuts the model', () => {
  it('is the first visible one with a known plane', () => {
    const rows = [section('A'), section('B', { visible: true, dangling: true, origin: undefined, normal: undefined }), section('C', { visible: true }), section('D', { visible: true })];
    expect(activeSection(rows)?.id).toBe('C');
    expect(activeSection([section('A')])).toBeNull();
    expect(activeSection([])).toBeNull();
  });

  it('gives the plane with the position along the axis', () => {
    expect(savedPlane(section('A', { offset: 12.5, origin: [12.5, 0, 0] }))).toEqual({ origin: [12.5, 0, 0], normal: [1, 0, 0], position: 12.5 });
    expect(savedPlane(section('A', { dangling: true }))).toBeNull();
    expect(savedPlane(section('A', { origin: undefined }))).toBeNull();
  });
});

describe('turning sections on and off', () => {
  const rows = [section('A', { visible: true }), section('B'), section('C')];

  it('turning one on turns the visible one off: one section cuts at a time', () => {
    expect(visibilityEdits(rows, 'B', true)).toEqual([
      { id: 'A', visible: false },
      { id: 'B', visible: true },
    ]);
  });

  it('does nothing for a section that is already on, and turns it off', () => {
    expect(visibilityEdits(rows, 'A', true)).toEqual([]);
    expect(visibilityEdits(rows, 'A', false)).toEqual([{ id: 'A', visible: false }]);
    expect(visibilityEdits(rows, 'C', false)).toEqual([]);
  });
});

describe('saving the live section', () => {
  it('takes the axis, the side and the position on the axis', () => {
    expect(liveSectionSpec({ axis: 'Y', flip: true }, 12.3456789)).toEqual({ plane: 'Y', offset: 12.345679, flip: true, visible: true });
    expect(liveSectionSpec({ axis: 'Z', flip: false }, 0, 'Cut').name).toBe('Cut');
  });

  it('lists the datum planes of a part', () => {
    const features = [
      { id: 'Mid', type: 'DatumPlane', datum: { planeOrigin: [0, 0, 5], planeNormal: [0, 0, 1] } },
      { id: 'Broken', type: 'DatumPlane' },
      { id: 'Axis', type: 'DatumAxis', datum: { axisOrigin: [0, 0, 0] } },
      { id: 'Body', type: 'Extrude' },
    ];
    expect(datumPlaneIds(features)).toEqual(['Mid']);
  });
});

describe('texts and numbers of the list', () => {
  it('describes the plane', () => {
    expect(describeSection({ plane: 'X', offset: 12.5, flip: false })).toBe('X = 12.5');
    expect(describeSection({ plane: 'Z', offset: -3, flip: true })).toBe('Z = -3 (⇄)');
    expect(describeSection({ plane: 'datum', datum: 'Mid', offset: 3, flip: false })).toBe('Mid + 3');
    expect(describeSection({ plane: 'datum', datum: 'Mid', offset: -2.5, flip: false })).toBe('Mid − 2.5');
  });

  it('reads a typed offset with a comma or a point, and refuses text', () => {
    expect(parseOffset('12,5')).toBe(12.5);
    expect(parseOffset(' -4.25 ')).toBe(-4.25);
    expect(parseOffset('')).toBeNull();
    expect(parseOffset('abc')).toBeNull();
    expect(parseOffset('1e999')).toBeNull();
  });
});

describe('saved measurements', () => {
  const face = (index: number): MeasurePick => ({ kind: 'face', index });

  it('saves the spec of complete picks of model elements', () => {
    expect(savableMeasure('distance', [face(1), face(2)], false)).toEqual({ type: 'distance', a: { kind: 'face', index: 1 }, b: { kind: 'face', index: 2 } });
    expect(savableMeasure('area', [face(3)], true)).toEqual({ type: 'area', a: { path: [], kind: 'face', index: 3 } });
    expect(savableMeasure('distance', [face(1)], false)).toBeNull();
  });

  it('does not save a distance to a point of a reference mesh', () => {
    const onMesh: MeasurePick = { kind: 'mesh', index: 4, mesh: 'Mesh001', point: [1, 2, 3], snap: 0.1 };
    expect(savableMeasure('distance', [face(1), onMesh], false)).toBeNull();
  });

  it('draws a saved measurement with the current points, not a dangling one', () => {
    expect(measureOfRow(measure())).toEqual({ type: 'distance', unit: 'mm', value: 40, points: [[0, 0, 0], [40, 0, 0]], diameter: undefined });
    expect(measureOfRow(measure({ dangling: true }))).toBeNull();
    expect(measureOfRow(measure({ points: [] }))).toBeNull();
    expect(measureOfRow(measure({ type: 'radius', unit: 'mm', value: 7, diameter: 14 }))?.diameter).toBe(14);
  });

  it('counts the dangling entries', () => {
    expect(danglingCount([measure(), measure({ dangling: true }), measure({ dangling: true })])).toBe(2);
    expect(danglingCount([section('A'), section('B', { dangling: true })])).toBe(1);
    expect(danglingCount([])).toBe(0);
  });
});
