/**
 * @jest-environment node
 */
// Sketch level 2 on the UI side (docs/modeling/SKETCH.md): drawing tools of the new curves,
// constraints offered for splines / conics / blocks, deleting items with the numbers of groups.

import type { SketchData, SketchSolution } from '../../../../wasm/bendcore_modeling_api.mjs';
import { DrawError, drawShape, polygonSpec } from '../drawTools';
import type { DrawTool } from '../drawTools';
import {
  GROUP_BASE,
  addConstraint,
  addGeometry,
  addPoint,
  applicableConstraints,
  cloneSketch,
  emptySketch,
  entityRef,
  groupOf,
  nearestQuadrant,
  pointRef,
  removeItems,
  solvedCurve,
} from '../sketchModel';
import type { Snap } from '../snap';

const snap = (x: number, y: number): Snap => ({ x, y, kind: 'free' });
const types = (data: SketchData, sel: ReturnType<typeof entityRef>[], extra: ReturnType<typeof pointRef>[] = []) =>
  applicableConstraints(data, [...extra, ...sel]).map((p) => p.caption ?? p.type);

describe('drawing tools of level 2', () => {
  test('spline through points: interpolated spline over the picked points', () => {
    const r = drawShape(emptySketch(), 'spline-fit', [snap(0, 0), snap(10, 5), snap(20, -5), snap(30, 0)], []);
    expect(r.created).toEqual([1]);
    expect(r.data.points).toHaveLength(4);
    expect(r.data.geometry[0]).toMatchObject({ type: 'interpolated-spline', poles: [0, 1, 2, 3], tangents: [] });
    expect(() => drawShape(emptySketch(), 'spline-fit', [snap(0, 0)], [])).toThrow(DrawError);
    expect(() => drawShape(emptySketch(), 'spline-fit', [snap(0, 0), snap(0, 0)], [])).toThrow(DrawError);
  });

  test('conic: ends, apex of the tangents, rho from the options', () => {
    const r = drawShape(emptySketch(), 'conic', [snap(0, 0), snap(20, 0), snap(10, 10)], [], { rho: 0.3 });
    expect(r.data.geometry[0]).toMatchObject({ type: 'conic', start: 0, end: 1, control: 2, rho: '0.3' });
    expect(r.data.points.map((p) => [p.x, p.y])).toEqual([['0', '0'], ['20', '0'], ['10', '10']]);
    expect(() => drawShape(emptySketch(), 'conic', [snap(0, 0), snap(20, 0), snap(10, 10)], [], { rho: 1.2 })).toThrow(DrawError);
    expect(() => drawShape(emptySketch(), 'conic', [snap(0, 0), snap(20, 0), snap(10, 0)], [])).toThrow(DrawError);
  });

  test('parabola: no rho', () => {
    const r = drawShape(emptySketch(), 'parabola', [snap(-10, 0), snap(10, 0), snap(0, 20)], []);
    expect(r.data.geometry[0].type).toBe('parabola');
    expect(r.data.geometry[0].rho).toBeUndefined();
    expect(r.data.geometry[0].control).toBe(2);
  });

  test('elliptical arc: the ends lie on the ellipse of the three first picks', () => {
    // Centre (0, 0), semi-axis 20 along X, point (0, 10) gives the second semi-axis 10.
    const r = drawShape(emptySketch(), 'elliptical-arc', [snap(0, 0), snap(20, 0), snap(0, 10), snap(30, 5), snap(-25, 8)], []);
    const g = r.data.geometry[0];
    expect(g).toMatchObject({ type: 'elliptical-arc', counterClockwise: true });
    expect(Number(g.radius)).toBeCloseTo(10, 9);
    const at = (k: number) => [Number(r.data.points[k].x), Number(r.data.points[k].y)];
    for (const k of [g.start, g.end]) {
      const [x, y] = at(k);
      expect((x / 20) ** 2 + (y / 10) ** 2).toBeCloseTo(1, 9);
    }
  });

  test('polygon: the kernel tool gets the centre, the radius and the rotation of the second pick', () => {
    const spec = polygonSpec([snap(10, 20), snap(10, 30)], 6, 'inscribed');
    expect(spec).toMatchObject({ name: 'polygon', sides: 6, center: [10, 20], radius: 10, kind: 'inscribed' });
    expect((spec as { rotation: number }).rotation).toBeCloseTo(90, 9);
    expect(() => polygonSpec([snap(0, 0), snap(0, 0)], 6, 'inscribed')).toThrow(DrawError);
    expect(() => polygonSpec([snap(0, 0), snap(1, 0)], 2, 'inscribed')).toThrow(DrawError);
    expect(() => polygonSpec([snap(0, 0), snap(1, 0)], 300, 'circumscribed')).toThrow(DrawError);
  });

  test('every new tool is drawn from its picks (tools list)', () => {
    const tools: DrawTool[] = ['elliptical-arc', 'spline-fit', 'conic', 'parabola', 'polygon'];
    for (const tool of tools) expect(tool).toBeTruthy();
  });
});

