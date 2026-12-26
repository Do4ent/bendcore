// Tools of the level-2 dimensions (format v5): chamfer, arc length, distance between circles,
// ordinate, taper, slope. Each takes the picks of edges of one view and sends them to
// addDimension with the dimension kind (docs/ui/DRAWING_UI.md, "Dimensions of level 2").

import React from 'react';
import { LEVEL2_PICKS, LEVEL2_RANGE, canCreateRange } from '../sheetGeometry';
import type { Level2Tool, PickState, RangeTool } from '../sheetGeometry';
import type { ToolContext, ToolDef } from './toolTypes';
import type { MessageKey } from '../../app/i18n';

const ICONS: Record<Level2Tool, string> = {
  chamfer: 'dimension-chamfer',
  arcLength: 'dimension-arc',
  circleDistance: 'dimension-circles',
  ordinate: 'dimension-ordinate',
  taper: 'dimension-taper',
  slope: 'dimension-slope',
  holeNotes: 'table-holes',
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
    if (id === 'holeNotes') {
      // One pick: an edge of the entry face (the face of the edge); the other holes of that face are noted.
      run(t('drawing.done.holeNotes'), (d) => d.addHoleNotes(sheetId, view, { faceEdge: indices[0] }));
      return;
    }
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

const RANGE_ICONS: Record<RangeTool, string> = {
  ordinateGroup: 'dimension-ordinate',
  coordinateTable: 'table-holes',
  holeTable: 'table-holes',
};

// Tools with a range of picks: the button or Enter creates the element from the picks.
function rangeTool(id: RangeTool): ToolDef {
  const create = (ctx: ToolContext, state: PickState) => {
    const { t, run, sheetId, params } = ctx;
    if (!canCreateRange(id, state.picks)) return;
    const view = state.picks[0].view;
    const indices = state.picks.map((p) => p.index);
    if (id === 'holeTable') {
      // First pick: an edge of the entry face; second (optional): the base of the coordinates.
      const spec: { faceEdge: number; originEdge?: number } = { faceEdge: indices[0] };
      if (indices.length > 1) spec.originEdge = indices[1];
      run(t('drawing.done.holeTable'), (d) => d.addHoleTable(sheetId, view, spec));
    } else if (id === 'coordinateTable') {
      run(t('drawing.done.coordinateTable'), (d) => d.addCoordinateTable(sheetId, view, indices, {}));
    } else {
      const options = { mode: 'ordinate' as const, axis: params.ordinateAxis, offset: Number(params.dimOffset) || 10 };
      run(t('drawing.done.ordinateGroup'), (d) => d.addDimensionGroup(sheetId, view, indices, options));
    }
  };
  return {
    id,
    icon: RANGE_ICONS[id],
    createFromPicks: create,
    onEnter: (ctx) => create(ctx, ctx.pickState),
    options: (ctx) => {
      const { t, params, setParams, pickState } = ctx;
      return (
        <>
          <p className="dr-muted">{t(`drawing.help.${id}` as MessageKey)}</p>
          {id === 'ordinateGroup' && (
            <>
              <label>
                {t('drawing.offset')} <input value={params.dimOffset} onChange={(e) => setParams({ dimOffset: e.target.value })} size={4} />
              </label>
              <label>
                {t('drawing.ordinateAxis')}{' '}
                <select data-testid="ordinate-axis" value={params.ordinateAxis} onChange={(e) => setParams({ ordinateAxis: e.target.value as 'x' | 'y' })}>
                  <option value="x">X</option>
                  <option value="y">Y</option>
                </select>
              </label>
            </>
          )}
          <button data-testid={`range-create-${id}`} disabled={!canCreateRange(id, pickState.picks)} onClick={() => create(ctx, pickState)}>
            {t(`drawing.tool.${id}` as MessageKey)}
          </button>
          <div className="dr-muted" data-testid="picks">{t('drawing.picks', { count: pickState.picks.length })}</div>
          <span hidden data-testid="range-min">{LEVEL2_RANGE[id].min}</span>
        </>
      );
    },
  };
}

export const holeNotesTool = level2Tool('holeNotes');
export const ordinateGroupTool = rangeTool('ordinateGroup');
export const coordinateTableTool = rangeTool('coordinateTable');
export const holeTableTool = rangeTool('holeTable');
