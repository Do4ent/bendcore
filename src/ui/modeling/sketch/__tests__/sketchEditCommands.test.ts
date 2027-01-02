// Pure helpers of the ribbon editing commands (sketchEditCommands.ts): chain order, the chain of
// one click, axes X / Y as a mirror axis, the grid of a two-direction pattern, the circular step.
// References are independent: hand-counted chains and the arithmetic of the grid.

import { addGeometry, addPoint, emptySketch } from '../sketchModel';
import { AXIS_LINE_LENGTH, buildSplitTool, chainFrom, circularStep, ensureAxisLine, ensureOrigin, gridOffsets, marqueeSelection, orderChain, pointsInRect, splitPickCount, splittable } from '../sketchEditCommands';
import { translate } from '../../../app/i18n';

/** A polyline through the given points; returns the data and the entity ids. */
function polyline(coords: [number, number][], closed: boolean) {
  const d = emptySketch();
  const p = coords.map(([x, y]) => addPoint(d, x, y));
  const ids: number[] = [];
  const n = closed ? p.length : p.length - 1;
  for (let i = 0; i < n; i++) ids.push(addGeometry(d, { type: 'line', start: p[i], end: p[(i + 1) % p.length] }));
  return { d, ids };
}

describe('orderChain', () => {
  it('orders an open chain from the free end whatever the selection order', () => {
    const { d, ids } = polyline([[0, 0], [10, 0], [10, 10], [0, 10]], false);
    // the chain starts at the first selected entity with a free end: either direction is a valid chain
    expect(orderChain(d, [ids[2], ids[0], ids[1]])).toEqual([ids[2], ids[1], ids[0]]);
    expect(orderChain(d, [ids[1], ids[2], ids[0]])).toEqual([ids[2], ids[1], ids[0]]);
    expect(orderChain(d, [ids[0], ids[2], ids[1]])).toEqual([ids[0], ids[1], ids[2]]);
  });

  it('walks a closed contour starting at the first entity', () => {
    const { d, ids } = polyline([[0, 0], [60, 0], [60, 40], [0, 40]], true);
    const out = orderChain(d, [ids[2], ids[0], ids[3], ids[1]])!;
    expect(out[0]).toBe(ids[2]);
    expect(out).toHaveLength(4);
    // every neighbour pair shares a point
    for (let i = 0; i < 4; i++) {
      const a = d.geometry[out[i] - 1];
      const b = d.geometry[out[(i + 1) % 4] - 1];
      expect([a.start, a.end].some((p) => p === b.start || p === b.end)).toBe(true);
    }
  });

  it('refuses a gap and a branch', () => {
    const gap = polyline([[0, 0], [10, 0], [20, 0], [30, 0]], false);
    expect(orderChain(gap.d, [gap.ids[0], gap.ids[2]])).toBeNull();
    const d = emptySketch();
    const o = addPoint(d, 0, 0);
    const legs = [[10, 0], [0, 10], [-10, 0]].map(([x, y]) => addGeometry(d, { type: 'line', start: o, end: addPoint(d, x, y) }));
    expect(orderChain(d, legs)).toBeNull();
  });

  it('keeps a single entity and refuses an empty selection or a circle among several', () => {
    const { d, ids } = polyline([[0, 0], [10, 0]], false);
    expect(orderChain(d, ids)).toEqual(ids);
    expect(orderChain(d, [])).toBeNull();
    const c = addGeometry(d, { type: 'circle', center: 0, radius: '3' });
    expect(orderChain(d, [ids[0], c])).toBeNull();
    expect(orderChain(d, [c])).toEqual([c]);
  });
});

describe('chainFrom', () => {
  it('takes the whole closed rectangle from one side', () => {
    const { d, ids } = polyline([[0, 0], [60, 0], [60, 40], [0, 40]], true);
    expect([...chainFrom(d, ids[1])].sort()).toEqual([...ids].sort());
  });

  it('stops at a junction of three curves', () => {
    const { d, ids } = polyline([[0, 0], [10, 0], [20, 0], [30, 0]], false);
    // a branch from the point shared by the first two lines
    addGeometry(d, { type: 'line', start: d.geometry[ids[0] - 1].end, end: addPoint(d, 10, 10) });
    expect(chainFrom(d, ids[0])).toEqual([ids[0]]);
    expect([...chainFrom(d, ids[2])].sort()).toEqual([ids[1], ids[2]].sort());
  });

  it('leaves a circle alone', () => {
    const d = emptySketch();
    const c = addGeometry(d, { type: 'circle', center: addPoint(d, 0, 0), radius: '12' });
    expect(chainFrom(d, c)).toEqual([c]);
  });
});

describe('axes and origin', () => {
  it('adds a fixed origin once', () => {
    const d = emptySketch();
    const a = ensureOrigin(d);
    expect(a.data.points[a.index]).toMatchObject({ x: '0', y: '0', fixed: true });
    const b = ensureOrigin(a.data);
    expect(b.index).toBe(a.index);
    expect(b.data.points).toHaveLength(1);
  });

  it('adds a construction line of the axis X through the origin and reuses it', () => {
    const r = ensureAxisLine(emptySketch(), 'x');
    const g = r.data.geometry[r.id - 1];
    expect(g).toMatchObject({ type: 'line', construction: true });
    expect(r.data.points[g.start]).toMatchObject({ x: '0', y: '0', fixed: true });
    expect(r.data.points[g.end]).toMatchObject({ x: String(AXIS_LINE_LENGTH), y: '0', fixed: true });
    const again = ensureAxisLine(r.data, 'x');
    expect(again.id).toBe(r.id);
    expect(again.data.geometry).toHaveLength(1);
    const y = ensureAxisLine(r.data, 'y');
    expect(y.id).not.toBe(r.id);
    expect(y.data.points[y.data.geometry[y.id - 1].end]).toMatchObject({ x: '0', y: String(AXIS_LINE_LENGTH) });
  });

  it('does not change the input data', () => {
    const d = emptySketch();
    ensureAxisLine(d, 'y');
    expect(d.points).toHaveLength(0);
    expect(d.geometry).toHaveLength(0);
  });
});

