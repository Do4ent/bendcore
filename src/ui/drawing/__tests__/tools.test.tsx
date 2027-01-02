// Registry of the drawing editor tools (src/ui/drawing/tools, docs/ui/DRAWING_UI.md, "Tools"):
// every tool of the ribbon has an entry, the entries send the kernel calls the editor used to send
// itself (dimensions, marks, views), react to the Enter key and to clicks on the sheet, and show
// their options panel.

import { breakOf, typedGap } from '../tools/viewCuts';
import { sheetToViewPoint } from '../sheetGeometry';
import React from 'react';
import { render, screen, fireEvent } from '@testing-library/react';
import { TOOLS, TOOL_ICONS } from '../tools/registry';
import { defaultToolParams } from '../tools/toolTypes';
import type { Drawing, ToolContext } from '../tools/toolTypes';
import { cutawayFor, emptyOutline, emptyPicks } from '../sheetGeometry';
import type { PickState } from '../sheetGeometry';
import { translate } from '../../app/i18n';
import type { MessageKey } from '../../app/i18n';
import type { PictureView, Point, SheetPicture } from '../../../wasm/bendcore_drawing_api.mjs';

const ALL = ['select', 'dimension', 'chain', 'baseline', 'chamfer', 'arcLength', 'circleDistance', 'ordinate', 'taper', 'slope', 'holeNotes', 'ordinateGroup', 'coordinateTable', 'holeTable', 'roughness', 'tolerance', 'datum', 'balloon', 'thread', 'section', 'localSection', 'cutaway', 'detail', 'viewBreak', 'viewCrop', 'modelItems', 'centerMark', 'centerAxis', 'centerPitch', 'centerHide', 'areaHatch', 'sectionHatch', 'freeTable', 'shapeLine', 'shapeCircle', 'shapeArc', 'shapePolyline'];

interface Call {
  method: string;
  args: unknown[];
}

function context(over: Partial<ToolContext> = {}) {
  const calls: Call[] = [];
  const labels: string[] = [];
  const messages: string[] = [];
  const drawing = new Proxy(
    {},
    {
      get: (_t, method: string) => (...args: unknown[]) => {
        calls.push({ method, args });
        return Promise.resolve({});
      },
    },
  ) as unknown as Drawing;
  const ctx: ToolContext = {
    t: (key: MessageKey, params) => translate('en', key, params),
    sheetId: 'S1',
    picture: null,
    params: defaultToolParams('A'),
    setParams: () => undefined,
    pickState: emptyPicks,
    outline: emptyOutline,
    setOutline: () => undefined,
    setMessage: (m) => messages.push(m),
    run: (label, action) => {
      labels.push(label);
      void action(drawing);
      return Promise.resolve(true);
    },
    ...over,
  };
  return { ctx, calls, labels, messages };
}

const picked = (n: number): PickState => ({
  picks: Array.from({ length: n }, (_, i) => ({ view: 'V1', index: i + 3, type: 'line' as const })),
  ready: true,
  message: null,
});

const view = {
  id: 'V1',
  anchor: [100, 100],
  factor: 1,
  frame: { toward: [0, -1, 0], right: [1, 0, 0], up: [0, 0, 1] },
  bounds: { minX: 0, minY: 0, maxX: 200, maxY: 200 },
} as unknown as PictureView;

describe('tool registry', () => {
  test('one entry per tool of the ribbon, the id is the key, the icon is listed', () => {
    expect(Object.keys(TOOLS).sort()).toEqual([...ALL].sort());
    for (const id of ALL) {
      expect(TOOLS[id as keyof typeof TOOLS].id).toBe(id);
      expect(TOOL_ICONS[id as keyof typeof TOOL_ICONS]).toBe(TOOLS[id as keyof typeof TOOLS].icon);
      expect(TOOLS[id as keyof typeof TOOLS].icon.length).toBeGreaterThan(0);
    }
  });

  test('every tool shows its options panel', () => {
    for (const id of ALL) {
      const { ctx } = context();
      const { container, unmount } = render(<div>{TOOLS[id as keyof typeof TOOLS].options(ctx)}</div>);
      expect(container.textContent).not.toBe('');
      unmount();
    }
  });
});

