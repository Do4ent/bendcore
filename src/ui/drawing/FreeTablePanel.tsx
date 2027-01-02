// Editor of one free table of the sheet (W2-6): cells, merged areas, rows and columns, widths, header rows, transfer,
// layer, CSV replacement. Every change is one call of the kernel (one step of the history).

import React, { useState } from 'react';
import type { FreeTableInfo, TableOverflow } from '../../wasm/bendcore_drawing_api.mjs';
import type { Translate } from '../app/i18n';
import type { Drawing } from './tools/toolTypes';

interface Props {
  t: Translate;
  sheetId: string;
  table: FreeTableInfo;
  /** Sheets to add for the rows that are not drawn (0: all are drawn). */
  sheetsNeeded: number;
  run(label: string, action: (d: Drawing) => unknown): Promise<boolean>;
  onClose(): void;
}

type Cell = [number, number];

/** The rectangle of the selected cells, grown so that it holds the merged areas it touches. */
export function selectedArea(table: Pick<FreeTableInfo, 'merges'>, a: Cell, b: Cell) {
  let r0 = Math.min(a[0], b[0]);
  let c0 = Math.min(a[1], b[1]);
  let r1 = Math.max(a[0], b[0]);
  let c1 = Math.max(a[1], b[1]);
  for (let grown = true; grown; ) {
    grown = false;
    for (const m of table.merges) {
      const apart = m.row > r1 || m.row + m.rows - 1 < r0 || m.col > c1 || m.col + m.cols - 1 < c0;
      if (apart || (m.row >= r0 && m.col >= c0 && m.row + m.rows - 1 <= r1 && m.col + m.cols - 1 <= c1)) continue;
      r0 = Math.min(r0, m.row);
      c0 = Math.min(c0, m.col);
      r1 = Math.max(r1, m.row + m.rows - 1);
      c1 = Math.max(c1, m.col + m.cols - 1);
      grown = true;
    }
  }
  return { row: r0, col: c0, rows: r1 - r0 + 1, cols: c1 - c0 + 1 };
}

