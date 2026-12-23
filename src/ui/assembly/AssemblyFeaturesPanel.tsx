/**
 * Panels "Assembly features" and "Hole series" (docs/assembly/ASSEMBLY_FEATURES.md): cut, hole, fillet and chamfer
 * made in the assembly only, and a hole through a stack of parts with its smart fastener. The panels hold only form
 * state; every action is an assembly document call made by AssemblyApp through the callbacks.
 */

import React, { useEffect, useState } from 'react';
import type {
  AssemblyFeatureKind,
  AssemblyFeatureSpec,
  AssemblyKernel,
  AssemblyState,
  FastenerStandardInfo,
  HoleSeriesSpec,
  SeriesFastenerSpec,
} from '../../wasm/bendcore_assembly_api.mjs';
import type { Remote } from '../worker/wasmClient';
import { useI18n } from '../app/i18n';
import type { MessageKey } from '../app/i18n';
import {
  DEFAULT_FEATURE,
  DEFAULT_SERIES,
  DEFAULT_SMART,
  SERIES_THREADS,
  smartScrews,
  fastenerSpec,
  featureSpec,
  partTargets,
  pathKey,
  seriesSpec,
  type OpsPick,
} from './asmFeatures';

const KINDS: AssemblyFeatureKind[] = ['cut', 'hole', 'fillet', 'chamfer'];

export interface AssemblyFeaturesPanelProps {
  state: AssemblyState;
  /** The last face or edge picked in the viewport. */
  pick: OpsPick | null;
  onAdd: (spec: AssemblyFeatureSpec) => void;
  onSuppress: (id: string, suppressed: boolean) => void;
  onRemove: (id: string) => void;
}

export const AssemblyFeaturesPanel: React.FC<AssemblyFeaturesPanelProps> = ({ state, pick, onAdd, onSuppress, onRemove }) => {
  const { t } = useI18n();
  const [form, setForm] = useState(DEFAULT_FEATURE);
  const targets = partTargets(state.occurrences);
  const spec = featureSpec(form);
  const onFace = form.kind === 'cut' || form.kind === 'hole';
  const field = (name: 'u' | 'v' | 'width' | 'height' | 'diameter' | 'depth' | 'headDiameter' | 'headDepth' | 'headAngle' | 'radius' | 'distance') => (
    <label className="as-field">
      {t(`assembly.features.${name}` as MessageKey)}
      <input data-testid={`feature-${name}`} inputMode="decimal" value={form[name]} onChange={(e) => setForm({ ...form, [name]: e.target.value })} />
    </label>
  );
  const toggleTarget = (key: string) =>
    setForm((f) => ({ ...f, targets: f.targets.includes(key) ? f.targets.filter((k) => k !== key) : [...f.targets, key] }));

  return (
    <div className="as-panel" data-testid="features-panel">
      <h3>{t('assembly.features.title')}</h3>
      <label className="as-field">
        {t('assembly.features.kind')}
        <select data-testid="feature-kind" value={form.kind} onChange={(e) => setForm({ ...form, kind: e.target.value as AssemblyFeatureKind })}>
          {KINDS.map((k) => (
            <option key={k} value={k}>
              {t(`assembly.features.kind.${k}` as MessageKey)}
            </option>
          ))}
        </select>
      </label>
      {onFace && (
        <>
          <fieldset data-testid="feature-targets">
            <legend>{t('assembly.features.targets')}</legend>
            {targets.map((p) => (
              <label key={pathKey(p.path)} className="as-key">
                <input
                  type="checkbox"
                  data-testid={`feature-target-${pathKey(p.path)}`}
                  checked={form.targets.includes(pathKey(p.path))}
                  onChange={() => toggleTarget(pathKey(p.path))}
                />
                {p.name}
              </label>
            ))}
          </fieldset>
          <p data-testid="feature-face">{t('assembly.features.face', { element: form.face?.label ?? '—' })}</p>
          <button type="button" data-testid="feature-use-face" disabled={pick?.kind !== 'face'} onClick={() => setForm({ ...form, face: pick })}>
            {t('assembly.features.useFace')}
          </button>
          {field('u')}
          {field('v')}
          {form.kind === 'cut' && (
            <>
              <label className="as-field">
                {t('assembly.features.profile')}
                <select data-testid="feature-profile" value={form.profile} onChange={(e) => setForm({ ...form, profile: e.target.value as 'rectangle' | 'circle' })}>
                  <option value="rectangle">{t('assembly.features.profile.rectangle')}</option>
                  <option value="circle">{t('assembly.features.profile.circle')}</option>
                </select>
              </label>
              {form.profile === 'rectangle' ? (
                <>
                  {field('width')}
                  {field('height')}
                </>
              ) : (
                field('diameter')
              )}
            </>
          )}
          {form.kind === 'hole' && (
            <>
              <label className="as-field">
                {t('assembly.features.holeType')}
                <select data-testid="feature-holeType" value={form.holeType} onChange={(e) => setForm({ ...form, holeType: e.target.value as typeof form.holeType })}>
                  {(['simple', 'counterbore', 'countersink'] as const).map((h) => (
                    <option key={h} value={h}>
                      {t(`assembly.features.holeType.${h}` as MessageKey)}
                    </option>
                  ))}
                </select>
              </label>
              {field('diameter')}
              {form.holeType !== 'simple' && field('headDiameter')}
              {form.holeType === 'counterbore' && field('headDepth')}
              {form.holeType === 'countersink' && field('headAngle')}
            </>
          )}
          {field('depth')}
          <p>{t('assembly.features.depthHint')}</p>
        </>
      )}
      {!onFace && (
        <>
          <ul data-testid="feature-edges">
            {form.edges.map((e) => (
              <li key={`${pathKey(e.path)}:${e.index}`}>{e.label}</li>
            ))}
          </ul>
          <button
            type="button"
            data-testid="feature-add-edge"
            disabled={pick?.kind !== 'edge' || form.edges.some((e) => e.index === pick.index && pathKey(e.path) === pathKey(pick.path))}
            onClick={() => pick && setForm({ ...form, edges: [...form.edges, pick] })}
          >
            {t('assembly.features.addEdge')}
          </button>
          <button type="button" data-testid="feature-clear-edges" disabled={form.edges.length === 0} onClick={() => setForm({ ...form, edges: [] })}>
            {t('assembly.features.clearEdges')}
          </button>
          {field(form.kind === 'fillet' ? 'radius' : 'distance')}
        </>
      )}
      <button type="button" data-testid="feature-add" disabled={!spec} onClick={() => spec && onAdd(spec)}>
        {t('assembly.features.add')}
      </button>

      <h4>{t('assembly.features.list')}</h4>
      <ul data-testid="feature-list">
        {state.assemblyFeatures.map((f) => (
          <li key={f.id} data-testid={`feature-row-${f.id}`}>
            <span>{`${f.name} (${t(`assembly.features.kind.${f.kind}` as MessageKey)})`}</span>
            {f.messages.map((m) => (
              <span key={m} className="as-error">
                {m}
              </span>
            ))}
            <label className="as-key">
              <input type="checkbox" data-testid={`feature-suppress-${f.id}`} checked={f.suppressed} onChange={(e) => onSuppress(f.id, e.target.checked)} />
              {t('assembly.features.suppressed')}
            </label>
            <button type="button" data-testid={`feature-remove-${f.id}`} onClick={() => onRemove(f.id)}>
              {t('assembly.features.remove')}
            </button>
          </li>
        ))}
      </ul>
    </div>
  );
};

