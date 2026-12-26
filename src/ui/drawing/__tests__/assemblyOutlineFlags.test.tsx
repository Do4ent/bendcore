// Panel flags "fasteners" and "springs" of an assembly view (docs/ui/DRAWING_UI.md): shown only where the view can
// carry them, reflect the state of the view, send the toggled flag, texts in both languages.

import React from 'react';
import { render, screen, fireEvent } from '@testing-library/react';
import { AssemblyOutlineFlags, showsOutlineFlags } from '../AssemblyOutlineFlags';
import { translate } from '../../app/i18n';
import type { MessageKey } from '../../app/i18n';

const en = (key: MessageKey) => translate('en', key);

describe('assembly outline flags', () => {
  test('shown for assembly views except detail, axonometric and flat', () => {
    for (const kind of ['base', 'projected', 'section', 'auxiliary']) expect(showsOutlineFlags('assembly', kind)).toBe(true);
    for (const kind of ['detail', 'axonometric', 'flat']) expect(showsOutlineFlags('assembly', kind)).toBe(false);
    expect(showsOutlineFlags('part', 'base')).toBe(false);
  });

  test('check boxes show the state of the view and send the toggled flag', () => {
    const toggled: string[] = [];
    const { rerender } = render(<AssemblyOutlineFlags t={en} fasteners={false} springs={true} onToggle={(f) => toggled.push(f)} />);
    const fasteners = screen.getByTestId('view-fasteners') as HTMLInputElement;
    const springs = screen.getByTestId('view-springs') as HTMLInputElement;
    expect(fasteners.checked).toBe(false);
    expect(springs.checked).toBe(true);
    fireEvent.click(fasteners);
    fireEvent.click(springs);
    expect(toggled).toEqual(['fasteners', 'springs']);
    rerender(<AssemblyOutlineFlags t={en} fasteners={true} springs={false} onToggle={() => undefined} />);
    expect((screen.getByTestId('view-fasteners') as HTMLInputElement).checked).toBe(true);
    expect((screen.getByTestId('view-springs') as HTMLInputElement).checked).toBe(false);
  });

  test('every message exists in Russian and English and differs between them', () => {
    for (const key of ['drawing.fasteners', 'drawing.fastenersHint', 'drawing.springs', 'drawing.springsHint', 'drawing.done.fasteners', 'drawing.done.springs'] as MessageKey[]) {
      const ru = translate('ru', key);
      const eng = translate('en', key);
      expect(ru.length).toBeGreaterThan(0);
      expect(eng.length).toBeGreaterThan(0);
      expect(ru).not.toBe(eng);
    }
  });
});
