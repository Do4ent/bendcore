/**
 * Panel "Pipelines" (docs/assembly/PIPING.md): the form of a route (points, ports of components or a 3D sketch), the
 * pipe size, ends, tees and reducers; lengths, specification and bending table of a stored route with CSV export.
 * Creating and changing a route are assembly document calls made by AssemblyApp.
 */

import React, { useEffect, useState } from 'react';
import type { AssemblyKernel, PipeReport, PipeRouteInfo, PipeStandardInfo } from '../../wasm/bendcore_assembly_api.mjs';
import { useI18n } from '../app/i18n';
import { kernelMessageLine, localizeKernelMessage } from '../app/kernelMessages';
import type { Remote } from '../worker/wasmClient';
import { emptyRouteForm, paramsFromRouteForm, routeFormFromParams } from './routing';
import type { EndKind, RouteForm, RoutePort, RouteSource } from './routing';

export interface RoutingPanelProps {
  kernel: Remote<AssemblyKernel>;
  records: PipeRouteInfo[];
  /** Top-level components (the source of a 3D sketch). */
  components: { id: number; name: string }[];
  /** The face picked in the viewport, a candidate for a port. */
  pick: RoutePort | null;
  /** Changes with every document edit: the report is read again. */
  revision: unknown;
  onReport: (route: number) => Promise<PipeReport>;
  onCreate: (params: string) => void;
  onUpdate: (route: number, params?: string) => void;
  onDownload: (fileName: string, text: string, type: string) => void;
}

const ENDS: EndKind[] = ['none', 'flange', 'cap'];
const fixed = (v: number, digits: number) => v.toFixed(digits);

