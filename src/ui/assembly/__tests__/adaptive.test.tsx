// Adaptive parts and cycles (docs/assembly/IN_CONTEXT.md, sections 9 and 10): the logic of the bounds and the
// chain, the adaptive icon of the tree, the flag in the panel of the part being edited, the cycle notice; RU and EN.

import React from 'react';
import { fireEvent, render, screen } from '@testing-library/react';
import AssemblyTree from '../AssemblyTree';
import { ContextPanel } from '../ContextPanel';
import type { ContextPanelProps } from '../ContextPanel';
import { I18nContext, translate } from '../../app/i18n';
import type { I18n, Lang } from '../../app/i18n';
import { adaptiveBounds, adaptiveParts, adaptiveText, cycleText } from '../inContext';
import type { AssemblyState, DependencyCycleInfo, OccurrenceInfo } from '../../../wasm/bendcore_assembly_api.mjs';

const placement = { position: [0, 0, 0], rotation: [0, 0, 0, 1] } as unknown as OccurrenceInfo['placement'];
const occurrence = (over: Partial<OccurrenceInfo>): OccurrenceInfo =>
  ({ id: 1, name: 'A', definition: 1, kind: 'part', placement, fixed: false, suppressed: false, designation: '', color: null, pattern: null, ...over }) as OccurrenceInfo;

const cycle: DependencyCycleInfo = {
  message: 'dependency cycle: ...',
  chain: [
    { provider: 6, providerName: 'Проушина', dependent: 5, dependentName: 'Шток', kind: 'adaptive', reference: 'L', description: '' },
    { provider: 5, providerName: 'Шток', dependent: 6, dependentName: 'Проушина', kind: 'externalReference', reference: 'ExtRef001', description: '' },
  ],
};

function state(over: Partial<AssemblyState> = {}): AssemblyState {
  return {
    occurrences: [occurrence({ id: 5, name: 'Шток', definition: 5 }), occurrence({ id: 6, name: 'Проушина', definition: 6 })],
    definitions: [
      { id: 5, name: 'Шток', hasPartDocument: true, adaptive: [{ variable: 'L', value: 50, min: 1, max: 500 }] },
      { id: 6, name: 'Проушина', hasPartDocument: false, adaptive: [] },
    ],
    mates: [],
    patterns: [],
    sensors: [],
    externalLinks: [],
    dependencyCycle: null,
    context: null,
    ...over,
  } as unknown as AssemblyState;
}

const i18nOf = (lang: Lang): I18n => ({ lang, setLang: () => undefined, t: (k, p) => translate(lang, k, p) });

function renderTree(lang: Lang, s: AssemblyState) {
  return render(
    <I18nContext.Provider value={i18nOf(lang)}>
      <AssemblyTree
        state={s}
        selectedComponent={null}
        onSelectComponent={() => undefined}
        onSetFixed={() => undefined}
        onSetSuppressed={() => undefined}
        onRemoveComponent={() => undefined}
        onSelectMate={() => undefined}
        onSuppressMate={() => undefined}
        onRemoveMate={() => undefined}
        onRemovePattern={() => undefined}
      />
    </I18nContext.Provider>,
  );
}

function panelProps(s: AssemblyState, over: Partial<ContextPanelProps> = {}): ContextPanelProps {
  const none = () => undefined;
  return {
    state: s,
    occurrence: null,
    target: 'base',
    onTarget: none,
    picks: {},
    edges: [],
    onCreate: none,
    onOpen: none,
    onClose: none,
    onRebuild: none,
    onSolveAdaptive: none,
    onAdaptive: none,
    onVariable: none,
    onBindLength: none,
    onRefresh: none,
    onAddLink: none,
    onLink: none,
    onUpTo: none,
    onDatum: none,
    onProject: none,
    ...over,
  } as ContextPanelProps;
}

function renderPanel(lang: Lang, props: ContextPanelProps) {
  return render(
    <I18nContext.Provider value={i18nOf(lang)}>
      <ContextPanel {...props} />
    </I18nContext.Provider>,
  );
}

const editing = (adaptive: boolean) =>
  state({
    context: {
      definition: 5,
      occurrence: 5,
      name: 'Шток',
      dirty: false,
      canUndo: false,
      canRedo: false,
      features: [{ id: 'Extrude1', type: 'Extrude', label: 'Extrude1', state: 'ok', parameters: {}, options: {}, messages: [] }],
      links: [],
      variables: [{ name: 'L', expression: '30', value: 30, adaptive, min: adaptive ? 1 : null, max: adaptive ? 500 : null }],
      volume: 100,
    },
  } as unknown as Partial<AssemblyState>);

describe('adaptive logic', () => {
  it('reads the bounds of the two fields', () => {
    expect(adaptiveBounds('', '')).toEqual({});
    expect(adaptiveBounds('1,5', ' 200 ')).toEqual({ min: 1.5, max: 200 });
    expect(adaptiveBounds('x', '')).toBeNull();
    expect(adaptiveBounds('10', '5')).toBeNull();
  });
  it('lists the adaptive parts and their values', () => {
    const parts = adaptiveParts(state());
    expect(parts).toHaveLength(1);
    expect(parts[0]!.name).toBe('Шток');
    expect(adaptiveText(parts[0]!.parameters)).toBe('L = 50');
    expect(adaptiveText([{ variable: 'W', value: null, min: null, max: null }])).toBe('W');
  });
  it('writes the chain of a cycle', () => {
    expect(cycleText(cycle)).toBe('Проушина → Шток → Проушина');
    expect(cycleText(null)).toBe('');
  });
});

