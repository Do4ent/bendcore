/**
 * Panels of the saved sections and measurements (docs/ui/KERNEL_VIEWPORT.md, "Сохранённые сечения
 * и измерения"). Shared by the part and assembly pages: they hold the rows from the kernel and make
 * the calls, the panels only show them. Every edit is a call to the document of the kernel, so it
 * is saved in the file and goes through undo.
 */

import React, { useEffect, useState } from 'react';
import KernelMessageText from '../app/KernelMessageText';
import { caption, useI18n } from '../app/i18n';
import { describeSection, parseOffset } from './savedViews';
import type { SavedMeasureRow, SavedSectionRow } from './savedViews';
import { formatMeasure } from './viewTools';

/** Text field that commits on Enter or when it loses focus; follows the value of the model. */
export const CommitInput: React.FC<{
  value: string;
  testId: string;
  label: string;
  inputMode?: 'text' | 'decimal';
  onCommit(text: string): void;
}> = ({ value, testId, label, inputMode = 'text', onCommit }) => {
  const [draft, setDraft] = useState(value);
  useEffect(() => setDraft(value), [value]);
  const commit = () => {
    if (draft !== value) onCommit(draft);
  };
  return (
    <input
      type="text"
      inputMode={inputMode}
      data-testid={testId}
      aria-label={label}
      value={draft}
      onChange={(e) => setDraft(e.target.value)}
      onBlur={commit}
      onKeyDown={(e) => {
        if (e.key === 'Enter') commit();
        if (e.key === 'Escape') setDraft(value);
      }}
    />
  );
};

export interface SavedSectionsPanelProps {
  rows: readonly SavedSectionRow[];
  /** The live section of the slider is on: it can be saved. */
  canSaveLive: boolean;
  onSaveLive(): void;
  /** Datum planes of the part (ids); an assembly has none. */
  datumPlanes?: readonly string[];
  onAddDatum?(datum: string, offset: number): void;
  onVisible(id: string, visible: boolean): void;
  onRename(id: string, name: string): void;
  onOffset(id: string, offset: number): void;
  onFlip(id: string, flip: boolean): void;
  onRemove(id: string): void;
}

export const SavedSectionsPanel: React.FC<SavedSectionsPanelProps> = ({
  rows,
  canSaveLive,
  onSaveLive,
  datumPlanes = [],
  onAddDatum,
  onVisible,
  onRename,
  onOffset,
  onFlip,
  onRemove,
}) => {
  const { t } = useI18n();
  const [datum, setDatum] = useState('');
  const [datumOffset, setDatumOffset] = useState('0');
  const chosen = datumPlanes.includes(datum) ? datum : (datumPlanes[0] ?? '');
  const offset = parseOffset(datumOffset);
  return (
    <section data-testid="saved-sections">
      <h2>{t('saved.sections.title')}</h2>
      <button type="button" data-testid="saved-section-save" disabled={!canSaveLive} title={t('saved.sections.saveHint')} onClick={onSaveLive}>
        {t('saved.sections.save')}
      </button>
      {onAddDatum && datumPlanes.length > 0 && (
        <div className="pm-field" role="group" aria-label={t('saved.sections.datum')}>
          <select data-testid="saved-section-datum" value={chosen} aria-label={t('saved.sections.datum')} onChange={(e) => setDatum(e.target.value)}>
            {datumPlanes.map((id) => (
              <option key={id} value={id}>
                {id}
              </option>
            ))}
          </select>
          <input
            type="text"
            inputMode="decimal"
            data-testid="saved-section-datum-offset"
            aria-label={t('saved.sections.offset')}
            value={datumOffset}
            onChange={(e) => setDatumOffset(e.target.value)}
          />
          <button type="button" data-testid="saved-section-add-datum" disabled={chosen === '' || offset === null} onClick={() => offset !== null && onAddDatum(chosen, offset)}>
            {t('saved.sections.addDatum')}
          </button>
        </div>
      )}
      {rows.length === 0 ? (
        <p className="pm-hint" data-testid="saved-sections-empty">
          {t('saved.sections.none')}
        </p>
      ) : (
        <ul data-testid="saved-section-list" className="saved-views-list">
          {rows.map((r) => (
            <li key={r.id} data-testid="saved-section-row" data-id={r.id} data-visible={r.visible} data-dangling={r.dangling === true} data-plane={r.plane} data-offset={r.offset}>
              <label>
                <input type="checkbox" data-testid="saved-section-visible" checked={r.visible} disabled={r.dangling === true} aria-label={t('saved.sections.visible')} onChange={(e) => onVisible(r.id, e.target.checked)} />
              </label>
              <CommitInput value={r.name} testId="saved-section-name" label={t('saved.sections.name')} onCommit={(text) => onRename(r.id, text)} />
              <span className="pm-hint" data-testid="saved-section-where">
                {describeSection(r)}
              </span>
              <CommitInput
                value={String(Number(r.offset.toFixed(3)))}
                testId="saved-section-offset"
                label={t('saved.sections.offset')}
                inputMode="decimal"
                onCommit={(text) => {
                  const v = parseOffset(text);
                  if (v !== null) onOffset(r.id, v);
                }}
              />
              <label>
                <input type="checkbox" data-testid="saved-section-flip" checked={r.flip} aria-label={t('tools.section.flip')} onChange={(e) => onFlip(r.id, e.target.checked)} />
                <span>{t('saved.sections.flip')}</span>
              </label>
              <button type="button" data-testid="saved-section-remove" aria-label={t('saved.sections.remove')} title={t('saved.sections.remove')} onClick={() => onRemove(r.id)}>
                ×
              </button>
              {r.dangling && (
                <p role="alert" data-testid="saved-section-reason">
                  {t('saved.dangling')} <KernelMessageText code="message" message={r.reason ?? ''} />
                </p>
              )}
            </li>
          ))}
        </ul>
      )}
    </section>
  );
};