describe('tools of the picked edges', () => {
  test('dimension: picks go to addDimension with the offset; Enter needs a complete input', () => {
    const circle: PickState = { picks: [{ view: 'V1', index: 3, type: 'circle' }], ready: false, message: null };
    const { ctx, calls, labels } = context({ pickState: circle });
    TOOLS.dimension.onEnter?.(ctx); // a circle dimensions itself
    expect(calls.map((c) => c.method)).toEqual(['addDimension']);
    expect(labels).toHaveLength(1);
    const empty = context({ pickState: picked(1) }); // a straight edge needs a second pick
    TOOLS.dimension.onEnter?.(empty.ctx);
    expect(empty.calls).toEqual([]);
    const two = context();
    TOOLS.dimension.createFromPicks?.(two.ctx, picked(2));
    expect(two.calls[0]).toEqual({ method: 'addDimension', args: ['S1', 'V1', [3, 4], { offset: 10 }] });
  });

  test('level-2 dimensions: the kind and its options go to addDimension; the picks needed differ', () => {
    const cases = [
      ['chamfer', 2, { kind: 'chamfer', offset: 10 }],
      ['arcLength', 1, { kind: 'arcLength', offset: 10 }],
      ['circleDistance', 2, { kind: 'circleDistance', offset: 10, mode: 'nearest' }],
      ['ordinate', 2, { kind: 'ordinate', offset: 10, ordinateY: true }],
      ['taper', 1, { kind: 'taper', offset: 10 }],
      ['slope', 2, { kind: 'slope', offset: 10 }],
    ] as const;
    for (const [id, n, options] of cases) {
      const params = { ...defaultToolParams('A'), circleMode: 'nearest' as const, ordinateAxis: 'y' as const };
      const { ctx, calls } = context({ params });
      TOOLS[id].createFromPicks?.(ctx, picked(n));
      expect(calls[0]).toEqual({ method: 'addDimension', args: ['S1', 'V1', Array.from({ length: n }, (_, i) => i + 3), options] });
      // Enter sends only a complete input.
      const partial = context({ pickState: picked(n - 1 || 0) });
      TOOLS[id].onEnter?.(partial.ctx);
      expect(partial.calls).toEqual([]);
    }
  });

  test('ranged tools: hole note by the entry face, hole table by face and base, coordinate table, ordinate group', () => {
    const holeNotes = context();
    TOOLS.holeNotes.createFromPicks?.(holeNotes.ctx, picked(1));
    expect(holeNotes.calls[0]).toEqual({ method: 'addHoleNotes', args: ['S1', 'V1', { faceEdge: 3 }] });
    // Hole table: the first pick is the face, the second the base; one pick is the face only.
    const both = context();
    TOOLS.holeTable.createFromPicks?.(both.ctx, picked(2));
    expect(both.calls[0]).toEqual({ method: 'addHoleTable', args: ['S1', 'V1', { faceEdge: 3, originEdge: 4 }] });
    const face = context();
    TOOLS.holeTable.createFromPicks?.(face.ctx, picked(1));
    expect(face.calls[0].args[2]).toEqual({ faceEdge: 3 });
    const none = context({ pickState: picked(0) });
    TOOLS.holeTable.onEnter?.(none.ctx);
    expect(none.calls).toEqual([]);
    const table = context();
    TOOLS.coordinateTable.createFromPicks?.(table.ctx, picked(4));
    expect(table.calls[0]).toEqual({ method: 'addCoordinateTable', args: ['S1', 'V1', [3, 4, 5, 6], {}] });
    const one = context({ pickState: picked(1) });
    TOOLS.coordinateTable.onEnter?.(one.ctx); // the origin alone is not a table
    expect(one.calls).toEqual([]);
    const params = { ...defaultToolParams('A'), ordinateAxis: 'y' as const };
    const ord = context({ params });
    TOOLS.ordinateGroup.createFromPicks?.(ord.ctx, picked(3));
    expect(ord.calls[0]).toEqual({ method: 'addDimensionGroup', args: ['S1', 'V1', [3, 4, 5], { mode: 'ordinate', axis: 'y', offset: 10 }] });
  });

  test('model items: a click on a view puts the items on that view with the typed offset, a click beside the views only helps', () => {
    const params = { ...defaultToolParams('A'), dimOffset: '12' };
    const click = context({ params });
    TOOLS.modelItems.onSheetClick?.(click.ctx, { x: 120, y: 120 }, view);
    expect(click.calls[0]).toEqual({ method: 'transferModelItems', args: ['S1', { views: ['V1'], offset: 12 }] });
    expect(click.labels[0]).toBe('Model dimensions put on view V1');
    const beside = context();
    TOOLS.modelItems.onSheetClick?.(beside.ctx, { x: 1, y: 1 }, null);
    expect(beside.calls).toEqual([]);
    expect(beside.messages[0]).toContain('Click a view');
    // The options panel: the help and the offset.
    render(<div>{TOOLS.modelItems.options(context().ctx)}</div>);
    expect(screen.getByTestId('model-items-offset')).toBeTruthy();
    expect(TOOL_ICONS.modelItems).toBe('model-items');
  });

  test('the half dimension and the notation of the dimension tool go to the options only when set', () => {
    const params = { ...defaultToolParams('A'), dimHalf: true, dimNotation: 'sphere' as const };
    const { ctx, calls } = context({ params });
    TOOLS.dimension.createFromPicks?.(ctx, picked(2));
    expect(calls[0].args[3]).toEqual({ offset: 10, half: true, notation: 'sphere' });
  });

  test('chain and baseline: addDimensionGroup with the mode and the spacing', () => {
    for (const mode of ['chain', 'baseline'] as const) {
      const { ctx, calls } = context();
      TOOLS[mode].createFromPicks?.(ctx, picked(3));
      expect(calls[0]).toEqual({ method: 'addDimensionGroup', args: ['S1', 'V1', [3, 4, 5], { mode, offset: 10, spacing: 7 }] });
    }
  });

  test('the baseline button waits for the spacing of at least 7 mm', () => {
    const params = { ...defaultToolParams('A'), groupSpacing: '5' };
    const { ctx } = context({ params, pickState: picked(3) });
    render(<div>{TOOLS.baseline.options(ctx)}</div>);
    expect((screen.getByTestId('group-create') as HTMLButtonElement).disabled).toBe(true);
  });

  test('roughness, tolerance and datum send the first pick with the typed options', () => {
    const r = context();
    TOOLS.roughness.createFromPicks?.(r.ctx, picked(1));
    expect(r.calls[0]).toEqual({ method: 'addRoughness', args: ['S1', 'V1', 3, { method: 'materialRemoval', parameter: 'Ra', value: '3,2' }] });
    const tol = context({ params: { ...defaultToolParams('A'), tol: { characteristic: 'parallelism', tolerance: '0,02', datums: 'A, B;C' } } });
    TOOLS.tolerance.createFromPicks?.(tol.ctx, picked(1));
    expect(tol.calls[0]).toEqual({
      method: 'addTolerance',
      args: ['S1', 'V1', 3, { characteristic: 'parallelism', tolerance: '0,02', datums: ['A', 'B', 'C'] }],
    });
    const d = context({ params: { ...defaultToolParams('A'), datumLetter: 'B' } });
    TOOLS.datum.createFromPicks?.(d.ctx, picked(1));
    expect(d.calls[0]).toEqual({ method: 'addDatum', args: ['S1', 'V1', 3, 'B'] });
  });

  test('the options of a tool are changed through setParams', () => {
    const patches: unknown[] = [];
    const { ctx } = context({ setParams: (p) => patches.push(p) });
    render(<div>{TOOLS.dimension.options(ctx)}</div>);
    fireEvent.change(screen.getByDisplayValue('10'), { target: { value: '12' } });
    expect(patches).toEqual([{ dimOffset: '12' }]);
  });
});

