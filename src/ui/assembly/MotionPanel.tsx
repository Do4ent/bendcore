/**
 * The motion page (docs/assembly/MOTION.md, docs/ui/ASSEMBLY_UI.md): motors on mates with their laws, the study with
 * probes, graphs of the position, velocity and acceleration of a point, the trajectory as a sketch curve, the collision
 * report along the motion, keyframes with playback and the video export. The panel holds form state only; the kernel
 * calls are made through `useMotionStudy` and the callbacks.
 */

import React, { useMemo, useState } from 'react';
import type { AssemblyMotor, AssemblyState, MotionLaw, MotionLawKind, MotionOptions } from '../../wasm/bendcore_assembly_api.mjs';
import { caption, useI18n } from '../app/i18n';
import type { Translate } from '../app/i18n';
import { NumberField } from './AnalysisPanels';
import type { useMotionStudy } from './useMotionStudy';
import { collisionRows, graphSeries, layoutGraph, runCsv } from './motion';
import type { GraphComponent, GraphQuantity, VideoFormat } from './motion';

const fixed = (v: number, digits = 4) => (Number.isFinite(v) ? Number(v.toFixed(digits)).toString() : String(v));
const LAW_KINDS: MotionLawKind[] = ['constant', 'table', 'expression'];
const QUANTITIES: GraphQuantity[] = ['position', 'velocity', 'acceleration'];
const COMPONENTS: GraphComponent[] = ['norm', 0, 1, 2];

type Motion = ReturnType<typeof useMotionStudy>;

export interface MotionPanelProps {
  state: AssemblyState;
  motion: Motion;
  /** Top-level components chosen in the tree or the viewport. */
  selection: number[];
  videoFormats: VideoFormat[];
  onAddMotor: (spec: { mate: number; name?: string; law: Partial<MotionLaw> }) => void;
  onEditMotor: (id: string, changes: { law?: Partial<MotionLaw>; enabled?: boolean; name?: string }) => void;
  onRemoveMotor: (id: string) => void;
  onStudy: (changes: { duration?: number; steps?: number; probes?: { id?: string; name?: string; path: number[]; point: [number, number, number] }[] }) => void;
  onMeasure: (mate: number) => Promise<number | null>;
  onDownload: (name: string, text: string, type: string) => void;
  onVideo: (format: VideoFormat) => void;
}

/** "t value" lines of a table law (separators: space, comma, semicolon, tab). */
export function parseTable(text: string): [number, number][] | null {
  const rows: [number, number][] = [];
  for (const line of text.split('\n')) {
    const cells = line.trim().split(/[\s,;]+/).filter(Boolean);
    if (cells.length === 0) continue;
    if (cells.length !== 2) return null;
    const [t, v] = cells.map(Number);
    if (!Number.isFinite(t) || !Number.isFinite(v)) return null;
    rows.push([t, v]);
  }
  return rows.length >= 1 ? rows : null;
}

const tableText = (table: [number, number][]) => table.map(([t, v]) => `${t} ${v}`).join('\n');

function lawSummary(law: MotionLaw, unit: string, t: Translate): string {
  if (law.kind === 'constant') return `${fixed(law.start)} ${unit} + ${fixed(law.speed)} ${unit}/${t('assembly.motion.unitSecond')} · t`;
  if (law.kind === 'table') return t('assembly.motion.tableRows', { count: law.table.length });
  return law.expression;
}

