/**
 * Panel "Generators" (docs/assembly/GENERATORS.md): shaft, V-belt and chain drives, spring, bolted joint and gear pairs. The fields and
 * the calculation come from the assembly module; the panel holds the form and shows the report (RU/EN) with its diagrams
 * and the export to text and CSV. Creating and changing a generator are assembly document calls made by AssemblyApp.
 */

import React, { useEffect, useState } from 'react';
import type { AssemblyKernel, GeneratorInfo, GeneratorKind, GeneratorRecordInfo, GeneratorReport } from '../../wasm/bendcore_assembly_api.mjs';
import { useI18n } from '../app/i18n';
import type { Remote } from '../worker/wasmClient';
import { defaultForm, diagramPoints, formatReportValue, formFromParams, paramsFromForm } from './generators';
import type { GeneratorForm } from './generators';

export interface GeneratorsPanelProps {
  /** Assembly module in the WASM worker. */
  kernel: Remote<AssemblyKernel>;
  records: GeneratorRecordInfo[];
  onCreate: (kind: GeneratorKind, params: string) => void;
  onUpdate: (generator: number, params: string) => void;
  onDownload: (fileName: string, text: string, type: string) => void;
}

export const GeneratorsPanel: React.FC<GeneratorsPanelProps> = ({ kernel, records, onCreate, onUpdate, onDownload }) => {
  const { t, lang } = useI18n();
  const [catalog, setCatalog] = useState<GeneratorInfo[]>([]);
  const [kind, setKind] = useState<GeneratorKind>('shaft');
  const [selected, setSelected] = useState<number | null>(null);
  const [form, setForm] = useState<GeneratorForm>({});
  const [report, setReport] = useState<GeneratorReport | null>(null);
  const [error, setError] = useState('');
  useEffect(() => {
    let live = true;
    kernel.generatorCatalog().then((c) => live && setCatalog(c), (e: unknown) => live && setError((e as Error).message));
    return () => {
      live = false;
    };
  }, [kernel]);

  const record = records.find((r) => r.id === selected) ?? null;
  const activeKind = record?.kind ?? kind;
  const generator = catalog.find((g) => g.kind === activeKind) ?? null;
  // The form follows the chosen generator and the stored parameters (also after undo).
  const formKey = generator ? `${generator.kind}|${record ? `${record.id}|${record.params}` : 'new'}` : '';
  const [shownKey, setShownKey] = useState('');
  if (generator && shownKey !== formKey) {
    setShownKey(formKey);
    setForm(record ? formFromParams(generator.fields, record.params) : defaultForm(generator.fields));
    setReport(null);
    setError('');
  }

  const read = (): string | null => {
    if (!generator) return null;
    const result = paramsFromForm(generator.fields, form);
    if ('invalid' in result) {
      setError(t('assembly.generators.invalidNumber', { field: result.invalid.label[lang] }));
      return null;
    }
    return result.params;
  };
  /** Calculates first: a refusal of the calculation is shown here and nothing changes. */
  const calculate = async (then?: (params: string) => void) => {
    const params = read();
    if (params === null) return;
    try {
      setReport(await kernel.calculateGenerator({ kind: activeKind, params }));
      setError('');
      then?.(params);
    } catch (e) {
      setReport(null);
      setError((e as Error).message);
    }
  };

  return (
    <div className="as-panel" data-testid="generators-panel">
      <h3>{t('assembly.generators.title')}</h3>
      <label className="as-field">
        <span>{t('assembly.generators.existing')}</span>
        <select data-testid="generator-record" value={selected ?? ''} onChange={(e) => setSelected(e.target.value === '' ? null : Number(e.target.value))}>
          <option value="">{t('assembly.generators.new')}</option>
          {records.map((r) => (
            <option key={r.id} value={r.id}>
              {r.name}
            </option>
          ))}
        </select>
      </label>
      <label className="as-field">
        <span>{t('assembly.generators.kind')}</span>
        <select data-testid="generator-kind" value={activeKind} disabled={record !== null} onChange={(e) => setKind(e.target.value as GeneratorKind)}>
          {catalog.map((g) => (
            <option key={g.kind} value={g.kind}>
              {g.title[lang]}
            </option>
          ))}
        </select>
      </label>
      {generator?.fields.map((f) => (
        <label className="as-field" key={`${generator.kind}.${f.key}`}>
          <span>
            {f.label[lang]}
            {f.unit ? `, ${f.unit}` : ''}
          </span>
          {f.type === 'choice' ? (
            <select data-testid={`generator-field-${f.key}`} value={form[f.key] ?? ''} onChange={(e) => setForm({ ...form, [f.key]: e.target.value })}>
              {f.options.map((o) => (
                <option key={o} value={o}>
                  {o}
                </option>
              ))}
            </select>
          ) : (
            <input
              data-testid={`generator-field-${f.key}`}
              value={form[f.key] ?? ''}
              inputMode={f.type === 'number' ? 'decimal' : 'text'}
              onChange={(e) => setForm({ ...form, [f.key]: e.target.value })}
            />
          )}
        </label>
      ))}
      <div className="as-actions">
        <button type="button" data-testid="generator-calculate" onClick={() => void calculate()}>
          {t('assembly.generators.calculate')}
        </button>
        {record ? (
          <button type="button" data-testid="generator-apply" onClick={() => void calculate((params) => onUpdate(record.id, params))}>
            {t('assembly.generators.apply')}
          </button>
        ) : (
          <button type="button" data-testid="generator-create" onClick={() => void calculate((params) => onCreate(activeKind, params))}>
            {t('assembly.generators.create')}
          </button>
        )}
      </div>
      {error && (
        <p className="as-bad" role="alert" data-testid="generator-error">
          {error}
        </p>
      )}
      {report && (
        <div data-testid="generator-report">
          <h4>{report.title[lang]}</h4>
          {report.sections.map((s) => (
            <table className="as-table" key={s.key}>
              <caption>{s.title[lang]}</caption>
              <tbody>
                {s.rows.map((r) => (
                  <tr key={r.key} data-testid={`generator-row-${r.key}`}>
                    <td>{r.label[lang]}</td>
                    <td>{formatReportValue(r.value, r.text)}</td>
                    <td>{r.unit}</td>
                  </tr>
                ))}
              </tbody>
            </table>
          ))}
          {report.diagrams.map((d) => {
            const plot = diagramPoints(d.x, d.y, 260, 60);
            return (
              <figure key={d.key}>
                <figcaption>
                  {d.title[lang]}: {formatReportValue(plot.max, '')} {d.unit}
                </figcaption>
                <svg viewBox="0 0 260 60" width="100%" role="img" aria-label={d.title[lang]}>
                  <line x1="0" x2="260" y1={plot.zero} y2={plot.zero} stroke="currentColor" strokeOpacity="0.4" />
                  <polyline points={plot.points} fill="none" stroke="currentColor" />
                </svg>
              </figure>
            );
          })}
          <ul>
            {report.notes.map((n) => (
              <li key={n.text.en} className={n.severity === 'warning' ? 'as-warn' : 'as-note'} data-testid={`generator-note-${n.severity}`}>
                {n.text[lang]}
              </li>
            ))}
          </ul>
          <div className="as-actions">
            <button type="button" data-testid="generator-export-text" onClick={() => onDownload(`${activeKind}.txt`, report.textExport[lang], 'text/plain')}>
              {t('assembly.generators.exportText')}
            </button>
            <button type="button" data-testid="generator-export-csv" onClick={() => onDownload(`${activeKind}.csv`, `\uFEFF${report.csvExport[lang]}`, 'text/csv')}>
              {t('assembly.generators.exportCsv')}
            </button>
          </div>
        </div>
      )}
    </div>
  );
};
