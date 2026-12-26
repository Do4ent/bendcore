/**
 * Panel "Состояния отображения" of the assembly page (docs/ui/ASSEMBLY_UI.md): named sets of the
 * visibility, colour, opacity and style of components. A state does not depend on the
 * configurations and is saved with the assembly by name. Entries are set for the selected
 * component (and its parts) or, with nothing selected, for the whole assembly; a deeper entry
 * overrides the one above it.
 */

import React, { useState } from 'react';
import type { AssemblyState, DisplayEntry, DisplayState, DisplayStyle } from '../../wasm/bendcore_assembly_api.mjs';
import { useI18n } from '../app/i18n';

export interface DisplayStatesPanelProps {
  state: AssemblyState;
  /** Path of the selected component (top-level id or a nested path); null — none. */
  selectedPath: number[] | null;
  disabled: boolean;
  onAdd(name: string): void;
  onSet(name: string, state: DisplayState): void;
  onRemove(name: string): void;
  onActivate(name: string): void;
}

const STYLES: DisplayStyle[] = ['shaded', 'shadedWithEdges', 'wireframe', 'hiddenLinesRemoved', 'hiddenLinesVisible'];

const hexOf = (c: number[] | null | undefined): string =>
  c ? `#${[c[0], c[1], c[2]].map((v) => Math.round(v * 255).toString(16).padStart(2, '0')).join('')}` : '#808080';

const colorOfHex = (hex: string): number[] => [1, 3, 5].map((i) => parseInt(hex.slice(i, i + 2), 16) / 255).concat([1]);

