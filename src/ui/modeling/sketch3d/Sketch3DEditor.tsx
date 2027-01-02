// Editor of the 3D sketch (docs/modeling/SKETCH3D.md, "Редактор"): the panel next to the viewport. The drawing itself happens
// in the viewport (KernelViewport draws the overlay and reports clicks and the cursor); this component keeps the data, runs
// the kernel solver after every change, and offers the tools, the drawing plane (Tab switches it as in SolidWorks), coordinate
// input, the attachment mode, the list of curves and points, the constraints and the dimensions. The colour of points and
// curves shows how well they are defined: blue free, green defined, red in conflict.

import React, { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import type { Sketch3DData, Sketch3DSolution, TopoReference } from '../../../wasm/bendcore_modeling_api.mjs';
import { useI18n } from '../../app/i18n';
import type { MessageKey } from '../../app/i18n';
import { DRAW_PLANES, nextPlane } from '../../kernel/sketch3dOverlay';
import type { DrawPlane, Sketch3DClick, Sketch3DOverlay, Vec3 } from '../../kernel/sketch3dOverlay';
import {
  SKETCH3D_TOOLS,
  addConstraint,
  applyHit,
  buildOverlay,
  cancelDrawing,
  curveState,
  deleteElements,
  finishSpline,
  initialState,
  isDimension,
  measuredValue,
  offsetAxisName,
  parseCoordinateInput,
  pointState,
  proposals,
  pruneRefs,
  removeConstraint,
  setConstraintDriven,
  setConstraintValue,
  setPointCoordinate,
  setTool,
  sketchDefinition,
  toggleConstruction,
  toggleLarge,
} from './sketch3dModel';
import type { ConstraintProposal, EditorState, Hit, Sketch3DRefs, Sketch3DTool } from './sketch3dModel';

type State = EditorState<TopoReference>;

export type AttachMode = 'free' | 'vertex' | 'edge' | 'face';
export const ATTACH_MODES: readonly AttachMode[] = ['free', 'vertex', 'edge', 'face'];

/** What the editor hands to the viewport: the glyphs, the pick mode and the handlers of its events. */
export interface Sketch3DBinding {
  overlay: Sketch3DOverlay;
  pickMode: 'none' | 'vertex' | 'edge' | 'face';
  move(point: Vec3 | null): void;
  click(click: Sketch3DClick): void;
}

export interface Sketch3DEditorProps {
  featureId: string;
  initial: { data: Sketch3DData; refs: Sketch3DRefs<TopoReference> };
  /** Solves the data in the kernel (the references resolve against the body before the node). */
  solve(data: Sketch3DData, refs: Sketch3DRefs<TopoReference>): Promise<Sketch3DSolution>;
  /** A reference to the vertex, edge or face of the body before the node. */
  makeReference(kind: 'vertex' | 'edge' | 'face', index: number): Promise<TopoReference>;
  /** The shape shown has faces to attach to. */
  hasBody: boolean;
  bind(binding: Sketch3DBinding | null): void;
  onExit(result: { data: Sketch3DData; refs: Sketch3DRefs<TopoReference> }): void;
  onCancel(): void;
  /** The unfinished work, for the recovery after a restart. */
  onDraft?(draft: { data: Sketch3DData; refs: Sketch3DRefs<TopoReference> }): void;
}

const PICK_OF: Record<AttachMode, Sketch3DBinding['pickMode']> = { free: 'none', vertex: 'vertex', edge: 'edge', face: 'face' };
const AXES = ['X', 'Y', 'Z'] as const;
const SOLVE_DELAY_MS = 40;

const isFormControl = (target: EventTarget | null): boolean => {
  const el = target as HTMLElement | null;
  const tag = el?.tagName;
  return tag === 'INPUT' || tag === 'TEXTAREA' || tag === 'SELECT' || el?.isContentEditable === true;
};

const Sketch3DEditor: React.FC<Sketch3DEditorProps> = ({ featureId, initial, solve, makeReference, hasBody, bind, onExit, onCancel, onDraft }) => {
  const { t } = useI18n();
  const [state, setState] = useState<State>(() => initialState(initial.data, initial.refs));
  const [plane, setPlane] = useState<DrawPlane>('XY');
  const [offset, setOffset] = useState('0');
  const [attach, setAttach] = useState<AttachMode>('vertex');
  const [cursor, setCursor] = useState<Vec3 | null>(null);
  const [solution, setSolution] = useState<Sketch3DSolution | null>(null);
  const [polylines, setPolylines] = useState<(Vec3[] | null)[]>([]);
  const [failure, setFailure] = useState<string | null>(null);
  const [coords, setCoords] = useState('');
  const [coordsError, setCoordsError] = useState(false);
  const [dimension, setDimension] = useState('');
  const [busy, setBusy] = useState(false);
  const stateRef = useRef(state);
  stateRef.current = state;
  const planeRef = useRef({ plane, offset: Number(offset) || 0, attach });
  planeRef.current = { plane, offset: Number(offset) || 0, attach };
  const offsetValue = Number(offset) || 0;

  // ---------------------------------------------------------------------------- the solver
  const solveCount = useRef(0);
  useEffect(() => {
    const mine = ++solveCount.current;
    const timer = setTimeout(() => {
      void solve(state.data, state.refs).then(
        (s) => {
          if (mine !== solveCount.current) return;
          setSolution(s);
          setPolylines(s.polylines ?? []);
          setFailure(null);
        },
        (e: unknown) => {
          if (mine !== solveCount.current) return;
          setSolution(null);
          setPolylines([]);
          setFailure(e instanceof Error ? e.message : String(e));
        },
      );
    }, SOLVE_DELAY_MS);
    return () => clearTimeout(timer);
  }, [state.data, state.refs, solve]);

  useEffect(() => {
    onDraft?.({ data: state.data, refs: state.refs });
  }, [state.data, state.refs, onDraft]);

  // ---------------------------------------------------------------------------- events of the viewport
  const resolveClick = useCallback(
    async (click: Sketch3DClick) => {
      setBusy(true);
      try {
        const hit: Hit<TopoReference> = { shift: click.shift };
        if (click.sketchPoint !== null) {
          hit.sketchPoint = click.sketchPoint;
        } else if (click.picked) {
          const ref = await makeReference(click.picked.kind, click.picked.index);
          hit[click.picked.kind] = { ref, point: click.picked.point };
        } else if (click.plane) {
          hit.plane = click.plane;
        }
        setState((s) => applyHit(s, hit));
      } catch (e) {
        setFailure(e instanceof Error ? e.message : String(e));
      } finally {
        setBusy(false);
      }
    },
    [makeReference],
  );

  const overlay = useMemo(
    () =>
      buildOverlay({
        data: state.data,
        solution,
        polylines,
        selection: state.selection,
        pending: state.pending,
        plane,
        offset: offsetValue,
        cursor,
        tool: state.tool,
      }),
    [state.data, state.selection, state.pending, state.tool, solution, polylines, plane, offsetValue, cursor],
  );

  const resolveRef = useRef(resolveClick);
  resolveRef.current = resolveClick;
  useEffect(() => {
    bind({
      overlay,
      pickMode: PICK_OF[attach],
      move: (p) => setCursor(p),
      click: (c) => void resolveRef.current(c),
    });
  }, [bind, overlay, attach]);
  useEffect(() => () => bind(null), [bind]);

  // ---------------------------------------------------------------------------- keyboard
  useEffect(() => {
    const onKey = (e: KeyboardEvent) => {
      if (e.key === 'Tab' && !isFormControl(e.target)) {
        e.preventDefault();
        setPlane((p) => nextPlane(p, e.shiftKey));
        return;
      }
      if (isFormControl(e.target)) return;
      if (e.key === 'Enter') {
        setState((s) => finishSpline(s));
      } else if (e.key === 'Escape') {
        setState((s) => (s.pending.length > 0 ? cancelDrawing(s) : s.tool !== 'select' ? setTool(s, 'select') : s));
      } else if (e.key === 'Delete' || e.key === 'Backspace') {
        removeSelection();
      }
    };
    window.addEventListener('keydown', onKey);
    return () => window.removeEventListener('keydown', onKey);
    // removeSelection reads the state through its ref.
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, []);

  // ---------------------------------------------------------------------------- editing
  const edit = (f: (s: State) => State) => setState((s) => f(s));
  const editData = (f: (d: Sketch3DData) => Sketch3DData) => setState((s) => ({ ...s, data: f(s.data) }));

  function removeSelection(): void {
    setState((s) => {
      if (s.selection.points.length === 0 && s.selection.geometry.length === 0) return s;
      const pruned = pruneRefs(deleteElements(s.data, s.selection), s.refs);
      return { ...s, data: pruned.data, refs: pruned.refs, pending: [], selection: { points: [], geometry: [] } };
    });
  }

  const placeTyped = () => {
    const p = parseCoordinateInput(coords, plane, offsetValue);
    if (!p) {
      setCoordsError(true);
      return;
    }
    setCoordsError(false);
    setCoords('');
    setState((s) => applyHit(s, { plane: p }));
  };

  const select = (kind: 'points' | 'geometry', index: number, shift: boolean) =>
    setState((s) => {
      const list = s.selection[kind];
      const has = list.includes(index);
      const next = shift ? (has ? list.filter((i) => i !== index) : [...list, index]) : [index];
      return { ...s, selection: shift ? { ...s.selection, [kind]: next } : { points: kind === 'points' ? next : [], geometry: kind === 'geometry' ? next : [] } };
    });

  const available = useMemo(() => proposals(state.data, state.selection), [state.data, state.selection]);
  const dimensionNeeded = available.some((p) => isDimension(p.type));
  const constraintLabel = (type: string, axis?: number) => t(`sketch3d.constraint.${type}` as MessageKey, { axis: axis === undefined ? '' : AXES[axis] ?? '' });

  const addProposal = (p: ConstraintProposal) => {
    const label = constraintLabel(p.type, p.axis);
    editData((d) => addConstraint(d, p, isDimension(p.type) && dimension.trim() !== '' ? dimension.trim() : null, solution, `${label} ${d.constraints.length + 1}`));
    setDimension('');
  };

  const definition = sketchDefinition(state.data, solution);
  const dofText = solution ? t('sketch3d.dof', { dof: solution.dof }) : '';
  const conflict = new Set(solution?.conflicting ?? []);
  const redundant = new Set(solution?.redundant ?? []);

  const geometryLabel = (i: number): string => {
    const g = state.data.geometry[i];
    return `${i + 1}. ${t(`sketch3d.curve.${g.type}` as MessageKey)}`;
  };

  return (
    <section className="s3d-editor" data-testid="sketch3d-editor" data-feature={featureId} data-definition={definition} data-dof={solution?.dof ?? ''}>
      <h2>{t('sketch3d.title', { id: featureId })}</h2>

      <div className="s3d-row" role="toolbar" aria-label={t('sketch3d.tools')}>
        {SKETCH3D_TOOLS.map((tool: Sketch3DTool) => (
          <button
            key={tool}
            type="button"
            data-testid={`sketch3d-tool-${tool}`}
            aria-pressed={state.tool === tool}
            title={t(`sketch3d.toolTip.${tool}` as MessageKey)}
            onClick={() => edit((s) => setTool(s, tool))}
          >
            {t(`sketch3d.tool.${tool}` as MessageKey)}
          </button>
        ))}
        {state.tool === 'spline' && (
          <button type="button" data-testid="sketch3d-finish-spline" disabled={state.pending.length < 3} onClick={() => edit(finishSpline)}>
            {t('sketch3d.finishSpline')}
          </button>
        )}
      </div>

      <div className="s3d-row">
        <span>{t('sketch3d.plane')}</span>
        {DRAW_PLANES.map((p) => (
          <button key={p} type="button" data-testid={`sketch3d-plane-${p}`} aria-pressed={plane === p} onClick={() => setPlane(p)}>
            {t(`sketch3d.plane.${p}` as MessageKey)}
          </button>
        ))}
        <label>
          {t('sketch3d.offset', { axis: offsetAxisName(plane) })}
          <input type="number" step="any" value={offset} data-testid="sketch3d-offset" onChange={(e) => setOffset(e.target.value)} />
        </label>
      </div>
      <p className="pm-hint" data-testid="sketch3d-plane-state" data-plane={plane}>
        {t('sketch3d.tabHint')}
      </p>

      <div className="s3d-row">
        <span>{t('sketch3d.snap')}</span>
        {ATTACH_MODES.map((m) => (
          <button key={m} type="button" data-testid={`sketch3d-snap-${m}`} aria-pressed={attach === m} title={t(`sketch3d.snapTip.${m}` as MessageKey)} onClick={() => setAttach(m)}>
            {t(`sketch3d.snap.${m}` as MessageKey)}
          </button>
        ))}
      </div>

      {!hasBody && attach !== 'free' && (
        <p className="pm-hint" data-testid="sketch3d-no-body">
          {t('sketch3d.noBody')}
        </p>
      )}

      <div className="s3d-row">
        <input
          type="text"
          value={coords}
          aria-label={t('sketch3d.coords')}
          title={t('sketch3d.coordsTip')}
          aria-invalid={coordsError}
          data-testid="sketch3d-coords"
          onChange={(e) => {
            setCoords(e.target.value);
            setCoordsError(false);
          }}
          onKeyDown={(e) => {
            if (e.key === 'Enter') placeTyped();
          }}
        />
        <button type="button" data-testid="sketch3d-coords-add" onClick={placeTyped}>
          {t('sketch3d.coordsPlace')}
        </button>
      </div>
      {coordsError && <p className="s3d-error">{t('sketch3d.coordsBad')}</p>}
      {cursor && (
        <p className="pm-hint" data-testid="sketch3d-cursor">
          {t('sketch3d.cursor', { x: cursor[0].toFixed(2), y: cursor[1].toFixed(2), z: cursor[2].toFixed(2) })}
        </p>
      )}

      <p className={`s3d-status s3d-${definition}`} data-testid="sketch3d-status" data-definition={definition} data-dof={solution?.dof ?? ''}>
        <span data-testid="sketch3d-definition">{t(`sketch3d.definition.${definition}` as MessageKey)}</span>
        <span data-testid="sketch3d-dof">{dofText}</span>
      </p>
      {failure && (
        <p className="s3d-error" data-testid="sketch3d-failure">
          {t('sketch3d.solveFailed', { message: failure })}
        </p>
      )}
      {solution && solution.message && (
        <p className="s3d-error" data-testid="sketch3d-message">
          {solution.message}
        </p>
      )}

      <h2>{t('sketch3d.curves')}</h2>
      <ul className="s3d-list" data-testid="sketch3d-curves">
        {state.data.geometry.map((g, i) => (
          <li key={i} className={state.selection.geometry.includes(i) ? 's3d-selected' : undefined}>
            <button type="button" data-testid={`sketch3d-curve-${i}`} data-state={curveState(state.data, solution, i)} onClick={(e) => select('geometry', i, e.shiftKey)}>
              {geometryLabel(i)}
            </button>
            <label title={t('sketch3d.construction')}>
              <input type="checkbox" checked={!!g.construction} data-testid={`sketch3d-construction-${i}`} onChange={() => editData((d) => toggleConstruction(d, i))} />
              {t('sketch3d.constructionShort')}
            </label>
            {g.type === 'arcCenter' && (
              <label title={t('sketch3d.large')}>
                <input type="checkbox" checked={!!g.large} data-testid={`sketch3d-large-${i}`} onChange={() => editData((d) => toggleLarge(d, i))} />
                {t('sketch3d.largeShort')}
              </label>
            )}
          </li>
        ))}
      </ul>

      <h2>{t('sketch3d.points')}</h2>
      <ul className="s3d-list" data-testid="sketch3d-points">
        {state.data.points.map((p, i) => (
          <li key={i} className={state.selection.points.includes(i) ? 's3d-selected' : undefined}>
            <button type="button" data-testid={`sketch3d-point-${i}`} data-state={pointState(state.data, solution, i)} onClick={(e) => select('points', i, e.shiftKey)}>
              {i + 1}
            </button>
            {(['x', 'y', 'z'] as const).map((axis) => (
              <input
                key={axis}
                type="text"
                className="s3d-coord"
                value={p[axis]}
                aria-label={`${axis.toUpperCase()} ${i + 1}`}
                data-testid={`sketch3d-point-${i}-${axis}`}
                onChange={(e) => editData((d) => setPointCoordinate(d, i, axis, e.target.value))}
              />
            ))}
            {p.attach ? <em title={t('sketch3d.attached')}>{t(`sketch3d.attach.${p.attach}` as MessageKey)}</em> : null}
          </li>
        ))}
      </ul>

      <h2>{t('sketch3d.constraints')}</h2>
      {available.length === 0 ? (
        <p className="pm-hint">{t('sketch3d.noSelection')}</p>
      ) : (
        <div className="s3d-row" data-testid="sketch3d-proposals">
          {dimensionNeeded && (
            <label>
              {t('sketch3d.value')}
              <input
                type="text"
                value={dimension}
                placeholder={(() => {
                  const first = available.find((p) => isDimension(p.type));
                  const m = first ? measuredValue(state.data, solution, first) : null;
                  return m === null ? '' : String(Number(m.toFixed(6)));
                })()}
                data-testid="sketch3d-dimension-value"
                onChange={(e) => setDimension(e.target.value)}
              />
            </label>
          )}
          {available.map((p) => (
            <button key={`${p.type}${p.axis ?? ''}`} type="button" data-testid={`sketch3d-add-${p.type}${p.axis !== undefined ? `-${AXES[p.axis]}` : ''}`} onClick={() => addProposal(p)}>
              {constraintLabel(p.type, p.axis)}
            </button>
          ))}
        </div>
      )}
      <ul className="s3d-list" data-testid="sketch3d-constraint-list">
        {state.data.constraints.map((c, i) => (
          <li key={i} data-testid={`sketch3d-constraint-${i}`} data-conflict={conflict.has(i)} data-redundant={redundant.has(i)} className={conflict.has(i) ? 's3d-conflict' : redundant.has(i) ? 's3d-redundant' : undefined}>
            <span>{c.name || constraintLabel(c.type, c.type === 'parallelAxis' ? c.b : undefined)}</span>
            {isDimension(c.type) && (
              <input
                type="text"
                className="s3d-coord"
                value={c.value}
                aria-label={t('sketch3d.value')}
                data-testid={`sketch3d-constraint-value-${i}`}
                onChange={(e) => editData((d) => setConstraintValue(d, i, e.target.value))}
              />
            )}
            {isDimension(c.type) && (
              <label title={t('sketch3d.drivenTip')}>
                <input type="checkbox" checked={!!c.driven} data-testid={`sketch3d-constraint-driven-${i}`} onChange={(e) => editData((d) => setConstraintDriven(d, i, e.target.checked))} />
                {t('sketch3d.driven')}
              </label>
            )}
            {isDimension(c.type) && solution && solution.constraintValues[i] !== undefined && (
              <span data-testid={`sketch3d-constraint-measured-${i}`}>{Number(solution.constraintValues[i].toFixed(6))}</span>
            )}
            {conflict.has(i) && <strong>{t('sketch3d.conflicting')}</strong>}
            {redundant.has(i) && <em>{t('sketch3d.redundant')}</em>}
            <button type="button" data-testid={`sketch3d-constraint-remove-${i}`} title={t('sketch3d.removeConstraint')} onClick={() => editData((d) => removeConstraint(d, i))}>
              {t('sketch3d.remove')}
            </button>
          </li>
        ))}
      </ul>

      <div className="s3d-row">
        <button type="button" data-testid="sketch3d-delete" disabled={state.selection.points.length + state.selection.geometry.length === 0} onClick={removeSelection}>
          {t('sketch3d.deleteSelected')}
        </button>
        <button type="button" data-testid="sketch3d-ok" disabled={busy} onClick={() => onExit({ data: state.data, refs: state.refs })}>
          {t('sketch3d.ok')}
        </button>
        <button type="button" data-testid="sketch3d-cancel" onClick={onCancel}>
          {t('sketch3d.cancel')}
        </button>
      </div>
    </section>
  );
};

export default Sketch3DEditor;
