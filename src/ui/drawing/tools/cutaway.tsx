// Tool "Cutaway of a quarter" (A1f, format v9; GOST 2.305, sect. 6, GOST 2.317 - the clauses are not verified): a click on a base, a projected
// or an axonometric view puts the edge of the wedge through the clicked point (the model point on the plane of the view through the model
// origin); the wedge is cut out of the body and both of its faces are hatched. The edge runs along the chosen model axis, the faces are
// perpendicular to the other two axes on the side that faces the viewer.

import React from 'react';
import { cutawayFor, sheetToViewPoint, viewPointToModel } from '../sheetGeometry';
import type { ToolDef } from './toolTypes';

export const cutawayTool: ToolDef = {
  id: 'cutaway',
  icon: 'view-cutaway',
  onSheetClick: ({ t, run, sheetId, params, setMessage }, p, view) => {
    if (!view) {
      setMessage(t('drawing.pick.clickView'));
      return;
    }
    if (view.kind !== 'base' && view.kind !== 'projected' && view.kind !== 'axonometric') {
      setMessage(t('drawing.cutaway.notView'));
      return;
    }
    const point = viewPointToModel(view, sheetToViewPoint(view, p));
    const cutaway = cutawayFor(view, params.cutawayAxis, params.cutawayFlip, point);
    if (!cutaway) {
      setMessage(t('drawing.cutaway.alongView'));
      return;
    }
    run(t('drawing.done.cutaway'), (d) => d.setView(sheetId, view.id, { cutaway }));
  },
  options: ({ t, params, setParams }) => (
    <>
      <p className="dr-muted">{t('drawing.help.cutaway')}</p>
      <label>
        {t('drawing.cutaway.axis')}{' '}
        <select data-testid="cutaway-axis" value={params.cutawayAxis} onChange={(e) => setParams({ cutawayAxis: e.target.value as 'x' | 'y' | 'z' })}>
          <option value="x">X</option>
          <option value="y">Y</option>
          <option value="z">Z</option>
        </select>
      </label>
      <label className="dr-check" title={t('drawing.cutaway.flipHint')}>
        <input type="checkbox" data-testid="cutaway-flip" checked={params.cutawayFlip} onChange={(e) => setParams({ cutawayFlip: e.target.checked })} />{' '}
        {t('drawing.cutaway.flip')}
      </label>
    </>
  ),
};