export const DisplayStatesPanel: React.FC<DisplayStatesPanelProps> = ({ state, selectedPath, disabled, onAdd, onSet, onRemove, onActivate }) => {
  const { t } = useI18n();
  const [name, setName] = useState('');
  const [visible, setVisible] = useState<'keep' | 'show' | 'hide'>('keep');
  const [useColor, setUseColor] = useState(false);
  const [color, setColor] = useState('#c0504d');
  const [useOpacity, setUseOpacity] = useState(false);
  const [opacity, setOpacity] = useState(0.5);
  const [style, setStyle] = useState<'keep' | DisplayStyle>('keep');
  const active = state.displayStates.find((s) => s.name === state.activeDisplayState) ?? null;
  const nameOf = (path: number[]) => {
    if (path.length === 0) return t('assembly.display.wholeAssembly');
    const names: string[] = [];
    let list = state.occurrences;
    for (const id of path) {
      const o = list.find((x) => x.id === id);
      if (!o) return path.join('/');
      names.push(o.name);
      list = o.children ?? [];
    }
    return names.join(' / ');
  };
  const apply = () => {
    if (!active) return;
    const entry: DisplayEntry = { path: selectedPath ?? [] };
    if (visible !== 'keep') entry.visible = visible === 'show';
    if (useColor) entry.color = colorOfHex(color);
    if (useOpacity) entry.opacity = opacity;
    if (style !== 'keep') entry.style = style;
    onSet(active.name, { name: active.name, entries: [...active.entries, entry] });
  };
  return (
    <div className="as-panel" data-testid="display-states-panel">
      <h2>{t('assembly.display.title')}</h2>
      <p className="as-hint">{t('assembly.display.hint')}</p>
      <ul className="as-list">
        <li className={`as-row ${state.activeDisplayState === '' ? 'as-selected' : ''}`}>
          <label className="as-name">
            <input
              type="radio"
              name="as-display-state"
              checked={state.activeDisplayState === ''}
              disabled={disabled}
              data-testid="display-state-none"
              onChange={() => onActivate('')}
            />
            {t('assembly.display.none')}
          </label>
        </li>
        {state.displayStates.map((s, i) => (
          <li key={s.name} className={`as-row ${state.activeDisplayState === s.name ? 'as-selected' : ''}`}>
            <label className="as-name">
              <input
                type="radio"
                name="as-display-state"
                checked={state.activeDisplayState === s.name}
                disabled={disabled}
                data-testid={`display-state-${i}`}
                onChange={() => onActivate(s.name)}
              />
              {s.name}
            </label>
            <span className="as-actions">
              <button type="button" disabled={disabled} data-testid={`display-state-remove-${i}`} onClick={() => onRemove(s.name)} title={t('assembly.display.remove')}>
                ✕
              </button>
            </span>
          </li>
        ))}
      </ul>
      <label className="as-field">
        {t('assembly.display.name')}
        <input value={name} onChange={(e) => setName(e.target.value)} data-testid="display-state-name" />
      </label>
      <button
        type="button"
        disabled={disabled || name.trim() === '' || state.displayStates.some((s) => s.name === name.trim())}
        data-testid="display-state-add"
        onClick={() => {
          onAdd(name.trim());
          setName('');
        }}
      >
        {t('assembly.display.add')}
      </button>
      {active && (
        <>
          <h2>{t('assembly.display.entryFor', { target: selectedPath ? nameOf(selectedPath) : t('assembly.display.wholeAssembly') })}</h2>
          <label className="as-field">
            {t('assembly.display.visibility')}
            <select value={visible} onChange={(e) => setVisible(e.target.value as 'keep' | 'show' | 'hide')} data-testid="display-visible">
              <option value="keep">{t('assembly.display.keep')}</option>
              <option value="show">{t('assembly.display.show')}</option>
              <option value="hide">{t('assembly.display.hide')}</option>
            </select>
          </label>
          <label className="as-field">
            <input type="checkbox" checked={useColor} onChange={(e) => setUseColor(e.target.checked)} data-testid="display-use-color" />
            {t('assembly.display.color')}
            <input type="color" value={color} onChange={(e) => setColor(e.target.value)} data-testid="display-color" />
          </label>
          <label className="as-field">
            <input type="checkbox" checked={useOpacity} onChange={(e) => setUseOpacity(e.target.checked)} data-testid="display-use-opacity" />
            {t('assembly.display.opacity', { value: opacity.toFixed(2) })}
            <input type="range" min={0} max={1} step={0.05} value={opacity} onChange={(e) => setOpacity(Number(e.target.value))} data-testid="display-opacity" />
          </label>
          <label className="as-field">
            {t('assembly.display.style')}
            <select value={style} onChange={(e) => setStyle(e.target.value as 'keep' | DisplayStyle)} data-testid="display-style">
              <option value="keep">{t('assembly.display.keep')}</option>
              {STYLES.map((s) => (
                <option key={s} value={s}>
                  {t(`assembly.display.style.${s}`)}
                </option>
              ))}
            </select>
          </label>
          <button type="button" className="as-primary" disabled={disabled} data-testid="display-apply" onClick={apply}>
            {t('assembly.display.apply')}
          </button>
          <ul className="as-list" data-testid="display-entries">
            {active.entries.map((e, i) => (
              <li key={i} className="as-row">
                <span className="as-name">
                  {nameOf(e.path)}
                  {e.visible === false ? ` · ${t('assembly.display.hide')}` : ''}
                  {e.color ? ` · ${hexOf(e.color)}` : ''}
                  {e.opacity !== null && e.opacity !== undefined ? ` · ${e.opacity}` : ''}
                  {e.style ? ` · ${t(`assembly.display.style.${e.style}`)}` : ''}
                </span>
                <span className="as-actions">
                  <button
                    type="button"
                    disabled={disabled}
                    data-testid={`display-entry-remove-${i}`}
                    onClick={() => onSet(active.name, { name: active.name, entries: active.entries.filter((_, k) => k !== i) })}
                  >
                    ✕
                  </button>
                </span>
              </li>
            ))}
          </ul>
        </>
      )}
    </div>
  );
};

export default DisplayStatesPanel;
