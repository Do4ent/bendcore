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
import type { SketchData } from '../../wasm/bendcore_modeling_api.mjs';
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
  contourSketch,
  featureForm,
  featureSpec,
  partTargets,
  pathKey,
  planeAxes,
  sketchContour,
  seriesSpec,
  type Contour,
  type FeaturePlane,
  type OpsPick,
} from './asmFeatures';

const KINDS: AssemblyFeatureKind[] = ['cut', 'hole', 'fillet', 'chamfer'];

export interface AssemblyFeaturesPanelProps {
  state: AssemblyState;
  /** The last face or edge picked in the viewport. */
  pick: OpsPick | null;
  onAdd: (spec: AssemblyFeatureSpec) => void;
  onEdit: (id: string, spec: AssemblyFeatureSpec) => void;
  onSuppress: (id: string, suppressed: boolean) => void;
  onRemove: (id: string) => void;
  /** Opens the sketch editor on the sketch (JSON text; null: empty); `done` gets the data of "Done". */
  onOpenSketch: (initial: string | null, hint: string, done: (data: SketchData) => void) => void;
}

export const AssemblyFeaturesPanel: React.FC<AssemblyFeaturesPanelProps> = ({ state, pick, onAdd, onEdit, onSuppress, onRemove, onOpenSketch }) => {
  const { t } = useI18n();
  const [form, setForm] = useState(DEFAULT_FEATURE);
  const [editing, setEditing] = useState<string | null>(null);
  const editedName = editing === null ? null : (state.assemblyFeatures.find((f) => f.id === editing)?.name ?? null);
  // The edited feature may be gone (removed, undone).
  useEffect(() => {
    if (editing !== null && editedName === null) {
      setEditing(null);
      setForm(DEFAULT_FEATURE);
    }
  }, [editing, editedName]);
  const targets = partTargets(state.occurrences);
  const spec = featureSpec(form);
  const onFace = form.kind === 'cut' || form.kind === 'hole';
  const field = (name: 'offset' | 'u' | 'v' | 'width' | 'height' | 'diameter' | 'depth' | 'headDiameter' | 'headDepth' | 'headAngle' | 'radius' | 'distance') => (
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
          <label className="as-field">
            {t('assembly.features.plane')}
            <select data-testid="feature-plane" value={form.plane} onChange={(e) => setForm({ ...form, plane: e.target.value as FeaturePlane })}>
              {(['face', 'xy', 'xz', 'yz', ...(form.keptPlacement ? (['kept'] as const) : [])] as FeaturePlane[]).map((plane) => (
                <option key={plane} value={plane}>
                  {t(`assembly.features.plane.${plane}` as MessageKey)}
                </option>
              ))}
            </select>
          </label>
          {form.plane === 'face' && (
            <>
              <p data-testid="feature-face">
                {t('assembly.features.face', { element: form.face?.label ?? (form.keptFace ? t('assembly.features.kept') : '—') })}
              </p>
              <button type="button" data-testid="feature-use-face" disabled={pick?.kind !== 'face'} onClick={() => setForm({ ...form, face: pick })}>
                {t('assembly.features.useFace')}
              </button>
            </>
          )}
          {(form.plane === 'xy' || form.plane === 'xz' || form.plane === 'yz') && field('offset')}
          {field('u')}
          {field('v')}
          {form.kind === 'cut' && (
            <>
              <label className="as-field">
                {t('assembly.features.profile')}
                <select data-testid="feature-profile" value={form.profile} onChange={(e) => setForm({ ...form, profile: e.target.value as typeof form.profile })}>
                  <option value="rectangle">{t('assembly.features.profile.rectangle')}</option>
                  <option value="circle">{t('assembly.features.profile.circle')}</option>
                  <option value="sketch">{t('assembly.features.profile.sketch')}</option>
                </select>
              </label>
              {form.profile === 'rectangle' && (
                <>
                  {field('width')}
                  {field('height')}
                </>
              )}
              {form.profile === 'circle' && field('diameter')}
              {form.profile === 'sketch' && (
                <>
                  <ContourEditor
                    contour={form.contour}
                    kept={form.keptSketch !== null}
                    onChange={(contour) => setForm({ ...form, contour, keptSketch: null })}
                  />
                  <button
                    type="button"
                    data-testid="feature-sketch-open"
                    onClick={() => {
                      const axes = planeAxes(form.plane);
                      const hint = t('assembly.features.sketchHint', {
                        x: t(`assembly.features.axis.${axes.x}` as MessageKey),
                        y: t(`assembly.features.axis.${axes.y}` as MessageKey),
                      });
                      onOpenSketch(form.keptSketch ?? contourSketch(form.contour), hint, (data) => {
                        const text = JSON.stringify(data);
                        setForm((f) => ({ ...f, keptSketch: text, contour: sketchContour(text) ?? f.contour }));
                      });
                    }}
                  >
                    {t('assembly.features.sketchOpen')}
                  </button>
                </>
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
            {form.keptEdges.map((e, i) => (
              <li key={`kept${i}`}>{`${t('assembly.features.kept')} ${i + 1}`}</li>
            ))}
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
          <button
            type="button"
            data-testid="feature-clear-edges"
            disabled={form.edges.length === 0 && form.keptEdges.length === 0}
            onClick={() => setForm({ ...form, edges: [], keptEdges: [] })}
          >
            {t('assembly.features.clearEdges')}
          </button>
          {field(form.kind === 'fillet' ? 'radius' : 'distance')}
        </>
      )}
      {editing === null ? (
        <button type="button" data-testid="feature-add" disabled={!spec} onClick={() => spec && onAdd(spec)}>
          {t('assembly.features.add')}
        </button>
      ) : (
        <>
          <p data-testid="feature-editing">{t('assembly.features.editing', { name: editedName ?? '' })}</p>
          <button type="button" data-testid="feature-apply" disabled={!spec} onClick={() => spec && onEdit(editing, spec)}>
            {t('assembly.features.apply')}
          </button>
          <button
            type="button"
            data-testid="feature-cancel"
            onClick={() => {
              setEditing(null);
              setForm(DEFAULT_FEATURE);
            }}
          >
            {t('assembly.features.cancel')}
          </button>
        </>
      )}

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
              <input
                type="checkbox"
                data-testid={`feature-suppress-${f.id}`}
                checked={f.suppressed}
                onChange={(e) => {
                  onSuppress(f.id, e.target.checked);
                  if (editing === f.id) setForm((x) => ({ ...x, suppressed: e.target.checked }));
                }}
              />
              {t('assembly.features.suppressed')}
            </label>
            <button
              type="button"
              data-testid={`feature-edit-${f.id}`}
              onClick={() => {
                setEditing(f.id);
                setForm(featureForm(f));
              }}
            >
              {t('assembly.features.edit')}
            </button>
            <button type="button" data-testid={`feature-remove-${f.id}`} onClick={() => onRemove(f.id)}>
              {t('assembly.features.remove')}
            </button>
          </li>
        ))}
      </ul>
    </div>
  );
};

