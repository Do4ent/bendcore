/**
 * Comparison, colouring and sensor panels of the assembly page (docs/assembly/ANALYSIS.md, sections
 * 8-10; docs/ui/ASSEMBLY_UI.md). Panels hold only form state; the kernel calls and the undo steps are
 * made by AssemblyApp through the callbacks.
 */

import React, { useState } from 'react';
import type {
  AssemblyComparison,
  AssemblySensor,
  AssemblyState,
  SensorCondition,
  SensorKind,
  SensorReport,
  SensorSpec,
  VisualizationMode,
  VisualizationReport,
  VisualizationSettings,
} from '../../wasm/bendcore_assembly_api.mjs';
import { caption, useI18n } from '../app/i18n';
import { NumberField } from './AnalysisPanels';
import { changeMark, describeChange, rgbCss, sensorText } from './levelTwo';

const fixed = (v: number, digits = 4) => (Number.isFinite(v) ? Number(v.toFixed(digits)).toString() : String(v));

export const MARK_COLORS = { added: '#2e9e5b', moved: '#e0902a', changed: '#4a7fd6', removed: '#c0392b' } as const;

const Swatch: React.FC<{ color: string; testId?: string }> = ({ color, testId }) => (
  <span
    data-testid={testId}
    data-color={color}
    style={{ display: 'inline-block', width: 12, height: 12, background: color, border: '1px solid #8a94a3', borderRadius: 2, flex: 'none' }}
  />
);

// ------------------------------------------------------------------ comparison

export interface ComparePanelProps {
  report: AssemblyComparison | null;
  baseName: string | null;
  positionTolerance: number;
  angleTolerance: number;
  selected: number | null;
  onLoadBase: (file: File) => void;
  onClear: () => void;
  onTolerances: (positionTolerance: number, angleTolerance: number) => void;
  onSelect: (index: number | null) => void;
  onDownload: () => void;
}

export const ComparePanel: React.FC<ComparePanelProps> = ({
  report,
  baseName,
  positionTolerance,
  angleTolerance,
  selected,
  onLoadBase,
  onClear,
  onTolerances,
  onSelect,
  onDownload,
}) => {
  const { t } = useI18n();
  return (
    <div className="as-panel as-wide" data-testid="compare-panel">
      <h2>{t('assembly.compare.title')}</h2>
      <p className="as-hint">{t('assembly.compare.hint')}</p>
      <label className="as-field">
        {t('assembly.compare.base')}
        <input
          type="file"
          accept=".json,application/json"
          data-testid="compare-input"
          onChange={(e) => {
            const f = e.target.files?.[0];
            if (f) onLoadBase(f);
            e.target.value = '';
          }}
        />
      </label>
      <NumberField label={t('assembly.compare.tolPosition')} value={positionTolerance} testId="compare-tol-position" onCommit={(v) => onTolerances(v, angleTolerance)} />
      <NumberField label={t('assembly.compare.tolAngle')} value={angleTolerance} testId="compare-tol-angle" onCommit={(v) => onTolerances(positionTolerance, v)} />
      <div className="as-types">
        <button type="button" onClick={onClear} disabled={!baseName} data-testid="compare-clear">
          {t('assembly.compare.clear')}
        </button>
        <button type="button" onClick={onDownload} disabled={!report} data-testid="compare-download">
          {t('assembly.compare.csv')}
        </button>
      </div>
      {report && baseName && (
        <>
          <p data-testid="compare-summary" data-added={report.added} data-removed={report.removed} data-changed={report.changed} data-unchanged={report.unchanged}>
            {t('assembly.compare.summary', { name: baseName, added: report.added, removed: report.removed, changed: report.changed, unchanged: report.unchanged })}
          </p>
          {report.configurationA !== report.configurationB && (
            <p data-testid="compare-configuration">
              {t('assembly.compare.configurations', { a: report.configurationA || t('assembly.compare.asSaved'), b: report.configurationB || t('assembly.compare.asSaved') })}
            </p>
          )}
          {report.identical && <p data-testid="compare-identical">{t('assembly.compare.identical')}</p>}
          <div className="as-legend" data-testid="compare-legend">
            {(['added', 'moved', 'changed', 'removed'] as const).map((k) => (
              <span key={k} className="as-legend-item">
                <Swatch color={MARK_COLORS[k]} /> {t(`assembly.compare.legend.${k}`)}
              </span>
            ))}
          </div>
          <ul className="as-list">
            {report.changes.map((c, i) => {
              const mark = changeMark(c);
              return (
                <li
                  key={`${c.kind}:${c.pathName}`}
                  className={`as-row ${selected === i ? 'as-selected' : ''}`}
                  onClick={() => onSelect(selected === i ? null : i)}
                  data-testid={`compare-change-${i}`}
                  data-kind={c.kind}
                  data-mark={mark ?? 'removed'}
                  data-path={c.pathName}
                  data-moved={c.moved}
                  data-shift={c.shiftDistance}
                  data-angle={c.angle}
                >
                  <Swatch color={MARK_COLORS[mark ?? 'removed']} />
                  <span className="as-name" title={c.pathName}>
                    {c.pathName}
                  </span>
                  <span className="as-status">{describeChange(c, t).join('; ')}</span>
                </li>
              );
            })}
          </ul>
        </>
      )}
      {!baseName && <p className="as-hint">{t('assembly.compare.none')}</p>}
    </div>
  );
};

