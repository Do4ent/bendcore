// Drawing tools of the second stage of the sketch ribbon (drawTools.ts): slot (four ways),
// parallelogram, rectangle by 3 points (from a corner and from the centre), centre line. The
// references are the analytic formulas: areas 2rL + πr² of a slot, w·L + π(w/2)² of an arc slot,
// base × height of a parallelogram, side × width of a rectangle; the shoelace area of the corners
// read back from the data. The kernel solves these data in tests/e2e-modeling/sketch_draw_shapes.spec.ts.

import { DrawError, drawShape, lineDistance, rectangleAbout, rectangleThrough } from '../drawTools';
import type { Snap } from '../snap';
import { emptySketch } from '../sketchModel';
import type { SketchData } from '../../../../wasm/bendcore_modeling_api.mjs';

const free = (x: number, y: number): Snap => ({ x, y, kind: 'free' });
const pt = (d: SketchData, i: number) => ({ x: Number(d.points[i].x), y: Number(d.points[i].y) });
const dist = (a: { x: number; y: number }, b: { x: number; y: number }) => Math.hypot(a.x - b.x, a.y - b.y);
/** Area of the polygon through the line starts of the entities (a closed chain of lines). */
function shoelace(d: SketchData, ids: number[]): number {
  const v = ids.map((id) => pt(d, d.geometry[id - 1].start));
  let s = 0;
  v.forEach((a, i) => {
    const b = v[(i + 1) % v.length];
    s += a.x * b.y - b.x * a.y;
  });
  return Math.abs(s) / 2;
}
const near = (a: number, b: number, tol = 1e-9) => expect(Math.abs(a - b)).toBeLessThanOrEqual(tol);

describe('centre line', () => {
  it('is a construction segment and continues from its end', () => {
    const r = drawShape(emptySketch(), 'centerline', [free(-30, 0), free(30, 0)], []);
    expect(r.data.geometry).toHaveLength(1);
    expect(r.data.geometry[0]).toMatchObject({ type: 'line', construction: true });
    expect(r.next).toMatchObject({ x: 30, y: 0 });
    expect(() => drawShape(emptySketch(), 'centerline', [free(1, 1), free(1, 1)], [])).toThrow(DrawError);
  });
});

describe('rectangle by 3 points', () => {
  const L = 40;
  const W = 15;
  const a = free(0, 0);
  const b = free(L * Math.cos(Math.PI / 6), L * Math.sin(Math.PI / 6));
  it('side at 30 degrees, width 15: area 600, diagonal sqrt(40^2+15^2), three right angles', () => {
    // third pick on the left of a -> b at the distance 15 from the line
    const n = { x: -Math.sin(Math.PI / 6), y: Math.cos(Math.PI / 6) };
    const r = drawShape(emptySketch(), 'rectangle-3', [a, b, free(n.x * W + 3, n.y * W + 3 * Math.tan(Math.PI / 6))], []);
    // (3, 1.732) is along the side (cos30, sin30) * 3.46: it does not change the distance from the line
    expect(r.created).toHaveLength(4);
    near(shoelace(r.data, r.created), L * W, 1e-7);
    near(dist(pt(r.data, 0), pt(r.data, 2)), Math.hypot(L, W), 1e-7);
    const side = pt(r.data, 1);
    near(Math.atan2(side.y, side.x), Math.PI / 6, 1e-12);
    expect(r.data.constraints.filter((c) => c.type === 'perpendicular').map((c) => [c.a, c.b])).toEqual([[1, 2], [2, 3], [3, 4]]);
  });

  it('the other side of the first side gives the same area', () => {
    const n = { x: Math.sin(Math.PI / 6), y: -Math.cos(Math.PI / 6) };
    const r = drawShape(emptySketch(), 'rectangle-3', [a, b, free(n.x * W, n.y * W)], []);
    near(shoelace(r.data, r.created), L * W, 1e-7);
  });

  it('an axis-parallel first side gets horizontal; a third pick on the side is degenerate', () => {
    const r = drawShape(emptySketch(), 'rectangle-3', [free(0, 0), free(30, 0), free(10, 12)], []);
    expect(r.data.constraints.some((c) => c.type === 'horizontal' && c.a === 0 && c.b === 1)).toBe(true);
    near(shoelace(r.data, r.created), 360);
    expect(() => drawShape(emptySketch(), 'rectangle-3', [free(0, 0), free(30, 0), free(10, 0)], [])).toThrow(DrawError);
    expect(rectangleThrough({ x: 0, y: 0 }, { x: 0, y: 0 }, { x: 1, y: 1 })).toBeNull();
  });
});

