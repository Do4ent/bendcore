// Pure helpers of the group "Эскиз целиком" (sketchWhole.ts): the tool of the repair panel, the tools that modify the whole
// sketch (order scale, rotate, move; curves and free points; refusals with the list), the typed fields, the tool chain.

import type { SketchData, SketchEditOutcome, SketchTool } from '../../../../wasm/bendcore_modeling_api.mjs';
import { addGeometry, addPoint, emptySketch } from '../sketchModel';
import { checkIssueOfKind } from '../sketchCheck';
import { DEFAULT_MODIFY_FIELDS, applyTools, buildModifyTools, buildRepairTool, freePoints, modifyInputOf, repairChanges } from '../sketchWhole';

/** Rectangle of four lines (entities 1..4) on four points and one point drawn on its own (index 4). */
const rectangle = (): SketchData => {
  const d = emptySketch();
  const p = [addPoint(d, 0, 0), addPoint(d, 40, 0), addPoint(d, 40, 20), addPoint(d, 0, 20)];
  addPoint(d, 7, 7);
  for (let i = 0; i < 4; i++) addGeometry(d, { type: 'line', start: p[i], end: p[(i + 1) % 4] });
  return d;
};

const input = (over = {}) => ({ dx: 0, dy: 0, angle: 0, factor: 1, center: [0, 0] as [number, number], keepRelations: true, ...over });

describe('buildRepairTool', () => {
  it('builds the tool with the switches; an empty tolerance is left to the kernel', () => {
    expect(buildRepairTool({ tolerance: '', dropDegenerate: true, mergeDuplicates: true, closeGaps: true })).toEqual({
      tool: { name: 'repair-sketch', dropDegenerate: true, mergeDuplicates: true, closeGaps: true },
    });
    expect(buildRepairTool({ tolerance: ' 0,05 ', dropDegenerate: false, mergeDuplicates: true, closeGaps: true })).toEqual({
      tool: { name: 'repair-sketch', dropDegenerate: false, mergeDuplicates: true, closeGaps: true, tolerance: 0.05 },
    });
  });

  it('refuses a tolerance outside 1e-6 ... 1 mm, a text, and all three actions switched off', () => {
    const base = { dropDegenerate: true, mergeDuplicates: true, closeGaps: true };
    for (const tolerance of ['0', '1e-7', '1.5', 'abc', '-1']) {
      expect(buildRepairTool({ ...base, tolerance })).toEqual({ error: 'sketch.repair.err.tolerance' });
    }
    expect(buildRepairTool({ ...base, tolerance: '1' })).toHaveProperty('tool');
    expect(buildRepairTool({ ...base, tolerance: '0.000001' })).toHaveProperty('tool');
    expect(buildRepairTool({ tolerance: '', dropDegenerate: false, mergeDuplicates: false, closeGaps: false })).toEqual({ error: 'sketch.repair.err.nothing' });
  });

  it('counts the changes of a report and turns a kernel issue kind into a check issue', () => {
    expect(repairChanges({ degenerate: 1, merged: 2, closed: 3, tolerance: 0.04, remaining: [], notes: [] })).toBe(6);
    expect(checkIssueOfKind('open contour', [1, 3], 0, 20)).toEqual({ code: 'open-contour', entities: [1, 3], location: [0, 20], detail: 'open contour' });
    expect(checkIssueOfKind('something new', [], 1, 2).code).toBe('profile-error');
  });
});

describe('buildModifyTools', () => {
  it('applies scale about the centre, then rotation about it, then the translation, on every curve and free point', () => {
    const built = buildModifyTools(rectangle(), input({ factor: 2, angle: 90, dx: 5, dy: -3, center: [1, 1] }));
    expect(built).toEqual({
      entities: [1, 2, 3, 4],
      points: [4],
      tools: [
        { name: 'scale', entities: [1, 2, 3, 4], points: [4], keepRelations: true, center: [1, 1], factor: 2 },
        { name: 'rotate', entities: [1, 2, 3, 4], points: [4], keepRelations: true, center: [1, 1], angle: 90 },
        { name: 'move', entities: [1, 2, 3, 4], points: [4], keepRelations: true, vector: [5, -3] },
      ],
    });
  });

  it('builds only the steps that change something and leaves out the points when every point belongs to a curve', () => {
    const d = rectangle();
    d.points.pop();
    const built = buildModifyTools(d, input({ factor: 3, keepRelations: false }));
    expect(built).toEqual({
      entities: [1, 2, 3, 4],
      points: [],
      tools: [{ name: 'scale', entities: [1, 2, 3, 4], keepRelations: false, center: [0, 0], factor: 3 }],
    });
  });

  it('does not need a centre for a plain translation', () => {
    const built = buildModifyTools(rectangle(), input({ dx: 2, center: null }));
    expect('tools' in built && built.tools.map((t) => t.name)).toEqual(['move']);
    expect(buildModifyTools(rectangle(), input({ factor: 2, center: null }))).toEqual({ error: 'sketch.transform.err.center' });
  });

  it('reports the first problem as a message key', () => {
    expect(buildModifyTools(rectangle(), input())).toEqual({ error: 'sketch.modify.err.nothing' });
    expect(buildModifyTools(emptySketch(), input({ dx: 1 }))).toEqual({ error: 'sketch.modify.err.empty' });
    expect(buildModifyTools(rectangle(), input({ factor: 0 }))).toEqual({ error: 'sketch.transform.err.factor' });
    expect(buildModifyTools(rectangle(), input({ factor: -2 }))).toEqual({ error: 'sketch.transform.err.factor' });
    expect(buildModifyTools(rectangle(), input({ dx: 1, dy: null }))).toEqual({ error: 'sketch.transform.err.vector' });
    expect(buildModifyTools(rectangle(), input({ angle: Number.NaN }))).toEqual({ error: 'sketch.transform.err.angle' });
  });

  it('refuses the whole sketch with the list of the curves that cannot be transformed', () => {
    const d = rectangle();
    addGeometry(d, { type: 'text', start: 0 });
    const conic = addGeometry(d, { type: 'conic', start: 0, end: 1, control: 2 });
    addGeometry(d, { type: 'line', start: 0, end: 2, projection: 0 });
    expect(buildModifyTools(d, input({ dx: 5 }))).toEqual({ error: 'sketch.modify.err.refused', values: { list: `5, ${conic}, 7` } });
  });

  it('a spline through points only moves: a translation is allowed, a rotation and a scale name it', () => {
    const d = rectangle();
    const spline = addGeometry(d, { type: 'interpolated-spline', poles: [0, 1, 2] });
    expect('tools' in buildModifyTools(d, input({ dx: 5 }))).toBe(true);
    expect(buildModifyTools(d, input({ angle: 10 }))).toEqual({ error: 'sketch.modify.err.refused', values: { list: String(spline) } });
    expect(buildModifyTools(d, input({ factor: 2 }))).toEqual({ error: 'sketch.modify.err.refused', values: { list: String(spline) } });
  });
});

