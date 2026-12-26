// Tools of the dimensions on the picked edges: a single dimension, a chain and a baseline group.

import React from 'react';
import { canDimensionGroup, canDimensionSingle } from '../sheetGeometry';
import type { PickState } from '../sheetGeometry';
import type { ToolContext, ToolDef } from './toolTypes';

function create(ctx: ToolContext, state: PickState, tool: 'dimension' | 'chain' | 'baseline') {
  const { t, run, sheetId, params } = ctx;
  const view = state.picks[0].view;
  const indices = state.picks.map((p) => p.index);
  if (tool === 'dimension') {
    run(t('drawing.done.dimension'), (d) => d.addDimension(sheetId, view, indices, { offset: Number(params.dimOffset) || 10 }));
  } else {
    run(t(tool === 'chain' ? 'drawing.done.chain' : 'drawing.done.baseline'), (d) =>
      d.addDimensionGroup(sheetId, view, indices, { mode: tool, offset: Number(params.dimOffset) || 10, spacing: Number(params.groupSpacing) || 7 }),
    );
  }
}

export const dimensionTool: ToolDef = {
  id: 'dimension',
  icon: 'dimension-linear',
  createFromPicks: (ctx, state) => create(ctx, state, 'dimension'),
  onEnter: (ctx) => {
    if (canDimensionSingle(ctx.pickState)) create(ctx, ctx.pickState, 'dimension');
  },
  options: (ctx) => {
    const { t, params, setParams, pickState } = ctx;
    return (
      <>
        <p className="dr-muted">{t('drawing.help.dimension')}</p>
        <label>
          {t('drawing.offset')} <input value={params.dimOffset} onChange={(e) => setParams({ dimOffset: e.target.value })} size={4} />
        </label>
        <button disabled={!canDimensionSingle(pickState)} onClick={() => create(ctx, pickState, 'dimension')}>
          {t('drawing.tool.dimension')}
        </button>
        <div className="dr-muted" data-testid="picks">{t('drawing.picks', { count: pickState.picks.length })}</div>
      </>
    );
  },
};

function groupTool(id: 'chain' | 'baseline', icon: string): ToolDef {
  return {
    id,
    icon,
    createFromPicks: (ctx, state) => create(ctx, state, id),
    onEnter: (ctx) => {
      if (canDimensionGroup(ctx.pickState)) create(ctx, ctx.pickState, id);
    },
    options: (ctx) => {
      const { t, params, setParams, pickState } = ctx;
      return (
        <>
          <p className="dr-muted">{t('drawing.help.group')}</p>
          <label>
            {t('drawing.offset')} <input value={params.dimOffset} onChange={(e) => setParams({ dimOffset: e.target.value })} size={4} />
          </label>
          {id === 'baseline' && (
            <label>
              {t('drawing.groupSpacing')}{' '}
              <input
                type="number"
                min={7}
                step={1}
                value={params.groupSpacing}
                title={t('drawing.groupSpacingHint')}
                data-testid="group-spacing"
                onChange={(e) => setParams({ groupSpacing: e.target.value })}
                size={4}
              />
            </label>
          )}
          <button
            data-testid="group-create"
            disabled={!canDimensionGroup(pickState) || (id === 'baseline' && !(Number(params.groupSpacing) >= 7))}
            onClick={() => create(ctx, pickState, id)}
          >
            {t('drawing.groupCreate')}
          </button>
          <div className="dr-muted" data-testid="picks">{t('drawing.picks', { count: pickState.picks.length })}</div>
        </>
      );
    },
  };
}

export const chainTool = groupTool('chain', 'dimension-chain');
export const baselineTool = groupTool('baseline', 'dimension-baseline');
