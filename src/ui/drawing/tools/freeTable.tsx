// Tool "Table" (W2-6, format v11): a free table of the sheet. The table is made from CSV text (pasted or read from a
// file) or as an empty grid; it stands in the corner stack (button "Create") or at a clicked point of the sheet. Its cells
// are edited in the panel of the sheet (FreeTablePanel). docs/ui/DRAWING_UI.md, "Free tables".

import React from 'react';
import type { FreeTableSpec, Point, TableOverflow, TablePlacement } from '../../../wasm/bendcore_drawing_api.mjs';
import type { MessageKey } from '../../app/i18n';
import type { ToolContext, ToolDef } from './toolTypes';

const MAX_NEW_SIDE = 50;

/** The arguments of addFreeTable for the options typed in the panel; null: the grid size is not valid. */
export function freeTableSpec(params: ToolContext['params']): FreeTableSpec | null {
  const spec: FreeTableSpec = {};
  if (params.tableCaption.trim()) spec.caption = params.tableCaption.trim();
  if (params.tableCsv.trim()) {
    spec.csv = params.tableCsv;
  } else {
    const rows = Number(params.tableRows);
    const cols = Number(params.tableCols);
    const ok = (n: number) => Number.isInteger(n) && n >= 1 && n <= MAX_NEW_SIDE;
    if (!ok(rows) || !ok(cols)) return null;
    spec.cells = Array.from({ length: rows }, () => Array.from({ length: cols }, () => ''));
  }
  const header = Number(params.tableHeaderRows);
  if (Number.isInteger(header) && header >= 0) spec.headerRows = header;
  if (params.tablePlacement === 'corner') spec.overflow = params.tableOverflow;
  return spec;
}

function create(ctx: ToolContext, extra: FreeTableSpec) {
  const spec = freeTableSpec(ctx.params);
  if (!spec) {
    ctx.setMessage(ctx.t('drawing.table.badSize'));
    return;
  }
  ctx.run(ctx.t('drawing.done.freeTable'), (d) => d.addFreeTable(ctx.sheetId, { ...spec, ...extra }));
}

export const freeTableTool: ToolDef = {
  id: 'freeTable',
  icon: 'free-table',
  onSheetClick: (ctx, p: Point) => {
    if (ctx.params.tablePlacement === 'at') create(ctx, { placement: 'at', at: p });
    else ctx.setMessage(ctx.t('drawing.table.cornerHint'));
  },
  options: (ctx) => {
    const { t, params, setParams } = ctx;
    const field = (key: 'tableRows' | 'tableCols' | 'tableHeaderRows', label: MessageKey, testid: string) => (
      <label>
        {t(label)} <input data-testid={testid} value={params[key]} onChange={(e) => setParams({ [key]: e.target.value })} size={3} />
      </label>
    );
    return (
      <>
        <p className="dr-muted">{t('drawing.help.freeTable')}</p>
        <label>
          {t('drawing.table.caption')}{' '}
          <input data-testid="table-new-caption" value={params.tableCaption} onChange={(e) => setParams({ tableCaption: e.target.value })} />
        </label>
        <label>
          {t('drawing.table.csv')}
          <textarea data-testid="table-new-csv" rows={4} value={params.tableCsv} onChange={(e) => setParams({ tableCsv: e.target.value })} />
        </label>
        <label>
          {t('drawing.table.csvFile')}{' '}
          <input
            type="file"
            accept=".csv,.tsv,.txt,text/csv,text/plain"
            data-testid="table-new-file"
            onChange={(e) => {
              const file = e.target.files?.[0];
              e.target.value = '';
              if (file) void file.text().then((text) => setParams({ tableCsv: text }));
            }}
          />
        </label>
        {!params.tableCsv.trim() && (
          <div className="dr-row">
            {field('tableRows', 'drawing.table.rows', 'table-new-rows')}
            {field('tableCols', 'drawing.table.cols', 'table-new-cols')}
          </div>
        )}
        {field('tableHeaderRows', 'drawing.table.headerRows', 'table-new-header')}
        <label>
          {t('drawing.table.placement')}{' '}
          <select data-testid="table-new-placement" value={params.tablePlacement} onChange={(e) => setParams({ tablePlacement: e.target.value as TablePlacement })}>
            <option value="corner">{t('drawing.table.placement.corner')}</option>
            <option value="at">{t('drawing.table.placement.at')}</option>
          </select>
        </label>
        {params.tablePlacement === 'corner' && (
          <label>
            {t('drawing.table.overflow')}{' '}
            <select data-testid="table-new-overflow" value={params.tableOverflow} onChange={(e) => setParams({ tableOverflow: e.target.value as TableOverflow })}>
              <option value="none">{t('drawing.table.overflow.none')}</option>
              <option value="columns">{t('drawing.table.overflow.columns')}</option>
              <option value="sheets">{t('drawing.table.overflow.sheets')}</option>
            </select>
          </label>
        )}
        {params.tablePlacement === 'corner' ? (
          <button data-testid="table-create" onClick={() => create(ctx, {})}>
            {t('drawing.table.create')}
          </button>
        ) : (
          <p className="dr-muted">{t('drawing.table.pointHint')}</p>
        )}
      </>
    );
  },
};
