// "Edit in place" button of a subassembly in the assembly tree (docs/assembly/ASSEMBLY_DOCUMENT.md,
// section 17): shown only for subassemblies whose definition is editable; RU and EN.

import React from 'react';
import { fireEvent, render, screen } from '@testing-library/react';
import AssemblyTree from '../AssemblyTree';
import { I18nContext, translate } from '../../app/i18n';
import type { I18n, Lang } from '../../app/i18n';
import type { AssemblyState, OccurrenceInfo } from '../../../wasm/bendcore_assembly_api.mjs';

const placement = { position: [0, 0, 0], rotation: [0, 0, 0, 1] } as unknown as OccurrenceInfo['placement'];

const occurrence = (over: Partial<OccurrenceInfo>): OccurrenceInfo =>
  ({ id: 1, name: 'A', definition: 1, kind: 'part', placement, fixed: false, suppressed: false, designation: '', color: null, pattern: null, ...over }) as OccurrenceInfo;

function state(editable: boolean): AssemblyState {
  const sub = occurrence({ id: 4, name: 'Привод', definition: 4, kind: 'assembly', flexible: false, children: [], dof: 0 });
  const part = occurrence({ id: 5, name: 'Рычаг', definition: 5 });
  return {
    occurrences: [sub, part],
    definitions: [{ id: 4, editable }, { id: 5, editable: false }],
    mates: [],
    patterns: [],
    sensors: [],
  } as unknown as AssemblyState;
}

function renderTree(lang: Lang, editable: boolean, onEditSubassembly?: (id: number) => void) {
  const i18n: I18n = { lang, setLang: () => undefined, t: (k, p) => translate(lang, k, p) };
  return render(
    <I18nContext.Provider value={i18n}>
      <AssemblyTree
        state={state(editable)}
        selectedComponent={null}
        onSelectComponent={() => undefined}
        onSetFixed={() => undefined}
        onSetSuppressed={() => undefined}
        onRemoveComponent={() => undefined}
        onSelectMate={() => undefined}
        onSuppressMate={() => undefined}
        onRemoveMate={() => undefined}
        onRemovePattern={() => undefined}
        onEditSubassembly={onEditSubassembly}
      />
    </I18nContext.Provider>,
  );
}

describe('assembly tree: edit a subassembly in place', () => {
  it('offers the button for an editable subassembly only and passes the occurrence', () => {
    const onEdit = jest.fn();
    renderTree('ru', true, onEdit);
    expect(screen.getByTestId('edit-in-place-4').textContent).toBe('Править');
    expect(screen.queryByTestId('edit-in-place-5')).toBeNull();
    fireEvent.click(screen.getByTestId('edit-in-place-4'));
    expect(onEdit).toHaveBeenCalledWith(4);
  });

  it('hides the button for a read-only subassembly and speaks English', () => {
    renderTree('en', false, jest.fn());
    expect(screen.queryByTestId('edit-in-place-4')).toBeNull();
  });

  it('shows the English label', () => {
    renderTree('en', true, jest.fn());
    expect(screen.getByTestId('edit-in-place-4').textContent).toBe('Edit');
  });
});
