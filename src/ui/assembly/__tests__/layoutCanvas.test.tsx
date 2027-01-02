// Geometry of the layout canvas: outlines at the poses, the grab point in the frame of a block, the pick of a block.

import { blockOutlines, fitView, pickInstance, toLocal, toSketch } from '../layoutCanvas';
import type { SketchData } from '../../../wasm/bendcore_modeling_api.mjs';

const bar = (length: number) => ({
  name: 'Bar',
  points: [
    { x: '0', y: '0', fixed: false },
    { x: String(length), y: '0', fixed: false },
    { x: '-2', y: '-2', fixed: false },
    { x: String(length + 2), y: '-2', fixed: false },
    { x: String(length + 2), y: '2', fixed: false },
    { x: '-2', y: '2', fixed: false },
  ],
  geometry: [
    { type: 'line', start: 0, end: 1, construction: true },
    { type: 'line', start: 2, end: 3, construction: false },
    { type: 'line', start: 3, end: 4, construction: false },
    { type: 'line', start: 4, end: 5, construction: false },
    { type: 'line', start: 5, end: 2, construction: false },
  ],
});

const sketch = {
  blocks: [bar(20)],
  points: [],
  geometry: [{ type: 'block-instance', block: 0, center: 0, angle: '0', scale: '1' }],
  constraints: [],
  regions: [],
} as unknown as SketchData;

const pose = (x: number, y: number, angle: number) => ({ instance: 1, block: 0, x, y, angle });

describe('layout canvas geometry', () => {
  it('moves points between the frame of a block and the sketch', () => {
    const p = pose(10, 5, 90);
    const world = toSketch(p, 1, { x: 20, y: 0 });
    expect(world.x).toBeCloseTo(10, 12);
    expect(world.y).toBeCloseTo(25, 12);
    const back = toLocal(p, 1, world);
    expect(back.x).toBeCloseTo(20, 12);
    expect(back.y).toBeCloseTo(0, 12);
    expect(toLocal(p, 2, toSketch(p, 2, { x: 3, y: 4 })).y).toBeCloseTo(4, 12);
  });

  it('draws the lines of a block at its pose and skips instances without a block', () => {
    const [o] = blockOutlines(sketch, [pose(0, 0, 0)]);
    expect(o.path.startsWith('M0.0000 0.0000L20.0000 0.0000')).toBe(true);
    expect(o.points).toHaveLength(6);
    expect(blockOutlines(sketch, [{ instance: 9, block: 0, x: 0, y: 0, angle: 0 }])).toEqual([]);
    expect(blockOutlines(null, [pose(0, 0, 0)])).toEqual([]);
  });

  it('fits the view around the outlines with a margin', () => {
    const outlines = blockOutlines(sketch, [pose(0, 0, 0)]);
    const v = fitView(outlines);
    expect(v.x).toBeLessThan(-2);
    expect(v.x + v.width).toBeGreaterThan(22);
    expect(fitView([])).toEqual({ x: -50, y: -50, width: 100, height: 100 });
  });

  it('picks the block under the pointer, inside the contour or near a line', () => {
    const outlines = blockOutlines(sketch, [pose(0, 0, 0)]);
    expect(pickInstance(outlines, { x: 10, y: 0 }, 0.5)?.instance).toBe(1);
    expect(pickInstance(outlines, { x: 10, y: 2.3 }, 0.5)?.instance).toBe(1);
    expect(pickInstance(outlines, { x: 10, y: 9 }, 0.5)).toBeNull();
    const turned = blockOutlines(sketch, [pose(0, 0, 90)]);
    expect(pickInstance(turned, { x: 0, y: 10 }, 0.5)?.instance).toBe(1);
    expect(pickInstance(turned, { x: 10, y: 0 }, 0.5)).toBeNull();
  });
});
