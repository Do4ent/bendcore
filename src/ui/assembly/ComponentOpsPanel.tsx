// Panel of the component operations (docs/ui/ASSEMBLY_UI.md, "Операции с компонентами"): forming and
// dissolving a subassembly, moving a component to another level of the tree, copy with mates (new
// references are chosen step by step), free move and rotation with snapping, alignment by faces
// without a mate. The kernel does the work (docs/assembly/ASSEMBLY_DOCUMENT.md, section 19).

import React, { useState } from 'react';
import type { MateInfo, MoveSpec, OccurrenceInfo, PendingMate } from '../../wasm/bendcore_assembly_api.mjs';
import { caption, useI18n } from '../app/i18n';
import type { MessageKey } from '../app/i18n';
import { flattenOccurrences, parseVec3 } from './assemblyMath';
import type { V3 } from './assemblyMath';

/** Mates that wait for the new references of a copy: the queue and the step the user is at. */
export interface PendingCopy {
  items: PendingMate[];
  index: number;
}

export interface ComponentOpsPanelProps {
  occurrences: OccurrenceInfo[];
  /** Top-level components selected for forming a subassembly / copying / moving. */
  selected: number[];
  /** Nested occurrence picked in the tree (path of two or more ids). */
  nested: number[] | null;
  /** World point of the last pick on the model, mm. */
  lastPoint: V3 | null;
  pending: PendingCopy | null;
  /** Elements chosen on the model for the alignment: the moving component A and the support B. */
  alignSlots: [string | null, string | null];
  onForm: (spec: { components: number[][]; name: string; flexible: boolean }) => void;
  onDissolve: (path: number[]) => void;
  onMoveToLevel: (source: number[], parent: number[]) => void;
  onCopy: (spec: {
    components: number[][];
    step: { position: V3 };
    count: number;
    withMates: boolean;
    keepExternalReferences: boolean;
  }) => void;
  onPendingKeep: () => void;
  onPendingSkip: () => void;
  onPendingStop: () => void;
  onMove: (spec: MoveSpec & { components: number[][] }) => void;
  onAlign: (spec: { type: MateInfo['type']; alignment: MateInfo['alignment'] }) => void;
}

type MoveMode = 'translateAxis' | 'translateDelta' | 'rotateAxis' | 'rotatePoints' | 'triples';

const AXES = ['x', 'y', 'z'] as const;
const point = (p: V3) => p.map((x) => Number(x.toFixed(6))).join(', ');

