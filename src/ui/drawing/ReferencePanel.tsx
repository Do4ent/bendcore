/**
 * Panel "Справочные размеры из измерений модели" of the drawing editor (docs/ui/DRAWING_UI.md,
 * "Справочный размер из измерения"): the saved measurements of the model the drawing shows (part or
 * assembly document), the view to dimension and "Place" per measurement. The kernel maps the
 * measured elements onto the view (DrawingHandle.addReferenceDimension); a measurement that is not
 * shown on the view in true size is refused with the kernel's reason, shown localized below.
 */

import React, { useState } from 'react';
import type { DrawingHandle, ModelMeasurementInfo, SheetInfo } from '../../wasm/bendcore_drawing_api.mjs';
import type { Remote } from '../worker/wasmClient';
import type { MessageKey } from '../app/i18n';
import KernelMessageText from '../app/KernelMessageText';

type Drawing = Remote<DrawingHandle>;
type Translate = (key: MessageKey, params?: Record<string, string | number>) => string;
type Run = (label: string, action: (d: Drawing) => unknown) => Promise<boolean>;

/** View the panel dimensions: the chosen one if it is on the sheet, else the selected, else the first. */
export function referenceViewOf(sheet: SheetInfo, chosen: string, selected: string | null): string {
  const ids = sheet.views.map((v) => v.id);
  if (ids.includes(chosen)) return chosen;
  if (selected && ids.includes(selected)) return selected;
  return ids[0] ?? '';
}

/** Value of a measurement as in the viewport: mm with 3 decimals, mm², degrees; radius with ⌀. */
export function measurementValueText(m: ModelMeasurementInfo): string {
  const n = (v: number) => String(Number(v.toFixed(3)));
  if (m.type === 'angle') return `${n(m.value)}°`;
  if (m.type === 'area') return `${n(m.value)} mm²`;
  if (m.type === 'radius') return `R ${n(m.value)} (⌀ ${n(m.diameter)}) mm`;
  return `${n(m.value)} mm`;
}

export function ReferencePanel(props: {
  sheet: SheetInfo;
  measurements: ModelMeasurementInfo[];
  view: string;
  setView(view: string): void;
  diameter: Record<string, boolean>;
  setDiameter(next: Record<string, boolean>): void;
  run: Run;
  t: Translate;
}) {
  const { sheet, measurements, view, setView, diameter, setDiameter, run, t } = props;
  const [failure, setFailure] = useState<{ id: string; error: unknown } | null>(null);
  const place = (m: ModelMeasurementInfo) => {
    const sid = sheet.id;
    const options = m.type === 'radius' && diameter[m.id] ? { diameter: true } : {};
    setFailure(null);
    let refused: unknown = null;
    void run(t('drawing.done.reference', { id: m.label }), async (d) => {
      try {
        const id = await d.addReferenceDimension(sid, view, m.id, options);
        return { warnings: [], id };
      } catch (e) {
        refused = e;
        throw e;
      }
    }).then((ok) => {
      if (!ok && refused) setFailure({ id: m.id, error: refused });
    });
  };
  return (
    <div className="dr-box" data-testid="reference-panel">
      <h2>{t('drawing.reference.title')}</h2>
      {sheet.views.length === 0 ? (
        <div className="dr-muted">{t('drawing.reference.noView')}</div>
      ) : (
        <label>
          {t('drawing.reference.view')}{' '}
          <select value={view} data-testid="reference-view" onChange={(e) => setView(e.target.value)}>
            {sheet.views.map((v) => (
              <option key={v.id} value={v.id}>{v.label ? `${v.id} (${v.label})` : v.id}</option>
            ))}
          </select>
        </label>
      )}
      {measurements.length === 0 ? (
        <div className="dr-muted" data-testid="reference-none">{t('drawing.reference.none')}</div>
      ) : (
        <ul className="dr-list" data-testid="reference-measurements">
          {measurements.map((m) => {
            const unavailable = m.dangling || m.reason !== '';
            return (
              <li key={m.id} data-testid={`measurement-${m.id}`} data-type={m.type} data-value={m.value} className={unavailable ? 'dr-dangling' : ''}>
                <span>{m.label}</span> {t(`drawing.reference.type.${m.type}`)} <strong>{measurementValueText(m)}</strong>
                {m.type === 'radius' && (
                  <label className="dr-check" title={t('drawing.reference.diameterHint')}>
                    <input
                      type="checkbox"
                      data-testid={`reference-diameter-${m.id}`}
                      checked={Boolean(diameter[m.id])}
                      onChange={(e) => setDiameter({ ...diameter, [m.id]: e.target.checked })}
                    />
                    {t('drawing.reference.diameter')}
                  </label>
                )}
                <button
                  data-testid={`reference-add-${m.id}`}
                  title={t('drawing.reference.addHint')}
                  disabled={unavailable || !view}
                  onClick={() => place(m)}
                >
                  {t('drawing.reference.add')}
                </button>
                {unavailable && <div className="dr-muted">{t('drawing.reference.unavailable', { reason: m.reason })}</div>}
                {failure?.id === m.id && (
                  <div className="dr-error-text" data-testid={`reference-error-${m.id}`}>
                    <KernelMessageText error={failure.error} />
                  </div>
                )}
              </li>
            );
          })}
        </ul>
      )}
    </div>
  );
}
