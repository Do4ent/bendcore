/**
 * Sheet metal of the part page (docs/modeling/SHEET_METAL.md): the settings of the sheet
 * (thickness, bend radius, K-factor, relief, material: expressions of the document variables
 * SheetThickness, BendRadius, KFactor, ReliefWidth, ReliefDepth) and the flat pattern with its
 * bend table, a preview and the DXF / CSV downloads. The values are those of the kernel; the panel
 * only edits expressions and shows what the document API returns.
 */
import React, { useEffect, useState } from 'react';

import type { FlatPatternView, SheetMetalSettings } from '../../wasm/bendcore_modeling_api.mjs';
import { caption, useI18n } from '../app/i18n';
import type { MessageKey } from '../app/i18n';

type TextField = 'thickness' | 'radius' | 'kFactor' | 'reliefWidth' | 'reliefDepth';
type SelectField = 'kSource' | 'relief' | 'material';

const TEXT_FIELDS: TextField[] = ['thickness', 'radius', 'kFactor', 'reliefWidth', 'reliefDepth'];
const SELECTS: Record<SelectField, string[]> = {
  kSource: ['value', 'din6935'],
  relief: ['rectangular', 'obround', 'tear'],
  material: ['none', 'steel', 'stainless', 'aluminium', 'copper', 'brass'],
};

interface Props {
  settings: SheetMetalSettings | null;
  /** The flat pattern shown, or the reason there is none. */
  flat: { pattern: FlatPatternView } | { error: string } | null;
  disabled: boolean;
  /** Partial settings are merged into the document's; null removes them. */
  onChange(settings: Partial<SheetMetalSettings> | null): void;
  onShowFlat(): void;
  onHideFlat(): void;
  onDownload(kind: 'dxf' | 'csv'): void;
}

const BEND_COLUMNS: MessageKey[] = [
  'part.flat.colId',
  'part.flat.colDirection',
  'part.flat.colAngle',
  'part.flat.colRadius',
  'part.flat.colK',
  'part.flat.colAllowance',
  'part.flat.colDeduction',
  'part.flat.colLength',
];

const fmt = (v: number, digits = 2) => (Math.round(v * 10 ** digits) / 10 ** digits).toString();

export function SheetMetalPanel(p: Props): React.ReactElement {
  const { t } = useI18n();
  const [values, setValues] = useState<Record<TextField, string>>(() => textValues(p.settings));
  useEffect(() => setValues(textValues(p.settings)), [p.settings]);
  const off = p.disabled;
  return (
    <section data-testid="sheet-metal" className="pm-sheet">
      <h2>{t('part.sheet')}</h2>
      <p className="pm-hint">{t('part.sheet.hint')}</p>
      {p.settings ? (
        <>
          <dl>
            {TEXT_FIELDS.map((f) => (
              <React.Fragment key={f}>
                <dt>
                  <label htmlFor={`sheet-${f}`}>{t(`part.sheet.${f}` as MessageKey)}</label>
                </dt>
                <dd>
                  <input
                    id={`sheet-${f}`}
                    data-testid={`sheet-${f}`}
                    value={values[f]}
                    disabled={off}
                    onChange={(e) => setValues({ ...values, [f]: e.target.value })}
                    onKeyDown={(e) => {
                      if (e.key === 'Enter') (e.target as HTMLInputElement).blur();
                    }}
                    onBlur={() => {
                      if (p.settings && values[f] !== p.settings[f]) p.onChange({ [f]: values[f] });
                    }}
                  />
                </dd>
              </React.Fragment>
            ))}
            {(Object.keys(SELECTS) as SelectField[]).map((f) => (
              <React.Fragment key={f}>
                <dt>
                  <label htmlFor={`sheet-${f}`}>{t(`part.sheet.${f}` as MessageKey)}</label>
                </dt>
                <dd>
                  <select
                    id={`sheet-${f}`}
                    data-testid={`sheet-${f}`}
                    value={p.settings![f]}
                    disabled={off}
                    onChange={(e) => p.onChange({ [f]: e.target.value })}
                  >
                    {SELECTS[f].map((v) => (
                      <option key={v} value={v}>
                        {caption(t, 'part.value.', v)}
                      </option>
                    ))}
                  </select>
                </dd>
              </React.Fragment>
            ))}
          </dl>
          <button type="button" data-testid="sheet-remove" disabled={off} onClick={() => p.onChange(null)}>
            {t('part.sheet.remove')}
          </button>
        </>
      ) : (
        <button type="button" data-testid="sheet-enable" disabled={off} onClick={() => p.onChange({})}>
          {t('part.sheet.enable')}
        </button>
      )}
      <h2>{t('part.flat')}</h2>
      {p.flat && 'pattern' in p.flat ? (
        <FlatView pattern={p.flat.pattern} onDownload={p.onDownload} onHide={p.onHideFlat} />
      ) : (
        <>
          <button type="button" data-testid="flat-show" disabled={off} onClick={p.onShowFlat}>
            {t('part.flat.show')}
          </button>
          {p.flat && 'error' in p.flat && (
            <p className="pm-hint" role="alert" data-testid="flat-error">
              {p.flat.error}
            </p>
          )}
        </>
      )}
    </section>
  );
}

