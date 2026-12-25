// Two quick edits of the configuration table, made before the new table reaches the panel, both stay.
import React from 'react';
import { fireEvent, render, screen } from '@testing-library/react';
import { I18nContext, translate } from '../../app/i18n';
import type { I18n } from '../../app/i18n';
import AssemblyConfigurationPanel from '../AssemblyConfigurationPanel';
import { assemblyTableInput } from '../configurationTable';
import type { AssemblyTableEdit, AssemblyTableInput } from '../configurationTable';
import type { AssemblyConfigurationTableInfo, AssemblyState } from '../../../wasm/bendcore_assembly_api.mjs';

const table = {
  columns: [
    { kind: 'mateValue', target: 1, title: 'mate:#1', unit: 'mm' },
    { kind: 'mateValue', target: 2, title: 'mate:#2', unit: 'mm' },
  ],
  rows: [
    { designation: '-01', name: 'a', cells: ['1', '2'], fullDesignation: 'A-01' },
    { designation: '-02', name: 'b', cells: ['3', '4'], fullDesignation: 'A-02' },
  ],
  base: ['0', '0'],
  active: '',
  designation: '',
} as unknown as AssemblyConfigurationTableInfo;

const state = {
  occurrences: [],
  mates: [],
  definitions: [],
  patterns: [],
  assemblyFeatures: [],
  history: { canUndo: false },
  dragging: null,
} as unknown as AssemblyState;

function renderPanel() {
  const edits: AssemblyTableEdit[] = [];
  const i18n: I18n = { lang: 'ru', setLang: () => undefined, t: (k, p) => translate('ru', k, p) };
  render(
    <I18nContext.Provider value={i18n}>
      <AssemblyConfigurationPanel
        table={table}
        state={state}
        activation={null}
        disabled={false}
        onSetTable={(e) => edits.push(e)}
        onActivate={() => undefined}
        onUndo={() => undefined}
        onImportCsv={() => undefined}
        onExportCsv={() => undefined}
      />
    </I18nContext.Provider>,
  );
  // The queue of the page: every edit is applied to the result of the previous one.
  const result = (): AssemblyTableInput => edits.reduce((t, e) => e(t), assemblyTableInput(table));
  return { result };
}

const type = (testid: string, value: string) => {
  const input = screen.getByTestId(testid);
  fireEvent.change(input, { target: { value } });
  fireEvent.blur(input);
};

describe('assembly configuration edits', () => {
  it('keeps two cell edits made from the same table', () => {
    const { result } = renderPanel();
    type('asm-config-cell-0-0', '10');
    type('asm-config-cell-0-1', '20');
    type('asm-config-name-1', 'c');
    expect(result().rows[0].cells).toEqual(['10', '20']);
    expect(result().rows[1].name).toBe('c');
  });

  it('finds a renamed row and addresses rows and columns after a removal', () => {
    const { result } = renderPanel();
    type('asm-config-designation-1', '-05');
    type('asm-config-cell-1-1', '40');
    fireEvent.click(screen.getByTestId('asm-config-remove-row-0'));
    fireEvent.click(screen.getByTestId('asm-config-remove-col-0'));
    type('asm-config-cell-1-1', '41');
    expect(result().rows).toEqual([{ designation: '-05', name: 'b', cells: ['41'] }]);
    expect(result().columns).toEqual([{ kind: 'mateValue', target: 2 }]);
  });
});
