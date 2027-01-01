// Tools of the free geometry of the sheet (format v10, W2-2; docs/drawing/SHEET_GEOMETRY.md): a line (two clicks), a circle (the centre and
// a point, or the centre and the typed radius), an arc (the centre, the start and the end direction) and a contour (the vertices, Enter or a
// click on the first point). A click snaps to the ends of lines, the centres of circles and arcs, the quadrants and the middles (snapPoint);
// a snap to a model edge makes the point follow the model.

import React from 'react';
import { addShapePoint, emptyOutline } from '../sheetGeometry';
import type { Outline, SnapRef } from '../sheetGeometry';
import type { Point, SheetShapeKind, SheetShapeLineType, SheetShapePoint } from '../../../wasm/bendcore_drawing_api.mjs';
import type { MessageKey } from '../../app/i18n';
import type { DrawingTool, ToolContext, ToolDef } from './toolTypes';

export const SHAPE_LINE_TYPES: SheetShapeLineType[] = ['solidThin', 'solidThick', 'dashed', 'dashDotThin', 'dashDotThick', 'dashDotDot'];

type ShapeTool = 'shapeLine' | 'shapeCircle' | 'shapeArc' | 'shapePolyline';

const KIND: Record<ShapeTool, SheetShapeKind> = { shapeLine: 'line', shapeCircle: 'circle', shapeArc: 'arc', shapePolyline: 'polyline' };
/** Clicks that complete the shape (a contour has no fixed count). */
const CLICKS: Record<ShapeTool, number> = { shapeLine: 2, shapeCircle: 2, shapeArc: 3, shapePolyline: 0 };

const num = (text: string) => Number(text.trim().replace(',', '.'));

/** The radius typed for a circle, mm of the sheet; null when the field is empty or not a positive number. */
export function typedRadius(text: string): number | null {
  if (text.trim() === '') return null;
  const r = num(text);
  return Number.isFinite(r) && r > 0 ? r : null;
}

/** Spec of addSheetShape for the clicks of a shape: the points that were snapped to the model edges of one view are bound to it. */
export function shapeSpec(
  ctx: ToolContext,
  tool: ShapeTool,
  points: Point[],
  snaps: (SnapRef | null)[],
  closed = false,
) {
  const { params, picture } = ctx;
  const view = snaps.find((s) => s)?.view;
  const point = (i: number): SheetShapePoint => {
    const s = snaps[i];
    return s && s.view === view ? { edge: s.edge, end: s.end } : { at: points[i] };
  };
  const list: SheetShapePoint[] = points.map((_, i) => point(i));
  const radius = tool === 'shapeCircle' && points.length === 1 ? typedRadius(params.shapeRadius) : null;
  if (radius !== null) {
    const s = snaps[0];
    if (s && s.view === view && s.end === 'center') {
      // The typed radius is on the sheet: the offset is in mm of the model in the plane of the view.
      const factor = picture?.views.find((v) => v.id === view)?.factor ?? 1;
      list.push({ edge: s.edge, end: 'center', offset: [radius / factor, 0] });
    } else {
      list.push({ at: [points[0][0] + radius, points[0][1]] });
    }
  }
  const spec: {
    kind: SheetShapeKind;
    points: SheetShapePoint[];
    lineType: SheetShapeLineType;
    view?: string;
    closed?: boolean;
    layer?: string;
  } = { kind: KIND[tool], points: list, lineType: params.shapeLineType };
  if (view) spec.view = view;
  if (tool === 'shapePolyline') spec.closed = closed;
  if (params.shapeLayer.trim() !== '') spec.layer = params.shapeLayer.trim();
  return spec;
}

function create(ctx: ToolContext, tool: ShapeTool, outline: Outline, closed = false) {
  const { t, run, sheetId, setOutline } = ctx;
  const snaps = outline.snaps ?? outline.points.map(() => null);
  const spec = shapeSpec(ctx, tool, outline.points, snaps, closed);
  setOutline(emptyOutline);
  run(t(`drawing.done.${tool}` as MessageKey), (d) => d.addSheetShape(sheetId, spec));
}

function makeTool(tool: ShapeTool, icon: string): ToolDef {
  return {
    id: tool as DrawingTool,
    icon,
    usesOutline: () => true,
    finishOutline: (ctx, o) => create(ctx, tool, o),
    onEnter: (ctx) => {
      if (tool !== 'shapePolyline') return;
      if (ctx.outline.points.length < 2) {
        ctx.setMessage(ctx.t('drawing.help.shapePolyline.few'));
        return;
      }
      create(ctx, tool, ctx.outline, false);
    },
    onSheetClick: (ctx, p, _view, snap) => {
      const { outline, setOutline, params } = ctx;
      const ref = snap?.ref ?? null;
      const next = addShapePoint(outline, p, ref);
      if (tool === 'shapePolyline') {
        if (next.closed) create(ctx, tool, next, true);
        else setOutline(next);
        return;
      }
      const done = next.points.length >= CLICKS[tool] || (tool === 'shapeCircle' && next.points.length === 1 && typedRadius(params.shapeRadius) !== null);
      if (done) create(ctx, tool, next);
      else setOutline(next);
    },
    options: (ctx) => {
      const { t, params, setParams, outline, setOutline } = ctx;
      return (
        <>
          <p className="dr-muted">{t(`drawing.help.${tool}` as MessageKey)}</p>
          <label>
            {t('drawing.shape.lineType')}{' '}
            <select data-testid="shape-line-type" value={params.shapeLineType} onChange={(e) => setParams({ shapeLineType: e.target.value as SheetShapeLineType })}>
              {SHAPE_LINE_TYPES.map((k) => (
                <option key={k} value={k}>
                  {t(`drawing.shape.lineType.${k}` as MessageKey)}
                </option>
              ))}
            </select>
          </label>
          <label>
            {t('drawing.shape.layer')}{' '}
            <input data-testid="shape-layer" value={params.shapeLayer} placeholder="GEOMETRY" onChange={(e) => setParams({ shapeLayer: e.target.value })} size={10} />
          </label>
          <label>
            <input data-testid="shape-snap" type="checkbox" checked={params.shapeSnap} onChange={(e) => setParams({ shapeSnap: e.target.checked })} /> {t('drawing.shape.snap')}
          </label>
          {tool === 'shapeCircle' && (
            <label>
              {t('drawing.shape.radius')} <input data-testid="shape-radius" value={params.shapeRadius} onChange={(e) => setParams({ shapeRadius: e.target.value })} size={5} />
            </label>
          )}
          {tool === 'shapePolyline' && (
            <>
              <button data-testid="shape-create" disabled={outline.points.length < 2} onClick={() => create(ctx, tool, outline, false)}>
                {t('drawing.shape.create')}
              </button>
              <div className="dr-muted">{t('drawing.shape.points', { count: outline.points.length })}</div>
            </>
          )}
          {outline.points.length > 0 && (
            <button data-testid="shape-cancel" onClick={() => setOutline(emptyOutline)}>
              {t('drawing.shape.cancel')}
            </button>
          )}
        </>
      );
    },
  };
}

export const shapeLineTool = makeTool('shapeLine', 'shape-line');
export const shapeCircleTool = makeTool('shapeCircle', 'shape-circle');
export const shapeArcTool = makeTool('shapeArc', 'shape-arc');
export const shapePolylineTool = makeTool('shapePolyline', 'shape-polyline');
