// Pure helpers of the transformation commands (sketchTransform.ts): the tool built from the panel
// values, the vector between two points, the entities a transformation can take, the default of
// "keep relations". References: the arithmetic of the vector, the documented limits of the commands.

import { addGeometry, addPoint, emptySketch } from '../sketchModel';
import { buildTransformTool, defaultKeepRelations, isTransformCommand, transformableEntities, vectorBetween, type TransformInput } from '../sketchTransform';

const input = (over: Partial<TransformInput>): TransformInput => ({
  command: 'move',
  entities: [1, 2],
  vector: [15, -7],
  center: [0, 0],
  angle: 30,
  factor: 1.5,
  count: 1,
  copy: false,
  keepRelations: true,
  ...over,
});

describe('buildTransformTool', () => {
  it('builds move, copy, rotate and scale tools with the parameters of the command only', () => {
    expect(buildTransformTool(input({}))).toEqual({ tool: { name: 'move', entities: [1, 2], keepRelations: true, vector: [15, -7] } });
    expect(buildTransformTool(input({ command: 'copy', count: 3, keepRelations: false }))).toEqual({
      tool: { name: 'copy', entities: [1, 2], keepRelations: false, vector: [15, -7], count: 3 },
    });
    expect(buildTransformTool(input({ command: 'rotate', center: [10, 5] }))).toEqual({
      tool: { name: 'rotate', entities: [1, 2], keepRelations: true, center: [10, 5], angle: 30 },
    });
    expect(buildTransformTool(input({ command: 'rotate', copy: true, count: 2 }))).toEqual({
      tool: { name: 'rotate', entities: [1, 2], keepRelations: true, center: [0, 0], angle: 30, copy: true, count: 2 },
    });
    expect(buildTransformTool(input({ command: 'scale', copy: true, count: 4 }))).toEqual({
      tool: { name: 'scale', entities: [1, 2], keepRelations: true, center: [0, 0], factor: 1.5, copy: true, count: 4 },
    });
  });

  it('reports the first problem as a message key', () => {
    const err = (over: Partial<TransformInput>) => (buildTransformTool(input(over)) as { error: string }).error;
    expect(err({ entities: [] })).toBe('sketch.cmd.needCurves');
    expect(err({ vector: null })).toBe('sketch.transform.err.vector');
    expect(err({ vector: [0, 0] })).toBe('sketch.transform.err.zeroVector');
    expect(err({ command: 'copy', count: 0 })).toBe('sketch.transform.err.count');
    expect(err({ command: 'copy', count: 501 })).toBe('sketch.transform.err.count');
    expect(err({ command: 'copy', count: 1.5 })).toBe('sketch.transform.err.count');
    expect(err({ command: 'rotate', center: null })).toBe('sketch.transform.err.center');
    expect(err({ command: 'rotate', angle: null })).toBe('sketch.transform.err.angle');
    expect(err({ command: 'rotate', angle: 360 })).toBe('sketch.transform.err.fullTurn');
    expect(err({ command: 'rotate', angle: -720 })).toBe('sketch.transform.err.fullTurn');
    expect(err({ command: 'scale', factor: 0 })).toBe('sketch.transform.err.factor');
    expect(err({ command: 'scale', factor: -2 })).toBe('sketch.transform.err.factor');
    expect(err({ command: 'scale', factor: 1 })).toBe('sketch.transform.err.factorOne');
    expect(err({ command: 'rotate', copy: true, count: 0 })).toBe('sketch.transform.err.count');
  });

  it('ignores the count when the entities themselves move', () => {
    expect(buildTransformTool(input({ count: 0 }))).toHaveProperty('tool');
    expect(buildTransformTool(input({ command: 'rotate', count: 0 }))).toHaveProperty('tool');
  });
});

describe('helpers', () => {
  it('vector between two points is b - a', () => {
    expect(vectorBetween({ x: 3, y: 4 }, { x: 10, y: -1 })).toEqual([7, -5]);
  });

  it('copies are free by default, the other commands keep the relations', () => {
    expect(defaultKeepRelations('copy')).toBe(false);
    for (const k of ['move', 'rotate', 'scale'] as const) expect(defaultKeepRelations(k)).toBe(true);
  });

  it('knows its commands', () => {
    expect(['move', 'copy', 'rotate', 'scale'].every(isTransformCommand)).toBe(true);
    expect(isTransformCommand('offset')).toBe(false);
    expect(isTransformCommand(null)).toBe(false);
  });

  it('refuses curves the kernel cannot transform', () => {
    const d = emptySketch();
    const [a, b, c] = [addPoint(d, 0, 0), addPoint(d, 10, 0), addPoint(d, 5, 5)];
    const line = addGeometry(d, { type: 'line', start: a, end: b });
    const text = addGeometry(d, { type: 'text', start: a });
    const block = addGeometry(d, { type: 'block-instance' });
    const conic = addGeometry(d, { type: 'conic', start: a, end: b, control: c });
    const spline = addGeometry(d, { type: 'interpolated-spline', poles: [a, c, b] });
    const projected = addGeometry(d, { type: 'line', start: a, end: b, projection: 0 });
    const all = [line, text, block, conic, spline, projected];
    expect(transformableEntities(d, all, 'move', false)).toEqual({ ok: [line, spline], refused: [text, block, conic, projected] });
    // a spline through points only moves
    for (const [cmd, copy] of [['rotate', false], ['scale', false], ['copy', true], ['move', true]] as const) {
      expect(transformableEntities(d, [spline], cmd, copy).refused).toEqual([spline]);
    }
    expect(transformableEntities(d, [line, 99], 'rotate', false)).toEqual({ ok: [line], refused: [99] });
  });
});

describe('stretch (buildTransformTool)', () => {
  it('builds the stretch tool from the selected points and the typed vector; the entities are not needed', () => {
    expect(buildTransformTool(input({ command: 'stretch', entities: [], points: [1, 2, 2], vector: [10, 0] }))).toEqual({
      tool: { name: 'stretch', points: [1, 2], vector: [10, 0], keepRelations: true },
    });
    expect(buildTransformTool(input({ command: 'stretch', entities: [], points: [3], vector: [0, -4], keepRelations: false }))).toEqual({
      tool: { name: 'stretch', points: [3], vector: [0, -4], keepRelations: false },
    });
  });

  it('refuses no points, no vector and a zero vector', () => {
    expect(buildTransformTool(input({ command: 'stretch', entities: [], points: [] }))).toEqual({ error: 'sketch.cmd.needPoints' });
    expect(buildTransformTool(input({ command: 'stretch', entities: [], vector: [10, 0] }))).toEqual({ error: 'sketch.cmd.needPoints' });
    expect(buildTransformTool(input({ command: 'stretch', entities: [], points: [1], vector: null }))).toEqual({ error: 'sketch.transform.err.vector' });
    expect(buildTransformTool(input({ command: 'stretch', entities: [], points: [1], vector: [0, 0] }))).toEqual({ error: 'sketch.transform.err.zeroVector' });
  });

  it('is a transformation command with the default "keep relations"', () => {
    expect(isTransformCommand('stretch')).toBe(true);
    expect(defaultKeepRelations('stretch')).toBe(true);
  });
});
