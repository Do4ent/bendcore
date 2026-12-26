// Tools of the level-2 dimensions (format v5): chamfer, arc length, distance between circles,
// ordinate, taper, slope. Each takes the picks of edges of one view and sends them to
// addDimension with the dimension kind (docs/ui/DRAWING_UI.md, "Dimensions of level 2").

import React from 'react';
import { LEVEL2_PICKS } from '../sheetGeometry';
import type { Level2Tool } from '../sheetGeometry';
import type { ToolContext, ToolDef } from './toolTypes';
import type { MessageKey } from '../../app/i18n';

const ICONS: Record<Level2Tool, string> = {
  chamfer: 'dimension-chamfer',
  arcLength: 'dimension-arc',
  circleDistance: 'dimension-circles',
  ordinate: 'dimension-ordinate',
  taper: 'dimension-taper',
  slope: 'dimension-slope',
};

function level2Tool(id: Level2Tool): ToolDef {
  const need = LEVEL2_PICKS[id];
  const create = (ctx: ToolContext, state: ToolContext['pickState']) => {
    const { t, run, sheetId, params } = ctx;
    const view = state.picks[0].view;
    const indices = state.picks.map((p) => p.index);
    const options: Record<string, unknown> = { kind: id, offset: Number(params.dimOffset) || 10 };
    if (id === 'circleDistance') options.mode = params.circleMode;
    if (id === 'ordinate') options.ordinateY = params.ordinateAxis === 'y';
    if (params.dimNotation !== 'none' && id !== 'ordinate') options.notation = params.dimNotation;
    run(t(`drawing.done.${id}` as MessageKey), (d) => d.addDimension(sheetId, view, indices, options));
  };
  return {
    id,
    icon: ICONS[id],
    createFromPicks: create,
    onEnter: (ctx) => {
      if (ctx.pickState.picks.length === need) create(ctx, ctx.pickState);
    },
    options: (ctx) => {
      const { t, params, setParams, pickState } = ctx;
      return (
        <>
          <p className="dr-muted">{t(`drawing.help.${id}` as MessageKey)}</p>
          <label>
            {t('drawing.offset')} <input value={params.dimOffset} onChange={(e) => setParams({ dimOffset: e.target.value })} size={4} />
          </label>
          {id === 'circleDistance' && (
            <label>
              {t('drawing.circleMode')}{' '}
              <select data-testid="circle-mode" value={params.circleMode} onChange={(e) => setParams({ circleMode: e.target.value as typeof params.circleMode })}>
                {(['centers', 'nearest', 'farthest'] as const).map((m) => (
                  <option key={m} value={m}>
                    {t(`drawing.circleMode.${m}` as MessageKey)}
                  </option>
                ))}
              </select>
            </label>
          )}
          {id === 'ordinate' && (
            <label>
              {t('drawing.ordinateAxis')}{' '}
              <select data-testid="ordinate-axis" value={params.ordinateAxis} onChange={(e) => setParams({ ordinateAxis: e.target.value as 'x' | 'y' })}>
                <option value="x">X</option>
                <option value="y">Y</option>
              </select>
            </label>
          )}
          <button data-testid={`level2-create-${id}`} disabled={pickState.picks.length !== need} onClick={() => create(ctx, pickState)}>
            {t(`drawing.tool.${id}` as MessageKey)}
          </button>
          <div className="dr-muted" data-testid="picks">{t('drawing.picks', { count: pickState.picks.length })}</div>
        </>
      );
    },
  };
}

export const chamferTool = level2Tool('chamfer');
export const arcLengthTool = level2Tool('arcLength');
export const circleDistanceTool = level2Tool('circleDistance');
export const ordinateTool = level2Tool('ordinate');
export const taperTool = level2Tool('taper');
export const slopeTool = level2Tool('slope');