describe('rectangle about its centre by 3 points', () => {
  it('centre, middle of a side, a point at the half width: 40 x 15, symmetric about the centre', () => {
    const r = drawShape(emptySketch(), 'rectangle-3-center', [free(0, 0), free(20, 0), free(5, 7.5)], []);
    near(shoelace(r.data, r.created), 600);
    const xs = r.data.points.slice(0, 4).map((p) => Number(p.x));
    near(Math.min(...xs), -20);
    near(Math.max(...xs), 20);
    expect(r.data.constraints.filter((c) => c.type === 'perpendicular')).toHaveLength(3);
    const sym = r.data.constraints.find((c) => c.type === 'symmetric-point')!;
    // corners are points 0..3, the centre is added after them (point 4); the opposite corners are 0 and 2
    expect([sym.a, sym.b, sym.c]).toEqual([0, 2, 4]);
  });

  it('rotated: the corners lie at the distance sqrt(a^2 + b^2) from the centre', () => {
    const corners = rectangleAbout({ x: 10, y: 5 }, { x: 10, y: 15 }, { x: 4, y: 9 })!;
    expect(corners).toHaveLength(4);
    for (const q of corners) near(dist(q, { x: 10, y: 5 }), Math.hypot(10, 6), 1e-12);
    expect(rectangleAbout({ x: 0, y: 0 }, { x: 0, y: 0 }, { x: 1, y: 1 })).toBeNull();
    expect(rectangleAbout({ x: 0, y: 0 }, { x: 5, y: 0 }, { x: 2, y: 0 })).toBeNull();
  });
});

describe('parallelogram', () => {
  it('(0,0), (40,0), (55,20): fourth vertex (15,20), area 800, sides 40 and 25, two pairs of parallels', () => {
    const r = drawShape(emptySketch(), 'parallelogram', [free(0, 0), free(40, 0), free(55, 20)], []);
    expect(pt(r.data, 3)).toEqual({ x: 15, y: 20 });
    near(shoelace(r.data, r.created), 800);
    near(dist(pt(r.data, 0), pt(r.data, 1)), 40);
    near(dist(pt(r.data, 1), pt(r.data, 2)), 25);
    expect(r.data.constraints.filter((c) => c.type === 'parallel').map((c) => [c.a, c.b])).toEqual([[1, 3], [2, 4]]);
    expect(r.data.constraints.some((c) => c.type === 'horizontal')).toBe(true);
  });

  it('collinear or repeated picks are refused', () => {
    expect(() => drawShape(emptySketch(), 'parallelogram', [free(0, 0), free(40, 0), free(60, 0)], [])).toThrow(DrawError);
    expect(() => drawShape(emptySketch(), 'parallelogram', [free(0, 0), free(0, 0), free(5, 5)], [])).toThrow(DrawError);
  });
});

