/**
 * Panel of the mate references of the part (docs/modeling/PART_DOCUMENT.md, "Ссылки сопряжений"):
 * names on elements of the final shape ("axis", "seat") that the assembly mates by. The page holds
 * the rows from the kernel and makes the calls; every edit is a call to the document, so it is
 * saved in the file and goes through undo.
 */

import React, { useState } from 'react';
import KernelMessageText from '../app/KernelMessageText';
import { useI18n } from '../app/i18n';
import { CommitInput } from './SavedViewsPanel';

export type MateReferenceUse = 'auto' | 'axis' | 'point';

export interface MateReferenceRow {
  id: string;
  name: string;
  use: MateReferenceUse;
  kind: 'face' | 'edge' | 'vertex';
  dangling: boolean;
  reason: string;
  elementName: string;
  index: number | null;
}

/** The element picked in the viewport that a new reference would name. */
export interface MateReferenceTarget {
  kind: 'face' | 'edge' | 'vertex';
  index: number;
}

export interface MateReferencesPanelProps {
  rows: readonly MateReferenceRow[];
  /** Exactly one element is selected: a reference can be added to it. */
  target: MateReferenceTarget | null;
  onAdd(name: string, target: MateReferenceTarget, use: MateReferenceUse): void;
  onRename(id: string, name: string): void;
  onUse(id: string, use: MateReferenceUse): void;
  onRemove(id: string): void;
  /** Highlights the element of the row in the viewport (null: off). */
  onShow?(row: MateReferenceRow | null): void;
}

const USES: readonly MateReferenceUse[] = ['auto', 'axis', 'point'];

export const MateReferencesPanel: React.FC<MateReferencesPanelProps> = ({ rows, target, onAdd, onRename, onUse, onRemove, onShow }) => {
  const { t } = useI18n();
  const [name, setName] = useState('');
  const [use, setUse] = useState<MateReferenceUse>('auto');
  const trimmed = name.trim();
  const taken = rows.some((r) => r.name.trim().toLowerCase() === trimmed.toLowerCase());
  const canAdd = target !== null && trimmed !== '' && !taken;
  return (
    <section data-testid="mate-references">
      <h2>{t('mateRef.title')}</h2>
      <p className="pm-hint">{t('mateRef.hint')}</p>
      <div className="pm-field" role="group" aria-label={t('mateRef.add')}>
        <input
          type="text"
          data-testid="mate-ref-name"
          aria-label={t('mateRef.name')}
          placeholder={t('mateRef.namePlaceholder')}
          value={name}
          maxLength={64}
          onChange={(e) => setName(e.target.value)}
        />
        <select data-testid="mate-ref-use" aria-label={t('mateRef.use')} value={use} onChange={(e) => setUse(e.target.value as MateReferenceUse)}>
          {USES.map((u) => (
            <option key={u} value={u}>
              {t(`mateRef.use.${u}`)}
            </option>
          ))}
        </select>
        <button
          type="button"
          data-testid="mate-ref-add"
          disabled={!canAdd}
          title={target === null ? t('mateRef.selectOne') : taken ? t('mateRef.taken') : t('mateRef.addHint')}
          onClick={() => {
            if (!target) return;
            onAdd(trimmed, target, use);
            setName('');
          }}
        >
          {t('mateRef.add')}
        </button>
      </div>
      {rows.length === 0 ? (
        <p className="pm-hint" data-testid="mate-refs-empty">
          {t('mateRef.none')}
        </p>
      ) : (
        <ul data-testid="mate-ref-list" className="saved-views-list">
          {rows.map((r) => (
            <li
              key={r.id}
              data-testid="mate-ref-row"
              data-id={r.id}
              data-name={r.name}
              data-use={r.use}
              data-index={r.index ?? ''}
              data-dangling={r.dangling}
              onMouseEnter={() => onShow?.(r)}
              onMouseLeave={() => onShow?.(null)}
            >
              <CommitInput value={r.name} testId="mate-ref-row-name" label={t('mateRef.name')} onCommit={(text) => onRename(r.id, text)} />
              <span className="pm-hint" data-testid="mate-ref-element">
                {t(`mateRef.kind.${r.kind}`)} {r.index ?? '—'}
              </span>
              <select data-testid="mate-ref-row-use" aria-label={t('mateRef.use')} value={r.use} onChange={(e) => onUse(r.id, e.target.value as MateReferenceUse)}>
                {USES.map((u) => (
                  <option key={u} value={u}>
                    {t(`mateRef.use.${u}`)}
                  </option>
                ))}
              </select>
              <button type="button" data-testid="mate-ref-remove" aria-label={t('mateRef.remove')} title={t('mateRef.remove')} onClick={() => onRemove(r.id)}>
                ×
              </button>
              {r.dangling && (
                <p role="alert" data-testid="mate-ref-reason">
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

export default MateReferencesPanel;
