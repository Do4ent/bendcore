import type { Sketch3DData, Sketch3DSolution } from '../../../../wasm/bendcore_modeling_api.mjs';
import {
  addConstraint,
  applyHit,
  buildOverlay,
  deleteElements,
  finishSpline,
  formatCoord,
  initialState,
  measuredValue,
  parseCoordinateInput,
  pointState,
  proposals,
  pruneRefs,
  setTool,
} from '../sketch3dModel';
import type { EditorState } from '../sketch3dModel';

type Ref = { id: string };

const click = (s: EditorState<Ref>, p: [number, number, number]) => applyHit(s, { plane: p });

describe('3D sketch drawing', () => {
  test('a segment tool chains: every click after the first adds a segment from the last point', () => {
    let s = initialState<Ref>();
    s = click(s, [0, 0, 0]);
    s = click(s, [10, 0, 0]);
    s = click(s, [10, 5, 0]);
    expect(s.data.points).toHaveLength(3);
    expect(s.data.geometry.map((g) => g.points)).toEqual([[0, 1], [1, 2]]);
    expect(s.pending).toEqual([2]);
    expect(s.data.points[1]).toMatchObject({ x: '10', y: '0', z: '0' });
  });

  test('a click on an existing point reuses it (a closed polyline shares its end point)', () => {
    let s = initialState<Ref>();
    s = click(s, [0, 0, 0]);
    s = click(s, [4, 0, 0]);
    s = click(s, [4, 3, 0]);
    s = applyHit(s, { sketchPoint: 0 });
    expect(s.data.points).toHaveLength(3);
    expect(s.data.geometry.map((g) => g.points)).toEqual([[0, 1], [1, 2], [2, 0]]);
  });

  test('an arc through three points and an arc by centre, start and end take three clicks and start afresh', () => {
    let s = setTool(initialState<Ref>(), 'arc3');
    for (const p of [[0, 0, 0], [1, 1, 0], [2, 0, 0]] as [number, number, number][]) s = click(s, p);
    expect(s.data.geometry).toEqual([{ type: 'arc3', points: [0, 1, 2], construction: false }]);
    expect(s.pending).toEqual([]);
    s = setTool(s, 'arcCenter');
    for (const p of [[5, 5, 0], [8, 5, 0], [5, 8, 0]] as [number, number, number][]) s = click(s, p);
    expect(s.data.geometry[1]).toMatchObject({ type: 'arcCenter', points: [3, 4, 5] });
  });

  test('a spline is made by Enter from at least three points', () => {
    let s = setTool(initialState<Ref>(), 'spline');
    s = click(s, [0, 0, 0]);
    s = click(s, [1, 1, 0]);
    expect(finishSpline(s).data.geometry).toHaveLength(0);
    s = click(s, [2, 0, 1]);
    const done = finishSpline(s);
    expect(done.data.geometry).toEqual([{ type: 'spline', points: [0, 1, 2], construction: false }]);
    expect(done.pending).toEqual([]);
  });

  test('points attach to a vertex (once), an edge (sliding) and a face; the references are shared', () => {
    let s = initialState<Ref>();
    s = applyHit(s, { vertex: { ref: { id: 'v7' }, point: [1, 2, 3] } });
    s = applyHit(s, { vertex: { ref: { id: 'v7' }, point: [1, 2, 3] } });
    expect(s.data.points).toHaveLength(1);
    expect(s.data.points[0]).toMatchObject({ attach: 'vertex', ref: 0, x: '1', y: '2', z: '3' });
    s = applyHit(s, { edge: { ref: { id: 'e1' }, point: [0, 0, 4] } });
    s = applyHit(s, { face: { ref: { id: 'f2' }, point: [3, 3, 3] } });
    expect(s.refs).toEqual({ vertices: [{ id: 'v7' }], edges: [{ id: 'e1' }], faces: [{ id: 'f2' }] });
    expect(s.data.points[1]).toMatchObject({ attach: 'edge', ref: 0, slide: true });
    expect(s.data.points[2]).toMatchObject({ attach: 'face', ref: 0 });
  });

  test('the selection tool selects points; Shift adds and removes', () => {
    let s = setTool(initialState<Ref>(), 'line');
    s = click(click(s, [0, 0, 0]), [1, 0, 0]);
    s = setTool(s, 'select');
    s = applyHit(s, { sketchPoint: 0 });
    s = applyHit(s, { sketchPoint: 1, shift: true });
    expect(s.selection.points).toEqual([0, 1]);
    s = applyHit(s, { sketchPoint: 0, shift: true });
    expect(s.selection.points).toEqual([1]);
    s = applyHit(s, { plane: [5, 5, 5] });
    expect(s.selection.points).toEqual([]);
  });
});