describe('straight slot', () => {
  /** Area 2rL + πr² from the centres and the radius the data hold. */
  function slotArea(d: SketchData): { r: number; L: number; area: number } {
    const arcs = d.geometry.filter((g) => g.type === 'arc');
    const r = dist(pt(d, arcs[0].center), pt(d, arcs[0].start));
    const L = dist(pt(d, arcs[0].center), pt(d, arcs[1].center));
    return { r, L, area: 2 * r * L + Math.PI * r * r };
  }

  it('centres (0,0), (30,0), width pick (15,8): r = 8, L = 30, area 681.06', () => {
    const r = drawShape(emptySketch(), 'slot', [free(0, 0), free(30, 0), free(15, 8)], []);
    const s = slotArea(r.data);
    near(s.r, 8);
    near(s.L, 30);
    near(s.area, 480 + 64 * Math.PI);
    near(s.area, 681.0619298297468, 1e-9);
    expect(r.created).toHaveLength(4);
    // tangent line-arc at each of the four junctions, equal end arcs, horizontal centres
    expect(r.data.constraints.filter((c) => c.type === 'tangent')).toHaveLength(4);
    expect(r.data.constraints.filter((c) => c.type === 'equal')).toHaveLength(1);
    expect(r.data.constraints.some((c) => c.type === 'horizontal' && c.a === 0 && c.b === 1)).toBe(true);
    // the arcs run through the far sides of the centres: the first through (-8, 0), the second through (38, 0)
    const [c1, c2] = r.data.geometry.filter((g) => g.type === 'arc');
    expect(c1).toMatchObject({ counterClockwise: true });
    expect(pt(r.data, c1.start)).toEqual({ x: 0, y: 8 });
    expect(pt(r.data, c1.end)).toEqual({ x: 0, y: -8 });
    expect(c2).toMatchObject({ counterClockwise: false });
    expect(pt(r.data, c2.start)).toEqual({ x: 30, y: 8 });
    expect(pt(r.data, c2.end)).toEqual({ x: 30, y: -8 });
  });

  it('the typed width replaces the pick: width 10 -> area 300 + 25π = 378.54', () => {
    const r = drawShape(emptySketch(), 'slot', [free(0, 0), free(30, 0), free(15, 8)], [], { slotWidth: 10 });
    near(slotArea(r.data).area, 300 + 25 * Math.PI);
    near(slotArea(r.data).area, 378.5398163397448, 1e-9);
  });

  it('end to end: the ends (-8,0), (38,0) give the same slot as the centres (0,0), (30,0)', () => {
    const r = drawShape(emptySketch(), 'slot-ends', [free(-8, 0), free(38, 0), free(15, 8)], []);
    const s = slotArea(r.data);
    near(s.r, 8);
    near(s.L, 30);
    near(s.area, 681.0619298297468, 1e-9);
    expect(r.data.points.filter((p) => Number(p.x) === 0 && Number(p.y) === 0)).toHaveLength(1);
  });

  it('a slanted slot keeps the radius and the length', () => {
    const r = drawShape(emptySketch(), 'slot', [free(0, 0), free(24, 18), free(10, 2)], []);
    const s = slotArea(r.data);
    near(s.L, 30);
    near(s.r, lineDistance({ x: 0, y: 0 }, { x: 24, y: 18 }, { x: 10, y: 2 }), 1e-12);
    expect(r.data.constraints.some((c) => c.type === 'horizontal' || c.type === 'vertical')).toBe(false);
  });

  it('refuses coincident centres, zero width and an end-to-end slot shorter than it is wide', () => {
    expect(() => drawShape(emptySketch(), 'slot', [free(0, 0), free(0, 0), free(5, 5)], [])).toThrow(DrawError);
    expect(() => drawShape(emptySketch(), 'slot', [free(0, 0), free(30, 0), free(15, 0)], [])).toThrow(DrawError);
    expect(() => drawShape(emptySketch(), 'slot-ends', [free(0, 0), free(10, 0), free(5, 8)], [])).toThrow(DrawError);
  });
});