describe('adaptive part in the tree', () => {
  it('shows the adaptive icon with the value in RU and EN', () => {
    const ru = renderTree('ru', state());
    expect(screen.getByTestId('adaptive-5').getAttribute('data-adaptive')).toBe('L');
    expect(screen.getByTestId('adaptive-5').getAttribute('title')).toContain('Адаптивная деталь');
    expect(screen.getByTestId('adaptive-5').getAttribute('title')).toContain('L = 50');
    expect(screen.queryByTestId('adaptive-6')).toBeNull();
    ru.unmount();
    renderTree('en', state());
    expect(screen.getByTestId('adaptive-5').getAttribute('title')).toContain('Adaptive part');
  });
});

describe('panel: adaptive flag, solve button, cycle', () => {
  it('flags a variable adaptive with its bounds and removes the flag', () => {
    const onAdaptive = jest.fn();
    renderPanel('ru', panelProps(editing(false), { onAdaptive }));
    const box = screen.getByTestId('context-adaptive-L') as HTMLInputElement;
    expect(box.checked).toBe(false);
    fireEvent.click(box);
    expect(onAdaptive).toHaveBeenLastCalledWith('L', true, {});
  });
  it('shows the bounds of an adaptive variable and passes a change on blur', () => {
    const onAdaptive = jest.fn();
    renderPanel('en', panelProps(editing(true), { onAdaptive }));
    expect((screen.getByTestId('context-adaptive-L') as HTMLInputElement).checked).toBe(true);
    const max = screen.getByTestId('context-adaptive-max-L') as HTMLInputElement;
    expect(max.value).toBe('500');
    fireEvent.change(max, { target: { value: '80' } });
    fireEvent.blur(max);
    expect(onAdaptive).toHaveBeenLastCalledWith('L', true, { min: 1, max: 80 });
    fireEvent.click(screen.getByTestId('context-adaptive-L'));
    expect(onAdaptive).toHaveBeenLastCalledWith('L', false, { min: 1, max: 80 });
  });
  it('adds a variable and binds the length of the extrusion', () => {
    const onVariable = jest.fn();
    const onBindLength = jest.fn();
    renderPanel('ru', panelProps(editing(false), { onVariable, onBindLength }));
    fireEvent.change(screen.getByTestId('context-var-name'), { target: { value: 'D' } });
    fireEvent.change(screen.getByTestId('context-var-value'), { target: { value: '12' } });
    fireEvent.click(screen.getByTestId('context-var-add'));
    expect(onVariable).toHaveBeenCalledWith('D', '12');
    fireEvent.click(screen.getByTestId('context-var-bind-L'));
    expect(onBindLength).toHaveBeenCalledWith('Extrude1', 'L');
  });
  it('lists the adaptive parts and enables the solve and rebuild buttons', () => {
    const onSolve = jest.fn();
    renderPanel('ru', panelProps(state(), { onSolveAdaptive: onSolve }));
    expect(screen.getByTestId('adaptive-part-5').textContent).toContain('L = 50');
    fireEvent.click(screen.getByTestId('context-solve-adaptive'));
    expect(onSolve).toHaveBeenCalled();
    expect(screen.getByTestId('context-rebuild')).not.toBeDisabled();
  });
  it('disables the buttons when nothing is adaptive or stale', () => {
    renderPanel('en', panelProps(state({ definitions: [{ id: 5, name: 'A', adaptive: [] }] } as unknown as Partial<AssemblyState>)));
    expect(screen.getByTestId('context-solve-adaptive')).toBeDisabled();
    expect(screen.getByTestId('context-rebuild')).toBeDisabled();
  });
  it('shows the cycle with its chain and the steps in RU and EN', () => {
    const ru = renderPanel('ru', panelProps(state({ dependencyCycle: cycle })));
    const notice = screen.getByTestId('context-cycle');
    expect(notice.getAttribute('data-chain')).toBe('Проушина → Шток → Проушина');
    expect(notice.textContent).toContain('Цикл зависимостей: Проушина → Шток → Проушина');
    expect(screen.getByTestId('context-cycle-step-0').textContent).toContain('подбирает параметр «L»');
    expect(screen.getByTestId('context-cycle-step-1').textContent).toContain('внешняя ссылка ExtRef001');
    ru.unmount();
    renderPanel('en', panelProps(state({ dependencyCycle: cycle })));
    expect(screen.getByTestId('context-cycle').textContent).toContain('Dependency cycle: Проушина → Шток → Проушина');
    expect(screen.getByTestId('context-cycle-step-0').textContent).toContain('adapts its parameter "L"');
  });
  it('shows no cycle notice without a cycle', () => {
    renderPanel('ru', panelProps(state()));
    expect(screen.queryByTestId('context-cycle')).toBeNull();
  });
});