// ------------------------------------------------------------------ visualization

const VIZ_MODES: VisualizationMode[] = ['none', 'mass', 'material', 'count', 'property'];
export const VIZ_PROPERTIES = ['designation', 'name', 'material', 'note', 'sectionCut', 'density', 'volume', 'mass', 'count'] as const;

export interface VisualizationPanelProps {
  settings: VisualizationSettings;
  report: VisualizationReport | null;
  selectedPath: number[] | null;
  onSettings: (changes: Partial<VisualizationSettings>) => void;
  onSelect: (path: number[] | null) => void;
}

export const VisualizationPanel: React.FC<VisualizationPanelProps> = ({ settings, report, selectedPath, onSettings, onSelect }) => {
  const { t } = useI18n();
  const legend = report?.legend ?? null;
  const key = (p: number[]) => p.join('/');
  const gradient = legend?.numeric
    ? `linear-gradient(to right, ${legend.stops.map((s) => `${rgbCss(s.color)} ${s.t * 100}%`).join(', ')})`
    : '';
  const valueText = (i: number) => {
    const c = report!.components[i];
    if (!c.hasValue) return t('assembly.viz.noValue');
    if (legend?.numeric) return `${fixed(c.value ?? 0, 6)} ${legend.unit}`;
    return c.label;
  };
  return (
    <div className="as-panel as-wide" data-testid="viz-panel">
      <h2>{t('assembly.viz.title')}</h2>
      <label className="as-field">
        {t('assembly.viz.mode')}
        <select value={settings.mode} onChange={(e) => onSettings({ mode: e.target.value as VisualizationMode })} data-testid="viz-mode">
          {VIZ_MODES.map((m) => (
            <option key={m} value={m}>
              {caption(t, 'assembly.viz.mode.', m)}
            </option>
          ))}
        </select>
      </label>
      {settings.mode === 'property' && (
        <label className="as-field">
          {t('assembly.viz.property')}
          <select value={settings.property} onChange={(e) => onSettings({ property: e.target.value })} data-testid="viz-property">
            {VIZ_PROPERTIES.map((p) => (
              <option key={p} value={p}>
                {caption(t, 'assembly.viz.prop.', p)}
              </option>
            ))}
          </select>
        </label>
      )}
      <label className="as-field">
        <input type="checkbox" checked={settings.descending} onChange={(e) => onSettings({ descending: e.target.checked })} data-testid="viz-descending" />
        {t('assembly.viz.descending')}
      </label>
      {settings.mode === 'none' && <p className="as-hint">{t('assembly.viz.off')}</p>}
      {legend && legend.numeric && (
        <div data-testid="viz-scale" data-min={legend.minimum} data-max={legend.maximum} data-unit={legend.unit}>
          <div style={{ height: 14, background: gradient, border: '1px solid #8a94a3', borderRadius: 2 }} />
          <div style={{ display: 'flex', justifyContent: 'space-between', fontSize: 12 }}>
            <span data-testid="viz-scale-min">{fixed(legend.minimum, 6)}</span>
            <span>{legend.unit}</span>
            <span data-testid="viz-scale-max">{fixed(legend.maximum, 6)}</span>
          </div>
        </div>
      )}
      {legend && !legend.numeric && (
        <ul className="as-list" data-testid="viz-legend">
          {legend.categories.map((c, i) => (
            <li key={`${c.label}:${i}`} className="as-row" data-testid={`viz-category-${i}`} data-label={c.label} data-count={c.count}>
              <Swatch color={rgbCss(c.color)} />
              <span className="as-name">{c.label === '' ? t('assembly.viz.noValue') : c.label}</span>
              <span className="as-status">{c.count}</span>
            </li>
          ))}
        </ul>
      )}
      {report && report.components.length > 0 && (
        <table className="as-bom" data-testid="viz-table">
          <thead>
            <tr>
              <th />
              <th>{t('assembly.viz.colName')}</th>
              <th>{t('assembly.viz.colValue')}</th>
            </tr>
          </thead>
          <tbody>
            {report.order.map((i, rank) => {
              const c = report.components[i];
              const sel = selectedPath !== null && key(selectedPath) === key(c.path);
              return (
                <tr
                  key={key(c.path)}
                  className={sel ? 'as-selected' : ''}
                  data-testid={`viz-row-${rank}`}
                  data-path={key(c.path)}
                  data-name={c.pathName}
                  data-value={c.value ?? ''}
                  data-color={rgbCss(c.color)}
                  onClick={() => onSelect(sel ? null : c.path)}
                >
                  <td>
                    <Swatch color={rgbCss(c.color)} />
                  </td>
                  <td>{c.pathName}</td>
                  <td>{valueText(i)}</td>
                </tr>
              );
            })}
          </tbody>
        </table>
      )}
    </div>
  );
};

