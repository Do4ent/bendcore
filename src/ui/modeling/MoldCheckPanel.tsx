/**
 * Panel "Проверка пресс-формы" (docs/modeling/MOLDS.md, D1): before the split into the matrix and the punch it lists
 * the faces of the part whose draft for the pull direction is below the threshold (vertical faces included) and the
 * undercuts that the two halves of the mould cannot release. A click on a row highlights its face in the viewport;
 * "all" highlights the whole list. The panel does not change the model.
 */

import React, { useCallback, useEffect, useRef, useState } from 'react';
import { kernelMessageLine, localizeKernelError } from '../app/kernelMessages';
import { useI18n } from '../app/i18n';
import type { MoldCheck } from '../../wasm/bendcore_modeling_api.mjs';
import type { AnalysisHighlight } from './AnalysisPanel';
import { MOLD_PULLS, moldPullVector, parseThreshold } from './moldCheck';

export interface MoldCheckPanelProps {
  /** Runs the check of the final shape for the pull direction and the draft threshold in degrees. */
  check(pull: [number, number, number], thresholdDeg: number): Promise<MoldCheck>;
  /** Changes when the model changes: the check is run again. */
  modelKey: unknown;
  onHighlight(highlight: AnalysisHighlight | null): void;
  onClose(): void;
}

const num = (v: number, digits = 3) => String(Number(v.toPrecision(digits)));

const MoldCheckPanel: React.FC<MoldCheckPanelProps> = (p) => {
  const { t } = useI18n();
  const [pull, setPull] = useState<string>('+Z');
  const [threshold, setThreshold] = useState('1');
  const [result, setResult] = useState<MoldCheck | null>(null);
  const [active, setActive] = useState<string | null>(null);
  const [error, setError] = useState<string | null>(null);
  const callRef = useRef(0);

  const parsed = parseThreshold(threshold);

  const run = useCallback(async () => {
    const call = ++callRef.current;
    if (parsed === null) {
      setResult(null);
      setError(t('part.mold.check.badThreshold'));
      return;
    }
    try {
      const r = await p.check(moldPullVector(pull), parsed);
      if (call !== callRef.current) return;
      setResult(r);
      setError(null);
    } catch (e) {
      if (call !== callRef.current) return;
      setResult(null);
      setError(kernelMessageLine(localizeKernelError(t, e)));
    }
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [p.check, pull, parsed, t]);

  useEffect(() => {
    setActive(null);
    p.onHighlight(null);
    void run();
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [p.modelKey, pull, threshold]);
  useEffect(() => () => p.onHighlight(null), []); // eslint-disable-line react-hooks/exhaustive-deps

  const show = (key: string, faces: number[]) => {
    if (active === key) {
      setActive(null);
      p.onHighlight(null);
      return;
    }
    setActive(key);
    p.onHighlight({ faces, edges: [] });
  };

  return (
    <section data-testid="mold-check-panel" className="pm-analysis">
      <h2>{t('part.mold.check.title')}</h2>
      <p className="pm-hint">{t('part.mold.check.hint')}</p>
      <label>
        {t('part.mold.check.pull')}
        <select data-testid="mold-check-pull" value={pull} onChange={(e) => setPull(e.target.value)}>
          {MOLD_PULLS.map((v) => (
            <option key={v} value={v}>
              {v}
            </option>
          ))}
        </select>
      </label>
      <label>
        {t('part.mold.check.threshold')}
        <input data-testid="mold-check-threshold" value={threshold} inputMode="decimal" onChange={(e) => setThreshold(e.target.value)} />
      </label>
      {result && (
        <>
          <p data-testid="mold-check-summary" data-clean={result.lowDraft.length === 0 && result.undercuts.length === 0 ? 'true' : 'false'}>
            {result.lowDraft.length === 0 && result.undercuts.length === 0
              ? t('part.mold.check.clean')
              : t('part.mold.check.summary', { draft: result.lowDraft.length, undercuts: result.undercuts.length })}
          </p>
          {result.undercuts.length > 0 && (
            <p role="alert" className="pm-error" data-testid="mold-check-undercut-warning">
              {t('part.mold.check.undercutWarning')}
            </p>
          )}
          {result.lowDraft.length > 0 && (
            <div data-testid="mold-check-draft">
              <h3>
                {t('part.mold.check.lowDraft')} ({num(result.lowDraftArea)} {t('part.mold.check.area')})
              </h3>
              <button type="button" data-testid="mold-check-draft-all" aria-pressed={active === 'draft:all'} onClick={() => show('draft:all', result.lowDraft.map((f) => f.face))}>
                {t('part.mold.check.all')}
              </button>
              <ul>
                {result.lowDraft.map((f) => (
                  <li key={f.face} data-testid={`mold-check-draft-${f.face}`} data-active={active === `draft:${f.face}` ? 'true' : 'false'}>
                    <button type="button" aria-pressed={active === `draft:${f.face}`} onClick={() => show(`draft:${f.face}`, [f.face])}>
                      {t('part.mold.check.face', { n: f.face + 1 })}: {num(f.minAngle)}…{num(f.maxAngle)}°, {num(f.area)}
                    </button>
                  </li>
                ))}
              </ul>
            </div>
          )}
          {result.undercuts.length > 0 && (
            <div data-testid="mold-check-undercuts">
              <h3>
                {t('part.mold.check.undercuts')} ({num(result.undercutArea)} {t('part.mold.check.area')})
              </h3>
              <button type="button" data-testid="mold-check-undercut-all" aria-pressed={active === 'under:all'} onClick={() => show('under:all', result.undercuts.map((f) => f.face))}>
                {t('part.mold.check.all')}
              </button>
              <ul>
                {result.undercuts.map((f) => (
                  <li key={f.face} data-testid={`mold-check-undercut-${f.face}`} data-active={active === `under:${f.face}` ? 'true' : 'false'}>
                    <button type="button" aria-pressed={active === `under:${f.face}`} onClick={() => show(`under:${f.face}`, [f.face])}>
                      {t('part.mold.check.face', { n: f.face + 1 })}: {num(f.blockedRatio * 100)} %, {num(f.blockDistance)} mm
                    </button>
                  </li>
                ))}
              </ul>
            </div>
          )}
        </>
      )}
      {error && (
        <p role="alert" className="pm-error" data-testid="mold-check-error">
          {error}
        </p>
      )}
      <div className="pm-buttons">
        <button type="button" data-testid="mold-check-close" onClick={p.onClose}>
          {t('part.mold.check.close')}
        </button>
      </div>
    </section>
  );
};

export default MoldCheckPanel;
