// Tools placed by a click on the sheet: balloon of an assembly and thread note.

import React from 'react';
import { balloonShelf } from '../sheetGeometry';
import type { ToolDef } from './toolTypes';

export const balloonTool: ToolDef = {
  id: 'balloon',
  icon: 'balloon',
  onSheetClick: ({ t, run, sheetId, pickState, setMessage }, p) => {
    // The shelf of a manual position: anywhere on the sheet, after the leader edge.
    const b = balloonShelf(pickState, p);
    if (!b) {
      setMessage(t('drawing.help.balloon'));
      return;
    }
    run(t('drawing.done.balloon'), (d) => d.addBalloon(sheetId, b.view, b.index, { at: b.at }));
  },
  options: ({ t, pickState }) => (
    <>
      <p className="dr-muted">{t('drawing.help.balloon')}</p>
      <div className="dr-muted" data-testid="balloon-pick">
        {pickState.picks.length ? t('drawing.pick.shelf') : t('drawing.picks', { count: 0 })}
      </div>
    </>
  ),
};

export const threadTool: ToolDef = {
  id: 'thread',
  icon: 'dimension-thread',
  onSheetClick: ({ t, run, sheetId, params, setMessage }, p, view) => {
    if (!view) {
      setMessage(t('drawing.pick.clickView'));
      return;
    }
    run(t('drawing.done.thread'), (d) =>
      d.addThreadNote(sheetId, view.id, { at: p, toleranceField: params.threadTol.trim(), leader: params.threadLeader }),
    );
  },
  options: ({ t, params, setParams }) => (
    <>
      <p className="dr-muted">{t('drawing.help.thread')}</p>
      <label>
        {t('drawing.threadTolerance')} <input value={params.threadTol} onChange={(e) => setParams({ threadTol: e.target.value })} size={4} data-testid="thread-tolerance" />
      </label>
      <label className="dr-check">
        <input type="checkbox" checked={params.threadLeader} onChange={(e) => setParams({ threadLeader: e.target.checked })} data-testid="thread-leader" />
        {t('drawing.threadLeader')}
      </label>
    </>
  ),
};
