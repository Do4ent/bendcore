import { filterMates, groupMates, invertRigid, mateTouches, movedWorld, multiply } from '../mateAssist';
import type { AssemblyState, MateInfo, Placement } from '../../../wasm/bendcore_assembly_api.mjs';

const mate = (id: number, name: string, a: number[], b: number[], type = 'concentric'): MateInfo =>
  ({ id, name, type, a: { path: a }, b: { path: b }, extra: [] }) as unknown as MateInfo;

const state = {
  occurrences: [
    { id: 1, name: 'Shaft' },
    { id: 2, name: 'Block' },
    { id: 3, name: 'Plate' },
  ],
  mates: [mate(10, 'Axis', [1], [2]), mate(11, '', [2], [3], 'coincident'), mate(12, 'Bolt', [3], [3, 7])],
  mateFolders: [{ id: 1, name: 'F', mates: [10, 11] }, { id: 2, name: 'Empty', mates: [] }],
} as unknown as AssemblyState;
const label = (type: string) => (type === 'coincident' ? 'Coincident' : 'Concentric');

describe('mate list search', () => {
  it('finds a mate by name, type caption and component name', () => {
    expect(filterMates(state, 'axis', null, label).map((m) => m.id)).toEqual([10]);
    expect(filterMates(state, 'COINC', null, label).map((m) => m.id)).toEqual([11]);
    expect(filterMates(state, 'plate', null, label).map((m) => m.id)).toEqual([11, 12]);
    expect(filterMates(state, '', null, label)).toHaveLength(3);
  });

  it('keeps the mates of one component', () => {
    expect(mateTouches(state.mates[0], 1)).toBe(true);
    expect(mateTouches(state.mates[0], 3)).toBe(false);
    expect(filterMates(state, '', 2, label).map((m) => m.id)).toEqual([10, 11]);
    expect(filterMates(state, 'block', 3, label).map((m) => m.id)).toEqual([11]);
  });

  it('groups the visible mates by folder', () => {
    const all = groupMates(state, state.mates, false);
    expect(all.folders.map((f) => f.mates.map((m) => m.id))).toEqual([[10, 11], []]);
    expect(all.loose.map((m) => m.id)).toEqual([12]);
    const some = groupMates(state, filterMates(state, 'axis', null, label), true);
    expect(some.folders).toHaveLength(1);
    expect(some.loose).toEqual([]);
  });
});

describe('preview matrices', () => {
  const rot = (deg: number, t: [number, number, number]): number[] => {
    const c = Math.cos((deg * Math.PI) / 180);
    const s = Math.sin((deg * Math.PI) / 180);
    return [c, s, 0, 0, -s, c, 0, 0, 0, 0, 1, 0, t[0], t[1], t[2], 1];
  };
  const placement = (m: number[]): Placement => ({ matrix: m }) as Placement;

  it('inverts a rigid matrix', () => {
    const m = rot(30, [1, 2, 3]);
    const id = multiply(m, invertRigid(m));
    id.forEach((v, i) => expect(v).toBeCloseTo(i % 5 === 0 ? 1 : 0, 12));
  });

  it('moves a part with its component', () => {
    const from = rot(0, [10, 0, 0]);
    const to = rot(90, [0, 5, 0]);
    // The part sits 3 mm along X of the component frame.
    const world = multiply(from, rot(0, [3, 0, 0]));
    const moved = movedWorld(world, placement(from), placement(to));
    const expected = multiply(to, rot(0, [3, 0, 0]));
    moved.forEach((v, i) => expect(v).toBeCloseTo(expected[i], 12));
  });
});
