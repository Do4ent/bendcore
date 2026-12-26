/**
 * Panel of the geometry analyses (docs/modeling/ANALYSIS_LEVEL2.md, B6): the form of the chosen
 * analysis, its result with the legend and the lists, and the saved analyses of the document. An
 * analysis does not change the model: the panel asks the kernel for the result, hands the colour map
 * to the viewport (onOverlay) and the faces and edges of a clicked row to the selection (onHighlight).
 * The zebra needs no call: the viewport draws it from the form.
 */

import React, { useEffect, useMemo, useRef, useState } from 'react';
import type { AnalysisKind, AnalysisResult, AnalysisSpec, FeatureView, SavedAnalysisInfo } from '../../wasm/bendcore_modeling_api.mjs';
import { kernelMessageLine, localizeKernelError } from '../app/kernelMessages';
import { caption, useI18n } from '../app/i18n';
import type { MessageKey } from '../app/i18n';
import type { AnalysisOverlay } from '../kernel/KernelViewport';
import type { ZebraParams } from '../kernel/zebra';
import { DEFAULT_ZEBRA } from '../kernel/zebra';
import { DRAFT_CLASS_NAMES, DRAFT_COLORS, cssColor, histogramHeights, sequentialColor } from './analysisColors';
import { ANALYSIS_KINDS, buildSpec, defaultForm, formFromSaved, parseNumber } from './analysisForm';
import type { AnalysisForm, DirectionMode, Quality } from './analysisForm';
import { overlayOf } from './analysisOverlay';
import type { OverlaySettings } from './analysisOverlay';

export interface AnalysisHighlight {
  faces: number[];
  edges: number[];
}

export interface AnalysisPanelProps {
  kind: AnalysisKind;
  onKind(kind: AnalysisKind): void;
  onClose(): void;
  hasBody: boolean;
  features: readonly FeatureView[];
  /** Faces and edges picked in the viewport (indices of the final shape). */
  selection: { faces: readonly number[]; edges: readonly number[] };
  saved: readonly SavedAnalysisInfo[];
  /** Changes when the model changes: a result of the earlier model is dropped. */
  modelKey: unknown;
  run(spec: AnalysisSpec | string, options?: { referenceStep?: string }): Promise<AnalysisResult>;
  save(spec: AnalysisSpec): Promise<boolean>;
  rename(id: string, name: string): void;
  remove(id: string): void;
  onOverlay(overlay: AnalysisOverlay | null): void;
  onHighlight(highlight: AnalysisHighlight | null): void;
}

const MESH_KINDS: readonly AnalysisKind[] = ['draft', 'thickness', 'curvature', 'compare', 'undercut'];
const num = (v: number | null | undefined, digits = 4) => (v === null || v === undefined || !Number.isFinite(v) ? '—' : String(Number(v.toPrecision(digits))));

/** Histogram of the deviations: a bar per bin, its height from the largest. */
export const Histogram: React.FC<{ bins: ArrayLike<number>; label: string }> = ({ bins, label }) => {
  const heights = histogramHeights(bins);
  const w = 100 / Math.max(1, heights.length);
  return (
    <svg viewBox="0 0 100 32" role="img" aria-label={label} data-testid="analysis-histogram" data-bins={heights.length} className="pm-analysis-histogram">
      {heights.map((h, i) => (
        <rect key={i} x={i * w + 0.5} y={32 - h * 30} width={Math.max(0.5, w - 1)} height={h * 30} fill={cssColor(sequentialColor(heights.length > 1 ? i / (heights.length - 1) : 0))} data-count={bins[i]} />
      ))}
    </svg>
  );
};

/** Colour strip of a scale with the numbers at its ends. */
const Legend: React.FC<{ from: string; to: string; diverging?: boolean }> = ({ from, to }) => {
  const { t } = useI18n();
  const stops = [0, 0.25, 0.5, 0.75, 1].map((x) => cssColor(sequentialColor(x))).join(',');
  return (
    <div className="pm-analysis-legend" data-testid="analysis-legend">
      <div style={{ height: 8, background: `linear-gradient(90deg,${stops})` }} aria-hidden="true" />
      <div style={{ display: 'flex', justifyContent: 'space-between' }}>
        <span title={t('part.analysis.legend.low')}>{from}</span>
        <span title={t('part.analysis.legend.high')}>{to}</span>
      </div>
    </div>
  );
};

