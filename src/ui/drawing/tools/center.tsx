// Tools of the manual centre lines (format v8; docs/ui/DRAWING_UI.md, "Centre lines and hatching"): the centre mark of a circle or arc,
// the axis (between edges, through points or free), the circle of centres, and the hiding of an automatic centre line.

import React from 'react';
import { canCreateCenterPitch, emptyOutline } from '../sheetGeometry';
import type { PickState } from '../sheetGeometry';
import type { Point } from '../../../wasm/bendcore_drawing_api.mjs';
import type { ToolContext, ToolDef } from './toolTypes';
import type { MessageKey } from '../../app/i18n';

/** The radius typed in the panel: a positive number or nothing (the radius of the circle). */
function radiusOption(ctx: ToolContext): { radius?: number } {
  const r = Number(ctx.params.centerRadius.replace(',', '.'));
  return r > 0 && Number.isFinite(r) ? { radius: r } : {};
}

export const centerMarkTool: ToolDef = {
  id: 'centerMark',
  icon: 'center-mark',
  createFromPicks: (ctx, state) => {
    const { t, run, sheetId } = ctx;
    run(t('drawing.done.centerMark'), (d) =>
      d.addCenterItem(sheetId, state.picks[0].view, { kind: 'mark', picks: [state.picks[0].index], ...radiusOption(ctx) }),
    );
  },
  options: (ctx) => {
    const { t, params, setParams } = ctx;
    return (
      <>
        <p className="dr-muted">{t('drawing.help.centerMark')}</p>
        <label>
          {t('drawing.center.radius')} <input data-testid="center-radius" value={params.centerRadius} onChange={(e) => setParams({ centerRadius: e.target.value })} size={5} />
        </label>
      </>
    );
  },
};

/** Free axis from the two points clicked on the sheet (outline points). */
function finishFree(ctx: ToolContext, points: Point[]) {
  const { t, run, sheetId, picture, setMessage, setOutline } = ctx;
  if (!picture || points.length < 2) return;
  const view = picture.views.find((v) => points[0][0] >= v.bounds.minX && points[0][0] <= v.bounds.maxX && points[0][1] >= v.bounds.minY && points[0][1] <= v.bounds.maxY);
  if (!view) {
    setMessage(t('drawing.pick.clickView'));
    return;
  }
  setOutline(emptyOutline);
  run(t('drawing.done.centerAxis'), (d) => d.addCenterItem(sheetId, view.id, { kind: 'free', points: points.slice(0, 2), ...radiusOption(ctx) }));
}

export const centerAxisTool: ToolDef = {
  id: 'centerAxis',
  icon: 'center-axis',
  usesOutline: (params) => params.centerAxisMode === 'free',
  createFromPicks: (ctx, state) => {
    const { t, run, sheetId, params } = ctx;
    if (params.centerAxisMode === 'free') return;
    const kind = params.centerAxisMode === 'points' ? 'axisPoints' : 'axisEdges';
    run(t('drawing.done.centerAxis'), (d) =>
      d.addCenterItem(sheetId, state.picks[0].view, { kind, picks: state.picks.map((p) => p.index), ...radiusOption(ctx) }),
    );
  },
  onSheetClick: (ctx, p) => {
    if (ctx.params.centerAxisMode !== 'free') return;
    const points = [...ctx.outline.points, p];
    if (points.length >= 2) finishFree(ctx, points);
    else ctx.setOutline({ points, closed: false });
  },
  options: (ctx) => {
    const { t, params, setParams, setOutline } = ctx;
    return (
      <>
        <label>
          {t('drawing.center.mode')}{' '}
          <select
            data-testid="center-axis-mode"
            value={params.centerAxisMode}
            onChange={(e) => {
              setParams({ centerAxisMode: e.target.value as typeof params.centerAxisMode });
              setOutline(emptyOutline);
            }}
          >
            {(['edges', 'points', 'free'] as const).map((m) => (
              <option key={m} value={m}>
                {t(`drawing.center.mode.${m}` as MessageKey)}
              </option>
            ))}
          </select>
        </label>
        <p className="dr-muted">{t(`drawing.help.centerAxis.${params.centerAxisMode}` as MessageKey)}</p>
        <label>
          {t('drawing.center.radius')} <input data-testid="center-radius" value={params.centerRadius} onChange={(e) => setParams({ centerRadius: e.target.value })} size={5} />
        </label>
      </>
    );
  },
};

function createPitch(ctx: ToolContext, state: PickState) {
  const { t, run, sheetId } = ctx;
  if (!canCreateCenterPitch(state.picks)) return;
  const view = state.picks[0].view;
  run(t('drawing.done.centerPitch'), (d) => d.addCenterItem(sheetId, view, { kind: 'pitchCircle', picks: state.picks.map((p) => p.index) }));
}

export const centerPitchTool: ToolDef = {
  id: 'centerPitch',
  icon: 'center-pitch',
  createFromPicks: createPitch,
  onEnter: (ctx) => createPitch(ctx, ctx.pickState),
  options: (ctx) => {
    const { t, pickState } = ctx;
    return (
      <>
        <p className="dr-muted">{t('drawing.help.centerPitch')}</p>
        <button data-testid="center-pitch-create" disabled={!canCreateCenterPitch(pickState.picks)} onClick={() => createPitch(ctx, pickState)}>
          {t('drawing.center.create')}
        </button>
        <div className="dr-muted" data-testid="picks">{t('drawing.picks', { count: pickState.picks.length })}</div>
      </>
    );
  },
};

export const centerHideTool: ToolDef = {
  id: 'centerHide',
  icon: 'center-hide',
  onSheetClick: ({ t, run, sheetId, setMessage }, p, view) => {
    if (!view) {
      setMessage(t('drawing.pick.clickView'));
      return;
    }
    run(t('drawing.done.centerHidden'), (d) => d.hideCenter(sheetId, view.id, { at: p }));
  },
  options: ({ t, run, sheetId }) => (
    <>
      <p className="dr-muted">{t('drawing.help.centerHide')}</p>
      <button data-testid="center-restore" onClick={() => run(t('drawing.done.centersRestored'), (d) => d.showCenters(sheetId))}>
        {t('drawing.center.restore')}
      </button>
    </>
  ),
};
