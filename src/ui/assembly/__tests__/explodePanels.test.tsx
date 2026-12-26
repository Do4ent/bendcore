// Exploded-view panel and display-state panel (docs/ui/ASSEMBLY_UI.md): step kinds with their fields,
// the new view handed to the page with angles in degrees, automatic explode, the animation controls,
// the display-state entries for the selected component; RU and EN.

import React from 'react';
import { fireEvent, render, screen } from '@testing-library/react';
import { ExplodePanel } from '../AssemblyPanels';
import { DisplayStatesPanel } from '../DisplayStatesPanel';
import { I18nContext, translate } from '../../app/i18n';
import type { I18n, Lang } from '../../app/i18n';
import type { AssemblyState } from '../../../wasm/bendcore_assembly_api.mjs';

const state = {
  occurrences: [
    { id: 1, name: 'Корпус', children: [] },
    { id: 2, name: 'Крышка', children: [] },
  ],
  explodedViews: [
    { name: 'Вид 1', steps: [{}, {}], sequential: true, showLines: true, fullProgress: 2, animation: { duration: 4, easing: 'easeInOut' } },
  ],
  displayStates: [{ name: 'Серый', entries: [{ path: [], opacity: 0.4 }, { path: [2], visible: false }] }],
  activeDisplayState: 'Серый',
} as unknown as AssemblyState;

function wrap(lang: Lang, node: React.ReactElement) {
  const i18n: I18n = { lang, setLang: () => undefined, t: (k, p) => translate(lang, k, p) };
  return render(<I18nContext.Provider value={i18n}>{node}</I18nContext.Provider>);
}

const noop = () => undefined;

describe('ExplodePanel', () => {
  it('builds a rotation step in degrees and hands the view over', () => {
    const onAddView = jest.fn();
    wrap(
      'ru',
      <ExplodePanel state={state} view={null} progress={0} selectedComponent={2} onSelectView={noop} onProgress={noop} onAddView={onAddView} onRemoveView={noop} />,
    );
    fireEvent.change(screen.getByTestId('explode-kind'), { target: { value: 'rotate' } });
    fireEvent.change(screen.getByTestId('explode-angle'), { target: { value: '120' } });
    fireEvent.change(screen.getByTestId('explode-pivot-x'), { target: { value: '10' } });
    fireEvent.change(screen.getByTestId('explode-direction'), { target: { value: '+Y' } });
    fireEvent.change(screen.getByTestId('explode-distance'), { target: { value: '5' } });
    fireEvent.click(screen.getByTestId('explode-add-step'));
    fireEvent.click(screen.getByTestId('explode-sequential'));
    fireEvent.click(screen.getByTestId('explode-create'));
    expect(onAddView).toHaveBeenCalledWith({
      name: 'Разнесённый вид',
      sequential: false,
      steps: [{ occurrences: [2], kind: 'rotate', pivot: [10, 0, 0], axis: [0, 1, 0], angle: 120, distance: 5 }],
    });
  });

  it('builds a radial step and a linear step; the pivot only for the non-linear kinds', () => {
    const onAddView = jest.fn();
    wrap(
      'en',
      <ExplodePanel state={state} view={null} progress={0} selectedComponent={1} onSelectView={noop} onProgress={noop} onAddView={onAddView} onRemoveView={noop} />,
    );
    expect(screen.queryByTestId('explode-pivot-x')).toBeNull();
    fireEvent.click(screen.getByTestId('explode-add-step'));
    fireEvent.change(screen.getByTestId('explode-kind'), { target: { value: 'radial' } });
    expect(screen.getByTestId('explode-pivot-x')).toBeTruthy();
    expect(screen.queryByTestId('explode-angle')).toBeNull();
    fireEvent.click(screen.getByTestId('explode-add-step'));
    fireEvent.click(screen.getByTestId('explode-create'));
    const view = onAddView.mock.calls[0][0];
    expect(view.steps[0]).toEqual({ occurrences: [1], kind: 'linear', direction: [0, 0, 1], distance: 50 });
    expect(view.steps[1]).toEqual({ occurrences: [1], kind: 'radial', pivot: [0, 0, 0], axis: [0, 0, 1], distance: 50, reference: 'massCenter' });
  });

  it('automatic explode, animation and the lines of the shown view', () => {
    const onAutoView = jest.fn();
    const onPlay = jest.fn();
    const onShowLines = jest.fn();
    const onAnimation = jest.fn();
    wrap(
      'ru',
      <ExplodePanel
        state={state}
        view={0}
        progress={0.5}
        selectedComponent={null}
        onSelectView={noop}
        onProgress={noop}
        onAddView={noop}
        onRemoveView={noop}
        onAutoView={onAutoView}
        onPlay={onPlay}
        onShowLines={onShowLines}
        onAnimation={onAnimation}
      />,
    );
    fireEvent.change(screen.getByTestId('explode-gap'), { target: { value: '12' } });
    fireEvent.click(screen.getByTestId('explode-auto-mates'));
    expect(onAutoView).toHaveBeenCalledWith({ mode: 'mates', gap: 12, distance: 50, pivot: [0, 0, 0], axis: [0, 0, 1], avoidCollisions: true });
    fireEvent.click(screen.getByTestId('explode-auto-radial'));
    expect(onAutoView.mock.calls[1][0].mode).toBe('radial');
    fireEvent.click(screen.getByTestId('explode-play'));
    fireEvent.click(screen.getByTestId('explode-play-assemble'));
    expect(onPlay.mock.calls).toEqual([['explode'], ['assemble']]);
    fireEvent.click(screen.getByTestId('explode-lines'));
    expect(onShowLines).toHaveBeenCalledWith(0, false);
    fireEvent.change(screen.getByTestId('explode-duration'), { target: { value: '6' } });
    fireEvent.blur(screen.getByTestId('explode-duration'));
    expect(onAnimation).toHaveBeenCalledWith(0, { duration: 6, easing: 'easeInOut' });
    // The slider ranges over the full progress of the view.
    expect((screen.getByTestId('explode-slider') as HTMLInputElement).max).toBe('2');
  });
});