const Field: React.FC<{ label: string; children: React.ReactNode; wide?: boolean }> = ({ label, children, wide }) => (
  <label className={wide ? 'pm-field pm-field-wide' : 'pm-field'}>
    <span>{label}</span>
    {children}
  </label>
);

const AnalysisPanel: React.FC<AnalysisPanelProps> = (p) => {
  const { t } = useI18n();
  const [forms, setForms] = useState<Partial<Record<AnalysisKind, AnalysisForm>>>({});
  const form = forms[p.kind] ?? defaultForm(p.kind);
  const [result, setResult] = useState<AnalysisResult | null>(null);
  const [resultKind, setResultKind] = useState<AnalysisKind | null>(null);
  const [error, setError] = useState<{ text: string; field?: string } | null>(null);
  const [busy, setBusy] = useState(false);
  const [highlightRow, setHighlightRow] = useState<string | null>(null);
  const [file, setFile] = useState<{ name: string; text: string } | null>(null);
  const [name, setName] = useState('');
  const callRef = useRef(0);
  const setForm = (patch: Partial<AnalysisForm>) => setForms((f) => ({ ...f, [p.kind]: { ...(f[p.kind] ?? defaultForm(p.kind)), ...patch } }));

  const clear = () => {
    callRef.current++;
    setResult(null);
    setResultKind(null);
    setHighlightRow(null);
    p.onHighlight(null);
  };

  // The result of the earlier model is dropped; so is the result of another kind, unless a saved analysis of
  // the new kind is being shown.
  const showingKind = useRef<AnalysisKind | null>(null);
  useEffect(() => {
    clear();
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [p.modelKey]);
  useEffect(() => {
    if (showingKind.current === p.kind) {
      showingKind.current = null;
      return;
    }
    clear();
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [p.kind]);
  useEffect(
    () => () => {
      p.onOverlay(null);
      p.onHighlight(null);
    },
    // eslint-disable-next-line react-hooks/exhaustive-deps
    [],
  );

  const settings: OverlaySettings = useMemo(
    () => ({
      quantity: form.quantity,
      range: parseNumber(form.range) ?? 0,
      thinBelow: parseNumber(form.thinBelow) ?? 0,
      thickAbove: parseNumber(form.thickAbove) ?? 0,
      highlightFaces: [],
    }),
    [form.quantity, form.range, form.thinBelow, form.thickAbove],
  );

  // The overlay follows the result and the display settings; the zebra follows the form alone.
  useEffect(() => {
    if (p.kind === 'zebra') {
      p.onOverlay({ zebra: form.zebra });
      return;
    }
    p.onOverlay(resultKind === p.kind ? overlayOf(result, settings) : null);
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [p.kind, result, resultKind, settings, form.zebra]);

  const fail = (e: unknown) => setError({ text: kernelMessageLine(localizeKernelError(t, e)) });

  const execute = async (spec: AnalysisSpec | string, shownForm?: AnalysisForm) => {
    const call = ++callRef.current;
    setBusy(true);
    setError(null);
    try {
      const referenceStep = typeof spec !== 'string' && spec.kind === 'compare' && (shownForm ?? form).against === 'file' ? file?.text : undefined;
      const r = await p.run(spec, referenceStep ? { referenceStep } : undefined);
      if (call !== callRef.current) return;
      setResult(r);
      setResultKind(r.kind);
    } catch (e) {
      if (call === callRef.current) {
        setResult(null);
        setResultKind(null);
        fail(e);
      }
    } finally {
      if (call === callRef.current) setBusy(false);
    }
  };

  const specOrError = (withName?: string) => {
    if (p.kind === 'compare' && form.against === 'file' && !file) {
      setError({ text: t('part.analysis.compare.noFile'), field: 'against' });
      return null;
    }
    const built = buildSpec(form, p.selection, withName);
    if (built.error) {
      setError({ text: t(built.error.key as MessageKey), field: built.error.field });
      return null;
    }
    return built.spec;
  };

  const runNow = () => {
    if (p.kind === 'zebra') return;
    const spec = specOrError();
    if (spec) void execute(spec);
  };
  const saveNow = async () => {
    const spec = specOrError(name.trim() || undefined);
    if (!spec) return;
    setError(null);
    if (await p.save(spec)) setName('');
  };
  const showSaved = (info: SavedAnalysisInfo) => {
    const f = formFromSaved(info);
    setForms((all) => ({ ...all, [info.kind]: f }));
    showingKind.current = info.kind === p.kind ? null : info.kind;
    p.onKind(info.kind);
    if (info.kind === 'zebra') return;
    void execute(info.id, f);
  };

  const highlight = (key: string, faces: readonly number[], edges: readonly number[] = []) => {
    setHighlightRow(key);
    p.onHighlight({ faces: [...faces], edges: [...edges] });
  };

  const datums = p.features.filter((f) => f.type === 'DatumPlane' || f.type === 'DatumAxis');
  const steps = p.features.filter((f) => f.hasBody && !f.suppressed);
  const invalid = (field: string) => (error?.field === field ? 'true' : undefined);
  const text = (field: keyof AnalysisForm, testId: string, label: string) => (
    <Field label={label}>
      <input
        type="text"
        inputMode="decimal"
        data-testid={testId}
        aria-label={label}
        aria-invalid={invalid(field)}
        value={String(form[field])}
        onChange={(e) => setForm({ [field]: e.target.value } as Partial<AnalysisForm>)}
      />
    </Field>
  );
  const check = (checked: boolean, testId: string, label: string, onChange: (v: boolean) => void) => (
    <label className="pm-field pm-field-wide">
      <span>
        <input type="checkbox" data-testid={testId} checked={checked} onChange={(e) => onChange(e.target.checked)} /> {label}
      </span>
    </label>
  );

  const direction = (
    <>
      <Field label={t('part.analysis.direction')}>
        <select data-testid="analysis-direction" value={form.directionMode} onChange={(e) => setForm({ directionMode: e.target.value as DirectionMode })}>
          {(['axis', 'vector', 'face', 'edge', 'datum'] as const).map((m) => (
            <option key={m} value={m}>
              {t(`part.analysis.direction.${m}` as MessageKey)}
            </option>
          ))}
        </select>
      </Field>
      {form.directionMode === 'axis' && (
        <Field label={t('part.analysis.direction.axis')}>
          <select data-testid="analysis-axis" value={form.axis} onChange={(e) => setForm({ axis: e.target.value })}>
            {['+X', '-X', '+Y', '-Y', '+Z', '-Z'].map((a) => (
              <option key={a} value={a}>
                {a}
              </option>
            ))}
          </select>
        </Field>
      )}
      {form.directionMode === 'vector' && (
        <div className="pm-field pm-field-wide" role="group" aria-label={t('part.analysis.direction.vector')}>
          {[0, 1, 2].map((i) => (
            <input
              key={i}
              type="text"
              inputMode="decimal"
              data-testid={`analysis-vector-${'xyz'[i]}`}
              aria-label={'XYZ'[i]}
              aria-invalid={invalid('vector')}
              value={form.vector[i]}
              onChange={(e) => {
                const v: [string, string, string] = [...form.vector];
                v[i] = e.target.value;
                setForm({ vector: v });
              }}
            />
          ))}
        </div>
      )}
      {(form.directionMode === 'face' || form.directionMode === 'edge') && (
        <p className="pm-hint" data-testid="analysis-direction-picked" aria-invalid={invalid('direction')}>
          {t('part.analysis.direction.picked', { count: form.directionMode === 'face' ? p.selection.faces.length : p.selection.edges.length })}
        </p>
      )}
      {form.directionMode === 'datum' &&
        (datums.length === 0 ? (
          <p className="pm-hint">{t('part.analysis.direction.noDatum')}</p>
        ) : (
          <Field label={t('part.analysis.direction.datum')}>
            <select data-testid="analysis-datum" value={form.datum} aria-invalid={invalid('datum')} onChange={(e) => setForm({ datum: e.target.value })}>
              <option value="">{t('part.analysis.compare.choose')}</option>
              {datums.map((d) => (
                <option key={d.id} value={d.id}>
                  {d.label}
                </option>
              ))}
            </select>
          </Field>
        ))}
    </>
  );

  const zebraSet = (patch: Partial<ZebraParams>) => setForm({ zebra: { ...form.zebra, ...patch } });
  const fields = (() => {
    switch (p.kind) {
      case 'draft':
        return (
          <>
            {direction}
            {text('thresholdDeg', 'analysis-threshold', t('part.analysis.threshold'))}
          </>
        );
      case 'undercut':
        return (
          <>
            {direction}
            {check(form.bothSides, 'analysis-both-sides', t('part.analysis.bothSides'), (v) => setForm({ bothSides: v }))}
          </>
        );
      case 'thickness':
        return (
          <>
            {text('thinBelow', 'analysis-thin', t('part.analysis.thickness.thin'))}
            {text('thickAbove', 'analysis-thick', t('part.analysis.thickness.thick'))}
            {text('maxDistance', 'analysis-far', t('part.analysis.thickness.far'))}
            {check(form.selectedFacesOnly, 'analysis-selected-faces', t('part.analysis.thickness.selected'), (v) => setForm({ selectedFacesOnly: v }))}
            <p className="pm-hint">{t('part.analysis.thickness.note')}</p>
          </>
        );
      case 'curvature':
        return (
          <>
            <Field label={t('part.analysis.curvature.quantity')}>
              <select data-testid="analysis-quantity" value={form.quantity} onChange={(e) => setForm({ quantity: e.target.value as 'gaussian' | 'mean' })}>
                <option value="gaussian">{t('part.analysis.curvature.gaussian')}</option>
                <option value="mean">{t('part.analysis.curvature.mean')}</option>
              </select>
            </Field>
            {text('range', 'analysis-range', t('part.analysis.curvature.range'))}
            <p className="pm-hint">{t('part.analysis.curvature.note')}</p>
          </>
        );
      case 'comb':
        return (
          <>
            {text('scale', 'analysis-scale', t('part.analysis.comb.scale'))}
            {text('density', 'analysis-density', t('part.analysis.comb.density'))}
            {check(form.selectedEdgesOnly, 'analysis-selected-edges', t('part.analysis.comb.selected'), (v) => setForm({ selectedEdgesOnly: v }))}
          </>
        );
      case 'zebra':
        return (
          <>
            <Field label={t('part.analysis.zebra.mode')}>
              <select data-testid="analysis-zebra-mode" value={form.zebra.mode} onChange={(e) => zebraSet({ mode: e.target.value as ZebraParams['mode'] })}>
                <option value="zebra">{t('part.analysis.zebra.zebra')}</option>
                <option value="isophote">{t('part.analysis.zebra.isophote')}</option>
              </select>
            </Field>
            <Field label={t('part.analysis.zebra.count')}>
              <input type="range" min={1} max={40} step={1} data-testid="analysis-zebra-count" value={form.zebra.count} onChange={(e) => zebraSet({ count: Number(e.target.value) })} />
            </Field>
            <Field label={t('part.analysis.zebra.width')}>
              <input type="range" min={0.05} max={0.95} step={0.05} data-testid="analysis-zebra-width" value={form.zebra.width} onChange={(e) => zebraSet({ width: Number(e.target.value) })} />
            </Field>
            <Field label={t('part.analysis.zebra.angle')}>
              <input type="range" min={0} max={180} step={5} data-testid="analysis-zebra-angle" value={form.zebra.angleDeg} onChange={(e) => zebraSet({ angleDeg: Number(e.target.value) })} />
            </Field>
            <button type="button" data-testid="analysis-zebra-reset" onClick={() => setForm({ zebra: { ...DEFAULT_ZEBRA } })}>
              {t('part.analysis.zebra.off')}
            </button>
            <p className="pm-hint">{t('part.analysis.zebra.note')}</p>
          </>
        );
      case 'check':
        return (
          <>
            {text('smallEdge', 'analysis-small-edge', t('part.analysis.check.smallEdge'))}
            {text('smallFaceArea', 'analysis-small-face', t('part.analysis.check.smallFace'))}
            {text('gapTolerance', 'analysis-gap', t('part.analysis.check.gap'))}
            {check(form.selfIntersection, 'analysis-self', t('part.analysis.check.self'), (v) => setForm({ selfIntersection: v }))}
          </>
        );
      case 'compare':
        return (
          <>
            <Field label={t('part.analysis.compare.against')}>
              <select data-testid="analysis-against" value={form.against} aria-invalid={invalid('against')} onChange={(e) => setForm({ against: e.target.value })}>
                <option value="">{t('part.analysis.compare.choose')}</option>
                {steps.map((f) => (
                  <option key={`after:${f.id}`} value={`after:${f.id}`}>
                    {t('part.analysis.compare.step', { name: f.label || caption(t, 'part.feature.', f.type) })}
                  </option>
                ))}
                {steps.map((f) => (
                  <option key={`before:${f.id}`} value={`before:${f.id}`}>
                    {t('part.analysis.compare.before', { name: f.label || caption(t, 'part.feature.', f.type) })}
                  </option>
                ))}
                <option value="file">{t('part.analysis.compare.file')}</option>
              </select>
            </Field>
            {form.against === 'file' && (
              <>
                <input
                  type="file"
                  accept=".step,.stp"
                  data-testid="analysis-compare-file"
                  aria-label={t('part.analysis.compare.file')}
                  onChange={(e) => {
                    const f = e.target.files?.[0];
                    if (f) void f.text().then((text) => setFile({ name: f.name, text }));
                    e.target.value = '';
                  }}
                />
                <p className="pm-hint">{file ? t('part.analysis.compare.fileName', { name: file.name }) : t('part.analysis.compare.fileHint')}</p>
              </>
            )}
            {text('bins', 'analysis-bins', t('part.analysis.compare.bins'))}
          </>
        );
    }
  })();

  const r = resultKind === p.kind ? result : null;
  const stat = (label: string, value: string, testId: string) => (
    <React.Fragment key={testId}>
      <dt>{label}</dt>
      <dd data-testid={testId}>{value}</dd>
    </React.Fragment>
  );
  const resultView = (() => {
    if (!r) return null;
    switch (r.kind) {
      case 'draft':
        return (
          <div data-testid="analysis-result" data-kind="draft">
            <ul className="pm-analysis-classes">
              {DRAFT_CLASS_NAMES.map((c) => (
                <li key={c} data-testid={`analysis-draft-${c}`} data-count={r.faceCount[c]}>
                  <button type="button" onClick={() => highlight(`draft:${c}`, r.faces.filter((f) => f.class === c).map((f) => f.face))} aria-pressed={highlightRow === `draft:${c}`}>
                    <span style={{ display: 'inline-block', width: 10, height: 10, background: cssColor(DRAFT_COLORS[c]) }} aria-hidden="true" /> {t(`part.analysis.draft.${c}` as MessageKey)}
                  </button>{' '}
                  <span className="pm-hint">{t('part.analysis.draft.row', { count: r.faceCount[c], area: num(r.area[c], 5) })}</span>
                </li>
              ))}
            </ul>
          </div>
        );
      case 'thickness':
        return (
          <div data-testid="analysis-result" data-kind="thickness">
            <Legend from={num(r.min)} to={num(r.max)} />
            <dl className="pm-props">
              {stat(t('part.analysis.thickness.min'), num(r.min, 6), 'analysis-thickness-min')}
              {stat(t('part.analysis.thickness.max'), num(r.max, 6), 'analysis-thickness-max')}
              {stat(t('part.analysis.thickness.mean'), num(r.mean, 6), 'analysis-thickness-mean')}
              {stat(t('part.analysis.thickness.analysed'), String(r.analysed), 'analysis-thickness-analysed')}
              {stat(t('part.analysis.thickness.thinCount'), String(r.thin), 'analysis-thickness-thin')}
              {stat(t('part.analysis.thickness.thickCount'), String(r.thick), 'analysis-thickness-thick')}
            </dl>
            {r.thinFaces.length > 0 && (
              <button type="button" data-testid="analysis-thin-faces" onClick={() => highlight('thin', Array.from(r.thinFaces))}>
                {t('part.analysis.thickness.thinCount')}: {r.thinFaces.length}
              </button>
            )}
            {r.thickFaces.length > 0 && (
              <button type="button" data-testid="analysis-thick-faces" onClick={() => highlight('thick', Array.from(r.thickFaces))}>
                {t('part.analysis.thickness.thickCount')}: {r.thickFaces.length}
              </button>
            )}
          </div>
        );
      case 'curvature': {
        const g = form.quantity === 'gaussian';
        return (
          <div data-testid="analysis-result" data-kind="curvature">
            <Legend from={num(g ? r.minGaussian : r.minMean)} to={num(g ? r.maxGaussian : r.maxMean)} />
            <dl className="pm-props">
              {stat(t('part.analysis.curvature.min'), num(g ? r.minGaussian : r.minMean, 6), 'analysis-curvature-min')}
              {stat(t('part.analysis.curvature.max'), num(g ? r.maxGaussian : r.maxMean, 6), 'analysis-curvature-max')}
            </dl>
          </div>
        );
      }
      case 'comb': {
        const minRadius = r.edges.reduce<number | null>((m, e) => (e.minRadius !== null && (m === null || e.minRadius < m) ? e.minRadius : m), null);
        return (
          <div data-testid="analysis-result" data-kind="comb">
            <dl className="pm-props">
              {stat(t('part.analysis.comb.edges'), String(r.edges.length), 'analysis-comb-edges')}
              {stat(t('part.analysis.comb.max'), num(r.maxCurvature, 6), 'analysis-comb-max')}
              {stat(t('part.analysis.comb.minRadius'), num(minRadius, 6), 'analysis-comb-radius')}
            </dl>
          </div>
        );
      }
      case 'check':
        return (
          <div data-testid="analysis-result" data-kind="check" data-valid={r.valid}>
            <p data-testid="analysis-check-valid">{r.valid ? t('part.analysis.check.valid') : t('part.analysis.check.invalid')}</p>
            <p className="pm-hint" data-testid="analysis-check-count" data-count={r.items.length}>
              {r.items.length === 0 ? t('part.analysis.check.clean') : t('part.analysis.check.count', { count: r.items.length })}
              {r.freeBoundWires > 0 ? `; ${t('part.analysis.check.wires', { count: r.freeBoundWires })}` : ''}
            </p>
            <ul className="saved-views-list" data-testid="analysis-check-list">
              {r.items.map((item, i) => (
                <li key={i} data-category={item.category} data-value={item.value ?? ''}>
                  <button type="button" aria-pressed={highlightRow === `check:${i}`} onClick={() => highlight(`check:${i}`, Array.from(item.faces), Array.from(item.edges))}>
                    {t(`part.analysis.check.${item.category}Item` as MessageKey)}
                    {item.value === null ? '' : `: ${num(item.value, 4)}`}
                  </button>{' '}
                  <span className="pm-hint">
                    {[...Array.from(item.faces, (f) => t('part.analysis.faceRow', { face: f })), ...Array.from(item.edges, (e) => `${t('part.edge')} ${e}`)].join(', ')}
                  </span>
                </li>
              ))}
            </ul>
          </div>
        );
      case 'compare':
        return (
          <div data-testid="analysis-result" data-kind="compare">
            <Legend from={r.signed ? num(r.minSigned) : '0'} to={num(r.signed ? r.maxSigned : r.max)} />
            <dl className="pm-props">
              {stat(t('part.analysis.compare.max'), num(r.max, 6), 'analysis-compare-max')}
              {stat(t('part.analysis.compare.mean'), num(r.mean, 6), 'analysis-compare-mean')}
              {stat(t('part.analysis.compare.rms'), num(r.rms, 6), 'analysis-compare-rms')}
            </dl>
            <p className="pm-hint">{t('part.analysis.compare.signed')}</p>
            <Histogram bins={r.histogram} label={t('part.analysis.compare.histogram')} />
          </div>
        );
      case 'undercut':
        return (
          <div data-testid="analysis-result" data-kind="undercut" data-count={r.faces.length}>
            <p data-testid="analysis-undercut-summary">{r.faces.length === 0 ? t('part.analysis.undercut.none') : t('part.analysis.undercut.found', { count: r.faces.length })}</p>
            {r.faces.length > 0 && <dl className="pm-props">{stat(t('part.analysis.undercut.area'), num(r.blockedArea, 6), 'analysis-undercut-area')}</dl>}
            <ul className="saved-views-list">
              {r.faces.map((f) => (
                <li key={f.face} data-face={f.face}>
                  <button type="button" aria-pressed={highlightRow === `undercut:${f.face}`} onClick={() => highlight(`undercut:${f.face}`, [f.face])}>
                    {t('part.analysis.undercut.face', { face: f.face, ratio: num(f.blockedRatio * 100, 3), distance: num(f.blockDistance, 4) })}
                  </button>
                </li>
              ))}
            </ul>
          </div>
        );
      case 'zebra':
        return null;
    }
  })();

  return (
    <section data-testid="analysis-panel" data-kind={p.kind} className="pm-analysis">
      <h2>{t('part.analysis.title')}</h2>
      <p className="pm-hint">{t('part.analysis.hint')}</p>
      <Field label={t('part.analysis.kind')}>
        <select data-testid="analysis-kind" value={p.kind} onChange={(e) => p.onKind(e.target.value as AnalysisKind)}>
          {ANALYSIS_KINDS.map((k) => (
            <option key={k} value={k}>
              {t(`ribbon.analysis.${k}` as MessageKey)}
            </option>
          ))}
        </select>
      </Field>
      {!p.hasBody && <p className="pm-hint" data-testid="analysis-no-body">{t('part.analysis.noBody')}</p>}
      {fields}
      {MESH_KINDS.includes(p.kind) && (
        <Field label={t('part.analysis.quality')}>
          <select data-testid="analysis-quality" value={form.quality} onChange={(e) => setForm({ quality: e.target.value as Quality })}>
            {(['coarse', 'normal', 'fine'] as const).map((q) => (
              <option key={q} value={q}>
                {t(`part.analysis.quality.${q}` as MessageKey)}
              </option>
            ))}
          </select>
        </Field>
      )}
      {error && (
        <p role="alert" className="pm-error" data-testid="analysis-error">
          {error.text}
        </p>
      )}
      <div className="pm-buttons">
        {p.kind !== 'zebra' && (
          <button type="button" data-testid="analysis-run" disabled={!p.hasBody || busy} onClick={runNow}>
            {busy ? t('part.analysis.running') : t('part.analysis.run')}
          </button>
        )}
        <button type="button" data-testid="analysis-close" onClick={p.onClose}>
          {t('part.analysis.close')}
        </button>
      </div>
      {resultView}
      <h3>{t('part.analysis.saved.title')}</h3>
      <div className="pm-field">
        <input type="text" data-testid="analysis-save-name" aria-label={t('part.analysis.saved.name')} placeholder={t('part.analysis.saved.name')} value={name} onChange={(e) => setName(e.target.value)} />
        <button type="button" data-testid="analysis-save" disabled={!p.hasBody || (p.kind === 'compare' && form.against === 'file')} title={t('part.analysis.saveHint')} onClick={() => void saveNow()}>
          {t('part.analysis.save')}
        </button>
      </div>
      {p.saved.length === 0 ? (
        <p className="pm-hint" data-testid="analysis-saved-empty">
          {t('part.analysis.saved.none')}
        </p>
      ) : (
        <ul className="saved-views-list" data-testid="analysis-saved-list">
          {p.saved.map((s) => (
            <li key={s.id} data-testid="analysis-saved-row" data-id={s.id} data-kind={s.kind} data-dangling={s.dangling}>
              <input
                type="text"
                data-testid="analysis-saved-name"
                aria-label={t('part.analysis.saved.name')}
                defaultValue={s.name}
                key={`${s.id}:${s.name}`}
                onBlur={(e) => e.target.value !== s.name && p.rename(s.id, e.target.value)}
                onKeyDown={(e) => e.key === 'Enter' && (e.target as HTMLInputElement).blur()}
              />
              <span className="pm-hint">{t(`ribbon.analysis.${s.kind}` as MessageKey)}</span>
              <button type="button" data-testid="analysis-saved-show" disabled={s.dangling} onClick={() => showSaved(s)}>
                {t('part.analysis.saved.show')}
              </button>
              <button type="button" data-testid="analysis-saved-remove" aria-label={t('part.analysis.saved.remove')} title={t('part.analysis.saved.remove')} onClick={() => p.remove(s.id)}>
                ×
              </button>
              {s.dangling && (
                <p role="alert" className="pm-hint" data-testid="analysis-saved-reason">
                  {t('part.analysis.saved.dangling')} {s.reason}
                </p>
              )}
            </li>
          ))}
        </ul>
      )}
    </section>
  );
};

export default AnalysisPanel;