export const RoutingPanel: React.FC<RoutingPanelProps> = ({ kernel, records, components, pick, revision, onReport, onCreate, onUpdate, onDownload }) => {
  const { t, lang } = useI18n();
  const [standards, setStandards] = useState<PipeStandardInfo[]>([]);
  const [selected, setSelected] = useState<number | null>(null);
  const [form, setForm] = useState<RouteForm>(emptyRouteForm);
  const [report, setReport] = useState<PipeReport | null>(null);
  const [error, setError] = useState('');
  useEffect(() => {
    let live = true;
    kernel.pipeCatalog().then((c) => live && setStandards(c.standards), (e: unknown) => live && setError((e as Error).message));
    return () => {
      live = false;
    };
  }, [kernel]);

  const record = records.find((r) => r.id === selected) ?? null;
  // The form follows the chosen route and its stored parameters (also after undo).
  const formKey = record ? `${record.id}|${record.params}` : 'new';
  const [shownKey, setShownKey] = useState('new');
  if (shownKey !== formKey) {
    setShownKey(formKey);
    if (record) setForm(routeFormFromParams(record.params));
    setError('');
  }
  const recordId = record?.id ?? null;
  useEffect(() => {
    let live = true;
    setReport(null);
    if (recordId !== null)
      onReport(recordId).then((r) => live && setReport(r), (e: unknown) => live && setError((e as Error).message));
    return () => {
      live = false;
    };
  }, [recordId, revision]); // eslint-disable-line react-hooks/exhaustive-deps

  const set = <K extends keyof RouteForm>(key: K, value: RouteForm[K]) => setForm((f) => ({ ...f, [key]: value }));
  const submit = () => {
    const result = paramsFromRouteForm(form);
    if ('invalid' in result) {
      const { field, line } = result.invalid;
      setError(t('assembly.routing.invalid', { field: t(`assembly.routing.field.${field}`), line: line ?? 1 }));
      return;
    }
    setError('');
    if (record) onUpdate(record.id, result.params);
    else onCreate(result.params);
  };

  const sizes = standards.find((s) => s.id === form.standard)?.sizes ?? [];
  const select = <K extends keyof RouteForm>(key: K, options: [string, string][]) => (
    <label className="as-field">
      <span>{t(`assembly.routing.${key}` as 'assembly.routing.mode')}</span>
      <select data-testid={`routing-${key}`} value={form[key] as string} onChange={(e) => set(key, e.target.value as RouteForm[K])}>
        {options.map(([value, label]) => (
          <option key={value} value={value}>
            {label}
          </option>
        ))}
      </select>
    </label>
  );
  const text = (key: 'bendRadius' | 'lead' | 'sketchFeature' | 'material' | 'slope' | 'supportSpacing' | 'supportOffset' | 'avoidClearance' | 'avoidStep') => (
    <label className="as-field">
      <span>{t(`assembly.routing.${key}`)}</span>
      <input data-testid={`routing-${key}`} value={form[key]} onChange={(e) => set(key, e.target.value)} />
    </label>
  );
  const area = (key: 'points' | 'branches' | 'reducers', rows: number) => (
    <label className="as-field">
      <span>{t(`assembly.routing.${key}`)}</span>
      <textarea data-testid={`routing-${key}`} rows={rows} value={form[key]} onChange={(e) => set(key, e.target.value)} />
    </label>
  );
  const port = (key: 'from' | 'to') => (
    <div className="as-field">
      <span>
        {t(`assembly.routing.${key}`)}: <span data-testid={`routing-${key}`}>{form[key]?.label ?? '—'}</span>
      </span>
      <button type="button" data-testid={`routing-take-${key}`} disabled={!pick} onClick={() => set(key, pick)}>
        {t('assembly.routing.takeFace')}
      </button>
    </div>
  );

  return (
    <div className="as-panel" data-testid="routing-panel">
      <h3>{t('assembly.routing.title')}</h3>
      <p className="as-note">{t('assembly.routing.unverified')}</p>
      <label className="as-field">
        <span>{t('assembly.routing.existing')}</span>
        <select data-testid="routing-record" value={selected ?? ''} onChange={(e) => setSelected(e.target.value === '' ? null : Number(e.target.value))}>
          <option value="">{t('assembly.routing.new')}</option>
          {records.map((r) => (
            <option key={r.id} value={r.id}>
              {r.name}
            </option>
          ))}
        </select>
      </label>
      {select('mode', [['fittings', t('assembly.routing.mode.fittings')], ['bent', t('assembly.routing.mode.bent')]])}
      {select('standard', standards.map((s) => [s.id, s.name]))}
      {select('size', sizes.map((s) => [s.key, `${s.key} (${fixed(s.massPerMetre, 2)} ${t('assembly.routing.kgPerMetre')})`]))}
      {form.mode === 'bent' && text('bendRadius')}
      {select('source', (['points', 'ports', 'sketch3d'] as RouteSource[]).map((s) => [s, t(`assembly.routing.source.${s}`)]))}
      {form.source === 'ports' && (
        <>
          {port('from')}
          {port('to')}
          {text('lead')}
          {text('avoidClearance')}
          {form.avoidClearance.trim() !== '' && text('avoidStep')}
        </>
      )}
      {form.source === 'sketch3d' ? (
        <>
          {select('sketchComponent', [['', '—'], ...components.map((c): [string, string] => [String(c.id), c.name])])}
          {text('sketchFeature')}
        </>
      ) : (
        area('points', 4)
      )}
      {select('start', ENDS.map((e) => [e, t(`assembly.routing.end.${e}`)]))}
      {select('end', ENDS.map((e) => [e, t(`assembly.routing.end.${e}`)]))}
      {(form.start === 'flange' || form.end === 'flange' || form.branches.includes('flange')) && select('pressure', [['10', 'PN10'], ['16', 'PN16']])}
      {form.mode === 'fittings' && (
        <>
          {area('branches', 2)}
          {area('reducers', 2)}
        </>
      )}
      {text('slope')}
      {text('supportSpacing')}
      {form.supportSpacing.trim() !== '' && text('supportOffset')}
      {form.source !== 'points' && (
        <label className="as-field">
          <span>{t('assembly.routing.autoUpdate')}</span>
          <input type="checkbox" data-testid="routing-autoUpdate" checked={form.autoUpdate} onChange={(e) => set('autoUpdate', e.target.checked)} />
        </label>
      )}
      {text('material')}
      <div className="as-actions">
        <button type="button" data-testid={record ? 'routing-apply' : 'routing-create'} onClick={submit}>
          {record ? t('assembly.routing.apply') : t('assembly.routing.create')}
        </button>
        {record && (
          <button type="button" data-testid="routing-rebuild" onClick={() => onUpdate(record.id)}>
            {t('assembly.routing.rebuild')}
          </button>
        )}
      </div>
      {record?.stale && (
        <p className="as-warn" data-testid="routing-stale">
          {t('assembly.routing.stale')}
        </p>
      )}
      {record?.updateError && (
        <p className="as-bad" data-testid="routing-update-error">
          {t('assembly.routing.updateError', { message: kernelMessageLine(localizeKernelMessage(t, 'message', record.updateError)) })}
        </p>
      )}
      {error && (
        <p className="as-bad" role="alert" data-testid="routing-error">
          {error}
        </p>
      )}
      {report && (
        <div data-testid="routing-report">
          <p data-testid="routing-totals">
            {t('assembly.routing.totals', {
              axis: fixed(report.axisLength, 1),
              pipe: fixed(report.pipeLength, 1),
              mass: fixed(report.mass, 3),
            })}
          </p>
          <table className="as-table" data-testid="routing-spec">
            <thead>
              <tr>
                <th>{t('assembly.routing.name')}</th>
                <th>{t('assembly.routing.quantity')}</th>
                <th>{t('assembly.routing.length')}</th>
                <th>{t('assembly.routing.mass')}</th>
              </tr>
            </thead>
            <tbody>
              {report.rows.map((r) => (
                <tr key={r.name}>
                  <td>{r.name}</td>
                  <td>{r.quantity}</td>
                  <td>{r.length > 0 ? fixed(r.length, 1) : ''}</td>
                  <td>{fixed(r.mass, 3)}</td>
                </tr>
              ))}
            </tbody>
          </table>
          {report.lra.length > 0 && (
            <table className="as-table" data-testid="routing-lra">
              <caption>{t('assembly.routing.lra')}</caption>
              <thead>
                <tr>
                  <th>{t('assembly.routing.bend')}</th>
                  <th>L</th>
                  <th>R</th>
                  <th>A</th>
                </tr>
              </thead>
              <tbody>
                {report.lra.map((r, i) => (
                  <tr key={i}>
                    <td>{r.end ? t('assembly.routing.tail') : r.bend}</td>
                    <td>{fixed(r.L, 1)}</td>
                    <td>{r.end ? '' : fixed(r.R, 1)}</td>
                    <td>{r.end ? '' : fixed(r.A, 1)}</td>
                  </tr>
                ))}
              </tbody>
            </table>
          )}
          <ul>
            {report.notes.map((n) => (
              <li key={n.en} className="as-warn">
                {n[lang]}
              </li>
            ))}
          </ul>
          <div className="as-actions">
            <button type="button" data-testid="routing-export-spec" onClick={() => onDownload('pipeline.csv', `\uFEFF${report.csvExport[lang]}`, 'text/csv')}>
              {t('assembly.routing.exportSpec')}
            </button>
            {report.lra.length > 0 && (
              <button type="button" data-testid="routing-export-lra" onClick={() => onDownload('lra.csv', `\uFEFF${report.lraExport[lang]}`, 'text/csv')}>
                {t('assembly.routing.exportLra')}
              </button>
            )}
          </div>
        </div>
      )}
    </div>
  );
};
