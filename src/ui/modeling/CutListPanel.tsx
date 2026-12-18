/**
 * Panel "Список отрезков" (docs/modeling/FRAMES.md, stage C2a): the cut list of the last frame node (or of the one
 * chosen): position, profile, length, cut angles at both ends, quantity, mass; the totals and the CSV export.
 * The panel does not change the model.
 */

import React from 'react';
import type { CutListRow } from '../../wasm/bendcore_modeling_api.mjs';
import { cutListTotals, formatAngle, formatLength, formatMass, profileLabel } from './frameForm';
import { useI18n } from '../app/i18n';
import type { MessageKey } from '../app/i18n';

export interface CutListPanelProps {
  /** Frame nodes of the part: id, label and rows, in tree order. */
  frames: readonly { id: string; label: string; rows: readonly CutListRow[] }[];
  /** The frame shown; null: the last one. */
  selected: string | null;
  onSelect(id: string): void;
  /** Downloads the CSV of a frame node. */
  onExportCsv(id: string): void;
  onClose(): void;
}

const CutListPanel: React.FC<CutListPanelProps> = ({ frames, selected, onSelect, onExportCsv, onClose }) => {
  const { t } = useI18n();
  const frame = frames.find((f) => f.id === selected) ?? frames[frames.length - 1];
  const totals = frame ? cutListTotals(frame.rows) : null;
  return (
    <section data-testid="cutlist-panel" className="pm-analysis">
      <h2>{t('frame.cutlist.title')}</h2>
      {frames.length === 0 && (
        <p className="pm-hint" data-testid="cutlist-empty">
          {t('frame.cutlist.empty')}
        </p>
      )}
      {frames.length > 1 && (
        <label className="pm-field">
          <span>{t('frame.cutlist.frame')}</span>
          <select value={frame?.id ?? ''} data-testid="cutlist-frame" onChange={(e) => onSelect(e.target.value)}>
            {frames.map((f) => (
              <option key={f.id} value={f.id}>
                {f.label}
              </option>
            ))}
          </select>
        </label>
      )}
      {frame && (
        <table className="pm-table" data-testid="cutlist-table">
          <thead>
            <tr>
              {(['position', 'profile', 'length', 'angle1', 'angle2', 'quantity', 'mass'] as const).map((c) => (
                <th key={c}>{t(`frame.cutlist.col.${c}` as MessageKey)}</th>
              ))}
            </tr>
          </thead>
          <tbody>
            {frame.rows.map((r) => (
              <tr key={r.position} data-testid={`cutlist-row-${r.position}`} title={r.bodies.join(', ')}>
                <td>{r.position}</td>
                <td>{profileLabel(r)}</td>
                <td data-testid={`cutlist-length-${r.position}`}>{formatLength(r.length)}</td>
                <td data-testid={`cutlist-angle1-${r.position}`}>{formatAngle(r.angle1)}</td>
                <td data-testid={`cutlist-angle2-${r.position}`}>{formatAngle(r.angle2)}</td>
                <td data-testid={`cutlist-quantity-${r.position}`}>{r.quantity}</td>
                <td>{formatMass(r.massTotal)}</td>
              </tr>
            ))}
          </tbody>
        </table>
      )}
      {totals && (
        <p className="pm-hint" data-testid="cutlist-totals">
          {t('frame.cutlist.totals', { quantity: String(totals.quantity), mass: formatMass(totals.mass), length: formatLength(totals.length) })}
        </p>
      )}
      <div className="pm-buttons">
        <button type="button" data-testid="cutlist-export" disabled={!frame} onClick={() => frame && onExportCsv(frame.id)}>
          {t('frame.cutlist.export')}
        </button>
        <button type="button" data-testid="cutlist-close" onClick={onClose}>
          {t('frame.cutlist.close')}
        </button>
      </div>
    </section>
  );
};

export default CutListPanel;
