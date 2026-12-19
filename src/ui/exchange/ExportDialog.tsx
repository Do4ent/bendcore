/**
 * Export dialog of the part, assembly and imported-model editors (docs/ui/DATA_EXCHANGE.md,
 * docs/modeling/EXCHANGE_LEVEL2.md): format (STEP, IGES, STL, 3MF, glTF, OBJ) and its options,
 * precision presets of the meshes with the triangle count, PMI of a part; "Save file" asks the editor's kernel module for
 * the bytes (exportFile) and downloads them. Errors of the module stay in the dialog.
 */

import React, { useEffect, useState } from 'react';
import { caption, useI18n } from '../app/i18n';
import {
  DEFAULT_EXPORT_FORM,
  EXPORT_FORMATS,
  MEDIA_TYPES,
  downloadBytes,
  exportFileName,
  PRECISION_PRESETS,
  exportOptions,
  isColorFormat,
  isMeshFormat,
  pmiRowsOf,
  presetFields,
} from './exchange';
import type { ExportForm, ExportFormat, ExportOptions, PmiRow, PrecisionPreset } from './exchange';
import './Exchange.css';
import { kernelMessageLine, localizeKernelError } from '../app/kernelMessages';

export interface ExportDialogProps {
  /** Document name; the file is named after it with the extension of the format. */
  name: string;
  /** Kernel call that writes the file (part, assembly or imported shape). */
  onExport: (format: ExportFormat, options: ExportOptions) => Promise<Uint8Array>;
  onClose: () => void;
  /** After a successful download: file name and size, for the editor's status line. */
  onSaved?: (fileName: string, size: number) => void;
  /** 3MF entries of this build are stored, not deflated (kernel exchangeInfo). */
  zipStored?: boolean;
  /** Part only: saved measurements, the candidates of the STEP PMI. Without them there is no PMI section. */
  measurements?: readonly { id: string; label: string; type: string; value: number; dangling: boolean }[];
  /** Format to start with (a ribbon command); the PMI option is switched on with `pmi`. */
  initialFormat?: ExportFormat;
  initialPmi?: boolean;
  /** Part only: size of the mesh these options produce (triangles, mesh area in mm^2). */
  onStats?: (options: ExportOptions) => Promise<{ triangles: number; area: number }>;
}

/** Last form of the session, so that a second export starts from the same settings. */
let lastForm: ExportForm = DEFAULT_EXPORT_FORM;

const SCHEMAS: ExportForm['schema'][] = ['AP214', 'AP242'];
const UNITS: ExportForm['unit'][] = ['mm', 'm', 'inch'];
const IGES_MODES: ExportForm['igesMode'][] = ['brep', 'faces'];
const STL_FORMATS: ExportForm['stlFormat'][] = ['binary', 'ascii'];

const PRESETS = Object.keys(PRECISION_PRESETS) as PrecisionPreset[];
const PMI_TYPES = ['distance', 'angle', 'radius', 'length'];

