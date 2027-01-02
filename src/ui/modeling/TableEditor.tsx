/**
 * Editor of one table of a feature (docs/modeling/PATTERNS_LEVEL2.md): the points of a table pattern,
 * the instances of a variational pattern, the skipped and mirrored instance numbers. Cells are
 * expressions; an empty cell means "not set". CSV import goes through the kernel parser.
 */

import React, { useRef, useState } from 'react';
import type { TableSpecInfo } from '../../wasm/bendcore_modeling_api.mjs';
import { caption, useI18n } from '../app/i18n';
import { KernelMessageText } from '../app/KernelMessageText';

export interface FormTable {
  columns: string[];
  rows: string[][];
}

export interface TableEditorProps {
  spec: TableSpecInfo;
  table: FormTable;
  onChange: (table: FormTable) => void;
  /** CSV text to a table; rejects with the kernel's error. Absent: no import button. */
  onImportCsv?: (text: string, columns: string[] | null, maxRows: number) => Promise<FormTable>;
}

/** Grows or shrinks every row to the column count. */
export function withColumns(table: FormTable, columns: string[]): FormTable {
  return { columns, rows: table.rows.map((r) => columns.map((_, i) => r[i] ?? '')) };
}

export const TableEditor: React.FC<TableEditorProps> = ({ spec, table, onChange, onImportCsv }) => {
  const { t } = useI18n();
  const [error, setError] = useState<string | null>(null);
  const [newColumn, setNewColumn] = useState('');
  const file = useRef<HTMLInputElement>(null);
  const columns = table.columns.length > 0 ? table.columns : spec.freeColumns ? [] : spec.columns;
  const id = spec.name;

  const setCell = (r: number, c: number, v: string) =>
    onChange({ columns, rows: table.rows.map((row, i) => (i === r ? row.map((x, j) => (j === c ? v : x)) : row)) });
  const addRow = () => {
    if (table.rows.length >= spec.maxRows) return;
    onChange({ columns, rows: [...table.rows, columns.map(() => '')] });
  };
  const removeRow = (r: number) => onChange({ columns, rows: table.rows.filter((_, i) => i !== r) });
  const addColumn = () => {
    const name = newColumn.trim();
    if (!name || columns.includes(name)) return;
    onChange(withColumns({ columns, rows: table.rows }, [...columns, name]));
    setNewColumn('');
  };
  const removeColumn = (c: number) => {
    const keep = columns.filter((_, i) => i !== c);
    onChange({ columns: keep, rows: table.rows.map((r) => r.filter((_, i) => i !== c)) });
  };
  const importFile = async (f: File | undefined) => {
    if (!f || !onImportCsv) return;
    setError(null);
    try {
      const text = await f.text();
      onChange(await onImportCsv(text, spec.freeColumns ? null : spec.columns, spec.maxRows));
    } catch (e) {
      setError(e instanceof Error ? e.message : String(e));
    }
    if (file.current) file.current.value = '';
  };

  return (
    <fieldset className="pm-group pm-table" data-testid={`table-${id}`}>
      <legend>{caption(t, 'part.table.', spec.name)}</legend>
      {columns.length > 0 && (
        <table className="pm-table-grid">
          <thead>
            <tr>
              <th>#</th>
              {columns.map((c, ci) => (
                <th key={c}>
                  {caption(t, 'part.column.', c)}
                  {spec.freeColumns && (
                    <button type="button" data-testid={`table-${id}-delcol-${c}`} title={t('part.table.removeColumn')} onClick={() => removeColumn(ci)}>
                      x
                    </button>
                  )}
                </th>
              ))}
              <th />
            </tr>
          </thead>
          <tbody>
            {table.rows.map((row, r) => (
              <tr key={r}>
                <td>{r + 1}</td>
                {columns.map((c, ci) => (
                  <td key={c}>
                    <input
                      value={row[ci] ?? ''}
                      data-testid={`cell-${id}-${r}-${c}`}
                      onChange={(e) => setCell(r, ci, e.target.value)}
                    />
                  </td>
                ))}
                <td>
                  <button type="button" data-testid={`table-${id}-delrow-${r}`} title={t('part.table.removeRow')} onClick={() => removeRow(r)}>
                    -
                  </button>
                </td>
              </tr>
            ))}
          </tbody>
        </table>
      )}
      <div className="pm-table-buttons">
        <button type="button" data-testid={`table-${id}-addrow`} disabled={columns.length === 0 || table.rows.length >= spec.maxRows} onClick={addRow}>
          {t('part.table.addRow')}
        </button>
        {spec.freeColumns && (
          <>
            <input
              value={newColumn}
              placeholder={t('part.table.columnName')}
              data-testid={`table-${id}-newcol`}
              onChange={(e) => setNewColumn(e.target.value)}
            />
            <button type="button" data-testid={`table-${id}-addcol`} onClick={addColumn}>
              {t('part.table.addColumn')}
            </button>
          </>
        )}
        {onImportCsv && (
          <>
            <button type="button" data-testid={`table-${id}-import`} onClick={() => file.current?.click()}>
              {t('part.table.importCsv')}
            </button>
            <input
              ref={file}
              type="file"
              accept=".csv,.tsv,.txt,text/csv,text/plain"
              style={{ display: 'none' }}
              data-testid={`table-${id}-file`}
              onChange={(e) => void importFile(e.target.files?.[0])}
            />
          </>
        )}
      </div>
      {error && (
        <div className="pm-preview-state pm-state-error" role="alert" data-testid={`table-${id}-error`}>
          <KernelMessageText code="message" message={error} />
        </div>
      )}
    </fieldset>
  );
};

export default TableEditor;