describe('arc slot', () => {
  /** Area w·L + π(w/2)² with L the length of the centre arc, from the points of the data. */
  function arcSlotArea(d: SketchData): { w: number; L: number; area: number } {
    const [outer, inner] = d.geometry.filter((g) => g.type === 'arc');
    const c = pt(d, outer.center);
    const Ro = dist(c, pt(d, outer.start));
    const Ri = dist(c, pt(d, inner.start));
    const a0 = Math.atan2(pt(d, outer.start).y - c.y, pt(d, outer.start).x - c.x);
    const a1 = Math.atan2(pt(d, outer.end).y - c.y, pt(d, outer.end).x - c.x);
    let sweep = outer.counterClockwise ? a1 - a0 : a0 - a1;
    sweep = ((sweep % (2 * Math.PI)) + 2 * Math.PI) % (2 * Math.PI);
    const w = Ro - Ri;
    const L = ((Ro + Ri) / 2) * sweep;
    return { w, L, area: w * L + Math.PI * (w / 2) ** 2 };
  }

  it('centre (0,0), 90 degrees at R = 50, width pick at R = 55: w = 10, area 863.94', () => {
    const r = drawShape(emptySketch(), 'slot-arc', [free(0, 0), free(50, 0), free(0, 50), free(55, 0)], []);
    const s = arcSlotArea(r.data);
    near(s.w, 10);
    near(s.L, (50 * Math.PI) / 2, 1e-9);
    near(s.area, 10 * ((50 * Math.PI) / 2) + 25 * Math.PI, 1e-9);
    near(s.area, 863.9379797371932, 1e-9);
    expect(r.created).toHaveLength(4);
    expect(r.data.constraints.filter((c) => c.type === 'tangent')).toHaveLength(4);
    const arcs = r.data.geometry.filter((g) => g.type === 'arc');
    // both long arcs share the centre point, the caps have their own
    expect(arcs[0].center).toBe(arcs[1].center);
    expect(new Set(arcs.map((a) => a.center)).size).toBe(3);
    expect(arcs.every((a) => a.counterClockwise)).toBe(true);
  });

  it('clockwise sweep and the typed width 10 with a pick inside the circle', () => {
    const r = drawShape(emptySketch(), 'slot-arc', [free(0, 0), free(50, 0), free(0, -50), free(46, 0)], []);
    const s = arcSlotArea(r.data);
    near(s.w, 8);
    near(s.area, 8 * ((50 * Math.PI) / 2) + 16 * Math.PI, 1e-9);
    expect(r.data.geometry.filter((g) => g.type === 'arc').every((a) => !a.counterClockwise)).toBe(true);
    const typed = drawShape(emptySketch(), 'slot-arc', [free(0, 0), free(50, 0), free(0, 50), free(55, 0)], [], { slotWidth: 6 });
    near(arcSlotArea(typed.data).w, 6);
  });

  it('by 3 points: the arc through (50,0), (35.355..,35.355..), (0,50) is the same centre arc', () => {
    const k = 50 / Math.SQRT2;
    const r = drawShape(emptySketch(), 'slot-arc-3', [free(50, 0), free(0, 50), free(k, k), free(55, 0)], []);
    const s = arcSlotArea(r.data);
    near(s.w, 10, 1e-9);
    near(s.area, 863.9379797371932, 1e-6);
    // the same arc the other way round (the middle pick on the long side) is the 270-degree arc
    const long = drawShape(emptySketch(), 'slot-arc-3', [free(50, 0), free(0, 50), free(-k, -k), free(55, 0)], []);
    near(arcSlotArea(long.data).L, ((50 * Math.PI) / 2) * 3, 1e-9);
  });

  it('refuses a width that leaves no inner arc, collinear arc picks and a zero width', () => {
    expect(() => drawShape(emptySketch(), 'slot-arc', [free(0, 0), free(50, 0), free(0, 50), free(112, 0)], [])).toThrow(DrawError);
    expect(() => drawShape(emptySketch(), 'slot-arc', [free(0, 0), free(50, 0), free(0, 50), free(50, 0)], [])).toThrow(DrawError);
    expect(() => drawShape(emptySketch(), 'slot-arc-3', [free(0, 0), free(10, 0), free(20, 0), free(5, 5)], [])).toThrow(DrawError);
  });
});