export const ComponentOpsPanel: React.FC<ComponentOpsPanelProps> = ({
  occurrences,
  selected,
  nested,
  lastPoint,
  pending,
  alignSlots,
  onForm,
  onDissolve,
  onMoveToLevel,
  onCopy,
  onPendingKeep,
  onPendingSkip,
  onPendingStop,
  onMove,
  onAlign,
}) => {
  const { t } = useI18n();
  const [name, setName] = useState('');
  const [flexible, setFlexible] = useState(true);
  const [parent, setParent] = useState('');
  const [count, setCount] = useState('1');
  const [step, setStep] = useState('60, 0, 0');
  const [withMates, setWithMates] = useState(true);
  const [keepRefs, setKeepRefs] = useState(false);
  const [mode, setMode] = useState<MoveMode>('translateAxis');
  const [axis, setAxis] = useState<(typeof AXES)[number]>('x');
  const [amount, setAmount] = useState('10');
  const [snap, setSnap] = useState('0');
  const [delta, setDelta] = useState('10, 0, 0');
  const [axisPoint, setAxisPoint] = useState('0, 0, 0');
  const [points, setPoints] = useState<[string, string, string]>(['0, 0, 0', '1, 0, 0', '0, 1, 0']);
  const [targets, setTargets] = useState<[string, string, string]>(['0, 0, 0', '1, 0, 0', '0, 1, 0']);
  const [solve, setSolve] = useState(false);
  const [alignType, setAlignType] = useState<MateInfo['type']>('coincident');
  const [alignment, setAlignment] = useState<MateInfo['alignment']>('closest');

  const rows = flattenOccurrences(occurrences);
  const assemblies = rows.filter((r) => r.occurrence.kind === 'assembly');
  const components = selected.map((id) => [id]);
  // The component the move to another level and the dissolve act on: the picked nested one or the selected one.
  const subject: number[] | null = nested ?? (selected.length === 1 ? [selected[0]] : null);
  const subjectRow = subject ? rows.find((r) => r.path.join('/') === subject.join('/')) : undefined;
  const dissolvable = subjectRow?.occurrence.kind === 'assembly';
  const current = pending ? pending.items[pending.index] : null;

  const apply = () => {
    const base = { components: nested ? [nested] : components };
    const fixed = (v: string): V3 => parseVec3(v);
    const triple = (p: [string, string, string]): [V3, V3, V3] => [fixed(p[0]), fixed(p[1]), fixed(p[2])];
    const flag = solve ? { solve: true } : {};
    const snapValue = Number(snap.replace(',', '.')) || 0;
    const value = Number(amount.replace(',', '.'));
    if (mode === 'translateAxis') onMove({ ...base, kind: 'translate', axis, distance: value, snap: snapValue, ...flag });
    else if (mode === 'translateDelta') onMove({ ...base, kind: 'translate', delta: fixed(delta), ...flag });
    else if (mode === 'rotateAxis') onMove({ ...base, kind: 'rotate', axis, point: fixed(axisPoint), angle: value, snap: snapValue, ...flag });
    else if (mode === 'rotatePoints') onMove({ ...base, kind: 'rotate', points: triple(points), angle: value, snap: snapValue, ...flag });
    else onMove({ ...base, kind: 'triples', from: triple(points), to: triple(targets), ...flag });
  };

  const takePoint = (list: [string, string, string], set: (v: [string, string, string]) => void, i: number) => {
    if (!lastPoint) return;
    const next: [string, string, string] = [list[0], list[1], list[2]];
    next[i] = point(lastPoint);
    set(next);
  };
  const pointRows = (label: MessageKey, list: [string, string, string], set: (v: [string, string, string]) => void, prefix: string) =>
    [0, 1, 2].map((i) => (
      <div className="as-field as-point-row" key={`${prefix}${i}`}>
        <label>
          {t(label, { n: i + 1 })}
          <input
            value={list[i]}
            data-testid={`${prefix}-${i + 1}`}
            onChange={(e) => {
              const next: [string, string, string] = [list[0], list[1], list[2]];
              next[i] = e.target.value;
              set(next);
            }}
          />
        </label>
        <button type="button" disabled={!lastPoint} data-testid={`${prefix}-take-${i + 1}`} title={t('assembly.ops.move.takeHint')} onClick={() => takePoint(list, set, i)}>
          {t('assembly.ops.move.take')}
        </button>
      </div>
    ));

  return (
    <div className="as-panel" data-testid="components-panel">
      <h2>{t('assembly.ops.title')}</h2>

      <section data-testid="ops-subassembly">
        <h3>{t('assembly.ops.sub.title')}</h3>
        <p data-testid="ops-selection">{t('assembly.ops.sub.selection', { n: selected.length })}</p>
        <label className="as-field">
          {t('assembly.ops.sub.name')}
          <input value={name} onChange={(e) => setName(e.target.value)} data-testid="ops-sub-name" />
        </label>
        <label className="as-field">
          <input type="checkbox" checked={flexible} onChange={(e) => setFlexible(e.target.checked)} data-testid="ops-sub-flexible" /> {t('assembly.ops.sub.flexible')}
        </label>
        <button
          type="button"
          className="as-primary"
          disabled={selected.length === 0}
          data-testid="ops-form"
          onClick={() => onForm({ components, name, flexible })}
        >
          {t('assembly.ops.sub.form')}
        </button>{' '}
        <button type="button" disabled={!dissolvable || !subject} data-testid="ops-dissolve" title={t('assembly.ops.sub.dissolveHint')} onClick={() => subject && onDissolve(subject)}>
          {t('assembly.ops.sub.dissolve')}
        </button>
      </section>

      <section data-testid="ops-level">
        <h3>{t('assembly.ops.level.title')}</h3>
        <p className="pm-hint">{t('assembly.ops.level.hint')}</p>
        <label className="as-field">
          {t('assembly.ops.level.target')}
          <select value={parent} onChange={(e) => setParent(e.target.value)} data-testid="ops-parent">
            <option value="">{t('assembly.ops.level.top')}</option>
            {assemblies.map((r) => (
              <option key={r.path.join('/')} value={r.path.join('/')}>
                {`${'· '.repeat(r.depth)}${r.occurrence.name}`}
              </option>
            ))}
          </select>
        </label>
        <button
          type="button"
          disabled={!subject}
          data-testid="ops-move-level"
          onClick={() => subject && onMoveToLevel(subject, parent === '' ? [] : parent.split('/').map(Number))}
        >
          {t('assembly.ops.level.move')}
        </button>
      </section>

      <section data-testid="ops-copy">
        <h3>{t('assembly.ops.copy.title')}</h3>
        <label className="as-field">
          {t('assembly.ops.copy.count')}
          <input value={count} onChange={(e) => setCount(e.target.value)} data-testid="ops-copy-count" />
        </label>
        <label className="as-field">
          {t('assembly.ops.copy.step')}
          <input value={step} onChange={(e) => setStep(e.target.value)} data-testid="ops-copy-step" />
        </label>
        <label className="as-field">
          <input type="checkbox" checked={withMates} onChange={(e) => setWithMates(e.target.checked)} data-testid="ops-copy-mates" /> {t('assembly.ops.copy.withMates')}
        </label>
        <label className="as-field">
          <input type="checkbox" checked={keepRefs} disabled={!withMates} onChange={(e) => setKeepRefs(e.target.checked)} data-testid="ops-copy-keep" /> {t('assembly.ops.copy.keep')}
        </label>
        <button
          type="button"
          className="as-primary"
          disabled={selected.length === 0 || pending !== null}
          data-testid="ops-copy-run"
          onClick={() =>
            onCopy({
              components,
              step: { position: parseVec3(step) },
              count: Math.max(1, Math.round(Number(count) || 1)),
              withMates,
              keepExternalReferences: withMates && keepRefs,
            })
          }
        >
          {t('assembly.ops.copy.run')}
        </button>
        {pending && current && (
          <div className="as-pending" data-testid="ops-pending">
            <p>
              {t('assembly.ops.copy.pending', {
                i: pending.index + 1,
                n: pending.items.length,
                type: caption(t, 'assembly.mateType.', current.spec.type),
                copy: current.copy,
              })}
            </p>
            <button type="button" data-testid="ops-pending-keep" onClick={onPendingKeep}>
              {t('assembly.ops.copy.pendingKeep')}
            </button>{' '}
            <button type="button" data-testid="ops-pending-skip" onClick={onPendingSkip}>
              {t('assembly.ops.copy.pendingSkip')}
            </button>{' '}
            <button type="button" data-testid="ops-pending-stop" onClick={onPendingStop}>
              {t('assembly.ops.copy.pendingStop')}
            </button>
          </div>
        )}
      </section>

      <section data-testid="ops-move">
        <h3>{t('assembly.ops.move.title')}</h3>
        <label className="as-field">
          {t('assembly.ops.move.mode')}
          <select value={mode} onChange={(e) => setMode(e.target.value as MoveMode)} data-testid="ops-move-mode">
            <option value="translateAxis">{t('assembly.ops.move.translateAxis')}</option>
            <option value="translateDelta">{t('assembly.ops.move.translateDelta')}</option>
            <option value="rotateAxis">{t('assembly.ops.move.rotateAxis')}</option>
            <option value="rotatePoints">{t('assembly.ops.move.rotatePoints')}</option>
            <option value="triples">{t('assembly.ops.move.triples')}</option>
          </select>
        </label>
        {(mode === 'translateAxis' || mode === 'rotateAxis') && (
          <label className="as-field">
            {t('assembly.ops.move.axis')}
            <select value={axis} onChange={(e) => setAxis(e.target.value as typeof axis)} data-testid="ops-move-axis">
              {AXES.map((a) => (
                <option key={a} value={a}>
                  {a.toUpperCase()}
                </option>
              ))}
            </select>
          </label>
        )}
        {mode === 'translateDelta' && (
          <label className="as-field">
            {t('assembly.ops.move.delta')}
            <input value={delta} onChange={(e) => setDelta(e.target.value)} data-testid="ops-move-delta" />
          </label>
        )}
        {mode === 'rotateAxis' && (
          <label className="as-field">
            {t('assembly.ops.move.axisPoint')}
            <input value={axisPoint} onChange={(e) => setAxisPoint(e.target.value)} data-testid="ops-move-axis-point" />
          </label>
        )}
        {(mode === 'translateAxis' || mode === 'rotateAxis' || mode === 'rotatePoints') && (
          <>
            <label className="as-field">
              {mode === 'translateAxis' ? t('assembly.ops.move.distance') : t('assembly.ops.move.angle')}
              <input value={amount} onChange={(e) => setAmount(e.target.value)} data-testid="ops-move-amount" />
            </label>
            <label className="as-field">
              {mode === 'translateAxis' ? t('assembly.ops.move.snapDistance') : t('assembly.ops.move.snapAngle')}
              <input value={snap} onChange={(e) => setSnap(e.target.value)} data-testid="ops-move-snap" />
            </label>
          </>
        )}
        {(mode === 'rotatePoints' || mode === 'triples') && pointRows(mode === 'triples' ? 'assembly.ops.move.fromPoint' : 'assembly.ops.move.point', points, setPoints, 'ops-point')}
        {mode === 'triples' && pointRows('assembly.ops.move.toPoint', targets, setTargets, 'ops-target')}
        {mode === 'rotatePoints' && <p className="pm-hint">{t('assembly.ops.move.pointsHint')}</p>}
        <label className="as-field">
          <input type="checkbox" checked={solve} onChange={(e) => setSolve(e.target.checked)} data-testid="ops-move-solve" /> {t('assembly.ops.move.solve')}
        </label>
        <button type="button" className="as-primary" disabled={selected.length === 0 && !nested} data-testid="ops-move-run" onClick={apply}>
          {t('assembly.ops.move.run')}
        </button>
      </section>

      <section data-testid="ops-align">
        <h3>{t('assembly.ops.align.title')}</h3>
        <p className="pm-hint">{t('assembly.ops.align.hint')}</p>
        <p data-testid="ops-align-slots">
          A: {alignSlots[0] ?? '—'} · B: {alignSlots[1] ?? '—'}
        </p>
        <label className="as-field">
          {t('assembly.ops.align.type')}
          <select value={alignType} onChange={(e) => setAlignType(e.target.value as MateInfo['type'])} data-testid="ops-align-type">
            {(['coincident', 'concentric', 'parallel', 'perpendicular'] as const).map((m) => (
              <option key={m} value={m}>
                {caption(t, 'assembly.mateType.', m)}
              </option>
            ))}
          </select>
        </label>
        <label className="as-field">
          {t('assembly.ops.align.alignment')}
          <select value={alignment} onChange={(e) => setAlignment(e.target.value as MateInfo['alignment'])} data-testid="ops-align-alignment">
            {(['closest', 'aligned', 'anti-aligned'] as const).map((m) => (
              <option key={m} value={m}>
                {m}
              </option>
            ))}
          </select>
        </label>
        <button
          type="button"
          className="as-primary"
          disabled={!alignSlots[0] || !alignSlots[1]}
          data-testid="ops-align-run"
          onClick={() => onAlign({ type: alignType, alignment })}
        >
          {t('assembly.ops.align.run')}
        </button>
      </section>
    </div>
  );
};