describe('coordinate input', () => {
  test('three numbers are a point, two are plane coordinates on the plane offset', () => {
    expect(parseCoordinateInput('1 2 3', 'XY', 0)).toEqual([1, 2, 3]);
    expect(parseCoordinateInput('1; 2; 3.5', 'XY', 0)).toEqual([1, 2, 3.5]);
    expect(parseCoordinateInput('4, 5', 'YZ', 7)).toEqual([7, 4, 5]);
    expect(parseCoordinateInput('4 5', 'XZ', 7)).toEqual([4, 7, 5]);
    expect(parseCoordinateInput('4', 'XY', 0)).toBeNull();
    expect(parseCoordinateInput('a b c', 'XY', 0)).toBeNull();
  });

  test('coordinates are written as short decimals', () => {
    expect(formatCoord(10)).toBe('10');
    expect(formatCoord(1 / 3)).toBe('0.333333');
    expect(formatCoord(-0.0000001)).toBe('0');
  });
});

const boxCorner = (): Sketch3DData => ({
  points: [
    { x: '0', y: '0', z: '0' },
    { x: '10', y: '0', z: '0' },
    { x: '10', y: '10', z: '0' },
  ],
  geometry: [
    { type: 'line', points: [0, 1] },
    { type: 'line', points: [1, 2] },
  ],
  constraints: [],
});

describe('constraints', () => {
  test('the proposals follow the selection', () => {
    const d = boxCorner();
    expect(proposals(d, { points: [0, 1], geometry: [] }).map((p) => p.type)).toEqual(['coincident', 'distance']);
    expect(proposals(d, { points: [0], geometry: [] }).map((p) => p.type)).toEqual(['fix']);
    expect(proposals(d, { points: [], geometry: [0] }).map((p) => `${p.type}${p.axis ?? ''}`)).toEqual(['parallelAxis0', 'parallelAxis1', 'parallelAxis2', 'length']);
    expect(proposals(d, { points: [], geometry: [0, 1] }).map((p) => p.type)).toEqual(['parallel', 'perpendicular', 'equalLength', 'angle']);
    expect(proposals(d, { points: [2], geometry: [0] }).map((p) => p.type)).toEqual(['pointOnCurve']);
  });

  test('a dimension takes the measured value: length 10, angle 90 degrees, radius of three points', () => {
    const d = boxCorner();
    expect(measuredValue(d, null, { type: 'length', a: 0, b: -1 })).toBeCloseTo(10, 12);
    expect(measuredValue(d, null, { type: 'distance', a: 0, b: 2 })).toBeCloseTo(Math.hypot(10, 10), 12);
    expect(measuredValue(d, null, { type: 'angle', a: 0, b: 1 })).toBeCloseTo(90, 9);
    const arc: Sketch3DData = {
      points: [{ x: '5', y: '0', z: '0' }, { x: '0', y: '5', z: '0' }, { x: '-5', y: '0', z: '0' }],
      geometry: [{ type: 'arc3', points: [0, 1, 2] }],
      constraints: [],
    };
    expect(measuredValue(arc, null, { type: 'radius', a: 0, b: -1 })).toBeCloseTo(5, 12);
    const withDimension = addConstraint(d, { type: 'length', a: 0, b: -1 }, null, null);
    expect(withDimension.constraints[0]).toMatchObject({ type: 'length', a: 0, value: '10' });
    expect(addConstraint(d, { type: 'length', a: 0, b: -1 }, 'a+2', null).constraints[0].value).toBe('a+2');
    expect(addConstraint(d, { type: 'parallel', a: 0, b: 1 }, 'ignored', null).constraints[0].value).toBe('0');
  });

  test('deleting a point removes its curves and the constraints on them, and renumbers the rest', () => {
    const d: Sketch3DData = {
      ...boxCorner(),
      constraints: [
        { type: 'fix', a: 0, b: -1, value: '0' },
        { type: 'length', a: 1, b: -1, value: '10' },
        { type: 'perpendicular', a: 0, b: 1, value: '0' },
        { type: 'distance', a: 1, b: 2, value: '10' },
      ],
    };
    const r = deleteElements(d, { points: [0], geometry: [] });
    expect(r.points).toHaveLength(2);
    expect(r.geometry).toEqual([{ type: 'line', points: [0, 1] }]);
    expect(r.constraints).toEqual([
      { type: 'length', a: 0, b: -1, value: '10' },
      { type: 'distance', a: 0, b: 1, value: '10' },
    ]);
    const g = deleteElements(d, { points: [], geometry: [1] });
    expect(g.geometry).toHaveLength(1);
    expect(g.points).toHaveLength(3);
    expect(g.constraints.map((c) => c.type)).toEqual(['fix', 'distance']);
  });

  test('references no point uses any more are dropped and the others renumbered', () => {
    const d: Sketch3DData = {
      points: [{ x: '0', y: '0', z: '0', attach: 'vertex', ref: 1 }, { x: '1', y: '0', z: '0', attach: 'face', ref: 0 }],
      geometry: [],
      constraints: [],
    };
    const r = pruneRefs(d, { vertices: [{ id: 'a' }, { id: 'b' }], edges: [{ id: 'e' }], faces: [{ id: 'f' }] });
    expect(r.refs).toEqual({ vertices: [{ id: 'b' }], edges: [], faces: [{ id: 'f' }] });
    expect(r.data.points[0].ref).toBe(0);
  });
});

