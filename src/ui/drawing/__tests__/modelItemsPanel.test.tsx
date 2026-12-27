// Panel "Model items" (src/ui/drawing/ModelItemsPanel.tsx, W2-5): the items of the model, the typed value goes to the model
// (setModelItemValue), a formula of variables is not editable, "Place" and "Place all" call transferModelItems, the automatic
// dimensioning sends the options, the completeness report lists the operations and what is not checked.

import React from 'react';
import { render, screen, fireEvent, waitFor } from '@testing-library/react';
import { ModelItemsPanel, itemEditable, itemValueText, sortedItems } from '../ModelItemsPanel';
import { defaultToolParams } from '../tools/toolTypes';
import { translate } from '../../app/i18n';
import type { MessageKey } from '../../app/i18n';
import type { CompletenessReport, ModelItemInfo, ModelItemsList, SheetInfo } from '../../../wasm/bendcore_drawing_api.mjs';

const item = (over: Partial<ModelItemInfo>): ModelItemInfo => ({
  id: 'sketch:Outline:c4',
  kind: 'sketchDimension',
  nodeId: 'Outline',
  key: 'c4',
  label: 'Outline: distance 100',
  value: 100,
  scale: 1,
  expression: 'L',
  variable: 'L',
  variables: ['L'],
  dimension: 'horizontal',
  hasGeometry: true,
  note: '',
  ...over,
});

const list: ModelItemsList = {
  items: [
    item({}),
    item({ id: 'sketch:HoleSketch:p1x', key: 'p1x', nodeId: 'HoleSketch', label: 'HoleSketch: point 2 X 85', value: 85, expression: 'L - 15', variable: null }),
    item({ id: 'feature:Body:thickness', kind: 'featureParameter', nodeId: 'Body', key: 'thickness', label: 'Body: thickness 1', value: 1, expression: '1', variable: null, variables: [], dimension: null, hasGeometry: false, note: 'unsupported-parameter' }),
    item({ id: 'variable:L', kind: 'variable', nodeId: null, key: 'L', label: 'variable L = 100', value: 100, expression: '100', variable: null, variables: [], dimension: null, hasGeometry: false, note: 'variable' }),
  ],
  features: [],
};

const sheet = {
  id: 'S1',
  views: [{ id: 'F', label: '' }, { id: 'T', label: '' }],
  dimensions: [{ id: 'D1', source: { kind: 'sketchDimension', nodeId: 'Outline', key: 'c4' } }],
} as unknown as SheetInfo;

function setup(over: { drawing?: Record<string, (...a: unknown[]) => unknown> } = {}) {
  const calls: { method: string; args: unknown[] }[] = [];
  const labels: string[] = [];
  const drawing = new Proxy(
    {},
    {
      get: (_t, method: string) => (...args: unknown[]) => {
        calls.push({ method, args });
        if (over.drawing?.[method]) return over.drawing[method](...args);
        if (method === 'transferModelItems') return Promise.resolve({ warnings: [], dangling: [], transferred: [], skipped: [{ item: 'sketch:HoleSketch:p1x', reason: 'not-shown', text: '' }] });
        if (method === 'autoDimension') return Promise.resolve({ warnings: [], dangling: [], dimensions: [], items: [], skipped: [{ item: 'overall width', reason: 'no-supports', text: '' }] });
        return Promise.resolve({ warnings: [], dangling: [], ignored: [] });
      },
    },
  );
  const run = (label: string, action: (d: never) => unknown) => {
    labels.push(label);
    return Promise.resolve(action(drawing as never)).then(
      () => true,
      () => false,
    );
  };
  let params = defaultToolParams('A');
  const ui = render(
    <ModelItemsPanel
      sheet={sheet}
      list={list}
      view="T"
      setView={() => undefined}
      params={params}
      setParams={(patch) => {
        params = { ...params, ...patch };
      }}
      run={run}
      t={(key: MessageKey, p) => translate('en', key, p)}
    />,
  );
  return { calls, labels, ui, getParams: () => params };
}

describe('model items panel helpers', () => {
  test('values, editability and the groups of the list', () => {
    expect(itemValueText(item({ value: 12.34567 }))).toBe('12.346');
    expect(itemValueText(item({ value: 30, dimension: 'angle' }))).toBe('30°');
    expect(itemEditable(item({}))).toBe(true); // exactly a variable
    expect(itemEditable(list.items[1])).toBe(false); // a formula of a variable
    expect(itemEditable(list.items[2])).toBe(true); // a number
    expect(itemEditable(list.items[3])).toBe(true); // a variable
    const g = sortedItems(list);
    expect(g.geometry.map((i) => i.id)).toEqual(['sketch:Outline:c4', 'sketch:HoleSketch:p1x']);
    expect(g.other.map((i) => i.id)).toEqual(['feature:Body:thickness']);
    expect(g.variables.map((i) => i.id)).toEqual(['variable:L']);
  });
});

