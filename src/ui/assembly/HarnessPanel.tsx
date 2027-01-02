/**
 * Panel "Harnesses" (docs/assembly/HARNESS.md): connectors with contacts, wires, junctions and branches of a harness;
 * lengths, connection table (CSV) and flat development (DXF, SVG). Document edits are made by AssemblyApp.
 */

import React, { useEffect, useState } from 'react';
import type { AssemblyKernel, ConnectorInfo, HarnessCatalog, HarnessInfo, HarnessReport } from '../../wasm/bendcore_assembly_api.mjs';
import { useI18n } from '../app/i18n';
import type { Remote } from '../worker/wasmClient';
import { emptyHarnessForm, harnessFormFromParams, paramsFromHarnessForm } from './harness';
import type { HarnessForm } from './harness';
import type { RoutePort } from './routing';

export interface HarnessPanelProps {
  kernel: Remote<AssemblyKernel>;
  connectors: ConnectorInfo[];
  records: HarnessInfo[];
  /** The face picked in the viewport: a support of a connector or a clamp. */
  pick: RoutePort | null;
  /** Changes with every document edit: the report is read again. */
  revision: unknown;
  onReport: (harness: number) => Promise<HarnessReport>;
  onInsert: (params: string) => void;
  onCreate: (params: string) => void;
  onUpdate: (harness: number, params?: string) => void;
  onDownload: (fileName: string, text: string, type: string) => void;
}

const fixed = (v: number, digits: number) => v.toFixed(digits);
const triple = (text: string): number[] | null => {
  const v = text.trim().split(/[\s;]+/).map((w) => Number(w.replace(',', '.')));
  return v.length === 3 && v.every(Number.isFinite) ? v : null;
};

