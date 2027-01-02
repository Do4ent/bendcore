// Tool of the area hatching (format v8; GOST 2.306): a click inside a closed area of a view (the area follows the model), or the
// vertices of a free contour.

import React from 'react';
import { HATCH_MATERIALS } from '../documentSettings';
import { addOutlinePoint, emptyOutline, viewAt } from '../sheetGeometry';
import type { HatchMaterial, Point } from '../../../wasm/bendcore_drawing_api.mjs';
import type { ToolContext, ToolDef } from './toolTypes';
import type { MessageKey } from '../../app/i18n';

const MATERIALS = ['', ...HATCH_MATERIALS] as const;

/** Angle, pitch and material typed in the panel as the options of the kernel call. */
function hatchOptions(ctx: ToolContext) {
  const { params } = ctx;
  const num = (text: string) => Number(text.replace(',', '.'));
  const options: { angle?: number; spacing?: number; material?: HatchMaterial } = {};
  const angle = num(params.hatchAngle);
  if (params.hatchAngle.trim() !== '' && Number.isFinite(angle)) options.angle = angle;
  const spacing = num(params.hatchSpacing);
  if (params.hatchSpacing.trim() !== '' && Number.isFinite(spacing)) options.spacing = spacing;
  if (params.hatchMaterial) options.material = params.hatchMaterial;
  return options;
}

function finishContour(ctx: ToolContext, points: Point[]) {
  const { t, run, sheetId, picture, setMessage, setOutline } = ctx;
  if (!picture || points.length === 0) return;
  const view = viewAt(picture.views, points[0]);
  if (!view) {
    setMessage(t('drawing.pick.clickView'));
    return;
  }
  if (points.length < 3) {
    setMessage(t('drawing.help.areaHatch.contour'));
    return;
  }
  setOutline(emptyOutline);
  run(t('drawing.done.areaHatch'), (d) => d.addAreaHatch(sheetId, view.id, { loop: points, ...hatchOptions(ctx) }));
}

export const areaHatchTool: ToolDef = {
  id: 'areaHatch',
  icon: 'area-hatch',
  usesOutline: (params) => params.hatchMode === 'contour',
  finishOutline: (ctx, o) => finishContour(ctx, o.points),
  onEnter: (ctx) => {
    if (ctx.params.hatchMode === 'contour') finishContour(ctx, ctx.outline.points);
  },
  onSheetClick: (ctx, p, view) => {
    const { t, run, sheetId, params, outline, setOutline, setMessage } = ctx;
    if (params.hatchMode === 'contour') {
      const next = addOutlinePoint(outline, p);
      if (next.closed) finishContour(ctx, next.points);
      else setOutline(next);
      return;
    }
    if (!view) {
      setMessage(t('drawing.pick.clickView'));
      return;
    }
    run(t('drawing.done.areaHatch'), (d) => d.addAreaHatch(sheetId, view.id, { at: p, ...hatchOptions(ctx) }));
  },
  options: (ctx) => {
    const { t, params, setParams, outline, setOutline } = ctx;
    return (
      <>
        <label>
          {t('drawing.hatch.mode')}{' '}
          <select
            data-testid="hatch-mode"
            value={params.hatchMode}
            onChange={(e) => {
              setParams({ hatchMode: e.target.value as 'seed' | 'contour' });
              setOutline(emptyOutline);
            }}
          >
            <option value="seed">{t('drawing.hatch.mode.seed')}</option>
            <option value="contour">{t('drawing.hatch.mode.contour')}</option>
          </select>
        </label>
        <p className="dr-muted">{t(`drawing.help.areaHatch.${params.hatchMode}` as MessageKey)}</p>
        <label>
          {t('drawing.hatch.angle')} <input data-testid="hatch-angle" value={params.hatchAngle} onChange={(e) => setParams({ hatchAngle: e.target.value })} size={4} />
        </label>
        <label>
          {t('drawing.hatch.spacing')} <input data-testid="hatch-spacing" value={params.hatchSpacing} onChange={(e) => setParams({ hatchSpacing: e.target.value })} size={4} />
        </label>
        <label>
          {t('drawing.hatch.material')}{' '}
          <select data-testid="hatch-material" value={params.hatchMaterial} onChange={(e) => setParams({ hatchMaterial: e.target.value as typeof params.hatchMaterial })}>
            {MATERIALS.map((m) => (
              <option key={m} value={m}>
                {m === '' ? t('drawing.hatchMaterial.metal') : t(`drawing.hatchMaterial.${m}` as MessageKey)}
              </option>
            ))}
          </select>
        </label>
        {params.hatchMode === 'contour' && (
          <>
            <button data-testid="hatch-create" disabled={outline.points.length < 3} onClick={() => finishContour(ctx, outline.points)}>
              {t('drawing.hatch.create')}
            </button>
            <div className="dr-muted">{t('drawing.hatch.points', { count: outline.points.length })}</div>
          </>
        )}
      </>
    );
  },
};
