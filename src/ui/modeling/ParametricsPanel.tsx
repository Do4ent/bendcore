// Parametrics of level 2 (docs/modeling/EXPRESSIONS.md): syntax hint, variables that measure the
// model (mass, volume, area, distance), validation rules and project (global) variables.
import React, { useState } from 'react';
import { useI18n } from '../app/i18n';
import type {
  MeasureQuantity,
  MeasureVariableSpec,
  MeasureVariableView,
  PartProjectVariables,
  RuleSpec,
  RuleView,
  RuleViolation,
} from '../../wasm/bendcore_modeling_api.mjs';

export interface PickedElement {
  kind: 'face' | 'edge';
  index: number;
  name: string;
}

export interface ParametricsPanelProps {
  measures: readonly MeasureVariableView[];
  rules: readonly RuleView[];
  violations: readonly RuleViolation[];
  project: PartProjectVariables | null;
  features: readonly { id: string; label: string }[];
  /** Element selected in the viewport (for the distance between two elements). */
  selection: PickedElement | null;
  disabled: boolean;
  onSetMeasure(spec: { name: string; quantity: MeasureQuantity; after: string; a?: PickedElement; b?: PickedElement }): void;
  onRemoveMeasure(name: string): void;
  onSetRule(rule: RuleSpec): void;
  onRemoveRule(id: string): void;
  onImportProject(text: string, source: string): void;
  onExportProject(): void;
  onSyncProject(): void;
  onDetachProject(): void;
}

const QUANTITIES: MeasureQuantity[] = ['mass', 'volume', 'area', 'distance'];
const QUANTITY_KEY = {
  mass: 'part.l2.q.mass',
  volume: 'part.l2.q.volume',
  area: 'part.l2.q.area',
  distance: 'part.l2.q.distance',
} as const;

/** Message of a rule in the language of the page. */
export function ruleText(r: { message: string; messageEn: string; id: string }, lang: string): string {
  const text = lang === 'ru' ? r.message || r.messageEn : r.messageEn || r.message;
  return text || r.id;
}