describe('grid and circular step', () => {
  it('a 3 x 2 grid of steps (20, 0) and (0, 15) has six positions', () => {
    const g = gridOffsets([20, 0], 3, [0, 15], 2);
    expect(g).toEqual([[0, 0], [20, 0], [40, 0], [0, 15], [20, 15], [40, 15]]);
  });

  it('a row of four with the step (25, 10): (25k, 10k)', () => {
    expect(gridOffsets([25, 10], 4, [0, 0], 1)).toEqual([[0, 0], [25, 10], [50, 20], [75, 30]]);
  });

  it('a full turn is shared by the copies, a smaller span by the gaps', () => {
    expect(circularStep(5, 360, 'equal')).toBeCloseTo(72, 12);
    expect(circularStep(4, 90, 'equal')).toBeCloseTo(30, 12);
    expect(circularStep(6, 60, 'step')).toBe(60);
  });
});

describe('captions', () => {
  it('the commands have captions and tips in both languages', () => {
    for (const lang of ['ru', 'en'] as const) {
      for (const k of ['offset', 'mirror', 'linear', 'circular', 'construction']) {
        expect(translate(lang, `sketch.cmd.${k}` as never)).not.toBe(`sketch.cmd.${k}`);
        expect(translate(lang, `ribbon.tip.sketchCmd.${k}` as never)).not.toBe(`ribbon.tip.sketchCmd.${k}`);
      }
    }
  });
});

describe('pointsInRect / marqueeSelection (selection rectangle)', () => {
  // Points of a 40 x 20 rectangle and one point far away; the reference is counted by hand.
  const pts = [{ x: 0, y: 0 }, { x: 40, y: 0 }, { x: 40, y: 20 }, { x: 0, y: 20 }, { x: 100, y: 100 }];

  it('takes the points inside, edges included, whatever the order of the corners', () => {
    expect(pointsInRect(pts, { x: 30, y: -5 }, { x: 45, y: 25 })).toEqual([1, 2]); // the right side
    expect(pointsInRect(pts, { x: 45, y: 25 }, { x: 30, y: -5 })).toEqual([1, 2]);
    expect(pointsInRect(pts, { x: 0, y: 0 }, { x: 40, y: 20 })).toEqual([0, 1, 2, 3]); // the boundary counts
    expect(pointsInRect(pts, { x: 1, y: 1 }, { x: 39, y: 19 })).toEqual([]);
    expect(pointsInRect([], { x: 0, y: 0 }, { x: 1, y: 1 })).toEqual([]);
  });

  it('adds to the selection with Shift/Ctrl (no duplicates) and replaces it otherwise', () => {
    expect(marqueeSelection([0, 1], [1, 2], true)).toEqual([0, 1, 2]);
    expect(marqueeSelection([0, 1], [1, 2], false)).toEqual([1, 2]);
    expect(marqueeSelection([], [], false)).toEqual([]);
  });
});

describe('buildSplitTool', () => {
  const d = emptySketch();
  const [a, b, c] = [addPoint(d, 0, 0), addPoint(d, 40, 0), addPoint(d, 10, 10)];
  const line = addGeometry(d, { type: 'line', start: a, end: b });
  const circle = addGeometry(d, { type: 'circle', center: c, radius: '5' });
  const text = addGeometry(d, { type: 'text', start: a });
  const spline = addGeometry(d, { type: 'interpolated-spline', poles: [a, c, b] });
  const projected = addGeometry(d, { type: 'line', start: a, end: b, projection: 0 });

  it('needs one point for an open curve and two for a circle or an ellipse', () => {
    expect(splitPickCount('line')).toBe(1);
    expect(splitPickCount('arc')).toBe(1);
    expect(splitPickCount('circle')).toBe(2);
    expect(splitPickCount('ellipse')).toBe(2);
    expect(buildSplitTool(d, line, [[15, 0]], false)).toEqual({ tool: { name: 'split', entity: line, picks: [[15, 0]] } });
    expect(buildSplitTool(d, line, [[15, 0]], true)).toEqual({ tool: { name: 'split', entity: line, picks: [[15, 0]], dimension: true } });
    expect(buildSplitTool(d, circle, [[5, 0], [0, 5]], false)).toEqual({ tool: { name: 'split', entity: circle, picks: [[5, 0], [0, 5]] } });
  });

  it('refuses a wrong number of points, equal points and curves the kernel cannot split', () => {
    expect(buildSplitTool(d, line, [], false)).toEqual({ error: 'sketch.split.err.picks' });
    expect(buildSplitTool(d, line, [[1, 0], [2, 0]], false)).toEqual({ error: 'sketch.split.err.picks' });
    expect(buildSplitTool(d, circle, [[5, 0]], false)).toEqual({ error: 'sketch.split.err.picks' });
    expect(buildSplitTool(d, circle, [[5, 0], [5, 0]], false)).toEqual({ error: 'sketch.split.err.same' });
    for (const id of [text, spline, projected, 99]) expect(buildSplitTool(d, id, [[1, 0]], false)).toEqual({ error: 'sketch.split.err.kind' });
    expect(splittable(undefined)).toBe(false);
  });
});
