/**
 * Panel "Элементы тела" (docs/modeling/DIRECT_EDIT.md, B5): the holes, fillets, chamfers and bosses the kernel
 * recognised in the body of the part (also an imported one), with their sizes. A click on a row highlights its
 * faces in the viewport; "Edit" adds the editable tree node (EditHole, ChangeFilletRadius, ChangeChamfer, EditBoss).
 * The panel does not change the model by itself.
 */

import React, { useCallback, useEffect, useRef, useState } from 'react';
import { kernelMessageLine, localizeKernelError } from '../app/kernelMessages';
import { useI18n } from '../app/i18n';
import type { MessageKey } from '../app/i18n';
import type { AnalysisHighlight } from './AnalysisPanel';
import { describeRecognized } from './directEditForm';
import type { RecognizedLike } from './directEditForm';

export interface RecognizedPanelProps {
  /** Reads the elements of the final shape. */
  list(): Promise<RecognizedLike[]>;
  /** Indices of the faces of the final shape with these names (-1: none). */
  faceIndices(names: readonly string[]): Promise<number[]>;
  /** Adds the editable node of the element. */
  convert(id: string): Promise<boolean>;
  /** Changes when the model changes: the list is read again. */
  modelKey: unknown;
  onHighlight(highlight: AnalysisHighlight | null): void;
  onClose(): void;
}

const KIND_ORDER = ['hole', 'boss', 'fillet', 'chamfer'];

const RecognizedPanel: React.FC<RecognizedPanelProps> = (p) => {
  const { t } = useI18n();
  const [items, setItems] = useState<RecognizedLike[] | null>(null);
  const [active, setActive] = useState<string | null>(null);
  const [error, setError] = useState<string | null>(null);
  const callRef = useRef(0);

  const reload = useCallback(async () => {
    const call = ++callRef.current;
    try {
      const list = await p.list();
      if (call !== callRef.current) return;
      setItems([...list].sort((a, b) => KIND_ORDER.indexOf(a.kind) - KIND_ORDER.indexOf(b.kind)));
      setError(null);
    } catch (e) {
      if (call !== callRef.current) return;
      setItems([]);
      setError(kernelMessageLine(localizeKernelError(t, e)));
    }
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [p.list, t]);

  useEffect(() => {
    setActive(null);
    p.onHighlight(null);
    void reload();
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [p.modelKey]);
  useEffect(() => () => p.onHighlight(null), []); // eslint-disable-line react-hooks/exhaustive-deps

  const show = async (e: RecognizedLike) => {
    if (active === e.id) {
      setActive(null);
      p.onHighlight(null);
      return;
    }
    setActive(e.id);
    const faces = (await p.faceIndices(e.faces)).filter((i) => i >= 0);
    p.onHighlight({ faces, edges: [] });
  };

  const convert = async (e: RecognizedLike) => {
    try {
      await p.convert(e.id);
      setError(null);
    } catch (err) {
      setError(kernelMessageLine(localizeKernelError(t, err)));
    }
  };

  return (
    <section data-testid="recognized-panel" className="pm-analysis">
      <h2>{t('part.direct.title')}</h2>
      <p className="pm-hint">{t('part.direct.hint')}</p>
      {items && items.length === 0 && (
        <p className="pm-hint" data-testid="recognized-empty">
          {t('part.direct.empty')}
        </p>
      )}
      <ul className="pm-recognized" data-testid="recognized-list">
        {(items ?? []).map((e) => {
          const d = describeRecognized(e);
          return (
            <li key={e.id} data-testid={`recognized-${e.id}`} data-kind={e.kind} data-active={active === e.id ? 'true' : 'false'}>
              <button type="button" aria-pressed={active === e.id} data-testid={`recognized-show-${e.id}`} onClick={() => void show(e)}>
                {t(`part.direct.kind.${e.kind}` as MessageKey)}: {t(d.key as MessageKey, d.params)}
              </button>
              <button type="button" data-testid={`recognized-edit-${e.id}`} onClick={() => void convert(e)}>
                {t('part.direct.convert')}
              </button>
            </li>
          );
        })}
      </ul>
      {error && (
        <p role="alert" className="pm-error" data-testid="recognized-error">
          {error}
        </p>
      )}
      <div className="pm-buttons">
        <button type="button" data-testid="recognized-close" onClick={p.onClose}>
          {t('part.direct.close')}
        </button>
      </div>
    </section>
  );
};

export default RecognizedPanel;