export interface SavedMeasurementsPanelProps {
  rows: readonly SavedMeasureRow[];
  /** A measurement of model elements is on screen: it can be saved. */
  canSave: boolean;
  /** Why it cannot be saved when a measurement is on screen (points on a mesh), else null. */
  blockedReason?: string | null;
  onSave(): void;
  /** Id of the measurement drawn in the viewport. */
  shownId: string | null;
  onShow(id: string | null): void;
  onRename(id: string, label: string): void;
  onRemove(id: string): void;
}

export const SavedMeasurementsPanel: React.FC<SavedMeasurementsPanelProps> = ({ rows, canSave, blockedReason = null, onSave, shownId, onShow, onRename, onRemove }) => {
  const { t } = useI18n();
  return (
    <section data-testid="saved-measures">
      <h2>{t('saved.measures.title')}</h2>
      <button type="button" data-testid="saved-measure-save" disabled={!canSave} title={blockedReason ?? t('saved.measures.saveHint')} onClick={onSave}>
        {t('saved.measures.save')}
      </button>
      {rows.length === 0 ? (
        <p className="pm-hint" data-testid="saved-measures-empty">
          {t('saved.measures.none')}
        </p>
      ) : (
        <ul data-testid="saved-measure-list" className="saved-views-list">
          {rows.map((r) => (
            <li key={r.id} data-testid="saved-measure-row" data-id={r.id} data-type={r.type} data-value={r.value} data-dangling={r.dangling} data-shown={shownId === r.id}>
              <CommitInput value={r.label} testId="saved-measure-label" label={t('saved.measures.label')} onCommit={(text) => onRename(r.id, text)} />
              <span className="pm-hint">{caption(t, 'tools.type.', r.type)}</span>
              <output data-testid="saved-measure-value" data-value={r.value}>
                {formatMeasure(r)}
                {r.type === 'radius' ? ` (${t('tools.measure.diameter')} ${formatMeasure({ value: r.diameter, unit: 'mm' })})` : ''}
              </output>
              <button type="button" data-testid="saved-measure-show" aria-pressed={shownId === r.id} disabled={r.dangling} onClick={() => onShow(shownId === r.id ? null : r.id)}>
                {shownId === r.id ? t('saved.measures.hide') : t('saved.measures.show')}
              </button>
              <button type="button" data-testid="saved-measure-remove" aria-label={t('saved.measures.remove')} title={t('saved.measures.remove')} onClick={() => onRemove(r.id)}>
                ×
              </button>
              {r.dangling && (
                <p role="alert" data-testid="saved-measure-reason">
                  {t('saved.dangling')} <KernelMessageText code="message" message={r.reason} />
                </p>
              )}
            </li>
          ))}
        </ul>
      )}
    </section>
  );
};

