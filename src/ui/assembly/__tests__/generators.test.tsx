/** Panel "Generators": form and diagram logic, calculation before an action, report and export. */

import React from 'react';
import { act, fireEvent, render, screen } from '@testing-library/react';
import type { GeneratorInfo, GeneratorReport } from '../../../wasm/bendcore_assembly_api.mjs';
import { GeneratorsPanel } from '../GeneratorsPanel';
import { diagramPoints, formFromParams, formatReportValue, paramsFromForm } from '../generators';

const text = (s: string) => ({ ru: s, en: s });
const fields: GeneratorInfo['fields'] = [
  { key: 'wire', type: 'number', label: text('Wire'), unit: 'mm', default: 4, options: [] },
  { key: 'state', type: 'choice', label: text('State'), unit: '', default: 'working', options: ['free', 'working'] },
];
const catalog: GeneratorInfo[] = [{ kind: 'spring', title: text('Spring'), fields }, { kind: 'shaft', title: text('Shaft'), fields: [] }];
const report: GeneratorReport = {
  title: { ru: 'Расчёт пружины', en: 'Spring calculation' },
  sections: [{ key: 'load', title: text('Load'), rows: [{ key: 'f2', label: text('F2'), unit: 'N', value: 1177.5, text: '' }] }],
  notes: [{ severity: 'review', text: text('check by a human') }],
  diagrams: [{ key: 'm', title: text('Moment'), unit: 'N·m', x: [0, 1, 2], y: [0, 5, 0] }],
  textExport: { ru: 'Текст', en: 'Text' },
  csvExport: { ru: 'a;b', en: 'a;b' },
};

describe('generator form', () => {
  test('numbers are read with a decimal comma, bad input names the field', () => {
    expect(paramsFromForm(fields, { wire: '4,5', state: 'free' })).toEqual({ params: JSON.stringify({ wire: 4.5, state: 'free' }) });
    expect(paramsFromForm(fields, { wire: '' })).toEqual({ invalid: fields[0] });
    expect(formFromParams(fields, '{"wire":6}')).toEqual({ wire: '6', state: 'working' });
    expect(formatReportValue(1 / 3, '')).toBe('0.333333');
    expect(formatReportValue(null, 'А')).toBe('А');
    expect(diagramPoints([0, 1, 2], [0, 5, 0], 100, 50)).toEqual({ points: '0.0,50.0 50.0,0.0 100.0,50.0', zero: 50, max: 5 });
  });
});

describe('panel', () => {
  const kernel = {
    generatorCatalog: jest.fn().mockResolvedValue(catalog),
    calculateGenerator: jest.fn().mockResolvedValue(report),
  };
  const render_ = async (records: React.ComponentProps<typeof GeneratorsPanel>['records']) => {
    const handlers = { onCreate: jest.fn(), onUpdate: jest.fn(), onDownload: jest.fn() };
    await act(async () => {
      render(<GeneratorsPanel kernel={kernel as never} records={records} {...handlers} />);
    });
    return handlers;
  };

  test('calculates, shows the report and creates', async () => {
    const handlers = await render_([]);
    fireEvent.change(screen.getByTestId('generator-kind'), { target: { value: 'spring' } });
    fireEvent.change(screen.getByTestId('generator-field-wire'), { target: { value: '5' } });
    await act(async () => {
      fireEvent.click(screen.getByTestId('generator-create'));
    });
    const params = JSON.stringify({ wire: 5, state: 'working' });
    expect(kernel.calculateGenerator).toHaveBeenLastCalledWith({ kind: 'spring', params });
    expect(handlers.onCreate).toHaveBeenCalledWith('spring', params);
    expect(screen.getByTestId('generator-row-f2').textContent).toContain('1177.5');
    expect(screen.getByTestId('generator-note-review')).toBeTruthy();
    fireEvent.click(screen.getByTestId('generator-export-text'));
    expect(handlers.onDownload).toHaveBeenCalledWith('spring.txt', 'Текст', 'text/plain');
  });

  test('a stored generator fills the form and is rebuilt; a refusal changes nothing', async () => {
    const handlers = await render_([{ id: 3, kind: 'spring', name: 'Spring 1', occurrence: 1, params: '{"wire":6,"state":"free"}' }]);
    fireEvent.change(screen.getByTestId('generator-record'), { target: { value: '3' } });
    expect((screen.getByTestId('generator-field-wire') as HTMLInputElement).value).toBe('6');
    await act(async () => {
      fireEvent.click(screen.getByTestId('generator-apply'));
    });
    expect(handlers.onUpdate).toHaveBeenCalledWith(3, JSON.stringify({ wire: 6, state: 'free' }));
    kernel.calculateGenerator.mockRejectedValueOnce(new Error('the coils of the model would touch'));
    handlers.onUpdate.mockClear();
    await act(async () => {
      fireEvent.click(screen.getByTestId('generator-apply'));
    });
    expect(handlers.onUpdate).not.toHaveBeenCalled();
    expect(screen.getByTestId('generator-error').textContent).toContain('coils');
  });
});