describe('tools of the sheet clicks', () => {
  test('detail: a click on a view makes the detail view, a click outside only says so', () => {
    const { ctx, calls, messages } = context();
    TOOLS.detail.onSheetClick?.(ctx, [110, 120], null);
    expect(calls).toEqual([]);
    expect(messages).toHaveLength(1);
    TOOLS.detail.onSheetClick?.(ctx, [110, 120], view);
    expect(calls[0].method).toBe('addView');
    expect(calls[0].args[1]).toMatchObject({ kind: 'detail', parent: 'V1', detailRadius: 10 });
  });

  test('thread: the note carries the tolerance field and the leader flag', () => {
    const { ctx, calls } = context({ params: { ...defaultToolParams('A'), threadTol: ' 6g ', threadLeader: true } });
    TOOLS.thread.onSheetClick?.(ctx, [5, 6], view);
    expect(calls[0]).toEqual({ method: 'addThreadNote', args: ['S1', 'V1', { at: [5, 6], toleranceField: '6g', leader: true }] });
  });

  test('balloon: without a picked leader edge the help is shown', () => {
    const { ctx, calls, messages } = context();
    TOOLS.balloon.onSheetClick?.(ctx, [5, 6], view);
    expect(calls).toEqual([]);
    expect(messages).toEqual([translate('en', 'drawing.help.balloon')]);
  });

  test('section: simple mode sends a section at the click, stepped mode collects the points', () => {
    const simple = context();
    TOOLS.section.onSheetClick?.(simple.ctx, [110, 120], view);
    expect(simple.calls[0].method).toBe('addView');
    expect(simple.calls[0].args[1]).toMatchObject({ kind: 'section', parent: 'V1', markView: 'V1', side: 'leftOf', ribsUnhatched: true });
    const outlines: unknown[] = [];
    const stepped = context({ params: { ...defaultToolParams('A'), sectionMode: 'stepped' }, setOutline: (o) => outlines.push(o) });
    TOOLS.section.onSheetClick?.(stepped.ctx, [110, 120], view);
    expect(stepped.calls).toEqual([]);
    expect(outlines).toEqual([{ points: [[110, 120]], closed: false }]);
    expect(TOOLS.section.usesOutline?.(stepped.ctx.params)).toBe(true);
    expect(TOOLS.section.usesOutline?.(simple.ctx.params)).toBe(false);
    expect(TOOLS.localSection.usesOutline?.(simple.ctx.params)).toBe(true);
  });

  test('section: the broken mode collects the points and creates a section by a path, the angled mode on the second click', () => {
    const picture = { views: [view] } as unknown as SheetPicture;
    const broken = context({ picture, params: { ...defaultToolParams('A'), sectionMode: 'broken', sectionFlip: true }, outline: { points: [[110, 120], [112, 130]], closed: false } });
    TOOLS.section.onEnter?.(broken.ctx);
    expect(broken.calls).toEqual([]);
    expect(broken.messages).toEqual([translate('en', 'drawing.sectionBrokenHint')]);
    const done = context({ picture, params: { ...defaultToolParams('A'), sectionMode: 'broken', sectionFlip: true }, outline: { points: [[110, 120], [112, 130], [115, 121]], closed: false } });
    TOOLS.section.onEnter?.(done.ctx);
    expect(done.calls[0].method).toBe('addView');
    const spec = done.calls[0].args[1] as { sectionPath: number[][]; sectionFlip?: boolean; side?: string };
    expect(spec).toMatchObject({ kind: 'section', parent: 'V1', markView: 'V1', sectionFlip: true });
    expect(spec.sectionPath).toHaveLength(3);
    expect(spec.side).toBeUndefined();
    const outlines: unknown[] = [];
    const first = context({ picture, params: { ...defaultToolParams('A'), sectionMode: 'angled' }, setOutline: (o) => outlines.push(o) });
    TOOLS.section.onSheetClick?.(first.ctx, [110, 120], view);
    expect(first.calls).toEqual([]);
    expect(outlines).toEqual([{ points: [[110, 120]], closed: false }]);
    const second = context({ picture, params: { ...defaultToolParams('A'), sectionMode: 'angled' }, outline: { points: [[110, 120]], closed: false } });
    TOOLS.section.onSheetClick?.(second.ctx, [118, 128], view);
    expect(second.calls[0].method).toBe('addView');
    expect((second.calls[0].args[1] as { sectionPath: number[][] }).sectionPath).toHaveLength(2);
    expect(TOOLS.section.usesOutline?.(second.ctx.params)).toBe(true);
  });

  test('section: the figure of the tool - extracted, overlaid and turned cross-sections (A1d)', () => {
    const run = (params: Record<string, unknown>) => {
      const c = context({ params: { ...defaultToolParams('A'), ...params } });
      TOOLS.section.onSheetClick?.(c.ctx, [110, 120], view);
      expect(c.calls[0].method).toBe('addView');
      return c.calls[0].args[1] as Record<string, unknown>;
    };
    const cut = run({});
    expect(cut.sectionKind).toBeUndefined();
    expect(cut.sectionOverlay).toBeUndefined();
    expect(cut.sectionRotation).toBeUndefined();
    const slice = run({ sectionFigure: 'slice' });
    expect(slice).toMatchObject({ kind: 'section', sectionKind: 'slice', side: 'leftOf' });
    expect(slice.sectionOverlay).toBeUndefined();
    const overlay = run({ sectionFigure: 'overlay' });
    expect(overlay).toMatchObject({ sectionKind: 'slice', sectionOverlay: true });
    expect(overlay.side).toBeUndefined();
    expect(overlay.toward).toBeDefined();
    const turned = run({ sectionFigure: 'slice', sectionAngle: '90' });
    expect(turned).toMatchObject({ sectionKind: 'slice', sectionRotation: 90 });
    expect(turned.side).toBeUndefined();
    expect(turned.toward).toBeDefined();
    // A comma as the decimal sign; an empty or zero angle turns nothing; a cut takes no angle.
    expect(run({ sectionFigure: 'overlay', sectionAngle: '22,5' }).sectionRotation).toBe(22.5);
    expect(run({ sectionFigure: 'slice', sectionAngle: '0' }).sectionRotation).toBeUndefined();
    expect(run({ sectionFigure: 'slice', sectionAngle: 'x' }).sectionRotation).toBeUndefined();
    expect(run({ sectionFigure: 'cut', sectionAngle: '45' }).sectionRotation).toBeUndefined();
    // The stepped mode takes the figure too.
    const picture = { views: [view] } as unknown as SheetPicture;
    const stepped = context({ picture, params: { ...defaultToolParams('A'), sectionMode: 'stepped', sectionFigure: 'slice' }, outline: { points: [[110, 120], [112, 130]], closed: false } });
    TOOLS.section.onEnter?.(stepped.ctx);
    expect(stepped.calls[0].args[1]).toMatchObject({ sectionKind: 'slice' });
    expect(stepped.messages).toEqual([]);
  });

  test('local section: fewer than three points are refused with the help text', () => {
    const picture = { views: [view] } as unknown as SheetPicture;
    const { ctx, calls, messages } = context({ picture, outline: { points: [[110, 120]], closed: false } });
    TOOLS.localSection.onEnter?.(ctx);
    expect(calls).toEqual([]);
    expect(messages).toEqual([translate('en', 'drawing.help.localSection')]);
  });

  test('local section: the line of the boundary goes to the kernel', () => {
    const picture = { views: [view] } as unknown as SheetPicture;
    const pts: Point[] = [[110, 120], [150, 120], [150, 160]];
    const plain = context({ picture, outline: { points: pts, closed: false } });
    TOOLS.localSection.onEnter?.(plain.ctx);
    expect(plain.calls[0].args[2]).toMatchObject({ breakStyle: 'wavy' });
    const zig = context({ picture, params: { ...defaultToolParams('A'), localBreak: 'zigzag' }, outline: { points: pts, closed: false } });
    TOOLS.localSection.onEnter?.(zig.ctx);
    expect(zig.calls[0].args[2]).toMatchObject({ breakStyle: 'zigzag' });
  });

  test('cutaway: the directions face the viewer, a direction in the plane of the view takes the side from the flag', () => {
    // Isometric view from (1, -1, 1): the edge along Z takes +X and -Y, along X takes -Y and +Z, along Y takes +X and +Z (cyclic order of the axes).
    const iso = { ...view, kind: 'axonometric', frame: { toward: [0.57735, -0.57735, 0.57735], right: [0.7071, 0.7071, 0], up: [-0.40825, 0.40825, 0.8165] } } as unknown as PictureView;
    const z = cutawayFor(iso, 'z', false, [1, 2, 3]);
    expect(z).toEqual({ point: [1, 2, 3], a: [1, 0, 0], b: [0, -1, 0] });
    expect(cutawayFor(iso, 'x', false, [0, 0, 0])).toMatchObject({ a: [0, -1, 0], b: [0, 0, 1] });
    expect(cutawayFor(iso, 'y', true, [0, 0, 0])).toMatchObject({ a: [0, 0, 1], b: [1, 0, 0] });
    // The front view looks along +Y (toward = -Y): the edge along Z takes -Y and the X side from the flag; along Y both faces are edge on.
    expect(cutawayFor(view, 'z', false, [0, 0, 0])).toMatchObject({ a: [1, 0, 0], b: [0, -1, 0] });
    expect(cutawayFor(view, 'z', true, [0, 0, 0])).toMatchObject({ a: [-1, 0, 0], b: [0, -1, 0] });
    expect(cutawayFor(view, 'y', false, [0, 0, 0])).toBeNull();
  });

  test('cutaway: a click on a view sets the wedge, a click elsewhere or on a section view says why it cannot', () => {
    const iso = { ...view, kind: 'axonometric', frame: { toward: [0.57735, -0.57735, 0.57735], right: [0.7071, 0.7071, 0], up: [-0.40825, 0.40825, 0.8165] } } as unknown as PictureView;
    const ok = context();
    TOOLS.cutaway.onSheetClick?.(ok.ctx, [100, 100], iso);
    expect(ok.calls[0].method).toBe('setView');
    expect(ok.calls[0].args).toEqual(['S1', 'V1', { cutaway: { point: [0, 0, 0], a: [1, 0, 0], b: [0, -1, 0] } }]);
    const none = context();
    TOOLS.cutaway.onSheetClick?.(none.ctx, [100, 100], null);
    expect(none.calls).toEqual([]);
    expect(none.messages).toEqual([translate('en', 'drawing.pick.clickView')]);
    const onSection = context();
    TOOLS.cutaway.onSheetClick?.(onSection.ctx, [100, 100], { ...iso, kind: 'section' } as PictureView);
    expect(onSection.messages).toEqual([translate('en', 'drawing.cutaway.notView')]);
    const along = context({ params: { ...defaultToolParams('A'), cutawayAxis: 'y' } });
    TOOLS.cutaway.onSheetClick?.(along.ctx, [100, 100], { ...view, kind: 'base' } as PictureView);
    expect(along.messages).toEqual([translate('en', 'drawing.cutaway.alongView')]);
  });
});