describe('DisplayStatesPanel', () => {
  const handlers = () => ({ onAdd: jest.fn(), onSet: jest.fn(), onRemove: jest.fn(), onActivate: jest.fn() });

  it('adds an entry for the selected component to the active state', () => {
    const h = handlers();
    wrap('en', <DisplayStatesPanel state={state} selectedPath={[1]} disabled={false} {...h} />);
    fireEvent.change(screen.getByTestId('display-visible'), { target: { value: 'hide' } });
    fireEvent.click(screen.getByTestId('display-use-opacity'));
    fireEvent.change(screen.getByTestId('display-opacity'), { target: { value: '0.25' } });
    fireEvent.change(screen.getByTestId('display-style'), { target: { value: 'wireframe' } });
    fireEvent.click(screen.getByTestId('display-apply'));
    expect(h.onSet).toHaveBeenCalledWith('Серый', {
      name: 'Серый',
      entries: [{ path: [], opacity: 0.4 }, { path: [2], visible: false }, { path: [1], visible: false, opacity: 0.25, style: 'wireframe' }],
    });
  });

  it('adds, activates and removes states; the entry for the whole assembly without a selection', () => {
    const h = handlers();
    wrap('ru', <DisplayStatesPanel state={state} selectedPath={null} disabled={false} {...h} />);
    fireEvent.change(screen.getByTestId('display-state-name'), { target: { value: 'Каркас' } });
    fireEvent.click(screen.getByTestId('display-state-add'));
    expect(h.onAdd).toHaveBeenCalledWith('Каркас');
    fireEvent.click(screen.getByTestId('display-state-none'));
    expect(h.onActivate).toHaveBeenCalledWith('');
    fireEvent.click(screen.getByTestId('display-state-remove-0'));
    expect(h.onRemove).toHaveBeenCalledWith('Серый');
    fireEvent.click(screen.getByTestId('display-style'));
    fireEvent.change(screen.getByTestId('display-style'), { target: { value: 'hiddenLinesVisible' } });
    fireEvent.click(screen.getByTestId('display-apply'));
    expect(h.onSet.mock.calls[0][1].entries[2]).toEqual({ path: [], style: 'hiddenLinesVisible' });
    expect(screen.getByTestId('display-entries').textContent).toContain('Крышка');
  });

  it('disabled while a drag is running', () => {
    const h = handlers();
    wrap('en', <DisplayStatesPanel state={state} selectedPath={null} disabled={true} {...h} />);
    expect((screen.getByTestId('display-apply') as HTMLButtonElement).disabled).toBe(true);
    expect((screen.getByTestId('display-state-add') as HTMLButtonElement).disabled).toBe(true);
  });
});