export const HarnessPanel: React.FC<HarnessPanelProps> = (props) => {
  const { kernel, connectors, records, pick, revision, onReport, onInsert, onCreate, onUpdate, onDownload } = props;
  const { t, lang } = useI18n();
  const [catalog, setCatalog] = useState<HarnessCatalog | null>(null);
  const [type, setType] = useState('rect-1x4');
  const [position, setPosition] = useState('0 0 0');
  const [direction, setDirection] = useState('1 0 0');
  const [offset, setOffset] = useState('10');
  const [selected, setSelected] = useState<number | null>(null);
  const [form, setForm] = useState<HarnessForm>(emptyHarnessForm);
  const [report, setReport] = useState<HarnessReport | null>(null);
  const [error, setError] = useState('');
  useEffect(() => {
    let live = true;
    kernel.harnessCatalog().then((c) => live && setCatalog(c), (e: unknown) => live && setError((e as Error).message));
    return () => {
      live = false;
    };
  }, [kernel]);

  const record = records.find((r) => r.id === selected) ?? null;
  // The form follows the chosen harness and its stored parameters (also after undo).
  const formKey = record ? `${record.id}|${record.params}` : 'new';
  const [shownKey, setShownKey] = useState('new');
  if (shownKey !== formKey) {
    setShownKey(formKey);
    if (record) setForm(harnessFormFromParams(record.params));
    setError('');
  }
  const recordId = record?.id ?? null;
  useEffect(() => {
    let live = true;
    setReport(null);
    if (recordId !== null) onReport(recordId).then((r) => live && setReport(r), (e: unknown) => live && setError((e as Error).message));
    return () => {
      live = false;
    };
  }, [recordId, revision]); // eslint-disable-line react-hooks/exhaustive-deps

  const invalid = (field: string, line?: number) =>
    setError(t('assembly.harness.invalid', { field: t(`assembly.harness.field.${field}` as 'assembly.harness.field.wires'), line: line ?? 1 }));
  const insert = (onFace: boolean) => {
    if (onFace) {
      if (!pick) return;
      setError('');
      onInsert(JSON.stringify({ type, component: pick.component, face: pick.face }));
      return;
    }
    const p = triple(position);
    const d = triple(direction);
    if (!p || !d) return invalid(p ? 'direction' : 'position');
    setError('');
    onInsert(JSON.stringify({ type, position: p, direction: d }));
  };
  const submit = () => {
    const result = paramsFromHarnessForm(form);
    if ('invalid' in result) return invalid(result.invalid.field, result.invalid.line);
    setError('');
    if (record) onUpdate(record.id, result.params);
    else onCreate(result.params);
  };
  const set = (key: keyof HarnessForm, value: string) => setForm((f) => ({ ...f, [key]: value }));
  /** Adds the picked face as a clamp at the end of the last branch. */
  const addClamp = () => {
    if (!pick) return;
    const rows = form.branches.replace(/\s+$/, '');
    set('branches', `${rows} @${pick.component.join('.')}:${pick.face}:${Number(offset.replace(',', '.')) || 0}`);
  };
  const input = (key: 'bendRadius' | 'lead' | 'slackPercent' | 'slackPerEnd' | 'packing') => (
    <label className="as-field">
      <span>{t(`assembly.harness.${key}`)}</span>
      <input data-testid={`harness-${key}`} value={form[key]} onChange={(e) => set(key, e.target.value)} />
    </label>
  );
  const area = (key: 'wires' | 'nodes' | 'branches', rows: number) => (
    <label className="as-field">
      <span>{t(`assembly.harness.${key}`)}</span>
      <textarea data-testid={`harness-${key}`} rows={rows} value={form[key]} onChange={(e) => set(key, e.target.value)} />
    </label>
  );
  const plain = (id: string, value: string, setValue: (v: string) => void) => (
    <label className="as-field">
      <span>{t(`assembly.harness.${id}` as 'assembly.harness.position')}</span>
      <input data-testid={`harness-${id}`} value={value} onChange={(e) => setValue(e.target.value)} />
    </label>
  );

  return (
    <div className="as-panel" data-testid="harness-panel">
      <h3>{t('assembly.harness.title')}</h3>
      <p className="as-note">{t('assembly.harness.unverified')}</p>
      <h4>{t('assembly.harness.connectors')}</h4>
      <label className="as-field">
        <span>{t('assembly.harness.type')}</span>
        <select data-testid="harness-type" value={type} onChange={(e) => setType(e.target.value)}>
          {(catalog?.connectors ?? []).map((c) => (
            <option key={c.id} value={c.id}>
              {lang === 'ru' ? c.nameRu : c.nameEn}
            </option>
          ))}
        </select>
      </label>
      {plain('position', position, setPosition)}
      {plain('direction', direction, setDirection)}
      <div className="as-actions">
        <button type="button" data-testid="harness-insert" onClick={() => insert(false)}>
          {t('assembly.harness.insert')}
        </button>
        <button type="button" data-testid="harness-insert-face" disabled={!pick} onClick={() => insert(true)}>
          {t('assembly.harness.insertFace')}
        </button>
      </div>
      <ul data-testid="harness-connectors">
        {connectors.map((c) => (
          <li key={c.id}>
            {c.name}: {t('assembly.harness.contacts', { list: c.contacts.join(', ') })}
          </li>
        ))}
      </ul>
      <label className="as-field">
        <span>{t('assembly.harness.existing')}</span>
        <select data-testid="harness-record" value={selected ?? ''} onChange={(e) => setSelected(e.target.value === '' ? null : Number(e.target.value))}>
          <option value="">{t('assembly.harness.new')}</option>
          {records.map((r) => (
            <option key={r.id} value={r.id}>
              {r.name}
            </option>
          ))}
        </select>
      </label>
      {area('wires', 4)}
      <p className="as-note">{t('assembly.harness.colors', { list: (catalog?.colors ?? []).join(', '), sections: (catalog?.wires ?? []).map((w) => w.section).join(', ') })}</p>
      {area('nodes', 2)}
      {area('branches', 3)}
      {plain('offset', offset, setOffset)}
      <button type="button" data-testid="harness-add-clamp" disabled={!pick} onClick={addClamp}>
        {t('assembly.harness.addClamp')}
      </button>
      {input('bendRadius')}
      {input('lead')}
      {input('slackPercent')}
      {input('slackPerEnd')}
      {input('packing')}
      <div className="as-actions">
        <button type="button" data-testid={record ? 'harness-apply' : 'harness-create'} onClick={submit}>
          {record ? t('assembly.harness.apply') : t('assembly.harness.create')}
        </button>
        {record && (
          <button type="button" data-testid="harness-rebuild" onClick={() => onUpdate(record.id)}>
            {t('assembly.harness.rebuild')}
          </button>
        )}
      </div>
      {error && (
        <p className="as-bad" role="alert" data-testid="harness-error">
          {error}
        </p>
      )}
      {report && (
        <div data-testid="harness-report">
          <table className="as-table" data-testid="harness-branch-table">
            <thead>
              <tr>
                <th>{t('assembly.harness.branch')}</th>
                <th>{t('assembly.harness.length')}</th>
                <th>Ø</th>
                <th>R</th>
              </tr>
            </thead>
            <tbody>
              {report.branches.map((b) => (
                <tr key={`${b.from}-${b.to}`}>
                  <td>
                    {b.from}–{b.to}
                  </td>
                  <td>{fixed(b.length, 1)}</td>
                  <td>{fixed(b.diameter, 1)}</td>
                  <td>{fixed(b.radius, 1)}</td>
                </tr>
              ))}
            </tbody>
          </table>
          <table className="as-table" data-testid="harness-table">
            <thead>
              <tr>
                <th>{t('assembly.harness.wire')}</th>
                <th>{t('assembly.harness.from')}</th>
                <th>{t('assembly.harness.to')}</th>
                <th>{t('assembly.harness.length')}</th>
                <th>{t('assembly.harness.cut')}</th>
              </tr>
            </thead>
            <tbody>
              {report.wires.map((w) => (
                <tr key={w.name}>
                  <td>{w.name}</td>
                  <td>{w.from}</td>
                  <td>{w.to}</td>
                  <td>{fixed(w.length, 1)}</td>
                  <td>{fixed(w.cut, 1)}</td>
                </tr>
              ))}
            </tbody>
          </table>
          <ul data-testid="harness-notes">
            {report.notes.map((n) => (
              <li key={n.en} className="as-warn">
                {n[lang]}
              </li>
            ))}
          </ul>
          <p data-testid="harness-sheet">{t('assembly.harness.sheet', { format: report.flat.format, scale: report.flat.scale })}</p>
          <img
            data-testid="harness-flat"
            alt={t('assembly.harness.flat')}
            style={{ width: '100%', background: '#fff' }}
            src={`data:image/svg+xml;charset=utf-8,${encodeURIComponent(report.flat.svg)}`}
          />
          <div className="as-actions">
            <button type="button" data-testid="harness-export-csv" onClick={() => onDownload('connections.csv', `\uFEFF${report.csvExport[lang]}`, 'text/csv')}>
              {t('assembly.harness.exportCsv')}
            </button>
            <button type="button" data-testid="harness-export-dxf" onClick={() => onDownload('harness.dxf', report.flat.dxf, 'application/dxf')}>
              DXF
            </button>
            <button type="button" data-testid="harness-export-svg" onClick={() => onDownload('harness.svg', report.flat.svg, 'image/svg+xml')}>
              SVG
            </button>
          </div>
        </div>
      )}
    </div>
  );
};