describe('manual centre lines and area hatching (format v8)', () => {
  test('centre mark and axis: the picks and the typed radius go to addCenterItem', () => {
    const params = { ...defaultToolParams('A'), centerRadius: '6,5' };
    const mark = context({ params });
    TOOLS.centerMark.createFromPicks?.(mark.ctx, picked(1));
    expect(mark.calls[0]).toEqual({ method: 'addCenterItem', args: ['S1', 'V1', { kind: 'mark', picks: [3], radius: 6.5 }] });
    const edges = context();
    TOOLS.centerAxis.createFromPicks?.(edges.ctx, picked(2));
    expect(edges.calls[0]).toEqual({ method: 'addCenterItem', args: ['S1', 'V1', { kind: 'axisEdges', picks: [3, 4] }] });
    const pts = context({ params: { ...defaultToolParams('A'), centerAxisMode: 'points' } });
    TOOLS.centerAxis.createFromPicks?.(pts.ctx, picked(2));
    expect(pts.calls[0].args[2]).toEqual({ kind: 'axisPoints', picks: [3, 4] });
  });

  test('free axis: the first click only collects the point, the second makes the axis', () => {
    const outlines: unknown[] = [];
    const params = { ...defaultToolParams('A'), centerAxisMode: 'free' as const };
    const picture = { views: [view] } as unknown as SheetPicture;
    const first = context({ params, picture, setOutline: (o) => outlines.push(o) });
    TOOLS.centerAxis.onSheetClick?.(first.ctx, [10, 20], view);
    expect(first.calls).toEqual([]);
    expect(outlines).toEqual([{ points: [[10, 20]], closed: false }]);
    const second = context({ params, picture, outline: { points: [[10, 20]], closed: false } });
    TOOLS.centerAxis.onSheetClick?.(second.ctx, [30, 20], view);
    expect(second.calls[0]).toEqual({ method: 'addCenterItem', args: ['S1', 'V1', { kind: 'free', points: [[10, 20], [30, 20]] }] });
  });

  test('centre circle: three picks of one view; fewer are not sent on Enter', () => {
    const ok = context();
    TOOLS.centerPitch.createFromPicks?.(ok.ctx, picked(3));
    expect(ok.calls[0]).toEqual({ method: 'addCenterItem', args: ['S1', 'V1', { kind: 'pitchCircle', picks: [3, 4, 5] }] });
    const few = context({ pickState: picked(2) });
    TOOLS.centerPitch.onEnter?.(few.ctx);
    expect(few.calls).toEqual([]);
  });

  test('hide: a click on the view hides the nearest automatic line; the restore button brings them back', () => {
    const { ctx, calls, messages } = context();
    TOOLS.centerHide.onSheetClick?.(ctx, [5, 6], null);
    expect(calls).toEqual([]);
    expect(messages).toHaveLength(1);
    TOOLS.centerHide.onSheetClick?.(ctx, [5, 6], view);
    expect(calls[0]).toEqual({ method: 'hideCenter', args: ['S1', 'V1', { at: [5, 6] }] });
    render(<div>{TOOLS.centerHide.options(ctx)}</div>);
    fireEvent.click(screen.getByTestId('center-restore'));
    expect(calls[1]).toEqual({ method: 'showCenters', args: ['S1'] });
  });

  test('area hatching: a click makes the seed hatching with the typed angle, pitch and material; contours need three points', () => {
    const params = { ...defaultToolParams('A'), hatchAngle: '30', hatchSpacing: '2,5', hatchMaterial: 'wood' as const };
    const seed = context({ params });
    TOOLS.areaHatch.onSheetClick?.(seed.ctx, [50, 60], view);
    expect(seed.calls[0]).toEqual({ method: 'addAreaHatch', args: ['S1', 'V1', { at: [50, 60], angle: 30, spacing: 2.5, material: 'wood' }] });
    const picture = { views: [view] } as unknown as SheetPicture;
    const contour = { ...defaultToolParams('A'), hatchMode: 'contour' as const };
    const few = context({ params: contour, picture, outline: { points: [[1, 1], [2, 2]], closed: false } });
    TOOLS.areaHatch.onEnter?.(few.ctx);
    expect(few.calls).toEqual([]);
    const ok = context({ params: contour, picture, outline: { points: [[10, 10], [60, 10], [60, 40]], closed: false } });
    TOOLS.areaHatch.onEnter?.(ok.ctx);
    expect(ok.calls[0].method).toBe('addAreaHatch');
    expect(ok.calls[0].args[2]).toMatchObject({ loop: [[10, 10], [60, 10], [60, 40]], angle: 45 });
  });

  test('section hatching: a click in a section figure sends the seed with the typed values; the whole view and the off flag; other views are refused', () => {
    const section = { ...view, kind: 'section' } as unknown as PictureView;
    const params = { ...defaultToolParams('A'), sectionHatchAngle: '30', sectionHatchSpacing: '4', sectionHatchShift: '1,5', sectionHatchMaterial: 'stone' as const };
    const seed = context({ params });
    TOOLS.sectionHatch.onSheetClick?.(seed.ctx, [50, 60], section);
    expect(seed.calls[0]).toEqual({
      method: 'addSectionHatch',
      args: ['S1', 'V1', { target: 'seed', at: [50, 60], angle: 30, spacing: 4, shift: 1.5, material: 'stone' }],
    });
    const whole = context({ params: { ...defaultToolParams('A'), sectionHatchTarget: 'view' as const, sectionHatchOff: true } });
    TOOLS.sectionHatch.onSheetClick?.(whole.ctx, [1, 2], section);
    expect(whole.calls[0]).toEqual({ method: 'addSectionHatch', args: ['S1', 'V1', { target: 'view', hatched: false }] });
    const other = context({});
    TOOLS.sectionHatch.onSheetClick?.(other.ctx, [1, 2], { ...view, kind: 'base' } as unknown as PictureView);
    expect(other.calls).toEqual([]);
    expect(other.messages).toHaveLength(1);
    TOOLS.sectionHatch.onSheetClick?.(other.ctx, [1, 2], null);
    expect(other.messages).toHaveLength(2);
    // W2-4: a base view with a figure of a section (half section, local section, cutaway) takes the hatching too.
    const half = context({});
    TOOLS.sectionHatch.onSheetClick?.(half.ctx, [1, 2], { ...view, kind: 'base', sectionFigure: true } as unknown as PictureView);
    expect(half.calls).toHaveLength(1);
    render(<div>{TOOLS.sectionHatch.options(seed.ctx)}</div>);
    expect(screen.getByTestId('section-hatch-material')).toBeTruthy();
  });

  describe('free geometry of the sheet (W2-2)', () => {
    const click = (tool: 'shapeLine' | 'shapeCircle' | 'shapeArc' | 'shapePolyline', points: Point[], over: Partial<ToolContext> = {}) => {
      // The state of the editor is mimicked: every click adds a point to the outline held by the test.
      let outline = emptyOutline;
      const h = context({ ...over });
      h.ctx.setOutline = (o) => {
        outline = o;
      };
      for (const p of points) {
        h.ctx.outline = outline;
        TOOLS[tool].onSheetClick?.(h.ctx, p, null, null);
      }
      return h;
    };
    test('a line takes two clicks and sends the points with the chosen line type and layer', () => {
      const params = { ...defaultToolParams('A'), shapeLineType: 'dashed' as const, shapeLayer: 'AXES' };
      const h = click('shapeLine', [[20, 30], [80, 70]], { params });
      expect(h.calls).toHaveLength(1);
      expect(h.calls[0]).toEqual({
        method: 'addSheetShape',
        args: ['S1', { kind: 'line', points: [{ at: [20, 30] }, { at: [80, 70] }], lineType: 'dashed', layer: 'AXES' }],
      });
    });
    test('one click makes no call', () => {
      expect(click('shapeLine', [[1, 1]]).calls).toEqual([]);
    });
    test('a circle: the centre and a point, or the centre and the typed radius', () => {
      const two = click('shapeCircle', [[50, 50], [60, 50]]);
      expect(two.calls[0].args[1]).toMatchObject({ kind: 'circle', points: [{ at: [50, 50] }, { at: [60, 50] }] });
      const typed = click('shapeCircle', [[50, 50]], { params: { ...defaultToolParams('A'), shapeRadius: '7,5' } });
      expect(typed.calls[0].args[1]).toMatchObject({ kind: 'circle', points: [{ at: [50, 50] }, { at: [57.5, 50] }] });
    });
    test('an arc takes three clicks', () => {
      const none = click('shapeArc', [[0, 0], [10, 0]]);
      expect(none.calls).toEqual([]);
      const h = click('shapeArc', [[0, 0], [10, 0], [0, 10]]);
      expect(h.calls[0].args[1]).toMatchObject({ kind: 'arc', points: [{ at: [0, 0] }, { at: [10, 0] }, { at: [0, 10] }] });
    });
    test('a contour is finished by Enter (two points at least) or by a click on the first point', () => {
      const few = context({ outline: { points: [[1, 1]], closed: false } });
      TOOLS.shapePolyline.onEnter?.(few.ctx);
      expect(few.calls).toEqual([]);
      expect(few.messages).toHaveLength(1);
      const ok = context({ outline: { points: [[0, 0], [10, 0], [10, 10]], snaps: [null, null, null], closed: false } });
      TOOLS.shapePolyline.onEnter?.(ok.ctx);
      expect(ok.calls[0].args[1]).toMatchObject({ kind: 'polyline', closed: false, points: [{ at: [0, 0] }, { at: [10, 0] }, { at: [10, 10] }] });
      const closed = click('shapePolyline', [[0, 0], [10, 0], [10, 10], [0.5, 0.5]]);
      expect(closed.calls[0].args[1]).toMatchObject({ kind: 'polyline', closed: true });
      expect((closed.calls[0].args[1] as { points: unknown[] }).points).toHaveLength(3);
    });
    test('snaps to model edges of a view make bound points', () => {
      const snap = { view: 'V1', edge: 4, end: 'center' as const };
      const picture = { views: [{ id: 'V1', factor: 2 }] } as unknown as SheetPicture;
      const h = context({ picture, params: { ...defaultToolParams('A'), shapeRadius: '5' } });
      TOOLS.shapeCircle.onSheetClick?.(h.ctx, [10, 10], null, { point: [10, 10], kind: 'center', ref: snap });
      // First click with a typed radius: the model offset is the sheet radius divided by the scale.
      expect(h.calls[0].args[1]).toMatchObject({ kind: 'circle', view: 'V1', points: [{ edge: 4, end: 'center' }, { edge: 4, end: 'center', offset: [2.5, 0] }] });
    });
    test('options show the line type, the layer and the snap; the contour has its button', () => {
      const h = context({});
      render(<div>{TOOLS.shapePolyline.options(h.ctx)}</div>);
      expect(screen.getByTestId('shape-line-type')).toBeTruthy();
      expect(screen.getByTestId('shape-layer')).toBeTruthy();
      expect(screen.getByTestId('shape-snap')).toBeTruthy();
      expect(screen.getByTestId('shape-create')).toBeTruthy();
    });
  });
});