const ParametricsPanel: React.FC<ParametricsPanelProps> = ({
  measures,
  rules,
  violations,
  project,
  features,
  selection,
  disabled,
  onSetMeasure,
  onRemoveMeasure,
  onSetRule,
  onRemoveRule,
  onImportProject,
  onExportProject,
  onSyncProject,
  onDetachProject,
}) => {
  const { t, lang } = useI18n();
  const [measure, setMeasure] = useState<{ name: string; quantity: MeasureQuantity; after: string }>({ name: '', quantity: 'mass', after: '' });
  const [pickA, setPickA] = useState<PickedElement | null>(null);
  const [pickB, setPickB] = useState<PickedElement | null>(null);
  const [rule, setRuleDraft] = useState<{ id: string; condition: string; message: string; messageEn: string; severity: 'error' | 'warning' }>({
    id: '',
    condition: '',
    message: '',
    messageEn: '',
    severity: 'error',
  });
  const distance = measure.quantity === 'distance';
  const measureReady = measure.name.trim() !== '' && (!distance || (pickA !== null && pickB !== null));
  const failed = violations.filter((v) => v.severity === 'error');
  const warned = violations.filter((v) => v.severity === 'warning');
  return (
    <section className="pm-parametrics" data-testid="parametrics">
      <h2>{t('part.l2.title')}</h2>
      {failed.length > 0 && (
        <div className="pm-rule-banner pm-rule-error" role="alert" data-testid="rule-banner">
          {failed.map((v) => (
            <div key={v.id} data-testid={`rule-violation-${v.id}`}>
              {t('part.l2.ruleBroken', { id: v.id })}: {ruleText(v, lang)} <small>({v.detail})</small>
            </div>
          ))}
        </div>
      )}
      {warned.length > 0 && (
        <div className="pm-rule-banner pm-rule-warning" role="status" data-testid="rule-warning">
          {warned.map((v) => (
            <div key={v.id}>
              {t('part.l2.ruleWarning', { id: v.id })}: {ruleText(v, lang)}
            </div>
          ))}
        </div>
      )}
      <details className="pm-syntax" data-testid="syntax-hint">
        <summary>{t('part.l2.syntax')}</summary>
        <ul>
          <li>{t('part.l2.syntaxIf')}</li>
          <li>{t('part.l2.syntaxCompare')}</li>
          <li>{t('part.l2.syntaxFunctions')}</li>
          <li>{t('part.l2.syntaxMeasure')}</li>
        </ul>
      </details>

      <h3>{t('part.l2.measures')}</h3>
      <table data-testid="measure-table">
        <tbody>
          {measures.map((m) => (
            <tr key={m.name} data-testid={`measure-${m.name}`}>
              <td>{m.name}</td>
              <td>{t(QUANTITY_KEY[m.quantity])}</td>
              <td title={m.error}>{m.error ? '!' : `= ${m.value === null ? '' : Number(m.value.toPrecision(6))} ${m.unit}`}</td>
              <td>
                <button type="button" aria-label={t('part.l2.removeMeasure', { name: m.name })} disabled={disabled} onClick={() => onRemoveMeasure(m.name)}>
                  ×
                </button>
              </td>
            </tr>
          ))}
        </tbody>
      </table>
      {measures.some((m) => m.error) && (
        <div className="pm-measure-errors" role="alert" data-testid="measure-errors">
          {measures.filter((m) => m.error).map((m) => (
            <div key={m.name}>
              {m.name}: {m.error}
            </div>
          ))}
        </div>
      )}
      <div className="pm-row">
        <input placeholder={t('part.variableName')} value={measure.name} data-testid="measure-name" disabled={disabled} onChange={(e) => setMeasure({ ...measure, name: e.target.value })} />
        <select value={measure.quantity} data-testid="measure-quantity" disabled={disabled} onChange={(e) => setMeasure({ ...measure, quantity: e.target.value as MeasureQuantity })}>
          {QUANTITIES.map((q) => (
            <option key={q} value={q}>
              {t(QUANTITY_KEY[q])}
            </option>
          ))}
        </select>
        <select value={measure.after} data-testid="measure-after" title={t('part.l2.after')} disabled={disabled} onChange={(e) => setMeasure({ ...measure, after: e.target.value })}>
          <option value="">{t('part.l2.afterFinal')}</option>
          {features.map((f) => (
            <option key={f.id} value={f.id}>
              {f.label || f.id}
            </option>
          ))}
        </select>
      </div>
      {distance && (
        <div className="pm-row">
          <button type="button" data-testid="measure-pick-a" disabled={disabled || !selection} onClick={() => selection && setPickA(selection)}>
            A{pickA ? `: ${pickA.name}` : ''}
          </button>
          <button type="button" data-testid="measure-pick-b" disabled={disabled || !selection} onClick={() => selection && setPickB(selection)}>
            B{pickB ? `: ${pickB.name}` : ''}
          </button>
        </div>
      )}
      <button
        type="button"
        data-testid="measure-add"
        disabled={disabled || !measureReady}
        onClick={() => {
          onSetMeasure({ name: measure.name.trim(), quantity: measure.quantity, after: measure.after, ...(distance && pickA && pickB ? { a: pickA, b: pickB } : {}) });
          setMeasure({ ...measure, name: '' });
          setPickA(null);
          setPickB(null);
        }}
      >
        {t('part.l2.addMeasure')}
      </button>

      <h3>{t('part.l2.rules')}</h3>
      <table data-testid="rule-table">
        <tbody>
          {rules.map((r) => (
            <tr key={r.id} data-testid={`rule-${r.id}`}>
              <td title={r.error}>{r.error ? '!' : r.satisfied ? '✓' : '✗'}</td>
              <td>{r.id}</td>
              <td>
                <code>{r.condition}</code>
              </td>
              <td>{r.severity === 'error' ? t('part.l2.severityError') : t('part.l2.severityWarning')}</td>
              <td>
                <button type="button" aria-label={t('part.l2.removeRule', { id: r.id })} disabled={disabled} onClick={() => onRemoveRule(r.id)}>
                  ×
                </button>
              </td>
            </tr>
          ))}
        </tbody>
      </table>
      <div className="pm-row">
        <input placeholder={t('part.l2.ruleId')} value={rule.id} data-testid="rule-id" disabled={disabled} onChange={(e) => setRuleDraft({ ...rule, id: e.target.value })} />
        <input placeholder={t('part.l2.ruleCondition')} value={rule.condition} data-testid="rule-condition" disabled={disabled} onChange={(e) => setRuleDraft({ ...rule, condition: e.target.value })} />
      </div>
      <div className="pm-row">
        <input placeholder={t('part.l2.messageRu')} value={rule.message} data-testid="rule-message-ru" disabled={disabled} onChange={(e) => setRuleDraft({ ...rule, message: e.target.value })} />
        <input placeholder={t('part.l2.messageEn')} value={rule.messageEn} data-testid="rule-message-en" disabled={disabled} onChange={(e) => setRuleDraft({ ...rule, messageEn: e.target.value })} />
        <select value={rule.severity} data-testid="rule-severity" disabled={disabled} onChange={(e) => setRuleDraft({ ...rule, severity: e.target.value as 'error' | 'warning' })}>
          <option value="error">{t('part.l2.severityError')}</option>
          <option value="warning">{t('part.l2.severityWarning')}</option>
        </select>
      </div>
      <button
        type="button"
        data-testid="rule-add"
        disabled={disabled || !rule.id.trim() || !rule.condition.trim()}
        onClick={() => {
          onSetRule({ id: rule.id.trim(), condition: rule.condition.trim(), message: rule.message, messageEn: rule.messageEn, severity: rule.severity });
          setRuleDraft({ ...rule, id: '', condition: '', message: '', messageEn: '' });
        }}
      >
        {t('part.l2.addRule')}
      </button>

      <h3>{t('part.l2.project')}</h3>
      {project ? (
        <div data-testid="project-vars">
          <div>
            {t('part.l2.projectSource', { source: project.source, revision: String(project.revision) })}
          </div>
          <table>
            <tbody>
              {project.variables.map((v) => (
                <tr key={v.name} data-testid={`project-var-${v.name}`}>
                  <td>{v.name}</td>
                  <td>
                    <code>{v.expression}</code>
                  </td>
                  <td title={v.error}>{v.error ? '!' : `= ${v.value === null ? '' : Number(v.value.toPrecision(6))}`}</td>
                  <td>{v.overridden ? t('part.l2.overridden') : ''}</td>
                </tr>
              ))}
            </tbody>
          </table>
        </div>
      ) : (
        <div className="pm-muted" data-testid="project-none">
          {t('part.l2.projectNone')}
        </div>
      )}
      <div className="pm-row">
        <label className="pm-file-button">
          <input
            type="file"
            accept=".json,application/json"
            data-testid="project-import"
            disabled={disabled}
            onChange={(e) => {
              const file = e.target.files?.[0];
              e.target.value = '';
              if (file) void file.text().then((text) => onImportProject(text, file.name));
            }}
          />
          {t('part.l2.projectImport')}
        </label>
        <button type="button" data-testid="project-export" disabled={disabled || !project} onClick={onExportProject}>
          {t('part.l2.projectExport')}
        </button>
        <button type="button" data-testid="project-sync" disabled={disabled || !project} onClick={onSyncProject}>
          {t('part.l2.projectSync')}
        </button>
        <button type="button" data-testid="project-detach" disabled={disabled || !project} onClick={onDetachProject}>
          {t('part.l2.projectDetach')}
        </button>
      </div>
    </section>
  );
};

export default ParametricsPanel;