/** Vertex list of the closed polyline and the circles of a cut by a sketch (coordinates of the plane, mm). */
const ContourEditor: React.FC<{ contour: Contour; kept: boolean; onChange: (c: Contour) => void }> = ({ contour, kept, onChange }) => {
  const { t } = useI18n();
  const input = (testid: string, label: string, value: string, set: (v: string) => void) => (
    <input data-testid={testid} aria-label={label} placeholder={label} inputMode="decimal" size={6} value={value} onChange={(e) => set(e.target.value)} />
  );
  const vertex = (i: number, key: 'x' | 'y', value: string) =>
    onChange({ ...contour, vertices: contour.vertices.map((v, k) => (k === i ? { ...v, [key]: value } : v)) });
  const circle = (i: number, key: 'x' | 'y' | 'r', value: string) =>
    onChange({ ...contour, circles: contour.circles.map((c, k) => (k === i ? { ...c, [key]: value } : c)) });
  return (
    <fieldset data-testid="feature-contour">
      <legend>{t('assembly.features.contour')}</legend>
      {kept && <p data-testid="feature-contour-kept">{t('assembly.features.contourKept')}</p>}
      <ol>
        {contour.vertices.map((v, i) => (
          <li key={i}>
            {input(`contour-x-${i}`, 'X', v.x, (x) => vertex(i, 'x', x))}
            {input(`contour-y-${i}`, 'Y', v.y, (y) => vertex(i, 'y', y))}
            <button type="button" data-testid={`contour-remove-${i}`} onClick={() => onChange({ ...contour, vertices: contour.vertices.filter((_, k) => k !== i) })}>
              {t('assembly.features.remove')}
            </button>
          </li>
        ))}
      </ol>
      <button type="button" data-testid="contour-add-vertex" onClick={() => onChange({ ...contour, vertices: [...contour.vertices, { x: '0', y: '0' }] })}>
        {t('assembly.features.addVertex')}
      </button>
      <ul>
        {contour.circles.map((c, i) => (
          <li key={i}>
            {input(`circle-x-${i}`, 'X', c.x, (x) => circle(i, 'x', x))}
            {input(`circle-y-${i}`, 'Y', c.y, (y) => circle(i, 'y', y))}
            {input(`circle-r-${i}`, 'R', c.r, (r) => circle(i, 'r', r))}
            <button type="button" data-testid={`circle-remove-${i}`} onClick={() => onChange({ ...contour, circles: contour.circles.filter((_, k) => k !== i) })}>
              {t('assembly.features.remove')}
            </button>
          </li>
        ))}
      </ul>
      <button type="button" data-testid="contour-add-circle" onClick={() => onChange({ ...contour, circles: [...contour.circles, { x: '0', y: '0', r: '5' }] })}>
        {t('assembly.features.addCircle')}
      </button>
      <p>{t('assembly.features.contourHint')}</p>
    </fieldset>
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
  onAutoUpdate: (id: string, autoUpdate: boolean) => void;
  onFastener: (id: string, spec: SeriesFastenerSpec) => void;
}

export const HoleSeriesPanel: React.FC<HoleSeriesPanelProps> = ({ state, pick, kernel, report, onAdd, onUpdate, onRemove, onAutoUpdate, onFastener }) => {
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
            {s.updateError && (
              <span className="as-error" data-testid={`series-error-${s.id}`}>
                {t('assembly.series.updateError', { message: s.updateError })}
              </span>
            )}
            <label className="as-key">
              <input type="checkbox" data-testid={`series-auto-${s.id}`} checked={s.autoUpdate} onChange={(e) => onAutoUpdate(s.id, e.target.checked)} />
              {t('assembly.series.autoUpdate')}
            </label>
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
