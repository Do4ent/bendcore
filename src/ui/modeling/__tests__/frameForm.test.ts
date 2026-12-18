import {
  cutListTotals,
  designationsOf,
  formatSegmentList,
  frameFormProblems,
  parseGroups,
  parseJoints,
  parseSegmentList,
  serializeGroups,
  serializeJoints,
} from '../frameForm';
import type { CutListRow, FrameProfileLibrary } from '../../../wasm/bendcore_modeling_api.mjs';

const library: FrameProfileLibrary = {
  anchors: ['centroid'],
  standards: [
    {
      id: 'GOST 8509',
      title: 'angles',
      source: '',
      kind: 'equalAngle',
      verified: false,
      sizes: [
        { designation: '50x50x5', tableMass: 3.77, area: 480, massPerMeter: 3.77 },
        { designation: '63x63x5', tableMass: 4.81, area: 613, massPerMeter: 4.81 },
      ],
    },
  ],
};

describe('segment lists', () => {
  it('parses numbers and ranges without repeats', () => {
    expect(parseSegmentList('1, 2, 5-7, 2')).toEqual([1, 2, 5, 6, 7]);
    expect(parseSegmentList('')).toEqual([]);
  });
  it('refuses text that is not a list', () => {
    expect(parseSegmentList('a')).toBeNull();
    expect(parseSegmentList('0')).toBeNull();
    expect(parseSegmentList('5-3')).toBeNull();
  });
  it('writes short ranges back', () => {
    expect(formatSegmentList([1, 2, 3, 5, 7, 8])).toBe('1-3, 5, 7, 8');
    expect(parseSegmentList(formatSegmentList([4, 5, 9]))).toEqual([4, 5, 9]);
  });
});

describe('groups and joints round trip through the option text', () => {
  it('keeps only what the group sets', () => {
    const text = serializeGroups([
      { name: 'legs', segments: '1-2', standard: 'GOST 8509', designation: '50x50x5', rotation: '90', anchor: 'corner1', mirror: true },
      { name: 'rest', segments: '3', standard: '', designation: '', rotation: '', anchor: '', mirror: false },
    ]);
    const raw = JSON.parse(text);
    expect(raw[0]).toEqual({ name: 'legs', segments: [1, 2], standard: 'GOST 8509', designation: '50x50x5', rotation: 90, anchor: 'corner1', mirror: true });
    expect(raw[1]).toEqual({ name: 'rest', segments: [3] });
    expect(parseGroups(text)[0]).toMatchObject({ name: 'legs', segments: '1, 2', rotation: '90', mirror: true });
    expect(serializeGroups([])).toBe('');
    expect(parseGroups('{broken')).toEqual([]);
  });
  it('writes joints with the continuing segment only when it is set', () => {
    const text = serializeJoints([
      { a: '1', b: '2', type: 'butt', continues: '2' },
      { a: '3', b: '4', type: 'miter', continues: '' },
    ]);
    expect(JSON.parse(text)).toEqual([{ a: 1, b: 2, type: 'butt', continues: 2 }, { a: 3, b: 4, type: 'miter' }]);
    expect(parseJoints(text)[0]).toEqual({ a: '1', b: '2', type: 'butt', continues: '2' });
  });
});

describe('problems of the form', () => {
  it('finds a segment in two groups, an empty group and a joint of a segment with itself', () => {
    const g = (name: string, segments: string) => ({ name, segments, standard: '', designation: '', rotation: '', anchor: '', mirror: false });
    expect(frameFormProblems([g('a', '1-3'), g('b', '3')], [])).toEqual(['group:b:overlap:3']);
    expect(frameFormProblems([g('a', '')], [])).toEqual(['group:a:segments']);
    expect(frameFormProblems([], [{ a: '2', b: '2', type: 'butt', continues: '' }])).toEqual(['joint:2-2']);
    expect(frameFormProblems([], [{ a: '1', b: '2', type: 'butt', continues: '3' }])).toEqual(['joint:1-2:continues']);
    expect(frameFormProblems([g('a', '1')], [{ a: '1', b: '2', type: 'miter', continues: '' }])).toEqual([]);
  });
});

describe('library and cut list helpers', () => {
  it('lists the sizes of a standard in table order', () => {
    expect(designationsOf(library, 'GOST 8509')).toEqual(['50x50x5', '63x63x5']);
    expect(designationsOf(library, 'nothing')).toEqual([]);
    expect(designationsOf(null, 'GOST 8509')).toEqual([]);
  });
  it('totals quantities, mass and length', () => {
    const row = (quantity: number, length: number, massTotal: number): CutListRow => ({
      position: 1, standard: 's', designation: 'd', length, angle1: 0, angle2: 0, endKind1: 'square', endKind2: 'square', quantity, massEach: massTotal / quantity, massTotal, segments: [], bodies: [],
    });
    expect(cutListTotals([row(2, 1000, 6), row(3, 500, 3)])).toEqual({ quantity: 5, mass: 9, length: 3500 });
  });
});