const ExportDialog: React.FC<ExportDialogProps> = ({ name, onExport, onClose, onSaved, zipStored, measurements, initialFormat, initialPmi, onStats }) => {
  const { t } = useI18n();
  const [form, setFormState] = useState<ExportForm>(() => ({
    ...lastForm,
    ...(initialFormat ? { format: initialFormat } : {}),
    ...(initialPmi ? { pmi: true } : {}),
  }));
  const [rows, setRows] = useState<PmiRow[]>(() => pmiRowsOf(measurements ?? []));
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState<string | null>(null);
  const [stats, setStats] = useState<{ triangles: number; area: number } | 'failed' | null>(null);
  const checked = exportOptions(form, name, rows);
  const fieldError = 'error' in checked ? checked.error : null;
  const rangeError = fieldError && fieldError.field !== 'pmi' ? fieldError : null;
  const pmiError = fieldError && fieldError.field === 'pmi' ? fieldError.row : null;
  const canPmi = measurements !== undefined && form.format === 'step';
  const meshOptions = 'options' in checked && isMeshFormat(form.format) ? checked.options : null;
  const meshKey = meshOptions ? `${meshOptions.linearDeflection}/${meshOptions.angularDeflectionDeg}` : null;

  // Size of the mesh for the chosen precision (part only), after a short pause while typing.
  useEffect(() => {
    if (!onStats || !meshOptions) {
      setStats(null);
      return undefined;
    }
    let cancelled = false;
    const timer = setTimeout(() => {
      onStats(meshOptions)
        .then((r) => !cancelled && setStats(r))
        .catch(() => !cancelled && setStats('failed'));
    }, 250);
    return () => {
      cancelled = true;
      clearTimeout(timer);
    };
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [meshKey, onStats]);

  const setRow = (id: string, patch: Partial<PmiRow>) => {
    setRows((rs) => rs.map((r) => (r.id === id ? { ...r, ...patch } : r)));
    setError(null);
  };

  const setForm = (patch: Partial<ExportForm>) => {
    setFormState((f) => {
      const next = { ...f, ...patch };
      lastForm = next;
      return next;
    });
    setError(null);
  };

  const save = async () => {
    if (!('options' in checked)) return;
    setBusy(true);
    setError(null);
    try {
      const bytes = await onExport(form.format, checked.options);
      const fileName = exportFileName(name, form.format);
      downloadBytes(fileName, bytes, MEDIA_TYPES[form.format]);
      onSaved?.(fileName, bytes.length);
      onClose();
    } catch (e) {
      const ke = e as { code?: string; detail?: string; message?: string };
      setError(ke.code ? `${kernelMessageLine(localizeKernelError(t, ke))} (${ke.code})` : String(ke.message ?? e));
    } finally {
      setBusy(false);
    }
  };

  const rangeText = rangeError ? t('exchange.rangeError', { min: rangeError.min, max: rangeError.max }) : '';
  const pmiErrorRow = pmiError ? rows.find((r) => r.id === pmiError.id) : undefined;
  const pmiErrorText = pmiError
    ? t(pmiError.field === 'upper' ? 'exchange.pmiUpperError' : pmiError.field === 'lower' ? 'exchange.pmiLowerError' : 'exchange.pmiOrderError', {
        name: pmiErrorRow?.label ?? pmiError.id,
      })
    : '';

  return (
    <div className="ex-backdrop" role="presentation" onMouseDown={(e) => e.target === e.currentTarget && !busy && onClose()}>
      <div className="ex-dialog" role="dialog" aria-modal="true" data-testid="export-dialog">
        <h2>{t('exchange.exportTitle', { name })}</h2>
        <label className="ex-row">
          <span>{t('exchange.format')}</span>
          <select value={form.format} onChange={(e) => setForm({ format: e.target.value as ExportFormat })} data-testid="export-format">
            {EXPORT_FORMATS.map((f) => (
              <option key={f} value={f}>
                {caption(t, 'exchange.format.', f)}
              </option>
            ))}
          </select>
        </label>
        {form.format === 'step' && (
          <label className="ex-row">
            <span>{t('exchange.schema')}</span>
            <select disabled={form.pmi && canPmi} value={form.pmi && canPmi ? 'AP242' : form.schema} onChange={(e) => setForm({ schema: e.target.value as ExportForm['schema'] })} data-testid="export-schema">
              {SCHEMAS.map((s) => (
                <option key={s} value={s}>
                  {s}
                </option>
              ))}
            </select>
          </label>
        )}
        {canPmi && (
          <>
            <label className="ex-row">
              <span>{t('exchange.pmi')}</span>
              <input type="checkbox" checked={form.pmi} onChange={(e) => setForm({ pmi: e.target.checked })} data-testid="export-pmi" />
            </label>
            {form.pmi && (
              <div className="ex-pmi" data-testid="export-pmi-rows">
                <p className="ex-hint">{t('exchange.pmiHint')}</p>
                {rows.length === 0 && <p className="ex-hint" data-testid="export-pmi-none">{t('exchange.pmiNone')}</p>}
                {rows.map((r) => (
                  <div className="ex-pmi-row" key={r.id} data-testid={`export-pmi-row-${r.id}`}>
                    <label>
                      <input type="checkbox" checked={r.include} onChange={(e) => setRow(r.id, { include: e.target.checked })} data-testid={`export-pmi-include-${r.id}`} />{' '}
                      {r.label} ({PMI_TYPES.includes(r.type) ? t(`exchange.pmiType.${r.type}` as 'exchange.pmiType.distance') : r.type}, {Math.round(r.value * 1e4) / 1e4})
                    </label>
                    {r.type === 'radius' && (
                      <label>
                        <input type="checkbox" checked={r.diameter} onChange={(e) => setRow(r.id, { diameter: e.target.checked })} data-testid={`export-pmi-diameter-${r.id}`} />{' '}
                        {t('exchange.pmiDiameter')}
                      </label>
                    )}
                    <input
                      type="text"
                      size={6}
                      placeholder={t('exchange.pmiClass')}
                      aria-label={t('exchange.pmiClass')}
                      value={r.toleranceClass}
                      disabled={!r.include || r.type === 'angle'}
                      onChange={(e) => setRow(r.id, { toleranceClass: e.target.value })}
                      data-testid={`export-pmi-class-${r.id}`}
                    />
                    <input
                      type="text"
                      size={6}
                      placeholder={t('exchange.pmiUpper')}
                      aria-label={t('exchange.pmiUpper')}
                      value={r.upper}
                      disabled={!r.include || r.toleranceClass.trim() !== ''}
                      onChange={(e) => setRow(r.id, { upper: e.target.value })}
                      data-testid={`export-pmi-upper-${r.id}`}
                    />
                    <input
                      type="text"
                      size={6}
                      placeholder={t('exchange.pmiLower')}
                      aria-label={t('exchange.pmiLower')}
                      value={r.lower}
                      disabled={!r.include || r.toleranceClass.trim() !== ''}
                      onChange={(e) => setRow(r.id, { lower: e.target.value })}
                      data-testid={`export-pmi-lower-${r.id}`}
                    />
                  </div>
                ))}
              </div>
            )}
          </>
        )}
        {form.format === 'iges' && (
          <label className="ex-row">
            <span>{t('exchange.igesMode')}</span>
            <select value={form.igesMode} onChange={(e) => setForm({ igesMode: e.target.value as ExportForm['igesMode'] })} data-testid="export-iges-mode">
              {IGES_MODES.map((m) => (
                <option key={m} value={m}>
                  {caption(t, 'exchange.igesMode.', m)}
                </option>
              ))}
            </select>
          </label>
        )}
        {!isMeshFormat(form.format) && (
          <label className="ex-row">
            <span>{t('exchange.unit')}</span>
            <select value={form.unit} onChange={(e) => setForm({ unit: e.target.value as ExportForm['unit'] })} data-testid="export-unit">
              {UNITS.map((u) => (
                <option key={u} value={u}>
                  {caption(t, 'exchange.unit.', u)}
                </option>
              ))}
            </select>
          </label>
        )}
        {form.format === 'stl' && (
          <label className="ex-row">
            <span>{t('exchange.stlFormat')}</span>
            <select value={form.stlFormat} onChange={(e) => setForm({ stlFormat: e.target.value as ExportForm['stlFormat'] })} data-testid="export-stl-format">
              {STL_FORMATS.map((f) => (
                <option key={f} value={f}>
                  {caption(t, 'exchange.stlFormat.', f)}
                </option>
              ))}
            </select>
          </label>
        )}
        {(form.format === 'obj' || form.format === 'obj-zip') && (
          <label className="ex-row">
            <span>{t('exchange.objUp')}</span>
            <select value={form.objUp} onChange={(e) => setForm({ objUp: e.target.value as ExportForm['objUp'] })} data-testid="export-obj-up">
              {(['z', 'y'] as const).map((u) => (
                <option key={u} value={u}>
                  {caption(t, 'exchange.objUp.', u)}
                </option>
              ))}
            </select>
          </label>
        )}
        {isColorFormat(form.format) && (
          <label className="ex-row" title={t('exchange.colorsHint')}>
            <span>{t('exchange.colors')}</span>
            <input type="checkbox" checked={form.colors} onChange={(e) => setForm({ colors: e.target.checked })} data-testid="export-colors" />
          </label>
        )}
        {isMeshFormat(form.format) && (
          <>
            <label className="ex-row">
              <span>{t('exchange.precision')}</span>
              <select
                value={form.precision}
                onChange={(e) => {
                  const v = e.target.value as ExportForm['precision'];
                  setForm(v === 'custom' ? { precision: v } : { precision: v, ...presetFields(v) });
                }}
                data-testid="export-precision"
              >
                {[...PRESETS, 'custom' as const].map((p) => (
                  <option key={p} value={p}>
                    {caption(t, 'exchange.precision.', p)}
                  </option>
                ))}
              </select>
            </label>
            <label className="ex-row">
              <span>{t('exchange.deflection')}</span>
              <input
                type="number"
                step="0.01"
                value={form.linearDeflection}
                onChange={(e) => setForm({ linearDeflection: e.target.value, precision: 'custom' })}
                aria-invalid={rangeError?.field === 'linearDeflection'}
                data-testid="export-deflection"
              />
            </label>
            <label className="ex-row">
              <span>{t('exchange.angle')}</span>
              <input
                type="number"
                step="1"
                value={form.angularDeflectionDeg}
                onChange={(e) => setForm({ angularDeflectionDeg: e.target.value, precision: 'custom' })}
                aria-invalid={rangeError?.field === 'angularDeflectionDeg'}
                data-testid="export-angle"
              />
            </label>
            <p className="ex-hint">{t('exchange.meshHint')}</p>
            {onStats && stats && (
              <p className="ex-hint" data-testid="export-stats">
                {stats === 'failed' ? t('exchange.statsFailed') : t('exchange.stats', { triangles: stats.triangles, area: Math.round(stats.area) })}
              </p>
            )}
            {form.format === '3mf' && zipStored && <p className="ex-hint">{t('exchange.zipStored')}</p>}
          </>
        )}
        {rangeError && (
          <p className="ex-error" role="alert" data-testid="export-range-error">
            {rangeText}
          </p>
        )}
        {pmiError && (
          <p className="ex-error" role="alert" data-testid="export-pmi-error">
            {pmiErrorText}
          </p>
        )}
        {error && (
          <p className="ex-error" role="alert" data-testid="export-error">
            {error}
          </p>
        )}
        <div className="ex-buttons">
          <button type="button" className="ex-primary" onClick={() => void save()} disabled={busy || fieldError !== null} data-testid="export-save">
            {t('exchange.save')}
          </button>
          <button type="button" onClick={onClose} disabled={busy} data-testid="export-cancel">
            {t('exchange.cancel')}
          </button>
        </div>
      </div>
    </div>
  );
};

export default ExportDialog;