export function FreeTablePanel({ t, sheetId, table, sheetsNeeded, run, onClose }: Props) {
  const [anchor, setAnchor] = useState<Cell>([0, 0]);
  const [end, setEnd] = useState<Cell>([0, 0]);
  const [csv, setCsv] = useState('');
  const rows = table.cells.length;
  const cols = table.cells[0]?.length ?? 0;
  const clamp = ([r, c]: Cell): Cell => [Math.min(r, rows - 1), Math.min(c, cols - 1)];
  const area = selectedArea(table, clamp(anchor), clamp(end));
  const owner = (r: number, c: number) => table.merges.find((m) => r >= m.row && r < m.row + m.rows && c >= m.col && c < m.col + m.cols);
  const inArea = (r: number, c: number) => r >= area.row && r < area.row + area.rows && c >= area.col && c < area.col + area.cols;
  const edit = (label: string, action: (d: Drawing) => unknown) => run(label, action);
  const changed = t('drawing.done.freeTableChanged');
  const set = (changes: Parameters<Drawing['setFreeTable']>[2]) => edit(changed, (d) => d.setFreeTable(sheetId, table.id, changes));
  const id = table.id;

  const widthAt = (c: number, text: string) => {
    const value = text.trim() === '' ? 0 : Number(text.replace(',', '.'));
    const widths = Array.from({ length: cols }, (_, i) => table.columnWidths[i] ?? 0);
    if (!Number.isFinite(value) || value === widths[c]) return;
    widths[c] = value;
    void set({ columnWidths: widths });
  };

  return (
    <div className="dr-box dr-free-table" data-testid="free-table-panel">
      <div className="dr-row">
        <strong>{t('drawing.table.panel', { id })}</strong>
        <button data-testid="free-table-close" onClick={onClose}>
          {t('drawing.table.close')}
        </button>
      </div>
      {sheetsNeeded > 0 && (
        <div className="dr-row" data-testid="free-table-sheets">
          <span className="dr-muted">{t('drawing.table.sheetsNeeded', { count: sheetsNeeded })}</span>
          <button data-testid="free-table-add-sheet" onClick={() => edit(t('drawing.done.sheetAdded'), (d) => d.addSheet({}))}>
            {t('drawing.addSheet')}
          </button>
        </div>
      )}
      <label>
        {t('drawing.table.caption')}{' '}
        <input
          key={table.caption}
          data-testid="free-table-caption"
          defaultValue={table.caption}
          onBlur={(e) => {
            if (e.target.value !== table.caption) void set({ caption: e.target.value });
          }}
        />
      </label>
      <div className="dr-table-scroll">
        <table className="dr-grid">
          <thead>
            <tr>
              {Array.from({ length: cols }, (_, c) => (
                <th key={c}>
                  <input
                    key={table.columnWidths[c] ?? 0}
                    data-testid={`free-table-width-${c}`}
                    title={t('drawing.table.width')}
                    placeholder={t('drawing.table.auto')}
                    defaultValue={table.columnWidths[c] ? String(table.columnWidths[c]) : ''}
                    size={4}
                    onBlur={(e) => widthAt(c, e.target.value)}
                  />
                </th>
              ))}
            </tr>
          </thead>
          <tbody>
            {table.cells.map((row, r) => (
              <tr key={r} className={r < table.headerRows ? 'dr-grid-header' : ''}>
                {row.map((value, c) => {
                  const m = owner(r, c);
                  if (m && (m.row !== r || m.col !== c)) return null;
                  return (
                    <td key={c} rowSpan={m?.rows} colSpan={m?.cols} className={inArea(r, c) ? 'dr-selected' : ''}>
                      <input
                        key={value}
                        data-testid={`free-table-cell-${r}-${c}`}
                        defaultValue={value}
                        size={8}
                        onMouseDown={(e) => {
                          if (e.shiftKey) {
                            e.preventDefault();
                            setEnd([r, c]);
                          } else {
                            setAnchor([r, c]);
                            setEnd([r, c]);
                          }
                        }}
                        onKeyDown={(e) => {
                          if (e.key === 'Enter') (e.target as HTMLInputElement).blur();
                        }}
                        onBlur={(e) => {
                          if (e.target.value !== value) void edit(changed, (d) => d.setFreeTableCell(sheetId, id, r, c, e.target.value));
                        }}
                      />
                    </td>
                  );
                })}
              </tr>
            ))}
          </tbody>
        </table>
      </div>
      <p className="dr-muted">{t('drawing.table.selectHint')}</p>
      <div className="dr-row dr-wrap">
        <button data-testid="free-table-merge" disabled={area.rows * area.cols < 2} onClick={() => edit(changed, (d) => d.mergeFreeTableCells(sheetId, id, area))}>
          {t('drawing.table.merge')}
        </button>
        <button data-testid="free-table-unmerge" disabled={!owner(area.row, area.col)} onClick={() => edit(changed, (d) => d.unmergeFreeTableCells(sheetId, id, area.row, area.col))}>
          {t('drawing.table.unmerge')}
        </button>
        <button data-testid="free-table-row-add" onClick={() => edit(changed, (d) => d.insertFreeTableRows(sheetId, id, area.row + area.rows))}>
          {t('drawing.table.addRow')}
        </button>
        <button data-testid="free-table-row-remove" disabled={rows <= area.rows} onClick={() => edit(changed, (d) => d.removeFreeTableRows(sheetId, id, area.row, area.rows))}>
          {t('drawing.table.removeRow')}
        </button>
        <button data-testid="free-table-col-add" onClick={() => edit(changed, (d) => d.insertFreeTableColumns(sheetId, id, area.col + area.cols))}>
          {t('drawing.table.addCol')}
        </button>
        <button data-testid="free-table-col-remove" disabled={cols <= area.cols} onClick={() => edit(changed, (d) => d.removeFreeTableColumns(sheetId, id, area.col, area.cols))}>
          {t('drawing.table.removeCol')}
        </button>
      </div>
      <label>
        {t('drawing.table.headerRows')}{' '}
        <input
          key={table.headerRows}
          data-testid="free-table-header-rows"
          defaultValue={String(table.headerRows)}
          size={3}
          onBlur={(e) => {
            const n = Number(e.target.value);
            if (Number.isInteger(n) && n >= 0 && n !== table.headerRows) void set({ headerRows: n });
          }}
        />
      </label>
      {table.placement === 'corner' && (
        <label>
          {t('drawing.table.overflow')}{' '}
          <select data-testid="free-table-overflow" value={table.overflow} onChange={(e) => void set({ overflow: e.target.value as TableOverflow })}>
            <option value="none">{t('drawing.table.overflow.none')}</option>
            <option value="columns">{t('drawing.table.overflow.columns')}</option>
            <option value="sheets">{t('drawing.table.overflow.sheets')}</option>
          </select>
        </label>
      )}
      <label>
        {t('drawing.table.layer')}{' '}
        <input
          key={table.layer}
          data-testid="free-table-layer"
          defaultValue={table.layer}
          onBlur={(e) => {
            if (e.target.value.trim() !== table.layer) void set({ layer: e.target.value.trim() });
          }}
        />
      </label>
      <label>
        {t('drawing.table.csvReplace')}
        <textarea data-testid="free-table-csv" rows={3} value={csv} onChange={(e) => setCsv(e.target.value)} />
      </label>
      <button
        data-testid="free-table-csv-apply"
        disabled={!csv.trim()}
        onClick={() => void set({ csv }).then((ok) => ok && setCsv(''))}
      >
        {t('drawing.table.csvApply')}
      </button>
    </div>
  );
}