describe('colour of the definition', () => {
  const solution = (extra: Partial<Sketch3DSolution>): Sketch3DSolution => ({
    status: 'solved',
    definition: 'under-defined',
    dof: 3,
    message: '',
    points: [[0, 0, 0], [10, 0, 0], [10, 10, 0]],
    pointDefined: [true, true, false],
    geometryDefined: [true, false],
    constraintNames: [],
    conflicting: [],
    redundant: [],
    constraintValues: [],
    constraintResiduals: [],
    ...extra,
  });

  test('defined, free and conflicting points get their own state', () => {
    const d: Sketch3DData = { ...boxCorner(), constraints: [{ type: 'length', a: 1, b: -1, value: '10' }] };
    expect(pointState(d, solution({}), 0)).toBe('defined');
    expect(pointState(d, solution({}), 2)).toBe('free');
    // The length of curve 1 conflicts: its points 1 and 2 turn red, the point 0 does not.
    const s = solution({ conflicting: [0] });
    expect(pointState(d, s, 1)).toBe('conflict');
    expect(pointState(d, s, 2)).toBe('conflict');
    expect(pointState(d, s, 0)).toBe('defined');
  });

  test('the overlay has a glyph per point and curve and the rubber band of the curve being drawn', () => {
    const d = boxCorner();
    const overlay = buildOverlay({
      data: d,
      solution: solution({}),
      polylines: [null, [[10, 0, 0], [10, 5, 0], [10, 10, 0]]],
      selection: { points: [], geometry: [1] },
      pending: [2],
      plane: 'XY',
      offset: 0,
      cursor: [20, 20, 0],
      tool: 'line',
    });
    expect(overlay.points.map((p) => p.state)).toEqual(['defined', 'defined', 'free']);
    expect(overlay.curves[0].polyline).toEqual([[0, 0, 0], [10, 0, 0]]);
    expect(overlay.curves[1].polyline).toHaveLength(3);
    expect(overlay.curves[1].selected).toBe(true);
    expect(overlay.preview).toEqual([[10, 10, 0], [20, 20, 0]]);
  });
});
