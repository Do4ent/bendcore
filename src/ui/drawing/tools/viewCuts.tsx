// Tools "Break a view" and "Crop a view" (W2-3, format v12; docs/drawing/VIEWS.md). A break: two clicks on a view give the two break
// lines; their direction is the longer of the horizontal and the vertical distance between the clicks. A crop: the vertices of a
// closed contour, closed by a click on the first one, by Enter or by the button; the kernel turns the sheet points into view points.

import React from 'react';
import { addOutlinePoint, emptyOutline, sheetToViewPoint, viewAt } from '../sheetGeometry';
import type { Point, ViewBreakSpec } from '../../../wasm/bendcore_drawing_api.mjs';
import type { MessageKey } from '../../app/i18n';
import type { ToolContext, ToolDef } from './toolTypes';

const round = (v: number) => Math.round(v * 1000) / 1000;

/** The gap typed in the field, mm of the sheet; null for an empty field (the default of the kernel). */
export function typedGap(text: string): number | null {
  if (text.trim() === '') return null;
  const g = Number(text.trim().replace(',', '.'));
  return Number.isFinite(g) && g > 0 ? g : null;
}

/** The break made by two points of the view (view coordinates, mm of the model). */
export function breakOf(a: Point, b: Point, style: ViewBreakSpec['style'], gap: number | null): ViewBreakSpec {
  const axis = Math.abs(b[0] - a[0]) >= Math.abs(b[1] - a[1]) ? 'x' : 'y';
  const i = axis === 'x' ? 0 : 1;
  const spec: ViewBreakSpec = { axis, from: round(Math.min(a[i], b[i])), to: round(Math.max(a[i], b[i])), style };
  if (gap !== null) spec.gap = gap;
  return spec;
}

export const viewBreakTool: ToolDef = {
  id: 'viewBreak',
  icon: 'view-break',
  usesOutline: () => true,
  onSheetClick: (ctx, p, view) => {
    const { t, run, sheetId, params, outline, setOutline, setMessage, picture, viewBreaks } = ctx;
    const first = outline.points[0];
    const firstView = first && picture ? viewAt(picture.views, first) : null;
    if (!view || (first && view.id !== firstView?.id)) {
      setMessage(t('drawing.pick.clickView'));
      return;
    }
    if (!first) {
      setOutline({ points: [p], closed: false });
      return;
    }
    const spec = breakOf(sheetToViewPoint(view, first), sheetToViewPoint(view, p), params.breakStyle, typedGap(params.breakGap));
    setOutline(emptyOutline);
    const breaks = [...(viewBreaks?.(view.id) ?? []), spec];
    run(t('drawing.done.viewBreak'), (d) => d.setView(sheetId, view.id, { breaks }));
  },
  options: ({ t, params, setParams }) => (
    <>
      <p className="dr-muted">{t('drawing.help.viewBreak')}</p>
      <label>
        {t('drawing.break.style')}{' '}
        <select data-testid="break-style" value={params.breakStyle} onChange={(e) => setParams({ breakStyle: e.target.value as 'straight' | 'wavy' | 'zigzag' })}>
          {(['wavy', 'straight', 'zigzag'] as const).map((s) => (
            <option key={s} value={s}>
              {t(`drawing.break.style.${s}` as MessageKey)}
            </option>
          ))}
        </select>
      </label>
      <label>
        {t('drawing.break.gap')} <input data-testid="break-gap" value={params.breakGap} placeholder="5" onChange={(e) => setParams({ breakGap: e.target.value })} size={4} />
      </label>
    </>
  ),
};

function finishCrop(ctx: ToolContext, points: Point[]) {
  const { t, run, sheetId, picture, setMessage, setOutline } = ctx;
  if (!picture || points.length === 0) return;
  const view = viewAt(picture.views, points[0]);
  if (!view) {
    setMessage(t('drawing.pick.clickView'));
    return;
  }
  if (points.length < 3) {
    setMessage(t('drawing.help.viewCrop'));
    return;
  }
  setOutline(emptyOutline);
  run(t('drawing.done.viewCrop'), (d) => d.setView(sheetId, view.id, { cropSheet: points }));
}

export const viewCropTool: ToolDef = {
  id: 'viewCrop',
  icon: 'view-crop',
  usesOutline: () => true,
  finishOutline: (ctx, o) => finishCrop(ctx, o.points),
  onEnter: (ctx) => finishCrop(ctx, ctx.outline.points),
  onSheetClick: (ctx, p) => {
    const next = addOutlinePoint(ctx.outline, p);
    if (next.closed) finishCrop(ctx, next.points);
    else ctx.setOutline(next);
  },
  options: (ctx) => {
    const { t, outline } = ctx;
    return (
      <>
        <p className="dr-muted">{t('drawing.help.viewCrop')}</p>
        <button data-testid="crop-done" disabled={outline.points.length < 3} onClick={() => finishCrop(ctx, outline.points)}>
          {t('drawing.localDone')}
        </button>
        <div className="dr-muted">{t('drawing.localPoints', { count: outline.points.length })}</div>
      </>
    );
  },
};