export interface HoleSeriesPanelProps {
  state: AssemblyState;
  pick: OpsPick | null;
  /** Assembly module in the WASM worker (the fastener library). */
  kernel: Remote<AssemblyKernel>;
  /** Result of the last smart fastener. */
  report: { designation: string; length: number; required: number } | null;
  onAdd: (spec: HoleSeriesSpec) => void;
  onUpdate: (id: string, spec: HoleSeriesSpec) => void;
  onRemove: (id: string) => void;
  onFastener: (id: string, spec: SeriesFastenerSpec) => void;
}

export const HoleSeriesPanel: React.FC<HoleSeriesPanelProps> = ({ state, pick, kernel, report, onAdd, onUpdate, onRemove, onFastener }) => {
  const { t } = useI18n();
  const [form, setForm] = useState(DEFAULT_SERIES);
  const [part, setPart] = useState('');
  const [smart, setSmart] = useState(DEFAULT_SMART);
  const [selected, setSelected] = useState('');
  const [catalog, setCatalog] = useState<FastenerStandardInfo[]>([]);
  useEffect(() => {
    let live = true;
    kernel.fastenerCatalog().then((c) => live && setCatalog(c), () => undefined);
    return () => {
      live = false;
    };
  }, [kernel]);
  const targets = partTargets(state.occurrences);
  const nameOf = (key: string) => targets.find((p) => pathKey(p.path) === key)?.name ?? key;
  const series = state.holeSeries.find((s) => s.id === selected) ?? state.holeSeries[0] ?? null;
  const spec = seriesSpec(form);
  const fastener = series ? fastenerSpec(smart, series.tappedLast, catalog) : null;

  return (
    <div className="as-panel" data-testid="series-panel">
      <h3>{t('assembly.series.title')}</h3>
      <label className="as-field">
        {t('assembly.series.thread')}
        <select data-testid="series-thread" value={form.thread} onChange={(e) => setForm({ ...form, thread: e.target.value })}>
          {SERIES_THREADS.map((d) => (
            <option key={d} value={String(d)}>{`M${d}`}</option>
          ))}
        </select>
      </label>
      <label className="as-field">
        {t('assembly.series.row')}
        <select data-testid="series-row" value={form.row} onChange={(e) => setForm({ ...form, row: e.target.value })}>
          {['1', '2', '3'].map((r) => (
            <option key={r} value={r}>
              {r}
            </option>
          ))}
        </select>
      </label>
      <label className="as-key">
        <input type="checkbox" data-testid="series-tapped" checked={form.tappedLast} onChange={(e) => setForm({ ...form, tappedLast: e.target.checked })} />
        {t('assembly.series.tappedLast')}
      </label>
      {form.tappedLast && (
        <label className="as-field">
          {t('assembly.series.threadDepth')}
          <input data-testid="series-threadDepth" inputMode="decimal" value={form.threadDepth} onChange={(e) => setForm({ ...form, threadDepth: e.target.value })} />
        </label>
      )}
      <p data-testid="series-face">{t('assembly.features.face', { element: form.face?.label ?? '—' })}</p>
      <button type="button" data-testid="series-use-face" disabled={pick?.kind !== 'face'} onClick={() => setForm({ ...form, face: pick })}>
        {t('assembly.features.useFace')}
      </button>
      {(['u', 'v'] as const).map((name) => (
        <label key={name} className="as-field">
          {t(`assembly.features.${name}`)}
          <input data-testid={`series-${name}`} inputMode="decimal" value={form[name]} onChange={(e) => setForm({ ...form, [name]: e.target.value })} />
        </label>
      ))}
      <h4>{t('assembly.series.parts')}</h4>
      <ol data-testid="series-parts">
        {form.parts.map((key) => (
          <li key={key}>
            {nameOf(key)}
            <button type="button" data-testid={`series-part-remove-${key}`} onClick={() => setForm({ ...form, parts: form.parts.filter((k) => k !== key) })}>
              {t('assembly.features.remove')}
            </button>
          </li>
        ))}
      </ol>
      <select data-testid="series-part" value={part} onChange={(e) => setPart(e.target.value)}>
        <option value="">—</option>
        {targets
          .filter((p) => !form.parts.includes(pathKey(p.path)))
          .map((p) => (
            <option key={pathKey(p.path)} value={pathKey(p.path)}>
              {p.name}
            </option>
          ))}
      </select>
      <button
        type="button"
        data-testid="series-part-add"
        disabled={!part}
        onClick={() => {
          setForm({ ...form, parts: [...form.parts, part] });
          setPart('');
        }}
      >
        {t('assembly.series.addPart')}
      </button>
      <button type="button" data-testid="series-add" disabled={!spec} onClick={() => spec && onAdd(spec)}>
        {t('assembly.series.add')}
      </button>

      <h4>{t('assembly.series.list')}</h4>
      <ul data-testid="series-list">
        {state.holeSeries.map((s) => (
          <li key={s.id} data-testid={`series-row-${s.id}`}>
            <label className="as-key">
              <input type="radio" name="series" data-testid={`series-select-${s.id}`} checked={series?.id === s.id} onChange={() => setSelected(s.id)} />
              {`${s.name} M${s.thread}`}
            </label>
            {s.stale && <span className="as-error">{t('assembly.series.stale')}</span>}
            <button type="button" data-testid={`series-update-${s.id}`} disabled={!spec} onClick={() => spec && onUpdate(s.id, spec)}>
              {t('assembly.series.update')}
            </button>
            <button type="button" data-testid={`series-remove-${s.id}`} onClick={() => onRemove(s.id)}>
              {t('assembly.features.remove')}
            </button>
          </li>
        ))}
      </ul>

      {series && (
        <>
          <h4>{t('assembly.series.fastener')}</h4>
          <label className="as-field">
            {t('assembly.series.screw')}
            <select data-testid="smart-screw" value={smart.screw} onChange={(e) => setSmart({ ...smart, screw: e.target.value })}>
              {smartScrews(catalog).map((s) => (
                <option key={s} value={s}>
                  {s}
                </option>
              ))}
            </select>
          </label>
          <label className="as-key">
            <input type="checkbox" data-testid="smart-washers" checked={smart.washers} onChange={(e) => setSmart({ ...smart, washers: e.target.checked })} />
            {t('assembly.series.washers')}
          </label>
          {!series.tappedLast && (
            <label className="as-key">
              <input type="checkbox" data-testid="smart-nut" checked={smart.nut} onChange={(e) => setSmart({ ...smart, nut: e.target.checked })} />
              {t('assembly.series.nut')}
            </label>
          )}
          <label className="as-field">
            {t(series.tappedLast ? 'assembly.series.engagement' : 'assembly.series.protrusion')}
            <input
              data-testid="smart-allowance"
              inputMode="decimal"
              value={series.tappedLast ? smart.engagement : smart.protrusion}
              onChange={(e) => setSmart(series.tappedLast ? { ...smart, engagement: e.target.value } : { ...smart, protrusion: e.target.value })}
            />
          </label>
          <button type="button" data-testid="smart-add" disabled={!fastener} onClick={() => fastener && onFastener(series.id, fastener)}>
            {t('assembly.series.placeFastener')}
          </button>
          {series.fastener && <p data-testid="smart-length">{t('assembly.series.length', { length: series.fastener.length })}</p>}
          {report && (
            <p data-testid="smart-report">{t('assembly.series.report', { designation: report.designation, required: Math.round(report.required * 100) / 100 })}</p>
          )}
        </>
      )}
    </div>
  );
};