describe('model items panel', () => {
  test('lists the items, marks the placed one, locks a formula', () => {
    setup();
    expect(screen.getByTestId('model-item-sketch:Outline:c4').getAttribute('data-placed')).toBe('true');
    expect(screen.getByTestId('model-item-sketch:HoleSketch:p1x').getAttribute('data-placed')).toBe('false');
    expect((screen.getByTestId('model-item-value-sketch:HoleSketch:p1x') as HTMLInputElement).disabled).toBe(true);
    expect(screen.getByText(/The formula "L - 15" uses the variables L: change a variable/)).toBeTruthy();
    expect((screen.getByTestId('model-item-place-sketch:Outline:c4') as HTMLButtonElement).disabled).toBe(true); // already on the sheet
    expect((screen.getByTestId('model-item-place-sketch:HoleSketch:p1x') as HTMLButtonElement).disabled).toBe(false);
  });

  test('the typed value goes to the model', async () => {
    const { calls, labels } = setup();
    const input = screen.getByTestId('model-item-value-sketch:Outline:c4') as HTMLInputElement;
    expect((screen.getByTestId('model-item-apply-sketch:Outline:c4') as HTMLButtonElement).disabled).toBe(true); // nothing typed
    fireEvent.change(input, { target: { value: '110' } });
    fireEvent.click(screen.getByTestId('model-item-apply-sketch:Outline:c4'));
    await waitFor(() => expect(calls.some((c) => c.method === 'setModelItemValue')).toBe(true));
    expect(calls.find((c) => c.method === 'setModelItemValue')!.args).toEqual(['sketch:Outline:c4', '110']);
    expect(labels[0]).toBe('Value of "Outline: distance 100" in the model: 110');
  });

  test('Place and Place all send the view; the skipped items come with the reason', async () => {
    const { calls } = setup();
    fireEvent.click(screen.getByTestId('model-item-place-sketch:HoleSketch:p1x'));
    await waitFor(() => expect(calls.length).toBe(1));
    expect(calls[0]).toEqual({ method: 'transferModelItems', args: ['S1', { views: ['T'], items: ['sketch:HoleSketch:p1x'], offset: 10 }] });
    fireEvent.click(screen.getByTestId('model-items-place-all'));
    await waitFor(() => expect(calls.length).toBe(2));
    expect(calls[1].args[1]).toEqual({ views: ['T'], items: undefined, offset: 10 });
    await waitFor(() => expect(screen.getByTestId('model-items-skipped')).toBeTruthy());
    expect(screen.getByTestId('model-items-skipped').textContent).toContain('no view of the sheet shows the dimension at its true size');
  });

  test('automatic dimensioning sends the options', async () => {
    const { calls } = setup();
    fireEvent.change(screen.getByTestId('auto-positions'), { target: { value: 'table' } });
    fireEvent.click(screen.getByTestId('auto-hole-notes'));
    fireEvent.click(screen.getByTestId('auto-dimension'));
    await waitFor(() => expect(calls.some((c) => c.method === 'autoDimension')).toBe(true));
    const call = calls.find((c) => c.method === 'autoDimension')!;
    expect(call.args[0]).toBe('S1');
    expect(call.args[1]).toBe('T');
    await waitFor(() => expect(screen.getByTestId('auto-skipped').textContent).toContain('supports not found'));
  });

  test('the completeness report names the operations, what is not checked, and ignores one', async () => {
    const report: CompletenessReport = {
      missing: [{ feature: 'Holes', type: 'Hole', label: 'Holes', text: '' }],
      withoutModelItem: ['D9'],
      ignored: [],
      notChecked: ['tolerances', 'roughness', 'assembly', 'sufficiency'],
    };
    const { calls } = setup({ drawing: { completenessReport: () => Promise.resolve(report) } });
    fireEvent.click(screen.getByTestId('completeness-check'));
    await waitFor(() => expect(screen.getByTestId('completeness-report')).toBeTruthy());
    expect(screen.getByTestId('completeness-missing').textContent).toContain('Holes');
    expect(screen.getByTestId('completeness-handmade').textContent).toContain('D9');
    expect(screen.getByTestId('completeness-not-checked').textContent).toContain('tolerances, roughness, assembly, technological sufficiency of the dimensions');
    fireEvent.click(screen.getByTestId('completeness-ignore-Holes'));
    await waitFor(() => expect(calls.some((c) => c.method === 'setCompletenessIgnored')).toBe(true));
    expect(calls.find((c) => c.method === 'setCompletenessIgnored')!.args).toEqual(['S1', ['Holes']]);
  });
});
