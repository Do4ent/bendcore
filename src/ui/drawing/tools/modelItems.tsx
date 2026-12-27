// Tool "Model items" (W2-5, docs/ui/DRAWING_UI.md, "Элементы модели"): a click on a view puts on it the items of the
// model (dimensions of the sketches, parameters of the operations) that the view shows at their true size; the panel of
// the tool (ModelItemsPanel) lists the items, changes their values in the model, dimensions a view automatically and
// reports the operations that have no dimension on the sheet.

import React from 'react';
import type { ToolDef } from './toolTypes';

export const modelItemsTool: ToolDef = {
  id: 'modelItems',
  icon: 'model-items',
  options: (ctx) => {
    const { t, params, setParams } = ctx;
    return (
      <>
        <p className="dr-muted">{t('drawing.help.modelItems')}</p>
        <label>
          {t('drawing.offset')} <input value={params.dimOffset} onChange={(e) => setParams({ dimOffset: e.target.value })} size={4} data-testid="model-items-offset" />
        </label>
      </>
    );
  },
  onSheetClick: (ctx, _p, view) => {
    const { t, run, sheetId, params, setMessage } = ctx;
    if (!view) {
      setMessage(t('drawing.help.modelItems'));
      return;
    }
    const viewId = view.id;
    void run(t('drawing.done.modelItems', { view: viewId }), (d) => d.transferModelItems(sheetId, { views: [viewId], offset: Number(params.dimOffset) || 10 }));
  },
};