export const MotionPanel: React.FC<MotionPanelProps> = ({
  state, motion, selection, videoFormats, onAddMotor, onEditMotor, onRemoveMotor, onStudy, onMeasure, onDownload, onVideo,
}) => {
  const { t } = useI18n();
  const drivable = state.mates.filter((m) => !m.suppressed && !m.broken && (m.type === 'distance' || (m.type === 'angle' && m.extra.length === 1)));
  const [mate, setMate] = useState<number | null>(null);
  const chosen = mate !== null && drivable.some((m) => m.id === mate) ? mate : drivable[0]?.id ?? null;
  const [kind, setKind] = useState<MotionLawKind>('constant');
  const [start, setStart] = useState(0);
  const [speed, setSpeed] = useState(10);
  const [expression, setExpression] = useState('$t * 10');
  const [table, setTable] = useState('0 0\n1 10');
  const [smooth, setSmooth] = useState(false);
  const [name, setName] = useState('');
  const parsedTable = parseTable(table);
  const ready = chosen !== null && (kind !== 'table' || parsedTable !== null) && (kind !== 'expression' || expression.trim() !== '');
  const mateOf = (id: number) => state.mates.find((m) => m.id === id);
  const unitOf = (m: AssemblyMotor) => (m.kind === 'rotary' ? '°' : t('assembly.sensors.unitMm'));
  const add = () => {
    if (chosen === null) return;
    const law: Partial<MotionLaw> = { kind, start, speed, smooth, expression };
    if (kind === 'table' && parsedTable) law.table = parsedTable;
    onAddMotor({ mate: chosen, name: name.trim() || undefined, law });
    setName('');
  };
  const take = async () => {
    if (chosen === null) return;
    const v = await onMeasure(chosen);
    if (v !== null) setStart(Number(v.toFixed(6)));
  };

  const study = state.motionStudy;
  const [probePart, setProbePart] = useState<number | null>(null);
  const probePartId = probePart !== null && state.occurrences.some((o) => o.id === probePart) ? probePart : selection[0] ?? state.occurrences[0]?.id ?? null;
  const [point, setPoint] = useState<[number, number, number]>([0, 0, 0]);
  const addProbe = () => {
    if (probePartId === null) return;
    onStudy({ probes: [...study.probes.map((p) => ({ id: p.id, name: p.name, path: p.path, point: p.point })), { path: [probePartId], point }] });
  };

  const run = motion.run;
  const [quantity, setQuantity] = useState<GraphQuantity>('position');
  const [component, setComponent] = useState<GraphComponent>('norm');
  const [graphProbe, setGraphProbe] = useState(0);
  const [tolerance, setTolerance] = useState(0.01);
  const [planeNormal, setPlaneNormal] = useState<'x' | 'y' | 'z'>('z');
  const options: MotionOptions = { duration: study.duration, steps: study.steps, derivatives: study.probes.length > 0, collisions: state.collision.mode !== 'off' };
  const [collisions, setCollisions] = useState(true);
  const rows = useMemo(() => (run ? collisionRows(run.collisions) : []), [run]);

  return (
    <div className="as-panel as-wide" data-testid="motion-panel">
      <h2>{t('assembly.motion.title')}</h2>
      <p className="as-hint">{t('assembly.motion.hint')}</p>

      <section data-testid="motion-motors">
        <h3>{t('assembly.motion.motors')}</h3>
        {drivable.length === 0 ? (
          <p className="as-hint" data-testid="motion-no-mates">{t('assembly.motion.noMates')}</p>
        ) : (
          <>
            <label className="as-field">
              {t('assembly.motion.mate')}
              <select value={chosen ?? ''} onChange={(e) => setMate(Number(e.target.value))} data-testid="motor-mate">
                {drivable.map((m) => (
                  <option key={m.id} value={m.id}>
                    {m.name || `#${m.id}`} · {m.type === 'angle' ? t('assembly.motion.rotary') : t('assembly.motion.linear')} ({fixed(m.value, 3)})
                  </option>
                ))}
              </select>
            </label>
            <label className="as-field">
              {t('assembly.motion.law')}
              <select value={kind} onChange={(e) => setKind(e.target.value as MotionLawKind)} data-testid="motor-law">
                {LAW_KINDS.map((k) => (
                  <option key={k} value={k}>{caption(t, 'assembly.motion.law.', k)}</option>
                ))}
              </select>
            </label>
            {kind === 'constant' && (
              <>
                <NumberField label={t('assembly.motion.start')} value={start} min={-Infinity} testId="motor-start" onCommit={setStart} />
                <button type="button" onClick={() => void take()} data-testid="motor-take-current">{t('assembly.motion.takeCurrent')}</button>
                <NumberField label={t('assembly.motion.speed')} value={speed} min={-Infinity} testId="motor-speed" onCommit={setSpeed} />
              </>
            )}
            {kind === 'table' && (
              <>
                <label className="as-field">
                  {t('assembly.motion.table')}
                  <textarea value={table} rows={4} onChange={(e) => setTable(e.target.value)} data-testid="motor-table" />
                </label>
                <label className="as-field">
                  <input type="checkbox" checked={smooth} onChange={(e) => setSmooth(e.target.checked)} data-testid="motor-smooth" />
                  {t('assembly.motion.smooth')}
                </label>
                {parsedTable === null && <p className="as-hint" data-testid="motor-table-error">{t('assembly.motion.tableError')}</p>}
              </>
            )}
            {kind === 'expression' && (
              <label className="as-field">
                {t('assembly.motion.expression')}
                <input value={expression} onChange={(e) => setExpression(e.target.value)} data-testid="motor-expression" />
              </label>
            )}
            <label className="as-field">
              {t('assembly.motion.name')}
              <input value={name} onChange={(e) => setName(e.target.value)} data-testid="motor-name" />
            </label>
            <button type="button" className="as-primary" disabled={!ready} onClick={add} data-testid="motor-add">{t('assembly.motion.addMotor')}</button>
          </>
        )}
        {state.motors.length === 0 && <p className="as-hint">{t('assembly.motion.noMotors')}</p>}
        <ul className="as-list">
          {state.motors.map((m) => (
            <li key={m.id} className="as-row" data-testid={`motor-${m.id}`} data-kind={m.kind ?? ''} data-law={m.law.kind} data-enabled={m.enabled}>
              <span className="as-name">
                {m.name || m.id} · {m.kind === null ? t('assembly.motion.dangling') : m.kind === 'rotary' ? t('assembly.motion.rotary') : t('assembly.motion.linear')} · #{m.mate}
                {mateOf(m.mate)?.name ? ` (${mateOf(m.mate)?.name})` : ''}
              </span>
              <span className="as-status">{lawSummary(m.law, unitOf(m), t)}</span>
              <span className="as-actions">
                <label>
                  <input type="checkbox" checked={m.enabled} onChange={(e) => onEditMotor(m.id, { enabled: e.target.checked })} data-testid={`motor-enabled-${m.id}`} />
                  {t('assembly.sensors.enabled')}
                </label>
                {m.law.kind === 'constant' && (
                  <NumberField label="" value={m.law.speed} min={-Infinity} testId={`motor-edit-speed-${m.id}`} onCommit={(v) => onEditMotor(m.id, { law: { speed: v } })} />
                )}
                {m.law.kind === 'table' && (
                  <button type="button" onClick={() => setTable(tableText(m.law.table))} data-testid={`motor-load-table-${m.id}`}>{t('assembly.motion.toTable')}</button>
                )}
                <button type="button" title={t('assembly.sensors.remove')} onClick={() => onRemoveMotor(m.id)} data-testid={`motor-remove-${m.id}`}>✕</button>
              </span>
            </li>
          ))}
        </ul>
      </section>

      <section data-testid="motion-study">
        <h3>{t('assembly.motion.study')}</h3>
        <NumberField label={t('assembly.motion.duration')} value={study.duration} testId="study-duration" onCommit={(v) => v > 0 && onStudy({ duration: v })} />
        <NumberField label={t('assembly.motion.steps')} value={study.steps} testId="study-steps" onCommit={(v) => Number.isInteger(v) && v >= 1 && onStudy({ steps: v })} />
        <label className="as-field">
          {t('assembly.motion.probePart')}
          <select value={probePartId ?? ''} onChange={(e) => setProbePart(Number(e.target.value))} data-testid="probe-part">
            {state.occurrences.map((o) => (
              <option key={o.id} value={o.id}>{o.name}</option>
            ))}
          </select>
        </label>
        <div className="as-types">
          {(['x', 'y', 'z'] as const).map((axis, i) => (
            <NumberField key={axis} label={axis} value={point[i]} min={-Infinity} testId={`probe-${axis}`} onCommit={(v) => setPoint((p) => p.map((x, k) => (k === i ? v : x)) as [number, number, number])} />
          ))}
        </div>
        <button type="button" disabled={probePartId === null} onClick={addProbe} data-testid="probe-add">{t('assembly.motion.addProbe')}</button>
        <ul className="as-list">
          {study.probes.map((p) => (
            <li key={p.id} className="as-row" data-testid={`probe-${p.id}`}>
              <span className="as-name">{p.name || p.id} · {state.occurrences.find((o) => o.id === p.path[0])?.name ?? p.path.join('/')} ({p.point.map((x) => fixed(x, 3)).join(', ')})</span>
              <span className="as-actions">
                <button type="button" title={t('assembly.sensors.remove')} onClick={() => onStudy({ probes: study.probes.filter((q) => q.id !== p.id).map((q) => ({ id: q.id, name: q.name, path: q.path, point: q.point })) })} data-testid={`probe-remove-${p.id}`}>✕</button>
              </span>
            </li>
          ))}
        </ul>
        <label className="as-field">
          <input type="checkbox" checked={collisions} onChange={(e) => setCollisions(e.target.checked)} data-testid="study-collisions" />
          {t('assembly.motion.checkCollisions')}
        </label>
        <button type="button" className="as-primary" disabled={motion.running || state.motors.every((m) => !m.enabled)} onClick={() => void motion.runStudy({ ...options, collisions })} data-testid="study-run">
          {motion.running ? t('assembly.motion.running') : t('assembly.motion.run')}
        </button>
      </section>

      {run && (
        <section data-testid="motion-result" data-completed={run.completed} data-samples={run.times.length}>
          <h3>{t('assembly.motion.result')}</h3>
          <p className="as-hint" data-testid="motion-summary">
            {run.completed
              ? t('assembly.motion.completed', { steps: run.steps, solves: run.solves })
              : t('assembly.motion.stopped', { time: fixed(run.failedAt, 4), reason: run.failure })}
          </p>
          <div className="as-types">
            <label className="as-field">
              {t('assembly.motion.quantity')}
              <select value={quantity} onChange={(e) => setQuantity(e.target.value as GraphQuantity)} data-testid="graph-quantity">
                {QUANTITIES.map((q) => (<option key={q} value={q}>{caption(t, 'assembly.motion.quantity.', q)}</option>))}
              </select>
            </label>
            <label className="as-field">
              {t('assembly.motion.component')}
              <select value={String(component)} onChange={(e) => setComponent(e.target.value === 'norm' ? 'norm' : (Number(e.target.value) as GraphComponent))} data-testid="graph-component">
                {COMPONENTS.map((c) => (<option key={String(c)} value={String(c)}>{c === 'norm' ? t('assembly.motion.length') : 'xyz'[c as number]}</option>))}
              </select>
            </label>
            {run.probes.length > 1 && (
              <label className="as-field">
                {t('assembly.motion.probe')}
                <select value={graphProbe} onChange={(e) => setGraphProbe(Number(e.target.value))} data-testid="graph-probe">
                  {run.probes.map((p, i) => (<option key={p} value={i}>{p}</option>))}
                </select>
              </label>
            )}
          </div>
          {run.probes.length === 0 ? <p className="as-hint">{t('assembly.motion.noProbes')}</p> : (
            <MotionGraph run={run} probe={Math.min(graphProbe, run.probes.length - 1)} quantity={quantity} component={component} time={motion.time} unit={caption(t, 'assembly.motion.unit.', quantity)} />
          )}
          <div className="as-types">
            <button type="button" onClick={() => onDownload('motion.csv', runCsv(run), 'text/csv')} data-testid="motion-csv">{t('assembly.motion.csv')}</button>
          </div>
          {run.probes.length > 0 && (
            <div data-testid="motion-trace">
              <h4>{t('assembly.motion.trace')}</h4>
              <label className="as-field">
                {t('assembly.motion.planeNormal')}
                <select value={planeNormal} onChange={(e) => setPlaneNormal(e.target.value as 'x' | 'y' | 'z')} data-testid="trace-plane">
                  {(['x', 'y', 'z'] as const).map((a) => (<option key={a} value={a}>{a.toUpperCase()}</option>))}
                </select>
              </label>
              <NumberField label={t('assembly.motion.traceTolerance')} value={tolerance} testId="trace-tolerance" onCommit={setTolerance} />
              <button type="button" onClick={() => void motion.makeTrace(Math.min(graphProbe, run.probes.length - 1), planeFrame(planeNormal), tolerance)} data-testid="trace-make">{t('assembly.motion.makeTrace')}</button>
              {motion.trace && (
                <p className="as-hint" data-testid="trace-info" data-closed={motion.trace.closed} data-points={motion.trace.points.length} data-deviation={motion.trace.planeDeviation}>
                  {t('assembly.motion.traceInfo', { points: motion.trace.points.length, length: fixed(motion.trace.length, 3), deviation: fixed(motion.trace.planeDeviation, 4), closed: motion.trace.closed ? t('assembly.motion.closed') : t('assembly.motion.open') })}
                </p>
              )}
              {motion.trace && (
                <button type="button" onClick={() => onDownload('trajectory.sketch.json', JSON.stringify({ plane: { origin: motion.trace?.origin, xAxis: motion.trace?.xAxis, normal: motion.trace?.normal }, sketch: motion.trace?.sketch }, null, 2), 'application/json')} data-testid="trace-download">
                  {t('assembly.motion.traceDownload')}
                </button>
              )}
            </div>
          )}
          <h4>{t('assembly.motion.collisionReport')}</h4>
          {rows.length === 0 ? <p className="as-hint" data-testid="collision-none">{t('assembly.motion.noCollisions')}</p> : (
            <table className="as-table" data-testid="collision-report">
              <thead><tr><th>{t('assembly.motion.time')}</th><th>{t('assembly.motion.pair')}</th></tr></thead>
              <tbody>
                {rows.map((r, i) => (
                  <tr key={`${r.pair}-${r.start}-${i}`} data-testid={`collision-row-${i}`} data-start={r.start} data-end={r.end} data-open={r.open} onClick={() => void motion.seek(r.start, 'run')}>
                    <td>{r.atStart ? '0' : fixed(r.start, 4)} … {r.open ? '∞' : fixed(r.end, 4)} {t('assembly.motion.unitSecond')}</td>
                    <td>{r.pair}</td>
                  </tr>
                ))}
              </tbody>
            </table>
          )}
        </section>
      )}

      <PlaybackAndKeyframes state={state} motion={motion} videoFormats={videoFormats} onVideo={onVideo} />
    </div>
  );
};

