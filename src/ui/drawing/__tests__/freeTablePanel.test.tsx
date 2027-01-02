// Panel of a free table (W2-6): the cells, the merge of a selected range, widths, the warning about sheets to add.

import React from 'react';
import { act, fireEvent, render, screen } from '@testing-library/react';
import { FreeTablePanel, selectedArea } from '../FreeTablePanel';
import { translate } from '../../app/i18n';
import type { MessageKey } from '../../app/i18n';
import type { Drawing } from '../tools/toolTypes';
import type { FreeTableInfo } from '../../../wasm/bendcore_drawing_api.mjs';

const table: FreeTableInfo = {
  id: 'TB1',
  caption: '',
  cells: [
    ['a', 'b', 'c'],
    ['1', '2', '3'],
    ['4', '5', '6'],
  ],
  headerRows: 1,
  columnWidths: [],
  rowHeights: [],
  rowHeight: 7,
  textHeight: 3.5,
  merges: [],
  align: [],
  placement: 'corner',
  at: [0, 0],
  overflow: 'columns',
  layer: '',
  state: 'ok',
  chunks: [],
};

function show(over: Partial<FreeTableInfo> = {}, sheetsNeeded = 0) {
  const calls: { method: string; args: unknown[] }[] = [];
  const drawing = new Proxy(
    {},
    {
      get: (_t, method: string) => (...args: unknown[]) => {
        calls.push({ method, args });
        return Promise.resolve({});
      },
    },
  ) as unknown as Drawing;
  render(
    <FreeTablePanel
      t={(key: MessageKey, params) => translate('en', key, params)}
      sheetId="S1"
      table={{ ...table, ...over }}
      sheetsNeeded={sheetsNeeded}
      run={(_label, action) => {
        void action(drawing);
        return Promise.resolve(true);
      }}
      onClose={() => undefined}
    />,
  );
  return calls;
}

describe('FreeTablePanel', () => {
  test('a changed cell is one call; an unchanged one none', () => {
    const calls = show();
    const cell = screen.getByTestId('free-table-cell-1-1');
    fireEvent.blur(cell);
    expect(calls).toHaveLength(0);
    fireEvent.change(cell, { target: { value: 'x' } });
    fireEvent.blur(cell);
    expect(calls[0]).toEqual({ method: 'setFreeTableCell', args: ['S1', 'TB1', 1, 1, 'x'] });
  });

  test('a range selected with Shift is merged; merged areas touched by the range are taken whole', () => {
    const calls = show();
    fireEvent.mouseDown(screen.getByTestId('free-table-cell-1-0'));
    fireEvent.mouseDown(screen.getByTestId('free-table-cell-2-1'), { shiftKey: true });
    fireEvent.click(screen.getByTestId('free-table-merge'));
    expect(calls[0]).toEqual({ method: 'mergeFreeTableCells', args: ['S1', 'TB1', { row: 1, col: 0, rows: 2, cols: 2 }] });
    expect(selectedArea({ merges: [{ row: 1, col: 1, rows: 2, cols: 2 }] }, [0, 0], [1, 1])).toEqual({ row: 0, col: 0, rows: 3, cols: 3 });
  });

  test('a width, a removed row and CSV replacement', async () => {
    const calls = show();
    const width = screen.getByTestId('free-table-width-1');
    fireEvent.change(width, { target: { value: '25' } });
    fireEvent.blur(width);
    expect(calls[0]).toEqual({ method: 'setFreeTable', args: ['S1', 'TB1', { columnWidths: [0, 25, 0] }] });
    fireEvent.mouseDown(screen.getByTestId('free-table-cell-2-0'));
    fireEvent.click(screen.getByTestId('free-table-row-remove'));
    expect(calls[1]).toEqual({ method: 'removeFreeTableRows', args: ['S1', 'TB1', 2, 1] });
    fireEvent.change(screen.getByTestId('free-table-csv'), { target: { value: 'x;y' } });
    await act(async () => {
      fireEvent.click(screen.getByTestId('free-table-csv-apply'));
    });
    expect(calls[2]).toEqual({ method: 'setFreeTable', args: ['S1', 'TB1', { csv: 'x;y' }] });
  });

  test('sheets to add are shown with the button that adds one', () => {
    const calls = show({}, 2);
    expect(screen.getByTestId('free-table-sheets').textContent).toContain('sheets to add: 2');
    fireEvent.click(screen.getByTestId('free-table-add-sheet'));
    expect(calls[0]).toEqual({ method: 'addSheet', args: [{}] });
  });
});