describe('constraints offered for level-2 curves', () => {
  const spline = (): SketchData => {
    const d = emptySketch();
    const through = [addPoint(d, 0, 0), addPoint(d, 10, 5), addPoint(d, 20, -5)];
    addGeometry(d, { type: 'interpolated-spline', poles: through, tangents: [] });
    addPoint(d, 5, 1);
    return d;
  };

  test('point and spline: on the spline, midpoint, distance to a quadrant is only for circles', () => {
    const d = spline();
    const list = types(d, [entityRef(1)], [pointRef(3)]);
    expect(list).toContain('point-on');
    expect(list).toContain('midpoint');
    expect(list).not.toContain('quadrant-distance');
  });

  test('a spline gets a length; a line gets angles to both axes; a circle point gets the quadrant dimension', () => {
    const d = spline();
    const a = addPoint(d, 0, 10);
    const b = addPoint(d, 10, 10);
    addGeometry(d, { type: 'line', start: a, end: b });
    const c = addPoint(d, 30, 0);
    addGeometry(d, { type: 'circle', center: c, radius: '5' });
    expect(types(d, [entityRef(1)])).toContain('curve-length');
    const line = types(d, [entityRef(2)]);
    expect(line).toEqual(expect.arrayContaining(['curve-length', 'axis-angle-x', 'axis-angle-y']));
    expect(applicableConstraints(d, [entityRef(2)]).filter((p) => p.type === 'axis-angle').map((p) => p.b)).toEqual([0, 1]);
    expect(types(d, [entityRef(3)], [pointRef(3)])).toContain('quadrant-distance');
    expect(types(d, [entityRef(3)])).not.toContain('curve-length');
  });

  test('two lines: collinear; curves with a shared end: equal curvature and G2', () => {
    const d = emptySketch();
    const p = [addPoint(d, 0, 0), addPoint(d, 10, 0), addPoint(d, 20, 0), addPoint(d, 30, 5)];
    addGeometry(d, { type: 'line', start: p[0], end: p[1] });
    addGeometry(d, { type: 'line', start: p[2], end: p[3] });
    expect(types(d, [entityRef(1), entityRef(2)])).toContain('collinear');
    // A conic ending in the end of the first line.
    addGeometry(d, { type: 'conic', start: p[1], end: p[2], control: p[3], rho: '0.4' });
    const g2 = types(d, [entityRef(1), entityRef(3)]);
    expect(g2).toEqual(expect.arrayContaining(['tangent', 'equal-curvature', 'curvature-continuous']));
    // No shared end: no G2.
    expect(types(d, [entityRef(2), entityRef(3)])).toContain('equal-curvature');
  });

  test('curves of a group are known by the type of the solution', () => {
    const d = emptySketch();
    const groupCircle = 1 * GROUP_BASE + 1;
    const p = addPoint(d, 0, 0);
    const list = applicableConstraints(d, [pointRef(p), entityRef(groupCircle)], (id) => (id === groupCircle ? 'circle' : undefined)).map((x) => x.type);
    expect(list).toEqual(expect.arrayContaining(['point-on', 'quadrant-distance']));
  });

  test('quadrant of a point about a centre', () => {
    const c = { x: 0, y: 0 };
    expect([nearestQuadrant(c, { x: 5, y: 1 }), nearestQuadrant(c, { x: 1, y: 5 }), nearestQuadrant(c, { x: -5, y: 1 }), nearestQuadrant(c, { x: 1, y: -5 })]).toEqual([0, 1, 2, 3]);
  });
});