function textValues(s: SheetMetalSettings | null): Record<TextField, string> {
  return {
    thickness: s?.thickness ?? '',
    radius: s?.radius ?? '',
    kFactor: s?.kFactor ?? '',
    reliefWidth: s?.reliefWidth ?? '',
    reliefDepth: s?.reliefDepth ?? '',
  };
}

function FlatView(props: { pattern: FlatPatternView; onDownload(kind: 'dxf' | 'csv'): void; onHide(): void }): React.ReactElement {
  const { t } = useI18n();
  const f = props.pattern;
  const pad = Math.max(f.width, f.height, 1) * 0.04;
  const w = f.width + 2 * pad;
  const h = f.height + 2 * pad;
  // The pattern's y axis points up; the picture's down.
  const pt = ([x, y]: [number, number]) => `${fmt(x + pad, 3)},${fmt(h - (y + pad), 3)}`;
  return (
    <div data-testid="flat-pattern">
      <svg
        viewBox={`0 0 ${fmt(w, 3)} ${fmt(h, 3)}`}
        width="100%"
        role="img"
        aria-label={t('part.flat.preview')}
        data-testid="flat-preview"
        style={{ maxHeight: 180, background: '#fff', border: '1px solid var(--kv-border)' }}
      >
        {f.outline.map((pl, i) => (
          <polyline key={i} points={pl.map(pt).join(' ')} fill="none" stroke="#1a1a1a" strokeWidth={Math.max(w, h) / 300} />
        ))}
        {f.bends.map((b) => (
          <line
            key={b.id}
            data-testid={`flat-bend-line-${b.id}`}
            x1={b.line[0] + pad}
            y1={h - (b.line[1] + pad)}
            x2={b.line[2] + pad}
            y2={h - (b.line[3] + pad)}
            stroke={b.up ? '#1a6fd1' : '#d1541a'}
            strokeWidth={Math.max(w, h) / 300}
            strokeDasharray={`${Math.max(w, h) / 40} ${Math.max(w, h) / 120}`}
          />
        ))}
      </svg>
      <p data-testid="flat-size">{t('part.flat.size', { w: fmt(f.width, 3), h: fmt(f.height, 3) })}</p>
      <p data-testid="flat-area">{t('part.flat.area', { area: fmt(f.area, 2) })}</p>
      {f.formMarks > 0 && <p>{t('part.flat.formMarks', { count: f.formMarks })}</p>}
      {f.warnings.map((m, i) => (
        <p key={i} className="pm-hint">
          {m}
        </p>
      ))}
      {f.bends.length === 0 ? (
        <p className="pm-hint">{t('part.flat.noBends')}</p>
      ) : (
        <table data-testid="bend-table">
          <thead>
            <tr>
              {BEND_COLUMNS.map((c) => (
                <th key={c}>{t(c)}</th>
              ))}
            </tr>
          </thead>
          <tbody>
            {f.bends.map((b) => (
              <tr key={b.id} data-testid={`bend-row-${b.id}`}>
                <td>{b.id}</td>
                <td>{t(b.up ? 'part.flat.up' : 'part.flat.down')}</td>
                <td>{fmt(b.angle, 2)}</td>
                <td>{fmt(b.radius, 3)}</td>
                <td>{fmt(b.kFactor, 3)}</td>
                <td>{fmt(b.allowance, 3)}</td>
                <td>{fmt(b.deduction, 3)}</td>
                <td>{fmt(b.length, 3)}</td>
              </tr>
            ))}
          </tbody>
        </table>
      )}
      <button type="button" data-testid="flat-dxf" onClick={() => props.onDownload('dxf')}>
        {t('part.flat.dxf')}
      </button>
      <button type="button" data-testid="flat-csv" onClick={() => props.onDownload('csv')}>
        {t('part.flat.csv')}
      </button>
      <button type="button" data-testid="flat-hide" onClick={props.onHide}>
        {t('part.flat.hide')}
      </button>
    </div>
  );
}
