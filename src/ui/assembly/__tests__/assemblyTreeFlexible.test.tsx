// Rigid / flexible switch of a subassembly in the assembly tree (docs/assembly/ASSEMBLY_DOCUMENT.md,
// section 16): the mode label, the switch button, the nested pick for exploded-view steps; RU and EN.

import React from 'react';
import { fireEvent, render, screen } from '@testing-library/react';
import AssemblyTree from '../AssemblyTree';
import { I18nContext, translate } from '../../app/i18n';
import type { I18n, Lang } from '../../app/i18n';
import type { AssemblyState, OccurrenceInfo } from '../../../wasm/bendcore_assembly_api.mjs';

const placement = { position: [0, 0, 0], rotation: [0, 0, 0, 1] } as unknown as OccurrenceInfo['placement'];

function occurrence(over: Partial<OccurrenceInfo>): OccurrenceInfo {
  return {
    id: 1,
    name: 'A',
    definition: 1,
    kind: 'part',
    placement,
    fixed: false,
    suppressed: false,
    designation: '',
    color: null,
    pattern: null,
    ...over,
  };
}

function stateWith(flexible: boolean): AssemblyState {
  const rod = occurrence({ id: 3, name: 'Шток', definition: 3 });
  const body = occurrence({ id: 2, name: 'Цилиндр', definition: 2 });
  const sub = occurrence({ id: 4, name: 'Привод', definition: 4, kind: 'assembly', flexible, children: [body, rod], dof: 2 });
  const lever = occurrence({ id: 5, name: 'Рычаг', definition: 5, dof: 1 });
  return { occurrences: [sub, lever], mates: [], patterns: [], sensors: [] } as unknown as AssemblyState;
}

function renderTree(lang: Lang, flexible: boolean, extra: Partial<React.ComponentProps<typeof AssemblyTree>> = {}) {
  const i18n: I18n = { lang, setLang: () => undefined, t: (k, p) => translate(lang, k, p) };
  const props: React.ComponentProps<typeof AssemblyTree> = {
    state: stateWith(flexible),
    selectedComponent: null,
    onSelectComponent: () => undefined,
    onSetFixed: () => undefined,
    onSetSuppressed: () => undefined,
    onRemoveComponent: () => undefined,
    onSelectMate: () => undefined,
    onSuppressMate: () => undefined,
    onRemoveMate: () => undefined,
    onRemovePattern: () => undefined,
    ...extra,
  };
  return render(
    <I18nContext.Provider value={i18n}>
      <AssemblyTree {...props} />
    </I18nContext.Provider>,
  );
}

describe('assembly tree: rigid / flexible subassembly', () => {
  it('shows the mode and switches it for subassemblies only', () => {
    const onSetFlexible = jest.fn();
    renderTree('ru', false, { onSetFlexible });
    expect(screen.getByTestId('mode-4').textContent).toBe('жёсткая');
    expect(screen.getByTestId('mode-4').getAttribute('data-flexible')).toBe('false');
    expect(screen.queryByTestId('mode-5')).toBeNull();
    expect(screen.queryByTestId('flex-5')).toBeNull();
    fireEvent.click(screen.getByTestId('flex-4'));
    expect(onSetFlexible).toHaveBeenCalledWith(4, true);
  });

  it('turns a flexible subassembly back to rigid and speaks English', () => {
    const onSetFlexible = jest.fn();
    renderTree('en', true, { onSetFlexible });
    expect(screen.getByTestId('mode-4').textContent).toBe('flexible');
    expect(screen.getByTestId('flex-4').getAttribute('aria-pressed')).toBe('true');
    expect(screen.getByTestId('flex-4').textContent).toBe('Rigid');
    fireEvent.click(screen.getByTestId('flex-4'));
    expect(onSetFlexible).toHaveBeenCalledWith(4, false);
  });

  it('picks a nested occurrence for the exploded view without leaving the parent selected alone', () => {
    const onSelectComponent = jest.fn();
    const onSelectNested = jest.fn();
    renderTree('ru', true, { onSelectComponent, onSelectNested });
    fireEvent.click(screen.getByTestId('component-4-3'));
    expect(onSelectComponent).toHaveBeenCalledWith(4);
    expect(onSelectNested).toHaveBeenCalledWith([4, 3]);
    fireEvent.click(screen.getByTestId('component-4'));
    expect(onSelectNested).toHaveBeenLastCalledWith(null);
  });
});