/** Axis-aligned planes for the trace: the curve is projected on the plane through the first point of the run. */
function planeFrame(normal: 'x' | 'y' | 'z') {
  if (normal === 'z') return { origin: [0, 0, 0] as [number, number, number], xAxis: [1, 0, 0] as [number, number, number], normal: [0, 0, 1] as [number, number, number] };
  if (normal === 'y') return { origin: [0, 0, 0] as [number, number, number], xAxis: [1, 0, 0] as [number, number, number], normal: [0, 1, 0] as [number, number, number] };
  return { origin: [0, 0, 0] as [number, number, number], xAxis: [0, 1, 0] as [number, number, number], normal: [1, 0, 0] as [number, number, number] };
}

const MotionGraph: React.FC<{
  run: NonNullable<Motion['run']>;
  probe: number;
  quantity: GraphQuantity;
  component: GraphComponent;
  time: number;
  unit: string;
}> = ({ run, probe, quantity, component, time, unit }) => {
  const width = 320;
  const height = 180;
  const series = useMemo(() => graphSeries(run, probe, quantity, component), [run, probe, quantity, component]);
  const g = useMemo(() => layoutGraph(series, width, height), [series]);
  const cursor = g.at(time);
  return (
    <svg viewBox={`0 0 ${width} ${height}`} className="as-graph" role="img" aria-label={unit} data-testid="motion-graph" data-quantity={quantity} data-samples={series.times.length} data-min={g.min} data-max={g.max}>
      {g.yTicks.map((tick) => (
        <g key={`y${tick.value}`}>
          <line x1={28} x2={width - 28} y1={tick.y} y2={tick.y} stroke="currentColor" strokeOpacity={0.15} />
          <text x={4} y={tick.y + 3} fontSize={9} fill="currentColor">{fixed(tick.value, 3)}</text>
        </g>
      ))}
      {g.xTicks.map((tick) => (
        <g key={`x${tick.value}`}>
          <line y1={28} y2={height - 28} x1={tick.x} x2={tick.x} stroke="currentColor" strokeOpacity={0.15} />
          <text x={tick.x - 6} y={height - 14} fontSize={9} fill="currentColor">{fixed(tick.value, 2)}</text>
        </g>
      ))}
      <path d={g.path} fill="none" stroke="#2f6fd0" strokeWidth={1.6} data-testid="motion-graph-line" />
      {cursor && <circle cx={cursor.x} cy={cursor.y} r={3.5} fill="#d04a2f" data-testid="motion-graph-cursor" />}
      <text x={width - 28} y={12} fontSize={10} textAnchor="end" fill="currentColor">{unit}</text>
    </svg>
  );
};