describe('free table tool (W2-6)', () => {
  test('a table from CSV goes to the kernel with the text, an empty grid with its size', () => {
    const csv = context({ params: { ...defaultToolParams('A'), tableCsv: 'a;b\n1;2\n', tableCaption: 'Fasteners', tableOverflow: 'sheets' as const } });
    render(<div>{TOOLS.freeTable.options(csv.ctx)}</div>);
    fireEvent.click(screen.getByTestId('table-create'));
    expect(csv.calls[0]).toEqual({ method: 'addFreeTable', args: ['S1', { caption: 'Fasteners', csv: 'a;b\n1;2\n', headerRows: 1, overflow: 'sheets' }] });
  });

  test('a click of the sheet makes a table at a point only for placement "at"; a bad size is a message', () => {
    const at = context({ params: { ...defaultToolParams('A'), tablePlacement: 'at' as const, tableRows: '2', tableCols: '1' } });
    TOOLS.freeTable.onSheetClick?.(at.ctx, [30, 200], null);
    expect(at.calls[0].args[1]).toEqual({ cells: [[''], ['']], headerRows: 1, placement: 'at', at: [30, 200] });
    const corner = context();
    TOOLS.freeTable.onSheetClick?.(corner.ctx, [30, 200], null);
    expect(corner.calls).toHaveLength(0);
    const bad = context({ params: { ...defaultToolParams('A'), tablePlacement: 'at' as const, tableRows: '0' } });
    TOOLS.freeTable.onSheetClick?.(bad.ctx, [1, 1], null);
    expect(bad.calls).toHaveLength(0);
    expect(bad.messages).toHaveLength(1);
  });
});

