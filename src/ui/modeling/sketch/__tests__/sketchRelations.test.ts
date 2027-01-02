// Relations of a selection (docs/ui/SKETCH_EDITOR.md, "Взаимосвязи"): which constraints the list of the
// ribbon command "Показать / удалить взаимосвязи" shows and what the command "Удалить все" removes.

import type { SketchData } from '../../../../wasm/bendcore_modeling_api.mjs';
import {
  addConstraint,
  addGeometry,
  addPoint,
  constraintRefs,
  constraintsOfSelection,
  curvePoints,
  emptySketch,
  entityRef,
  pointRef,
  removeItems,
} from '../sketchModel';

/** Rectangle 40 x 20: points 0..3, lines 1 (bottom), 2 (right), 3 (top), 4 (left); constraints 1..6. */
function rectangle(): SketchData {
  const d = emptySketch();
  const p0 = addPoint(d, 0, 0, true);
  const p1 = addPoint(d, 40, 0);
  const p2 = addPoint(d, 40, 20);
  const p3 = addPoint(d, 0, 20);
  addGeometry(d, { type: 'line', start: p0, end: p1 });
  addGeometry(d, { type: 'line', start: p1, end: p2 });
  addGeometry(d, { type: 'line', start: p2, end: p3 });
  addGeometry(d, { type: 'line', start: p3, end: p0 });
  addConstraint(d, 'horizontal', p0, p1); // 1
  addConstraint(d, 'vertical', p1, p2); // 2
  addConstraint(d, 'horizontal', p2, p3); // 3
  addConstraint(d, 'vertical', p3, p0); // 4
  addConstraint(d, 'distance', p0, p1, -1, '40'); // 5: width
  addConstraint(d, 'distance', p1, p2, -1, '20'); // 6: height
  return d;
}

/** Reference answer written from the definition: all point operands are points of the curve. */
function expectedOfSide(d: SketchData, id: number): number[] {
  const own = new Set(curvePoints(d.geometry[id - 1]));
  const out: number[] = [];
  d.constraints.forEach((c, i) => {
    const refs = constraintRefs(c);
    if (refs.length > 0 && refs.every((r) => r.kind === 'point' && own.has(r.index))) out.push(i + 1);
  });
  return out;
}

describe('constraintsOfSelection', () => {
  it('one side of the rectangle: its horizontal and the width, not the constraints of the neighbours', () => {
    const d = rectangle();
    expect(constraintsOfSelection(d, [entityRef(1)])).toEqual(expectedOfSide(d, 1));
    expect(constraintsOfSelection(d, [entityRef(1)])).toEqual([1, 5]);
    expect(constraintsOfSelection(d, [entityRef(2)])).toEqual([2, 6]);
    expect(constraintsOfSelection(d, [entityRef(3)])).toEqual([3]);
    expect(constraintsOfSelection(d, [entityRef(4)])).toEqual([4]);
  });

  it('two sides: the union, in the order of the list', () => {
    const d = rectangle();
    expect(constraintsOfSelection(d, [entityRef(4), entityRef(1)])).toEqual([1, 4, 5]);
  });

  it('a point: every constraint that refers to it; nothing selected: nothing', () => {
    const d = rectangle();
    expect(constraintsOfSelection(d, [pointRef(1)])).toEqual([1, 2, 5, 6]);
    expect(constraintsOfSelection(d, [])).toEqual([]);
  });

  it('constraints with a curve operand belong to the curve; group curves own no points', () => {
    const d = rectangle();
    addConstraint(d, 'parallel', 1, 3); // 7
    addConstraint(d, 'point-on', 1, 2); // 8: point 1 on line 2
    expect(constraintsOfSelection(d, [entityRef(3)])).toEqual([3, 7]);
    expect(constraintsOfSelection(d, [entityRef(2)])).toEqual([2, 6, 8]);
    expect(constraintsOfSelection(d, [entityRef(1_000_001)])).toEqual([]);
  });

  it('"delete all" of a side removes exactly the listed constraints and renumbers the rest', () => {
    const d = rectangle();
    const listed = constraintsOfSelection(d, [entityRef(1)]);
    const { data, constraintMap } = removeItems(d, [], listed);
    expect(data.constraints.length).toBe(d.constraints.length - listed.length);
    expect(data.constraints.map((c) => c.type)).toEqual(['vertical', 'horizontal', 'vertical', 'distance']);
    expect(constraintMap.slice(1)).toEqual([0, 1, 2, 3, 0, 4]);
    expect(data.geometry.length).toBe(4);
  });
});