const PlaybackAndKeyframes: React.FC<{
  state: AssemblyState;
  motion: Motion;
  videoFormats: VideoFormat[];
  onVideo: (format: VideoFormat) => void;
}> = ({ state, motion, videoFormats, onVideo }) => {
  const { t } = useI18n();
  const animation = state.animation;
  const [at, setAt] = useState(0);
  const [label, setLabel] = useState('');
  const [ease, setEase] = useState<'linear' | 'smooth'>('smooth');
  const [format, setFormat] = useState(0);
  const canPlay = motion.source === 'run' ? motion.run !== null : animation.keyframes.length > 0;
  const chosenFormat = videoFormats[Math.min(format, videoFormats.length - 1)];
  return (
    <section data-testid="motion-playback">
      <h3>{t('assembly.motion.animation')}</h3>
      <label className="as-field">
        {t('assembly.motion.source')}
        <select value={motion.source} onChange={(e) => { motion.setSource(e.target.value as 'run' | 'animation'); motion.setPlaying(false); }} data-testid="playback-source">
          <option value="run" disabled={motion.run === null}>{t('assembly.motion.source.run')}</option>
          <option value="animation" disabled={animation.keyframes.length === 0}>{t('assembly.motion.source.animation')}</option>
        </select>
      </label>
      <div className="as-types">
        <button type="button" disabled={!canPlay} onClick={() => motion.setPlaying(!motion.playing)} data-testid="playback-play">
          {motion.playing ? t('assembly.motion.pause') : t('assembly.motion.play')}
        </button>
        <button type="button" onClick={() => void motion.stop()} data-testid="playback-stop">{t('assembly.motion.stop')}</button>
      </div>
      <input type="range" min={0} max={motion.duration || 1} step={(motion.duration || 1) / 1000} value={Math.min(motion.time, motion.duration || 1)} disabled={!canPlay} onChange={(e) => void motion.seek(Number(e.target.value))} data-testid="playback-time" />
      <p className="as-hint" data-testid="playback-clock" data-time={motion.time}>{fixed(motion.time, 3)} / {fixed(motion.duration, 3)} {t('assembly.motion.unitSecond')}</p>

      <h4>{t('assembly.motion.keyframes')}</h4>
      <NumberField label={t('assembly.motion.keyTime')} value={at} testId="key-time" onCommit={setAt} />
      <label className="as-field">
        {t('assembly.motion.name')}
        <input value={label} onChange={(e) => setLabel(e.target.value)} data-testid="key-label" />
      </label>
      <label className="as-field">
        {t('assembly.motion.ease')}
        <select value={ease} onChange={(e) => setEase(e.target.value as 'linear' | 'smooth')} data-testid="key-ease">
          <option value="linear">{t('assembly.motion.ease.linear')}</option>
          <option value="smooth">{t('assembly.motion.ease.smooth')}</option>
        </select>
      </label>
      <button type="button" onClick={() => void motion.captureKeyframe(at, label.trim(), ease)} data-testid="key-capture">{t('assembly.motion.capture')}</button>
      <p className="as-hint">{t('assembly.motion.captureHint')}</p>
      <ul className="as-list">
        {animation.keyframes.map((k, i) => (
          <li key={k.time} className="as-row" data-testid={`key-${i}`} data-time={k.time}>
            <span className="as-name" onClick={() => { motion.setSource('animation'); void motion.seek(k.time, 'animation'); }}>
              {fixed(k.time, 3)} {t('assembly.motion.unitSecond')}{k.label ? ` · ${k.label}` : ''} · {k.placements.length} {t('assembly.motion.keyPlacements')}
              {k.camera ? ` · ${t('assembly.motion.keyCamera')}` : ''}
              {k.explode && k.explode.progress > 0 ? ` · ${t('assembly.motion.keyExplode')}` : ''}
            </span>
            <span className="as-actions">
              <button type="button" title={t('assembly.sensors.remove')} onClick={() => void motion.removeKeyframe(i)} data-testid={`key-remove-${i}`}>✕</button>
            </span>
          </li>
        ))}
      </ul>
      <NumberField label={t('assembly.motion.fps')} value={animation.fps} testId="key-fps" onCommit={(v) => v <= 240 && void motion.setFps(v)} />

      <h4>{t('assembly.motion.visibility')}</h4>
      <ul className="as-list">
        {state.occurrences.map((o) => (
          <li key={o.id} className="as-row" data-testid={`vis-${o.id}`} data-hidden={motion.hidden.has(o.id)}>
            <label>
              <input type="checkbox" checked={!motion.hidden.has(o.id)} onChange={() => motion.toggleHidden(o.id)} data-testid={`vis-toggle-${o.id}`} />
              {o.name}
            </label>
          </li>
        ))}
      </ul>

      <h4>{t('assembly.motion.video')}</h4>
      {videoFormats.length === 0 ? (
        <p className="as-hint" data-testid="video-unsupported">{t('assembly.motion.videoUnsupported')}</p>
      ) : (
        <>
          <label className="as-field">
            {t('assembly.motion.videoFormat')}
            <select value={format} onChange={(e) => setFormat(Number(e.target.value))} data-testid="video-format">
              {videoFormats.map((f, i) => (<option key={f.extension} value={i}>{f.extension.toUpperCase()}</option>))}
            </select>
          </label>
          <button type="button" disabled={!canPlay || motion.exporting !== null} onClick={() => chosenFormat && onVideo(chosenFormat)} data-testid="video-export">{t('assembly.motion.videoExport')}</button>
          {motion.exporting && (
            <p className="as-hint" data-testid="video-progress" data-done={motion.exporting.done} data-total={motion.exporting.total}>
              {t('assembly.motion.videoProgress', { done: motion.exporting.done, total: motion.exporting.total })}
              <button type="button" onClick={motion.cancelExport} data-testid="video-cancel">{t('assembly.motion.videoCancel')}</button>
            </p>
          )}
          {motion.exportError && <p className="as-hint" data-testid="video-error">{motion.exportError}</p>}
        </>
      )}
    </section>
  );
};