describe('break and crop of a view', () => {
  // A view with the origin at (100, 100), factor 1, a break 30..70 with the gap 5: the sheet point 45 mm right of the origin is x = 80.
  const broken = { ...(view as unknown as PictureView), breaks: [{ axis: 'x' as const, from: 30, to: 70, gap: 5 }] };
  const picture = { views: [{ ...view, id: 'V1', bounds: { minX: 100, minY: 90, maxX: 200, maxY: 110 } }] } as unknown as SheetPicture;

  test('sheet points are mapped back through the breaks', () => {
    expect(sheetToViewPoint(broken, [145, 100])[0]).toBeCloseTo(80, 9);
    expect(sheetToViewPoint(broken, [120, 100])[0]).toBeCloseTo(20, 9);
    expect(sheetToViewPoint(broken, [132.5, 100])[0]).toBeCloseTo(50, 9);
  });

  test('two clicks: the axis is the longer distance, the second click calls setView with the breaks', () => {
    expect(breakOf([70, 3], [30, 0], 'zigzag', 4)).toEqual({ axis: 'x', from: 30, to: 70, style: 'zigzag', gap: 4 });
    expect(breakOf([1, 2], [3, 40], 'wavy', null)).toEqual({ axis: 'y', from: 2, to: 40, style: 'wavy' });
    expect(typedGap('')).toBeNull();
    expect(typedGap('2,5')).toBe(2.5);
    const outline = { points: [[110, 100] as [number, number]], closed: false };
    const { ctx, calls } = context({ picture, outline, viewBreaks: () => [] });
    TOOLS.viewBreak.onSheetClick?.(ctx, [150, 100], picture.views[0]);
    expect(calls).toEqual([{ method: 'setView', args: ['S1', 'V1', { breaks: [{ axis: 'x', from: 10, to: 50, style: 'wavy' }] }] }]);
  });

  test('crop: Enter sends the sheet points of the contour, fewer than three are not sent', () => {
    const points: [number, number][] = [[110, 95], [150, 95], [150, 105]];
    const { ctx, calls } = context({ picture, outline: { points, closed: false } });
    TOOLS.viewCrop.onEnter?.(ctx);
    expect(calls).toEqual([{ method: 'setView', args: ['S1', 'V1', { cropSheet: points }] }]);
    const short = context({ picture, outline: { points: points.slice(0, 2), closed: false } });
    TOOLS.viewCrop.onEnter?.(short.ctx);
    expect(short.calls).toEqual([]);
  });
});