describe('freePoints', () => {
  it('lists the points no curve uses (ends, centres, foci, poles, control points count as used)', () => {
    const d = emptySketch();
    for (let i = 0; i < 9; i++) addPoint(d, i, i);
    addGeometry(d, { type: 'line', start: 0, end: 1 });
    addGeometry(d, { type: 'circle', center: 2 });
    addGeometry(d, { type: 'ellipse', center: 3, focus: 4 });
    addGeometry(d, { type: 'bspline', poles: [5, 6] });
    expect(freePoints(d)).toEqual([7, 8]);
    expect(freePoints(emptySketch())).toEqual([]);
  });
});

describe('modifyInputOf', () => {
  it('reads the typed fields; an empty field is the identity; a comma is a decimal point', () => {
    expect(modifyInputOf({ ...DEFAULT_MODIFY_FIELDS, dx: '1,5', dy: '', angle: '45', factor: '' }, null)).toEqual({
      dx: 1.5, dy: 0, angle: 45, factor: 1, center: [0, 0], keepRelations: true,
    });
  });

  it('takes the centre from the selected point or from the numbers and names the field that is not a number', () => {
    expect(modifyInputOf({ ...DEFAULT_MODIFY_FIELDS, center: 'point' }, { x: 3, y: 4 })).toMatchObject({ center: [3, 4] });
    expect(modifyInputOf({ ...DEFAULT_MODIFY_FIELDS, center: 'point' }, null)).toEqual({ error: 'sketch.modify.needPoint' });
    expect(modifyInputOf({ ...DEFAULT_MODIFY_FIELDS, center: 'values', cx: '10', cy: '-2' }, null)).toMatchObject({ center: [10, -2] });
    expect(modifyInputOf({ ...DEFAULT_MODIFY_FIELDS, angle: 'x' }, null)).toEqual({ error: 'sketch.modify.err.number', field: 'angle' });
    expect(modifyInputOf({ ...DEFAULT_MODIFY_FIELDS, center: 'values', cy: 'y' }, null)).toEqual({ error: 'sketch.modify.err.number', field: 'cy' });
    expect(modifyInputOf({ ...DEFAULT_MODIFY_FIELDS, keep: false }, null)).toMatchObject({ keepRelations: false });
  });
});

describe('applyTools', () => {
  it('runs the tools one after another on the result of the previous one and sums the dropped constraints', async () => {
    const seen: string[] = [];
    const edit = async (sketch: SketchData, tool: SketchTool): Promise<SketchEditOutcome> => {
      seen.push(`${tool.name}:${sketch.points.length}`);
      const next = { ...sketch, points: [...sketch.points, { x: '0', y: '0', fixed: false }] };
      return { sketch: next, created: [], modified: [], removed: [], points: [], constraints: [], droppedConstraints: tool.name === 'rotate' ? 2 : 1 };
    };
    const tools: SketchTool[] = [
      { name: 'scale', entities: [1], center: [0, 0], factor: 2 },
      { name: 'rotate', entities: [1], center: [0, 0], angle: 10 },
      { name: 'move', entities: [1], vector: [1, 0] },
    ];
    const result = await applyTools(edit, emptySketch(), tools);
    expect(seen).toEqual(['scale:0', 'rotate:1', 'move:2']);
    expect(result.dropped).toBe(4);
    expect(result.sketch.points).toHaveLength(3);
  });

  it('stops at the first tool that fails', async () => {
    const edit = async (): Promise<SketchEditOutcome> => {
      throw new Error('refused');
    };
    await expect(applyTools(edit, emptySketch(), [{ name: 'move', entities: [1], vector: [1, 0] }])).rejects.toThrow('refused');
  });
});