// ------------------------------------------------------------------ sensors

const SENSOR_KINDS: SensorKind[] = ['mass', 'clearance', 'distance'];
const SENSOR_CONDITIONS: SensorCondition[] = ['less', 'greater', 'outside'];

export interface SensorsPanelProps {
  state: AssemblyState;
  report: SensorReport | null;
  /** Top-level components chosen in the tree or the viewport. */
  selection: number[];
  onAdd: (spec: SensorSpec) => void;
  onEdit: (id: string, changes: SensorSpec) => void;
  onRemove: (id: string) => void;
}

export const SensorsPanel: React.FC<SensorsPanelProps> = ({ state, report, selection, onAdd, onEdit, onRemove }) => {
  const { t } = useI18n();
  const [kind, setKind] = useState<SensorKind>('clearance');
  const [condition, setCondition] = useState<SensorCondition>('less');
  const [threshold, setThreshold] = useState(1);
  const [thresholdMax, setThresholdMax] = useState(10);
  const [groupA, setGroupA] = useState<number[]>([]);
  const [groupB, setGroupB] = useState<number[]>([]);
  const [measurement, setMeasurement] = useState('');
  const [name, setName] = useState('');
  const distances = state.measurements.filter((m) => m.type === 'distance' && !m.dangling);
  const chosen = measurement || distances[0]?.id || '';
  const ready = kind === 'mass' ? true : kind === 'clearance' ? groupA.length > 0 && groupB.length > 0 : chosen !== '';
  const states = new Map((report?.sensors ?? []).map((s) => [s.id, s]));
  const add = () => {
    const spec: SensorSpec = { name: name.trim() || undefined, kind, condition, threshold, thresholdMax };
    if (kind === 'mass') spec.a = groupA.map((id) => [id]);
    if (kind === 'clearance') {
      spec.a = groupA.map((id) => [id]);
      spec.b = groupB.map((id) => [id]);
    }
    if (kind === 'distance') spec.measurement = chosen;
    onAdd(spec);
    setName('');
  };
  const groupText = (g: number[]) => (g.length === 0 ? t('assembly.sensors.wholeAssembly') : t('assembly.sensors.groupCount', { count: g.length }));
  const names = (paths: number[][]) => paths.map((p) => state.occurrences.find((o) => o.id === p[0])?.name ?? p.join('/')).join(', ');
  return (
    <div className="as-panel as-wide" data-testid="sensors-panel">
      <h2>{t('assembly.sensors.title')}</h2>
      <p className="as-hint">{t('assembly.sensors.hint')}</p>
      <label className="as-field">
        {t('assembly.sensors.kind')}
        <select value={kind} onChange={(e) => setKind(e.target.value as SensorKind)} data-testid="sensor-kind">
          {SENSOR_KINDS.map((k) => (
            <option key={k} value={k}>
              {caption(t, 'assembly.sensors.kind.', k)}
            </option>
          ))}
        </select>
      </label>
      <label className="as-field">
        {t('assembly.sensors.condition')}
        <select value={condition} onChange={(e) => setCondition(e.target.value as SensorCondition)} data-testid="sensor-condition">
          {SENSOR_CONDITIONS.map((c) => (
            <option key={c} value={c}>
              {caption(t, 'assembly.sensors.condition.', c)}
            </option>
          ))}
        </select>
      </label>
      <NumberField label={condition === 'outside' ? t('assembly.sensors.thresholdMin') : t('assembly.sensors.threshold')} value={threshold} testId="sensor-threshold" onCommit={setThreshold} />
      {condition === 'outside' && <NumberField label={t('assembly.sensors.thresholdMax')} value={thresholdMax} testId="sensor-threshold-max" onCommit={setThresholdMax} />}
      {(kind === 'mass' || kind === 'clearance') && (
        <div className="as-types">
          <span data-testid="sensor-group-a">
            {kind === 'clearance' ? t('assembly.sensors.groupA') : t('assembly.sensors.components')}: {groupText(groupA)}
          </span>
          <button type="button" disabled={selection.length === 0} onClick={() => setGroupA(selection)} data-testid="sensor-take-a">
            {t('assembly.sensors.takeSelection')}
          </button>
        </div>
      )}
      {kind === 'clearance' && (
        <div className="as-types">
          <span data-testid="sensor-group-b">
            {t('assembly.sensors.groupB')}: {groupB.length === 0 ? '—' : t('assembly.sensors.groupCount', { count: groupB.length })}
          </span>
          <button type="button" disabled={selection.length === 0} onClick={() => setGroupB(selection)} data-testid="sensor-take-b">
            {t('assembly.sensors.takeSelection')}
          </button>
        </div>
      )}
      {kind === 'distance' &&
        (distances.length === 0 ? (
          <p className="as-hint" data-testid="sensor-no-measurements">
            {t('assembly.sensors.noMeasurements')}
          </p>
        ) : (
          <label className="as-field">
            {t('assembly.sensors.measurement')}
            <select value={chosen} onChange={(e) => setMeasurement(e.target.value)} data-testid="sensor-measurement">
              {distances.map((m) => (
                <option key={m.id} value={m.id}>
                  {m.label} ({fixed(m.value, 3)} {t('assembly.sensors.unitMm')})
                </option>
              ))}
            </select>
          </label>
        ))}
      <label className="as-field">
        {t('assembly.sensors.name')}
        <input value={name} onChange={(e) => setName(e.target.value)} data-testid="sensor-name" />
      </label>
      <button type="button" className="as-primary" disabled={!ready} onClick={add} data-testid="sensor-add">
        {t('assembly.sensors.add')}
      </button>
      {state.sensors.length === 0 && <p className="as-hint">{t('assembly.sensors.empty')}</p>}
      <ul className="as-list">
        {state.sensors.map((s: AssemblySensor) => {
          const st = states.get(s.id);
          const status = st?.status ?? (s.enabled ? 'ok' : 'disabled');
          return (
            <li key={s.id} className={`as-row as-sensor as-sensor-${status}`} data-testid={`sensor-${s.id}`} data-status={status} data-value={st?.value ?? ''} data-kind={s.kind}>
              <span className="as-name">
                {s.name} · {caption(t, 'assembly.sensors.kind.', s.kind)}
                {s.kind !== 'distance' && s.a.length > 0 && ` (${names(s.a)}${s.kind === 'clearance' ? ` ↔ ${names(s.b)}` : ''})`}
              </span>
              <span className="as-status" data-testid={`sensor-state-${s.id}`}>
                {caption(t, 'assembly.sensors.status.', status)}
                {st && (status === 'ok' || status === 'alert') ? `: ${sensorText(st, t)}` : ''}
                {st && (status === 'dangling' || status === 'error') && st.reason ? `: ${st.reason}` : ''}
              </span>
              <span className="as-actions">
                <label>
                  <input type="checkbox" checked={s.enabled} onChange={(e) => onEdit(s.id, { enabled: e.target.checked })} data-testid={`sensor-enabled-${s.id}`} />
                  {t('assembly.sensors.enabled')}
                </label>
                <select
                  value={s.condition}
                  onChange={(e) => {
                    const condition = e.target.value as SensorCondition;
                    // A range needs an upper bound not below the lower one.
                    onEdit(s.id, condition === 'outside' && s.thresholdMax < s.threshold ? { condition, thresholdMax: s.threshold } : { condition });
                  }}
                  data-testid={`sensor-edit-condition-${s.id}`}
                >
                  {SENSOR_CONDITIONS.map((c) => (
                    <option key={c} value={c}>
                      {caption(t, 'assembly.sensors.condition.', c)}
                    </option>
                  ))}
                </select>
                <NumberField label="" value={s.threshold} testId={`sensor-edit-threshold-${s.id}`} onCommit={(v) => onEdit(s.id, { threshold: v })} />
                {s.condition === 'outside' && (
                  <NumberField label="" value={s.thresholdMax} testId={`sensor-edit-threshold-max-${s.id}`} onCommit={(v) => onEdit(s.id, { thresholdMax: v })} />
                )}
                <button type="button" title={t('assembly.sensors.remove')} onClick={() => onRemove(s.id)} data-testid={`sensor-remove-${s.id}`}>
                  ✕
                </button>
              </span>
            </li>
          );
        })}
      </ul>
    </div>
  );
};