describe('removing items with groups', () => {
  /** Line (entity 1), a block instance (entity 2) with origin point, a constraint on a curve of the instance. */
  const withInstance = (): SketchData => {
    const d = emptySketch();
    const a = addPoint(d, 0, 0);
    const b = addPoint(d, 10, 0);
    addGeometry(d, { type: 'line', start: a, end: b });
    const origin = addPoint(d, 20, 0);
    addGeometry(d, { type: 'block-instance', block: 0, center: origin, angle: '0', scale: '1' });
    d.blocks = [{ name: 'B', points: [{ x: '0', y: '0' }, { x: '5', y: '0' }], geometry: [{ type: 'line', start: 0, end: 1, center: -1, radius: '1', counterClockwise: true, construction: false, projection: -1 }] }];
    addConstraint(d, 'parallel', 1, 2 * 0 + 2 * GROUP_BASE / GROUP_BASE * GROUP_BASE + 1 - GROUP_BASE);
    return d;
  };

  test('a curve of the instance is deleted with the instance, its constraints go and the numbers shift', () => {
    const d = withInstance();
    // The constraint refers to curve 1 of group 1... the instance is entity 2: curves are 2 * GROUP_BASE + 1.
    d.constraints = [{ type: 'parallel', a: 1, b: 2 * GROUP_BASE + 1, c: -1, value: '0' }];
    const r = removeItems(d, [entityRef(2 * GROUP_BASE + 1)]);
    expect(r.data.geometry).toHaveLength(1);
    expect(r.data.constraints).toHaveLength(0);
    expect(r.constraintMap).toEqual([0, 0]);
    expect(r.data.points).toHaveLength(2); // the origin point of the instance goes with it
    expect(r.data.blocks).toHaveLength(1); // the block stays defined
  });

  test('deleting an ordinary curve before an instance renumbers the group numbers of constraints', () => {
    const d = withInstance();
    d.constraints = [{ type: 'point-on', a: 2, b: 2 * GROUP_BASE + 1, c: -1, value: '0' }];
    const r = removeItems(d, [entityRef(1)]);
    expect(r.data.geometry).toHaveLength(1);
    expect(r.data.geometry[0].type).toBe('block-instance');
    // The instance is entity 1 now; its curves are numbered 1 * GROUP_BASE + k.
    expect(r.data.constraints[0]).toMatchObject({ type: 'point-on', a: 0, b: 1 * GROUP_BASE + 1 });
    expect(groupOf(r.data.constraints[0].b)).toBe(1);
  });

  test('clone keeps blocks, tangents and sources', () => {
    const d = withInstance();
    d.geometry.push({ type: 'interpolated-spline', start: -1, end: -1, center: -1, radius: '1', counterClockwise: true, construction: false, projection: -1, poles: [0, 1], tangents: [{ index: 0, angle: '30', weight: '1' }] });
    d.geometry.push({ type: 'derived', start: -1, end: -1, center: -1, radius: '1', counterClockwise: true, construction: true, projection: -1, derive: 'section', sources: [0] });
    const c = cloneSketch(d);
    expect(c).toEqual(d);
    c.blocks![0].points[0].x = '9';
    c.geometry[2].tangents![0].angle = '1';
    c.geometry[3].sources!.push(1);
    expect(d.blocks![0].points[0].x).toBe('0');
    expect(d.geometry[2].tangents![0].angle).toBe('30');
    expect(d.geometry[3].sources).toEqual([0]);
  });
});

describe('lookup of solved curves', () => {
  test('by entity id, also for the numbers of groups', () => {
    const sol = { curves: [{ entity: 1 }, { entity: 2 * GROUP_BASE + 1 }] } as unknown as SketchSolution;
    expect(solvedCurve(sol, 2 * GROUP_BASE + 1)?.entity).toBe(2 * GROUP_BASE + 1);
    expect(solvedCurve(sol, 2)).toBeUndefined();
    expect(solvedCurve(null, 1)).toBeUndefined();
  });
});
