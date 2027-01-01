/**
 * Sketch editor with constraints (docs/ui/SKETCH_EDITOR.md). Edits the SketchData of one sketch
 * node of the part document: drawing tools, constraints and dimensions, dragging, editing tools,
 * region selection. Every change is solved by the kernel (PartDocumentHandle.solveSketch); the
 * geometry shown, the degrees of freedom, the definition of each element and the conflicting /
 * redundant constraints are the kernel's answer. Editing tools (trim, extend, offset, mirror,
 * patterns, corner fillet and chamfer) are kernel functions (editSketch). The document itself is
 * changed once, when the user leaves the sketch.
 */

import React, { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import { createPortal } from 'react-dom';
import type { KernelMesh } from '../../../wasm/bendcore_kernel_api.mjs';
import type {
  DxfSketchImport,
  ModelingKernel,
  PartDocumentHandle,
  SketchData,
  SketchSolution,
  SketchEditOutcome,
  SketchEquationReport,
  SketchRepairReport,
  SketchSolvedCurve,
  SketchTool,
} from '../../../wasm/bendcore_modeling_api.mjs';
import type { Remote } from '../../worker/wasmClient';
import { LatestRunner } from '../../worker/latestRunner';
import SketchCanvas from './SketchCanvas';
import ConstraintProposals from './ConstraintProposals';
import { CHECK_FEATURES, checkSketchForFeature } from './sketchCheck';
import { EquationPanel, reportText as equationReportText } from './SketchEquationPanel';
import { buildEquationTool } from './sketchEquation';
import type { EquationInput } from './sketchEquation';
import { ModifyPanel, RepairPanel } from './SketchWholePanels';
import { applyTools, buildModifyTools, buildRepairTool, modifyInputOf } from './sketchWhole';
import type { ModifyFields, RepairInput } from './sketchWhole';
import type { CheckFeature, CheckIssue } from './sketchCheck';
import DxfImportPanel from './DxfImportPanel';
import type { SketchCanvasHandle, SketchPointerEvent } from './SketchCanvas';
import { dimensionGraphic, formatValue, offsetFor, twoPointDimension } from './dimensionLayout';
import type { DimensionGraphic } from './dimensionLayout';
import { DRAW_TOOLS, DrawError, DrawTool, KernelDrawTool, PICK_COUNT, PICK_HINTS, ShapeTool, VARIABLE_PICKS, drawShape, polygonSpec } from './drawTools';
import { pickBodyElement } from './projectPick';
import { chainFrom, circularStep, ensureAxisLine, ensureOrigin, gridOffsets, orderChain } from './sketchEditCommands';
import type { SketchEditCommand } from './sketchEditCommands';
import { buildSplitTool, marqueeSelection, pointsInRect, splitPickCount } from './sketchEditCommands';
import { buildTransformTool, defaultKeepRelations, isTransformCommand, transformableEntities, vectorBetween, type SketchTransformCommand } from './sketchTransform';
import { constraintCaption, definitionCaption, describeConstraint } from './sketchLabels';
import { useI18n } from '../../app/i18n';
import { kernelMessageLine, localizeKernelError } from '../../app/kernelMessages';
import type { MessageKey } from '../../app/i18n';
import {
  ConstraintProposal,
  DIMENSION_TYPES,
  SketchRef,
  addConstraint,
  applicableConstraints,
  cloneSketch,
  constraintState,
  constraintsOfSelection,
  cornerLines,
  definitionState,
  emptySketch,
  entityRef,
  groupOf,
  hasValue,
  highlights,
  isDimension,
  isGroupId,
  masterOf,
  nearestQuadrant,
  pointRef,
  refKey,
  removeItems,
  solvedCurve,
  toggleConstruction,
} from './sketchModel';
import { findSnap, nearestEntity, nearestPoint } from './snap';
import type { Snap } from './snap';
import Ribbon from '../../app/Ribbon';
import { ContextMenu } from '../../ContextMenu';
import type { ContextMenuAction } from '../../ContextMenu';
import { Icon } from '../../icons';
import { sketchRibbon } from './sketchRibbon';
import type { SketchRibbonTool } from './sketchRibbon';
import './SketchEditor.css';

export type EditorTool =
  | 'select'
  | DrawTool
  | 'dimension'
  | 'trim'
  | 'extend'
  | 'split'
  | 'fillet'
  | 'chamfer'
  | 'regions'
  | 'project'
  | 'derive-silhouette'
  | 'derive-section'
  | 'derive-offset'
  | 'insert-block';

const DERIVE_MODES = { 'derive-silhouette': 'silhouette', 'derive-section': 'section', 'derive-offset': 'offset' } as const;

const isDrawTool = (t: EditorTool): t is DrawTool => (DRAW_TOOLS as string[]).includes(t);
/** Slot tools: the parameter block holds the typed width. */
const SLOT_TOOLS: EditorTool[] = ['slot', 'slot-ends', 'slot-arc-3', 'slot-arc'];
const isKernelDrawTool = (t: EditorTool): t is KernelDrawTool => t === 'polygon';
/** Tools that add constraints or dimensions to the same data (numbers of the old ones do not change). */
const isAutomatic = (spec: SketchTool): boolean => spec.name === 'auto-constrain' || spec.name === 'auto-dimension' || spec.name === 'merge-points' || spec.name === 'equation-curve';

/** Captions sketch.tool.<tool> and hints sketch.hint.<tool> of the tools other than drawing. */

/**
 * Dimension text offsets by "<document handle>:<sketch id>": the part file has no place for
 * them, so they live as long as the page.
 */
const TEXT_OFFSETS = new Map<string, Record<number, { x: number; y: number }>>();

/** Pixel radius of snapping and picking. */
const PICK_PIXELS = 8;

export interface SketchEditorState {
  featureId: string;
  tool: EditorTool;
  definition: string;
  dof: number;
  converged: boolean;
  conflicting: number[];
  redundant: number[];
  constraints: { type: string; a: number; b: number; c: number; value: string; driven: boolean; measured: number; state: string }[];
  points: { x: number; y: number; fixed: boolean; defined: boolean }[];
  /** projection: index in the node's 'projected' references, -1 for a drawn curve */
  curves: { entity: number; type: string; construction: boolean; defined: boolean; projection: number; midpoint: [number, number] | null }[];
  regions: { index: number; area: number; selected: boolean }[] | null;
  profileIssues: string[];
  selection: string[];
  message: string | null;
  pendingDimension: boolean;
}

export interface SketchEditorTestApi {
  getState(): SketchEditorState;
  sketchToClient(x: number, y: number): { x: number; y: number };
}

declare global {
  interface Window {
    bendcoreSketchEditor?: SketchEditorTestApi;
  }
}

export interface SketchEditorProps {
  /** Part document in the WASM worker: solves and edits are asynchronous. */
  doc: Remote<PartDocumentHandle>;
  /** Modeling module of the document (DXF import, ModelingKernel.dxfSketch). */
  kernel: Remote<ModelingKernel>;
  featureId: string;
  /** Body the sketch is drawn on (shown behind the sketch). */
  body: KernelMesh | null;
  /** Leave the sketch keeping the data. */
  onExit: (data: SketchData) => void;
  /** Leave the sketch dropping the changes. */
  onCancel: () => void;
  /** Element the sketch ribbon is rendered into (in place of the part ribbon); inline when null. */
  ribbonHost?: HTMLElement | null;
  /**
   * A sketch restored after a restart or a reload: the editor starts from these data and its own
   * undo steps instead of the node's saved sketch (docs/ui/APP_SHELL.md, «Незавершённая панель
   * и эскиз»).
   */
  restore?: { data: SketchData; history: SketchData[] } | null;
  /** Called with the sketch data and the editor's undo steps after each change (draft of the unfinished sketch). */
  onDraft?: (draft: { data: SketchData; history: SketchData[] }) => void;
  /**
   * Layout of a mechanism (the layout sketch of an assembly, docs/assembly/SKELETON.md): block instances are rigid
   * bodies whose turns the sketch solver of the part does not follow (step 0 of F3: it reports the joints that need a
   * turn as conflicting), the kinematics is solved by the assembly. The editor then does not mark constraints as
   * conflicting or redundant and says where the mechanism is checked.
   */
  layoutMode?: boolean;
}

interface PendingDimension {
  /** data with the dimension as the last constraint (reference while pending) */
  data: SketchData;
  k: number;
  text: string;
  /** existing dimension being edited (then data is the current data) */
  existing: boolean;
  /** place of the text chosen by the click */
  at: { x: number; y: number } | null;
}


const SketchEditor: React.FC<SketchEditorProps> = ({ doc, kernel, featureId, body, onExit, onCancel, ribbonHost = null, restore = null, onDraft, layoutMode = false }) => {
  const { t } = useI18n();
  /** Kernel errors in the interface language (docs/ui/APP_SHELL.md, "Сообщения ядра"). */
  const errorText = (e: unknown): string => kernelMessageLine(localizeKernelError(t, e));
  const [data, setData] = useState<SketchData>(emptySketch);
  const [solution, setSolution] = useState<SketchSolution | null>(null);
  const [history, setHistory] = useState<SketchData[]>([]);
  const [tool, setToolState] = useState<EditorTool>('select');
  const [picks, setPicksState] = useState<Snap[]>([]);
  // Picks are read by handlers that run after pending commits (enqueue): the ref is current.
  const picksRef = useRef<Snap[]>([]);
  const setPicks = (next: Snap[]) => {
    picksRef.current = next;
    setPicksState(next);
  };
  const [hover, setHover] = useState<Snap | null>(null);
  // Split tool: the first point of a closed curve (a circle or an ellipse is cut at two points) and the dimension option.
  const [splitFirst, setSplitFirst] = useState<{ entity: number; at: [number, number] } | null>(null);
  const [splitDimension, setSplitDimension] = useState(false);
  // Selection rectangle (mode Select): the corner where the drag started and the current rectangle.
  const marqueeStart = useRef<{ x: number; y: number } | null>(null);
  const [marquee, setMarquee] = useState<{ x0: number; y0: number; x1: number; y1: number } | null>(null);
  const [preview, setPreview] = useState<SketchSolvedCurve[]>([]);
  const [selection, setSelection] = useState<SketchRef[]>([]);
  const [selectedConstraints, setSelectedConstraints] = useState<number[]>([]);
  const [dimPicks, setDimPicksState] = useState<SketchRef[]>([]);
  // The picks of the dimension tool are read by the pointer handler: a second click that arrives
  // before React re-renders must see the first pick, so the handler reads this ref, which every
  // change updates at once (the state drives the highlight).
  const dimPicksRef = useRef<SketchRef[]>([]);
  const setDimPicks = useCallback((next: SketchRef[]) => {
    dimPicksRef.current = next;
    setDimPicksState(next);
  }, []);
  const [pending, setPending] = useState<PendingDimension | null>(null);
  // Text offsets of the dimensions, kept for the page session per document and sketch.
  const offsetKey = `${doc.remoteId}:${featureId}`;
  const [offsets, setOffsetsState] = useState<Record<number, { x: number; y: number }>>(() => TEXT_OFFSETS.get(offsetKey) ?? {});
  const setOffsets = (next: Record<number, { x: number; y: number }> | ((o: Record<number, { x: number; y: number }>) => Record<number, { x: number; y: number }>)) =>
    setOffsetsState((o) => {
      const value = typeof next === 'function' ? next(o) : next;
      TEXT_OFFSETS.set(offsetKey, value);
      return value;
    });
  const [message, setMessage] = useState<string | null>(null);
  const [dxfOpen, setDxfOpen] = useState(false);
  const [dxfInserted, setDxfInserted] = useState<{ curves: number; open: number } | null>(null);
  const [construction, setConstruction] = useState(false);
  const [gridSnap, setGridSnap] = useState(false);
  const [reference, setReference] = useState(false);
  const [offsetBoth, setOffsetBoth] = useState(false);
  const [offsetCorners, setOffsetCorners] = useState<'extend' | 'round'>('extend');
  // Ribbon editing commands (sketchEditCommands.ts): the open command and its options.
  const [editCommand, setEditCommand] = useState<SketchEditCommand | SketchTransformCommand | null>(null);
  // Transformation commands (sketchTransform.ts): where the vector / centre comes from, copies, relations.
  const [xfVector, setXfVector] = useState<'values' | 'points'>('values');
  const [xfCenter, setXfCenter] = useState<'origin' | 'point' | 'values'>('origin');
  const [xfCopy, setXfCopy] = useState(false);
  const [xfKeep, setXfKeep] = useState(true);
  const [wholeChain, setWholeChain] = useState(true);
  const [cmdConstrain, setCmdConstrain] = useState(true);
  const [mirrorAxis, setMirrorAxis] = useState<'line' | 'x' | 'y'>('line');
  const [secondDirection, setSecondDirection] = useState(false);
  const [circularCenter, setCircularCenter] = useState<'point' | 'origin'>('point');
  const [angleMode, setAngleMode] = useState<'step' | 'equal'>('step');
  // Dynamic mirror (ribbon toggle): every shape drawn is mirrored about this line entity (null: off).
  const [dynamicAxis, setDynamicAxis] = useState<number | null>(null);
  // Relations panel of the ribbon group "Взаимосвязи": proposals for the selection or its relations (checked ones to delete).
  const [relationPanel, setRelationPanel] = useState<'add' | 'list' | null>(null);
  const [checkedRelations, setCheckedRelations] = useState<number[]>([]);
  // Ribbon "Проверка эскиза": the panel, the operation to check for, the axis (revolve) and the issues found (null: not computed).
  const [checkOpen, setCheckOpen] = useState(false);
  const [checkFeature, setCheckFeature] = useState<CheckFeature>('extrude');
  // undefined: the default axis (the last construction line); null: none chosen.
  const [checkAxis, setCheckAxis] = useState<number | null | undefined>(undefined);
  const [checkIssues, setCheckIssues] = useState<CheckIssue[] | null>(null);
  // Ribbon group "Эскиз целиком": the open panel (repair, modify) and the report of the last repair.
  // The command "Кривая по уравнению" (group "Рисование") opens its panel in the same slot ('equation').
  const [wholePanel, setWholePanel] = useState<'repair' | 'modify' | 'equation' | null>(null);
  const [repairReport, setRepairReport] = useState<SketchRepairReport | null>(null);
  const [equationReport, setEquationReport] = useState<SketchEquationReport | null>(null);
  const [params, setParams] = useState({
    filletRadius: '5',
    xfDx: '10',
    xfDy: '0',
    xfAngle: '90',
    xfFactor: '2',
    xfCount: '1',
    xfCx: '0',
    xfCy: '0',
    chamfer1: '5',
    chamfer2: '5',
    offset: '5',
    stepX: '20',
    stepY: '0',
    count: '3',
    angle: '90',
    angleTotal: '360',
    step2X: '0',
    step2Y: '15',
    count2: '2',
    sides: '6',
    slotWidth: '',
    rho: '0.4',
    deriveDistance: '5',
    blockAngle: '0',
    blockScale: '1',
    textString: 'Text',
    textHeight: '5',
    textSlant: '0',
    textSpacing: '1',
    textAngle: '0',
  });
  const [textAlign, setTextAlign] = useState<{ h: 'left' | 'center' | 'right'; v: 'bottom' | 'middle' | 'top' }>({ h: 'left', v: 'bottom' });
  const [polygonKind, setPolygonKind] = useState<'inscribed' | 'circumscribed'>('inscribed');
  const [blockIndex, setBlockIndex] = useState(0);
  const [menu, setMenu] = useState<{ x: number; y: number } | null>(null);
  const [unitsPerPixel, setUnitsPerPixel] = useState(0.2);

  const canvasRef = useRef<SketchCanvasHandle>(null);
  const dataRef = useRef(data);
  dataRef.current = data;
  const solutionRef = useRef(solution);
  solutionRef.current = solution;
  const dragRef = useRef<{ point: number; active: boolean; last: SketchSolution | null } | null>(null);
  /** Pointer-move solves (drag, preview): the newest position wins (LatestRunner). */
  const moveRunner = useRef(new LatestRunner()).current;
  /** Serialises commits so that each one solves the data the previous one produced. */
  const commitQueue = useRef<Promise<unknown>>(Promise.resolve());

  /** Solves `next` and makes it the current data (free points move to the solution). */
  const commit = useCallback(
    (next: SketchData, record = true): Promise<SketchSolution | null> => {
      const task = commitQueue.current.then(() => solveAndCommit(next, record));
      commitQueue.current = task.catch(() => null);
      return task;
    },
    // solveAndCommit reads refs only.
    // eslint-disable-next-line react-hooks/exhaustive-deps
    [doc, featureId],
  );

  /** Runs `job` after every pending commit; jobs read dataRef and commit with solveAndCommit. */
  const enqueue = <T,>(job: () => Promise<T>): Promise<T> => {
    const task = commitQueue.current.then(job);
    commitQueue.current = task.catch(() => null);
    return task;
  };

  const solveAndCommit = async (next: SketchData, record: boolean): Promise<SketchSolution | null> => {
    {
      try {
        const sol = await doc.solveSketch(featureId, next);
        // The updater runs at the next render, after dataRef moves on: capture the data now.
        const previous = dataRef.current;
        if (record) setHistory((h) => [...h, previous]);
        dataRef.current = sol.sketch;
        solutionRef.current = sol;
        setData(sol.sketch);
        setSolution(sol);
        setMessage(sol.textError ? t('sketch.text.error', { message: sol.textError }) : null);
        return sol;
      } catch (e) {
        setMessage(errorText(e));
        return null;
      }
    }
  };

  // Enter: the sketch data of the node.
  const enteredRef = useRef(false);
  const restoreRef = useRef(restore);
  useEffect(() => {
    let cancelled = false;
    enteredRef.current = false;
    doc.feature(featureId).then(
      (f) => {
        if (cancelled) return;
        const restored = restoreRef.current;
        restoreRef.current = null;
        const initial = restored ? restored.data : (f.sketch ?? emptySketch());
        dataRef.current = initial;
        enteredRef.current = true;
        setData(initial);
        setHistory(restored ? restored.history : []);
        void commit(initial, false);
      },
      (e: unknown) => !cancelled && setMessage(errorText(e)),
    );
    return () => {
      cancelled = true;
    };
  }, [doc, featureId, commit]);

  // The unfinished sketch is reported as a draft after every change.
  const onDraftRef = useRef(onDraft);
  onDraftRef.current = onDraft;
  useEffect(() => {
    if (enteredRef.current) onDraftRef.current?.({ data, history });
  }, [data, history]);

  const setTool = (next: EditorTool) => {
    setToolState(next);
    setSplitFirst(null);
    setEditCommand(null);
    setPicks([]);
    setPreview([]);
    setDimPicks([]);
    setPending(null);
    setMessage(null);
  };

  const marks = useMemo(
    () => highlights(data, layoutMode && solution ? { ...solution, conflicting: [], redundant: [], partiallyRedundant: [] } : solution),
    [data, solution, layoutMode],
  );

  // ------------------------------------------------------------------ edits

  const undoStep = () => {
    if (history.length === 0) return;
    const prev = history[history.length - 1];
    setHistory(history.slice(0, -1));
    setSelection([]);
    setSelectedConstraints([]);
    setOffsets({});
    void commit(prev, false);
  };

  const deleteSelection = () => {
    if (selection.length === 0 && selectedConstraints.length === 0) return;
    const { data: next, constraintMap } = removeItems(data, selection, selectedConstraints);
    void commit(next).then((sol) => {
      if (!sol) return;
      const moved: Record<number, { x: number; y: number }> = {};
      for (const [k, o] of Object.entries(offsets)) {
        const nk = constraintMap[Number(k)];
        if (nk > 0) moved[nk] = o;
      }
      setOffsets(moved);
      setSelection([]);
      setSelectedConstraints([]);
    });
  };

  /**
   * DXF import (DxfImportPanel): the kernel appended the file's curves to the data; solve it as
   * one step of the sketch history and select the open ends, so that gaps in the contour show.
   */
  const insertDxf = (r: DxfSketchImport) =>
    enqueue(async () => {
      setOffsets({});
      setSelectedConstraints([]);
      if ((await solveAndCommit(r.sketch, true)) === null) return;
      setSelection(Array.from(r.openEnds).map(pointRef));
      setDxfInserted({ curves: r.entities.length, open: r.openEnds.length });
      setDxfOpen(false);
      canvasRef.current?.fit();
    });

  /** Runs a kernel editing tool on the current data. */
  const runTool = (
    spec: SketchTool,
    after?: (out: SketchEditOutcome, sol: SketchSolution, before: SketchData) => string | null,
    base?: SketchData,
  ): Promise<boolean> =>
    enqueue(async () => {
      try {
        const before = base ?? dataRef.current;
        const out = await doc.editSketch(featureId, before, spec);
        // Constraint numbers may change (removed constraints): text offsets are dropped.
        if (!isAutomatic(spec)) setOffsets({});
        setSelection([]);
        setSelectedConstraints([]);
        const sol = await solveAndCommit(out.sketch, true);
        if (!sol) return false;
        const note = after?.(out, sol, before);
        if (note) setMessage(note);
        return true;
      } catch (e) {
        setMessage(errorText(e));
        return false;
      }
    });

  /** Projects a model edge or face under the click (doc.projectToSketch). */
  const runProject = (x: number, y: number, tolerance: number): Promise<boolean> =>
    enqueue(async () => {
      const placement = solutionRef.current?.placement;
      const pick = body && placement ? pickBodyElement(body, placement, x, y, tolerance) : null;
      if (!pick) {
        setMessage(t('sketch.projectNothing'));
        return false;
      }
      try {
        const out = await doc.projectToSketch(featureId, dataRef.current, [pick], { construction });
        if (out.created.length === 0) {
          setMessage(t('sketch.projectPoint'));
          return false;
        }
        setSelection(out.created.map(entityRef));
        if ((await solveAndCommit(out.sketch, true)) === null) return false;
        setMessage(t('sketch.projected', { n: out.created.length }));
        return true;
      } catch (e) {
        setMessage(errorText(e));
        return false;
      }
    });

  /** Adds curves derived from the face of the body under the click (doc.deriveSketch). */
  const runDerive = (mode: 'silhouette' | 'section' | 'offset', x: number, y: number): Promise<boolean> =>
    enqueue(async () => {
      const placement = solutionRef.current?.placement;
      // Tolerance below zero: faces only, edges are not picked.
      const pick = body && placement ? pickBodyElement(body, placement, x, y, -1) : null;
      if (!pick || pick.kind !== 'face') {
        setMessage(t('sketch.deriveNothing'));
        return false;
      }
      try {
        const out = await doc.deriveSketch(featureId, dataRef.current, {
          mode,
          faces: [pick.index],
          distance: mode === 'offset' ? params.deriveDistance.trim() : undefined,
          construction,
        });
        const sol = await solveAndCommit(out.sketch, true);
        if (!sol) return false;
        const group = out.created[0];
        const n = sol.curves.filter((c) => isGroupId(c.entity) && groupOf(c.entity) === group).length;
        setSelection(sol.curves.filter((c) => isGroupId(c.entity) && groupOf(c.entity) === group).map((c) => entityRef(c.entity)));
        setMessage(t('sketch.derived', { n }));
        return true;
      } catch (e) {
        setMessage(errorText(e));
        return false;
      }
    });

  /** Automatic constraints or dimensions (kernel tools auto-constrain / auto-dimension). */
  const runAuto = (name: 'auto-constrain' | 'auto-dimension') =>
    runTool({ name }, (out, sol, before) => {
      const added = out.sketch.constraints.length - before.constraints.length;
      const key = name === 'auto-constrain' ? 'sketch.autoConstrained' : 'sketch.autoDimensioned';
      const none = name === 'auto-constrain' ? 'sketch.autoConstrainedNone' : 'sketch.autoDimensionedNone';
      return added > 0 ? t(key, { n: added, dof: out.dof ?? sol.dof }) : t(none);
    });

  /** Curves of the data (not of a group) among the selection, as entity ids. */
  const ownCurves = (refs: SketchRef[]): number[] =>
    refs.filter((r): r is { kind: 'entity'; id: number } => r.kind === 'entity' && !isGroupId(r.id)).map((r) => r.id);

  const makeBlock = () => {
    const entities = ownCurves(selection);
    if (entities.length === 0) {
      setMessage(t('sketch.needCurves'));
      return;
    }
    const name = `${t('sketch.blockChoice')} ${(dataRef.current.blocks?.length ?? 0) + 1}`;
    void runTool({ name: 'make-block', entities, blockName: name }, (out) => t('sketch.blockMade', { name, dropped: out.droppedConstraints ?? 0 }));
  };

  const explodeBlock = () => {
    const instance = selection.find((r): r is { kind: 'entity'; id: number } => r.kind === 'entity' && isGroupId(r.id));
    const own = selection.find((r): r is { kind: 'entity'; id: number } => r.kind === 'entity' && !isGroupId(r.id) && dataRef.current.geometry[r.id - 1]?.type === 'block-instance');
    const entity = instance ? groupOf(instance.id) : own?.id;
    if (entity === undefined) {
      setMessage(t('sketch.needBlockCurve'));
      return;
    }
    void runTool({ name: 'explode-block', entity }, () => t('sketch.blockExploded'));
  };

  const insertBlock = (x: number, y: number) => {
    if ((dataRef.current.blocks?.length ?? 0) === 0) {
      setMessage(t('sketch.noBlocks'));
      return;
    }
    const [angle, scale] = [numberParam('blockAngle', 'sketch.what.blockAngle'), numberParam('blockScale', 'sketch.what.blockScale')];
    if (angle === null || scale === null) return;
    void runTool({ name: 'insert-block', block: Math.min(blockIndex, (dataRef.current.blocks?.length ?? 1) - 1), at: [x, y], angle, scale }, () => t('sketch.blockInserted'));
  };

  const numberParam = (key: keyof typeof params, what: MessageKey): number | null => {
    const v = Number(params[key]);
    if (!Number.isFinite(v)) {
      setMessage(t('sketch.needNumber', { what: t(what) }));
      return null;
    }
    return v;
  };

  /** Adds a dimension as a reference one, lets the kernel measure it and asks for the value. */
  const startDimension = (p: ConstraintProposal, at: { x: number; y: number } | null) =>
    enqueue(() => startDimensionNow(p, at));

  const startDimensionNow = async (p: ConstraintProposal, at: { x: number; y: number } | null) => {
    const next = cloneSketch(dataRef.current);
    const k = addConstraint(next, p.type, p.a, p.b, p.c, '0', true);
    try {
      const sol = await doc.solveSketch(featureId, next, { lite: true });
      setPending({ data: next, k, text: formatValue(sol.constraintValues[k - 1]), existing: false, at });
      setMessage(null);
    } catch (e) {
      setMessage(errorText(e));
    }
  };

  const confirmDimension = async () => {
    if (!pending) return;
    const next = cloneSketch(pending.data);
    const c = next.constraints[pending.k - 1];
    const makeReference = pending.existing ? Boolean(c.driven) : reference;
    if (!makeReference) {
      if (!pending.text.trim()) {
        setMessage(t('sketch.enterValue'));
        return;
      }
      c.value = pending.text.trim();
      delete c.driven;
    }
    const sol = await commit(next);
    if (!sol) return;
    if (pending.at && !pending.existing) {
      const g = dimensionGraphic(sol.sketch, sol, pending.k, 24 * unitsPerPixel);
      if (g) setOffsets((o) => ({ ...o, [pending.k]: offsetFor(g, pending.at!) }));
    }
    setPending(null);
    setDimPicks([]);
  };

  const applyConstraint = (p0: ConstraintProposal) => {
    let p = p0;
    if (p.type === 'quadrant-distance' && solution) {
      // The quadrant of the circle the point is nearest to.
      const centre = solvedCurve(solution, p.b)?.center;
      const at = solution.points[p.a];
      if (centre && at) p = { ...p, c: nearestQuadrant({ x: centre[0], y: centre[1] }, at) };
    }
    if (DIMENSION_TYPES.has(p.type)) {
      void startDimension(p, null);
      return;
    }
    const next = cloneSketch(dataRef.current);
    let value = '0';
    if (p.type === 'rotation' && solution) {
      // Angle from (a - c) to (b - c), the current rotation of a onto b.
      const [a, b, c] = [solution.points[p.a], solution.points[p.b], solution.points[p.c]];
      const deg = ((Math.atan2(b.y - c.y, b.x - c.x) - Math.atan2(a.y - c.y, a.x - c.x)) * 180) / Math.PI;
      value = formatValue(deg);
    }
    addConstraint(next, p.type, p.a, p.b, p.c, value);
    void commit(next).then((sol) => sol && setSelection([]));
  };

  /** Deletes constraints by number; the text offsets of the dimensions that remain follow their new numbers. */
  const removeConstraintNumbers = (numbers: number[]) =>
    enqueue(async () => {
      const { data: next, constraintMap } = removeItems(dataRef.current, [], numbers);
      const sol = await solveAndCommit(next, true);
      if (!sol) return;
      const moved: Record<number, { x: number; y: number }> = {};
      for (const [key, o] of Object.entries(offsets)) if (constraintMap[Number(key)] > 0) moved[constraintMap[Number(key)]] = o;
      setOffsets(moved);
      setSelectedConstraints([]);
      setCheckedRelations([]);
    });

  /** Ribbon "Слияние точек": the second selected point moves onto the first, a coincident relation joins them. */
  const mergeSelectedPoints = () => {
    const pts = selection.filter((r): r is { kind: 'point'; index: number } => r.kind === 'point').map((r) => r.index);
    if (pts.length !== 2 || selection.length !== 2) {
      setMessage(t('sketch.relation.needSelection'));
      return;
    }
    void runTool({ name: 'merge-points', points: [pts[0], pts[1]] }, (out) => t('sketch.relation.merged', { k: out.constraints[0] ?? 0 }));
  };

  /** Panel "Исправление эскиза": the kernel tool repair-sketch, the counters go to the message and the panel. */
  const runRepair = (input: RepairInput) => {
    const built = buildRepairTool(input);
    if ('error' in built) {
      setMessage(t(built.error as MessageKey));
      return;
    }
    void runTool(built.tool, (out) => {
      const rep = out.repair ?? null;
      setRepairReport(rep);
      if (!rep) return null;
      return t(rep.degenerate + rep.merged + rep.closed === 0 ? 'sketch.repair.clean' : 'sketch.repair.done', {
        d: rep.degenerate,
        m: rep.merged,
        c: rep.closed,
        tol: formatValue(rep.tolerance),
        r: rep.remaining.length,
      });
    });
  };

  /** Panel "Изменить эскиз": scale, rotate and move every curve, the kernel tools one after another, one step of the history. */
  const applyModify = (fields: ModifyFields) => {
    const only = selection.length === 1 && selPoints.length === 1 ? solutionRef.current?.points[selPoints[0]] : undefined;
    const input = modifyInputOf(fields, only ? { x: only.x, y: only.y } : null);
    if ('error' in input) {
      setMessage(input.field ? t('sketch.needNumber', { what: t(`sketch.modify.${input.field}` as MessageKey) }) : t(input.error as MessageKey));
      return;
    }
    const cur = dataRef.current;
    const built = buildModifyTools(cur, input);
    if ('error' in built) {
      setMessage(t(built.error as MessageKey, built.values));
      return;
    }
    void enqueue(async () => {
      try {
        const result = await applyTools((sketch, tool) => doc.editSketch(featureId, sketch, tool), cur, built.tools);
        setOffsets({});
        setSelection([]);
        setSelectedConstraints([]);
        const sol = await solveAndCommit(result.sketch, true);
        if (!sol) return false;
        setMessage(t('sketch.modify.done', { n: built.entities.length, k: result.dropped }));
        canvasRef.current?.fit();
        return true;
      } catch (e) {
        setMessage(errorText(e));
        return false;
      }
    });
  };

  /** Panel "Кривая по уравнению": the kernel tool equation-curve writes the points and the spline; the report goes to the message and the panel. */
  const runEquation = (input: EquationInput) => {
    const built = buildEquationTool(input);
    if ('error' in built) {
      setMessage(t(built.error as MessageKey, built.values));
      return;
    }
    void runTool(built.tool, (out) => {
      const rep = out.equation ?? null;
      setEquationReport(rep);
      return rep ? equationReportText(t, rep) : null;
    });
  };

  /** Straight lines of the sketch (the candidates of the revolve axis, construction ones first). */
  const axisCandidates = (solution?.curves ?? [])
    .filter((c) => c.type === 'line' && !isGroupId(c.entity))
    .sort((a, b) => Number(b.construction) - Number(a.construction) || a.entity - b.entity)
    .map((c) => c.entity);
  const defaultAxis = (solution?.curves ?? []).filter((c) => c.type === 'line' && c.construction && !isGroupId(c.entity)).map((c) => c.entity).pop();
  const axisEntity = checkAxis === undefined ? defaultAxis : checkAxis !== null && axisCandidates.includes(checkAxis) ? checkAxis : undefined;

  // The check runs on every change of the data while the panel is open (a solve with the path diagnostics).
  useEffect(() => {
    if (!checkOpen) return undefined;
    let cancelled = false;
    doc
      .solveSketch(featureId, dataRef.current, { paths: true })
      .then((sol) => {
        if (!cancelled) setCheckIssues(checkSketchForFeature(sol, checkFeature, { axisEntity }));
      })
      .catch((e) => {
        if (cancelled) return;
        setCheckIssues(null);
        setMessage(errorText(e));
      });
    return () => {
      cancelled = true;
    };
    // dataRef follows data; errorText and doc are stable.
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [checkOpen, checkFeature, axisEntity, data]);

  /** "Показать" of a check issue: selects its curves. */
  const showIssue = (issue: CheckIssue) => {
    setTool('select');
    setSelection(issue.entities.filter((e) => !isGroupId(e)).map(entityRef));
    if (issue.location) setMessage(t('sketch.check.at', { at: `(${formatValue(issue.location[0])}; ${formatValue(issue.location[1])})` }));
  };

  const toggleDriven = (k: number) => {
    const next = cloneSketch(dataRef.current);
    const c = next.constraints[k - 1];
    if (c.driven) {
      delete c.driven;
      // A reference dimension becomes driving at its measured value.
      c.value = formatValue(solutionRef.current?.constraintValues[k - 1] ?? Number(c.value));
    } else {
      c.driven = true;
    }
    void commit(next);
  };

  const toggleRegion = (x: number, y: number) => {
    const regions = solutionRef.current?.profile?.regions ?? [];
    // Innermost region whose kernel triangulation contains the point.
    let hit: (typeof regions)[number] | null = null;
    for (const r of regions) {
      for (let t = 0; t + 2 < r.indices.length; t += 3) {
        const [a, b, c] = [0, 1, 2].map((i) => ({ x: r.positions[r.indices[t + i] * 3], y: r.positions[r.indices[t + i] * 3 + 1] }));
        const s1 = (b.x - a.x) * (y - a.y) - (b.y - a.y) * (x - a.x);
        const s2 = (c.x - b.x) * (y - b.y) - (c.y - b.y) * (x - b.x);
        const s3 = (a.x - c.x) * (y - c.y) - (a.y - c.y) * (x - c.x);
        if ((s1 >= 0 && s2 >= 0 && s3 >= 0) || (s1 <= 0 && s2 <= 0 && s3 <= 0)) {
          if (!hit || r.depth > hit.depth) hit = r;
          break;
        }
      }
    }
    if (!hit) return;
    const chosen = regions.filter((r) => (r === hit ? !r.selected : r.selected));
    if (chosen.some((r) => r.selector === null)) {
      setMessage(t('sketch.regionNoOwnCurve'));
      return;
    }
    if (chosen.length === 0) {
      setMessage(t('sketch.regionKeepOne'));
      return;
    }
    void commit({ ...cloneSketch(dataRef.current), regions: chosen.map((r) => r.selector as number) });
  };

  // ------------------------------------------------------------------ pointer

  const hitAt = (e: SketchPointerEvent): SketchRef | null => {
    const sol = solutionRef.current;
    if (!sol) return null;
    const tol = PICK_PIXELS * e.unitsPerPixel;
    const p = nearestPoint(sol, e.x, e.y, tol);
    if (p) return pointRef(p.point);
    const c = nearestEntity(sol, e.x, e.y, tol);
    return c ? entityRef(c.entity) : null;
  };

  const snapAt = (e: SketchPointerEvent): Snap =>
    findSnap(e, dataRef.current, solutionRef.current, {
      tolerance: PICK_PIXELS * e.unitsPerPixel,
      reference: picksRef.current.length > 0 ? picksRef.current[picksRef.current.length - 1] : null,
      grid: gridSnap ? 1 : 0,
    });

  const positions = () => (solutionRef.current?.points ?? []).map((p) => ({ x: p.x, y: p.y }));

  /** Fields of the text tool (expressions are checked by the kernel when the sketch is solved). */
  const textOptions = () => ({
    text: params.textString,
    height: params.textHeight.trim(),
    slant: params.textSlant.trim(),
    spacing: params.textSpacing.trim(),
    angle: params.textAngle.trim(),
    alignH: textAlign.h,
    alignV: textAlign.v,
  });

  /** Typed width of a slot: undefined (empty field) takes the width from the last pick; null: not a positive number. */
  const typedSlotWidth = (): number | undefined | null => {
    const raw = params.slotWidth.trim();
    if (raw === '') return undefined;
    const v = Number(raw);
    if (!Number.isFinite(v) || v <= 0) {
      setMessage(t('sketch.needNumber', { what: t('sketch.what.slotWidth') }));
      return null;
    }
    return v;
  };

  /** Mirrors the shape just drawn (entities `created`) about the dynamic axis, in the same history step. */
  const mirrorDrawn = async (created: number[], axis: number): Promise<void> => {
    const cur = dataRef.current;
    if (cur.geometry[axis - 1]?.type !== 'line') {
      setDynamicAxis(null);
      setMessage(t('sketch.dynamicMirror.lost'));
      return;
    }
    const entities = created.filter((id) => id !== axis && cur.geometry[id - 1] && !['text', 'block-instance'].includes(cur.geometry[id - 1].type));
    if (entities.length === 0) return;
    try {
      const out = await doc.editSketch(featureId, cur, { name: 'mirror', entities, axis, constrain: true });
      await solveAndCommit(out.sketch, false);
    } catch (e) {
      setMessage(errorText(e));
    }
  };

  const finishShape = (all: Snap[]) => {
    if (!isDrawTool(tool)) return;
    const axis = dynamicAxis;
    const drawTool = tool;
    moveRunner.clear();
    setPreview([]);
    if (isKernelDrawTool(drawTool)) {
      try {
        const sides = numberParam('sides', 'sketch.what.polygonSides');
        if (sides === null) return;
        const spec = polygonSpec(all, sides, polygonKind);
        let made: number[] = [];
        void runTool(spec, (out) => {
          made = out.created;
          return null;
        }).then((ok) => {
          setPicks([]);
          if (ok && axis !== null) void enqueue(() => mirrorDrawn(made, axis));
        });
      } catch (e) {
        if (!(e instanceof DrawError)) throw e;
        setMessage(t(e.key, e.params));
        setPicks([]);
      }
      return;
    }
    void enqueue(async () => {
      try {
        const rho = drawTool === 'conic' ? numberParam('rho', 'sketch.what.rho') : undefined;
        if (rho === null) {
          setPicks([]);
          return;
        }
        const slotWidth = typedSlotWidth();
        if (slotWidth === null) {
          setPicks([]);
          return;
        }
        const shape = drawShape(dataRef.current, drawTool, all, positions(), { construction, rho, text: textOptions(), slotWidth });
        const sol = await solveAndCommit(shape.data, true);
        if (sol && axis !== null) await mirrorDrawn(shape.created, axis);
        setPicks(sol && shape.next ? [shape.next] : []);
      } catch (e) {
        if (!(e instanceof DrawError)) throw e;
        setMessage(t(e.key, e.params));
        setPicks([]);
      }
      setPreview([]);
    });
  };

  const onDown = (e: SketchPointerEvent) => {
    setUnitsPerPixel(e.unitsPerPixel);
    if (tool !== 'select' || pending) return;
    const hit = hitAt(e);
    dragRef.current =
      hit && hit.kind === 'point' && !solutionRef.current?.points[hit.index]?.fixed
        ? { point: hit.index, active: false, last: null }
        : null;
    // A drag that starts on empty space is a selection rectangle.
    marqueeStart.current = hit ? null : { x: e.x, y: e.y };
  };

  const onMove = (e: SketchPointerEvent) => {
    const drag = dragRef.current;
    if (drag) {
      // Drag: the kernel pulls the point and re-solves; the data is committed on release.
      drag.active = true;
      const data = dataRef.current;
      moveRunner.schedule(async () => {
        try {
          const sol = await doc.solveSketch(featureId, data, { drag: { point: drag.point, x: e.x, y: e.y }, lite: true });
          drag.last = sol;
          solutionRef.current = { ...sol, profile: solutionRef.current?.profile ?? null, intersections: [] };
          setSolution(solutionRef.current);
        } catch (err) {
          setMessage(errorText(err));
        }
      });
      return;
    }
    const start = marqueeStart.current;
    if (start && tool === 'select') {
      setMarquee({ x0: start.x, y0: start.y, x1: e.x, y1: e.y });
      return;
    }
    if (tool === 'split') {
      setHover(snapAt(e));
      return;
    }
    if (!isDrawTool(tool)) {
      if (hover) setHover(null);
      return;
    }
    const snap = snapAt(e);
    setHover(snap);
    const all = [...picksRef.current, snap];
    const variable = VARIABLE_PICKS.includes(tool);
    const enough = variable ? all.length >= 2 : all.length === PICK_COUNT[tool] && picksRef.current.length > 0;
    if (!enough) {
      if (preview.length > 0) setPreview([]);
      return;
    }
    // The polygon is built by the kernel (editSketch); the other shapes by drawShape.
    let build: () => Promise<{ data: SketchData; created: number[] }>;
    try {
      if (isKernelDrawTool(tool)) {
        const sides = Number(params.sides);
        const spec = polygonSpec(all, sides, polygonKind);
        const base = dataRef.current;
        build = async () => {
          const out = await doc.editSketch(featureId, base, spec);
          return { data: out.sketch, created: out.created };
        };
      } else {
        const rho = Number(params.rho);
        const width = Number(params.slotWidth);
        const shape = drawShape(dataRef.current, tool as ShapeTool, all, positions(), {
          construction,
          rho: Number.isFinite(rho) ? rho : undefined,
          text: textOptions(),
          slotWidth: params.slotWidth.trim() !== '' && width > 0 ? width : undefined,
        });
        build = async () => shape;
      }
    } catch {
      // A degenerate tentative shape (cursor on a pick) has no preview.
      setPreview([]);
      return;
    }
    moveRunner.schedule(async () => {
      try {
        const shape = await build();
        const sol = await doc.solveSketch(featureId, shape.data, { lite: true });
        setPreview(shape.created.map((id) => solvedCurve(sol, id)).filter((c): c is SketchSolvedCurve => c !== undefined));
      } catch {
        setPreview([]);
      }
    });
  };

  // A release is handled after pending commits: it picks on the data they produce.
  const upHandler = useRef<(e: SketchPointerEvent, moved: boolean) => void>(() => undefined);
  const onUp = (e: SketchPointerEvent, moved: boolean) => {
    const handler = upHandler;
    void commitQueue.current.then(() => handler.current(e, moved));
  };
  upHandler.current = (e: SketchPointerEvent, moved: boolean) => {
    const drag = dragRef.current;
    dragRef.current = null;
    const rect = marqueeStart.current;
    marqueeStart.current = null;
    setMarquee(null);
    if (rect && moved && tool === 'select' && !pending) {
      const inside = pointsInRect(positions(), rect, e);
      const add = e.shift || e.ctrl;
      const points = marqueeSelection(add ? selPoints : [], inside, add);
      setSelectedConstraints([]);
      setSelection([...(add ? selection.filter((r) => r.kind !== 'point') : []), ...points.map(pointRef)]);
      return;
    }
    if (drag?.active) {
      // The last move is solved before the data is committed.
      void moveRunner.settled().then(() => drag.last && commit(drag.last.sketch));
      return;
    }
    if (pending) return;
    if (isDrawTool(tool)) {
      if (moved) return;
      const all = [...picksRef.current, snapAt(e)];
      if (all.length >= PICK_COUNT[tool]) finishShape(all);
      else setPicks(all);
      return;
    }
    if (moved) return;
    const hit = hitAt(e);
    switch (tool) {
      case 'select': {
        setSelectedConstraints([]);
        if (!hit) {
          if (!e.shift && !e.ctrl) setSelection([]);
          return;
        }
        const key = refKey(hit);
        const has = selection.some((r) => refKey(r) === key);
        if (e.shift || e.ctrl) setSelection(has ? selection.filter((r) => refKey(r) !== key) : [...selection, hit]);
        else setSelection(has && selection.length === 1 ? [] : [hit]);
        return;
      }
      case 'dimension': {
        if (hit && dimPicksRef.current.length < 2 && !dimPicksRef.current.some((r) => refKey(r) === refKey(hit))) {
          setDimPicks([...dimPicksRef.current, hit]);
          return;
        }
        if (dimPicksRef.current.length === 0) return;
        const options = applicableConstraints(dataRef.current, dimPicksRef.current, (id) => solvedCurve(solutionRef.current, id)?.type).filter((p) => DIMENSION_TYPES.has(p.type));
        let choice = options[0];
        const pts = dimPicksRef.current.filter((r) => r.kind === 'point');
        const sol = solutionRef.current;
        if (pts.length === 2 && dimPicksRef.current.length === 2 && sol) {
          const [a, b] = pts.map((r) => sol.points[(r as { index: number }).index]);
          const type = twoPointDimension(a, b, e, PICK_PIXELS * e.unitsPerPixel);
          choice = options.find((p) => p.type === type) ?? choice;
        }
        // A circle is dimensioned by its diameter, an arc by its radius (as in SolidWorks / КОМПАС).
        const only = dimPicksRef.current.length === 1 && dimPicksRef.current[0].kind === 'entity' ? dataRef.current.geometry[dimPicksRef.current[0].id - 1] : null;
        if (only?.type === 'circle') choice = options.find((p) => p.type === 'diameter') ?? choice;
        if (!choice) {
          setMessage(t('sketch.noDimension'));
          setDimPicks([]);
          return;
        }
        void startDimension(choice, { x: e.x, y: e.y });
        return;
      }
      case 'trim':
      case 'extend':
        if (hit?.kind === 'entity') void runTool({ name: tool, entity: hit.id, pick: [e.x, e.y] });
        return;
      case 'split': {
        // The division point is the snap (an end, the middle, ...) or the click itself; the kernel projects it onto the curve.
        const at = snapAt(e);
        const point: [number, number] = [at.x, at.y];
        const entity = hit?.kind === 'entity' ? hit.id : splitFirst?.entity;
        if (entity === undefined || (hit?.kind === 'point' && !splitFirst)) {
          if (hit?.kind === 'point') setMessage(t('sketch.split.onCurve'));
          return;
        }
        const need = splitPickCount(dataRef.current.geometry[entity - 1]?.type);
        const picks: [number, number][] = splitFirst && splitFirst.entity === entity ? [splitFirst.at, point] : [point];
        if (picks.length < need) {
          setSplitFirst({ entity, at: point });
          setMessage(t('sketch.split.second'));
          return;
        }
        setSplitFirst(null);
        const built = buildSplitTool(dataRef.current, entity, picks, splitDimension);
        if ('error' in built) {
          setMessage(t(built.error as MessageKey));
          return;
        }
        void runTool(built.tool, (out) => t('sketch.split.done', { n: out.created.length }));
        return;
      }
      case 'fillet':
      case 'chamfer': {
        if (hit?.kind !== 'point') return;
        const lines = cornerLines(dataRef.current, hit.index);
        if (!lines) {
          setMessage(t('sketch.noCorner'));
          return;
        }
        if (tool === 'fillet') {
          const r = numberParam('filletRadius', 'sketch.what.filletRadius');
          if (r !== null) void runTool({ name: 'fillet', a: lines[0], b: lines[1], radius: r });
        } else {
          const d1 = numberParam('chamfer1', 'sketch.what.chamfer');
          const d2 = numberParam('chamfer2', 'sketch.what.chamfer');
          if (d1 !== null && d2 !== null) void runTool({ name: 'chamfer', a: lines[0], b: lines[1], d1, d2 });
        }
        return;
      }
      case 'regions':
        toggleRegion(e.x, e.y);
        return;
      case 'project':
        void runProject(e.x, e.y, PICK_PIXELS * e.unitsPerPixel);
        return;
      case 'derive-silhouette':
      case 'derive-section':
      case 'derive-offset':
        void runDerive(DERIVE_MODES[tool], e.x, e.y);
        return;
      case 'insert-block':
        insertBlock(e.x, e.y);
        return;
    }
  };

  const finishChain = () => {
    if (VARIABLE_PICKS.includes(tool as DrawTool) && picksRef.current.length >= 2) finishShape(picksRef.current);
    else {
      setPicks([]);
      setPreview([]);
    }
  };

  const keyHandler = useRef<(e: KeyboardEvent) => void>(() => undefined);
  keyHandler.current = (e: KeyboardEvent) => {
    const target = e.target as HTMLElement | null;
    const typing = target && ['INPUT', 'TEXTAREA', 'SELECT'].includes(target.tagName);
    if (e.key === 'Escape') {
      if (pending) setPending(null);
      else if (picksRef.current.length > 0 || dimPicksRef.current.length > 0) {
        setPicks([]);
        setPreview([]);
        setDimPicks([]);
      } else setTool('select');
      return;
    }
    if (typing) return;
    if (e.key === 'Enter') finishChain();
    else if (e.key === 'Delete' || e.key === 'Backspace') deleteSelection();
    else if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'z') {
      e.preventDefault();
      undoStep();
    }
  };
  useEffect(() => {
    // Keys act after pending commits (Esc ends the chain the last click extended).
    const onKey = (e: KeyboardEvent) => {
      const target = e.target as HTMLElement | null;
      const typing = target && ['INPUT', 'TEXTAREA', 'SELECT'].includes(target.tagName);
      if (!typing && (e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'z') e.preventDefault();
      void commitQueue.current.then(() => keyHandler.current(e));
    };
    window.addEventListener('keydown', onKey);
    return () => window.removeEventListener('keydown', onKey);
  }, []);

  // ------------------------------------------------------------------ derived view data

  const shown = pending && !pending.existing ? pending.data : data;
  const dimensions: DimensionGraphic[] = useMemo(() => {
    if (!solution) return [];
    const out: DimensionGraphic[] = [];
    data.constraints.forEach((c, i) => {
      if (!isDimension(c)) return;
      const g = dimensionGraphic(data, solution, i + 1, 24 * unitsPerPixel, offsets[i + 1]);
      if (g) out.push(g);
    });
    return out;
  }, [data, solution, offsets, unitsPerPixel]);

  const selectedEntities = useMemo(() => {
    const s = new Set<number>();
    for (const r of [...selection, ...dimPicks]) if (r.kind === 'entity') s.add(r.id);
    return s;
  }, [selection, dimPicks]);
  const selectedPoints = useMemo(() => {
    const s = new Set<number>();
    for (const r of [...selection, ...dimPicks]) if (r.kind === 'point') s.add(r.index);
    return s;
  }, [selection, dimPicks]);

  const curveType = (id: number) => solvedCurve(solution, id)?.type;
  const proposals = tool === 'select' ? applicableConstraints(data, selection, curveType) : [];
  const relationNumbers = constraintsOfSelection(data, selection);
  const selEntities = selection.filter((r) => r.kind === 'entity').map((r) => (r as { id: number }).id);
  const selPoints = selection.filter((r) => r.kind === 'point').map((r) => (r as { index: number }).index);
  const definition = solution?.definition ?? 'under-defined';
  const profile = solution?.profile ?? null;

  // ------------------------------------------------------------------ test API

  const stateRef = useRef<SketchEditorState | null>(null);
  stateRef.current = {
    featureId,
    tool,
    definition,
    dof: solution?.dof ?? -1,
    converged: solution?.converged ?? false,
    conflicting: layoutMode ? [] : (solution?.conflicting ?? []),
    redundant: layoutMode ? [] : (solution?.redundant ?? []),
    constraints: data.constraints.map((c, i) => ({
      type: c.type,
      a: c.a,
      b: c.b,
      c: c.c,
      value: c.value,
      driven: Boolean(c.driven),
      measured: solution?.constraintValues[i] ?? NaN,
      state: constraintState(i + 1, marks),
    })),
    points: solution?.points ?? [],
    curves: (solution?.curves ?? []).map((c) => ({
      entity: c.entity,
      type: c.type,
      construction: c.construction,
      defined: c.defined,
      midpoint: c.midpoint,
      projection: (isGroupId(c.entity) ? undefined : data.geometry[c.entity - 1])?.projection ?? -1,
    })),
    regions: profile ? profile.regions.map((r) => ({ index: r.index, area: r.area, selected: r.selected })) : null,
    profileIssues: profile ? profile.issues.map((i) => i.kind) : [],
    selection: selection.map(refKey),
    message,
    pendingDimension: pending !== null,
  };
  useEffect(() => {
    window.bendcoreSketchEditor = {
      getState: () => stateRef.current!,
      sketchToClient: (x, y) => {
        if (!canvasRef.current) throw new Error('sketch canvas is not mounted');
        return canvasRef.current.sketchToClient(x, y);
      },
    };
    return () => {
      delete window.bendcoreSketchEditor;
    };
  }, []);

  // ------------------------------------------------------------------ render

  const hint = isDrawTool(tool)
    ? t('sketch.toolHint', { tool: t(`sketch.tool.${tool}`), pick: t(PICK_HINTS[tool][Math.min(picks.length, PICK_HINTS[tool].length - 1)]) })
    : t(`sketch.hint.${tool}`);
  const pendingGraphic =
    pending && solution && pending.existing ? dimensions.find((g) => g.constraint === pending.k) ?? null : null;
  const inputAt = (() => {
    if (!pending || !canvasRef.current) return null;
    const p = pending.at ?? pendingGraphic?.text ?? null;
    return p ? canvasRef.current.sketchToClient(p.x, p.y) : null;
  })();
  /** Entity number of the selected text (any of its glyph curves selects it), or null. */
  const selText = (() => {
    for (const r of selection) {
      if (r.kind !== 'entity' || !isGroupId(r.id)) continue;
      const g = groupOf(r.id);
      if (data.geometry[g - 1]?.type === 'text') return g;
    }
    return null;
  })();
  /** Changes the fields of a text; the kernel lays the glyphs out again when it solves the data. */
  const editText = (entity: number, change: Partial<SketchData['geometry'][number]>) => {
    const next = cloneSketch(dataRef.current);
    const g = next.geometry[entity - 1];
    if (!g || g.type !== 'text') return;
    const before = JSON.stringify(g);
    Object.assign(g, change);
    if (JSON.stringify(g) === before) return;
    void commit(next);
  };
  const paramField = (key: keyof typeof params, text: string) => (
    <label className="sk-param">
      <span>{text}</span>
      <input value={params[key]} data-testid={`sketch-param-${key}`} onChange={(e) => setParams({ ...params, [key]: e.target.value })} />
    </label>
  );
  const ribbon = sketchRibbon(
    t,
    {
      tool: tool as SketchRibbonTool,
      canUndo: history.length > 0,
      dxfOpen,
      hasBody: body !== null,
      canMakeBlock: ownCurves(selection).length > 0,
      canExplode: selection.some((r) => r.kind === 'entity' && (isGroupId(r.id) || data.geometry[r.id - 1]?.type === 'block-instance')),
      hasBlocks: (data.blocks?.length ?? 0) > 0,
      editCommand,
      canToggleConstruction: selEntities.some((id) => !isGroupId(id)),
      dynamicMirror: dynamicAxis !== null,
      checkOpen,
      wholePanel,
      relationPanel,
      canAddRelation: applicableConstraints(data, selection, curveType).length > 0,
      canMergePoints: selection.length === 2 && selPoints.length === 2,
    },
    {
      setRelationPanel: (panel) => {
        setTool('select');
        setEditCommand(null);
        setCheckedRelations([]);
        setRelationPanel(relationPanel === panel ? null : panel);
      },
      mergePoints: mergeSelectedPoints,
      setWholePanel: (panel) => {
        setTool('select');
        setRepairReport(null);
        setEquationReport(null);
        setWholePanel(wholePanel === panel ? null : panel);
      },
      toggleCheck: () => {
        setCheckIssues(null);
        setCheckOpen(!checkOpen);
      },
      toggleDynamicMirror: () => {
        if (dynamicAxis !== null) {
          setDynamicAxis(null);
          setMessage(null);
          return;
        }
        if (lastLine === undefined) {
          setMessage(t('sketch.dynamicMirror.needAxis'));
          return;
        }
        setDynamicAxis(lastLine);
        setMessage(t('sketch.dynamicMirror.on', { n: String(lastLine) }));
      },
      setEditCommand: (k) => {
        const same = editCommand === k;
        setTool('select');
        if (!same) {
          setEditCommand(k);
          if (isTransformCommand(k)) {
            setXfKeep(defaultKeepRelations(k));
            setXfCopy(false);
          }
        }
      },
      toggleConstruction: () => void commit(toggleConstruction(data, selEntities.filter((id) => !isGroupId(id)))),
      autoConstrain: () => void runAuto('auto-constrain'),
      autoDimension: () => void runAuto('auto-dimension'),
      makeBlock,
      explodeBlock,
      setTool: (k) => setTool(k),
      exit: () => void commitQueue.current.then(() => onExit(dataRef.current)),
      cancel: onCancel,
      undo: undoStep,
      fit: () => canvasRef.current?.fit(),
      openDxf: () => setDxfOpen(true),
      modes: () => (
        <>
          <label className="sk-check" title={t('ribbon.tip.construction')}>
            <input type="checkbox" checked={construction} data-testid="sketch-construction" onChange={(e) => setConstruction(e.target.checked)} />
            {t('sketch.construction')}
          </label>
          <label className="sk-check" title={t('ribbon.tip.gridSnap')}>
            <input type="checkbox" checked={gridSnap} data-testid="sketch-grid-snap" onChange={(e) => setGridSnap(e.target.checked)} />
            {t('sketch.gridSnap')}
          </label>
          <label className="sk-check" title={t('ribbon.tip.reference')}>
            <input type="checkbox" checked={reference} data-testid="sketch-reference" onChange={(e) => setReference(e.target.checked)} />
            {t('sketch.referenceNew')}
          </label>
        </>
      ),
    },
  );
  const ribbonElement = (
    <Ribbon title={t('sketch.title', { id: featureId })} testId="sketch-ribbon" quick={ribbon.quick} tabs={ribbon.tabs} activeTab="sketchEdit" />
  );
  /** Commands of the context menu: constraints of the selection, editing, or the end of the input. */
  const menuActions = (): ContextMenuAction[] => {
    const out: ContextMenuAction[] = [];
    if (tool !== 'select') {
      if (picks.length >= 2 && (tool === 'line' || tool === 'centerline' || VARIABLE_PICKS.includes(tool as DrawTool))) {
        out.push({ id: 'finish', label: t('sketch.menu.finish'), shortcut: 'Enter', action: finishChain });
      }
      out.push({
        id: 'cancel',
        label: t('sketch.menu.cancel'),
        shortcut: 'Esc',
        action: () => {
          if (picks.length > 0) {
            setPicks([]);
            setPreview([]);
          } else setTool('select');
        },
      });
      return out;
    }
    for (const p of proposals) {
      out.push({ id: `c-${p.caption ?? p.type}`, label: constraintCaption(t, p.caption ?? p.type), action: () => applyConstraint(p) });
    }
    if (selection.length > 0) {
      if (out.length > 0) out.push({ id: 'd1', label: '', divider: true });
      if (selEntities.length > 0) {
        out.push({ id: 'construction', label: t('sketch.toggleConstruction'), action: () => void commit(toggleConstruction(data, selEntities.filter((id) => !isGroupId(id)))) });
      }
      if (ownCurves(selection).length > 0) out.push({ id: 'make-block', label: t('sketch.makeBlock'), action: makeBlock });
      if (selection.some((r) => r.kind === 'entity' && (isGroupId(r.id) || data.geometry[r.id - 1]?.type === 'block-instance'))) {
        out.push({ id: 'explode-block', label: t('sketch.explodeBlock'), action: explodeBlock });
      }
      out.push({ id: 'delete', label: t('sketch.delete'), shortcut: 'Del', action: deleteSelection });
    }
    if (out.length === 0) out.push({ id: 'nothing', label: t('sketch.menu.nothing'), disabled: true });
    return out;
  };
  const lastLine = [...selEntities].reverse().find((id) => data.geometry[id - 1]?.type === 'line');

  /** Runs a transformation command (move, copy, rotate, scale) on the selected curves. */
  const runTransform = (command: SketchTransformCommand) => {
    if (command === 'stretch') {
      const [dx, dy] = [numberParam('xfDx', 'sketch.what.moveX'), numberParam('xfDy', 'sketch.what.moveY')];
      if (dx === null || dy === null) return;
      const built = buildTransformTool({ command, entities: [], points: selPoints, vector: [dx, dy], center: null, angle: null, factor: null, count: null, copy: false, keepRelations: xfKeep });
      if ('error' in built) {
        setMessage(t(built.error as MessageKey));
        return;
      }
      void runTool(built.tool, (out) => {
        const dropped = out.droppedConstraints ?? 0;
        return dropped > 0 ? t('sketch.transform.dropped', { n: dropped }) : t('sketch.transform.done');
      });
      return;
    }
    const cur = dataRef.current;
    const { ok, refused } = transformableEntities(cur, selEntities.filter((id) => !isGroupId(id)), command, xfCopy || command === 'copy');
    if (refused.length > 0) {
      setMessage(t('sketch.transform.refused', { list: refused.join(', ') }));
      return;
    }
    const sol = solutionRef.current;
    const point = (i: number) => sol?.points[i];
    const num = (key: keyof typeof params, what: MessageKey): number | null => numberParam(key, what);
    let vector: [number, number] | null = null;
    if (command === 'move' || command === 'copy') {
      if (xfVector === 'points') {
        const [a, b] = [point(selPoints[0]), point(selPoints[1])];
        if (selPoints.length !== 2 || !a || !b) {
          setMessage(t('sketch.transform.needTwoPoints'));
          return;
        }
        vector = vectorBetween(a, b);
      } else {
        const [dx, dy] = [num('xfDx', 'sketch.what.moveX'), num('xfDy', 'sketch.what.moveY')];
        if (dx === null || dy === null) return;
        vector = [dx, dy];
      }
    }
    let center: [number, number] | null = null;
    if (command === 'rotate' || command === 'scale') {
      if (xfCenter === 'origin') center = [0, 0];
      else if (xfCenter === 'point') {
        const a = selPoints.length === 1 ? point(selPoints[0]) : undefined;
        if (!a) {
          setMessage(t('sketch.cmd.needPoint'));
          return;
        }
        center = [a.x, a.y];
      } else {
        const [cx, cy] = [num('xfCx', 'sketch.what.centerX'), num('xfCy', 'sketch.what.centerY')];
        if (cx === null || cy === null) return;
        center = [cx, cy];
      }
    }
    const angle = command === 'rotate' ? num('xfAngle', 'sketch.what.rotateAngle') : null;
    const factor = command === 'scale' ? num('xfFactor', 'sketch.what.factor') : null;
    const count = command === 'copy' || xfCopy ? num('xfCount', 'sketch.what.count') : null;
    if ((command === 'rotate' && angle === null) || (command === 'scale' && factor === null) || ((command === 'copy' || xfCopy) && count === null)) return;
    const built = buildTransformTool({ command, entities: ok, vector, center, angle, factor, count, copy: xfCopy, keepRelations: xfKeep });
    if ('error' in built) {
      setMessage(t(built.error as MessageKey));
      return;
    }
    void runTool(built.tool, (out) => {
      const dropped = out.droppedConstraints ?? 0;
      return dropped > 0 ? t('sketch.transform.dropped', { n: dropped }) : t('sketch.transform.done');
    });
  };

  /** Runs the open ribbon editing command on the selection (sketchEditCommands.ts prepares chain, axis and centre). */
  const runEditCommand = () => {
    const cur = dataRef.current;
    const curves = selEntities.filter((id) => !isGroupId(id));
    if (editCommand === null) return;
    if (editCommand === 'stretch') {
      runTransform('stretch');
      return;
    }
    if (curves.length === 0) {
      setMessage(t('sketch.cmd.needCurves'));
      return;
    }
    if (isTransformCommand(editCommand)) {
      runTransform(editCommand);
      return;
    }
    if (editCommand === 'offset') {
      const d = numberParam('offset', 'sketch.what.offset');
      if (d === null) return;
      const chain = wholeChain && curves.length === 1 ? chainFrom(cur, curves[0]) : orderChain(cur, curves);
      if (!chain) {
        setMessage(t('sketch.cmd.notChain'));
        return;
      }
      void runTool({ name: 'offset', chain, distance: d, bothSides: offsetBoth, corners: offsetCorners, constrain: cmdConstrain });
    } else if (editCommand === 'mirror') {
      let base: SketchData | undefined;
      let axis = lastLine;
      if (mirrorAxis !== 'line') {
        const a = ensureAxisLine(cur, mirrorAxis);
        base = a.data;
        axis = a.id;
      }
      const entities = curves.filter((id) => id !== axis);
      if (axis === undefined) {
        setMessage(t('sketch.cmd.needAxis'));
        return;
      }
      if (entities.length === 0) {
        setMessage(t('sketch.cmd.needCurves'));
        return;
      }
      void runTool({ name: 'mirror', entities, axis, constrain: cmdConstrain }, undefined, base);
    } else if (editCommand === 'linear') {
      const [dx, dy, n] = [numberParam('stepX', 'sketch.what.stepX'), numberParam('stepY', 'sketch.what.stepY'), numberParam('count', 'sketch.what.count')];
      if (dx === null || dy === null || n === null) return;
      const first: SketchTool = { name: 'linear-pattern', entities: curves, step: [dx, dy], count: n, constrain: cmdConstrain };
      if (!secondDirection) {
        void runTool(first);
        return;
      }
      const [d2x, d2y, m] = [numberParam('step2X', 'sketch.what.step2X'), numberParam('step2Y', 'sketch.what.step2Y'), numberParam('count2', 'sketch.what.count2')];
      if (d2x === null || d2y === null || m === null) return;
      // The grid: the row of the first direction, then the row and its copies along the second one, as one history step.
      void enqueue(async () => {
        try {
          const o1 = await doc.editSketch(featureId, cur, first);
          const o2 = await doc.editSketch(featureId, o1.sketch, {
            name: 'linear-pattern',
            entities: [...curves, ...o1.created],
            step: [d2x, d2y],
            count: m,
            constrain: cmdConstrain,
          });
          setOffsets({});
          setSelection([]);
          setSelectedConstraints([]);
          return (await solveAndCommit(o2.sketch, true)) !== null;
        } catch (e) {
          setMessage(errorText(e));
          return false;
        }
      });
    } else {
      const n = numberParam('count', 'sketch.what.count');
      const a = numberParam(angleMode === 'step' ? 'angle' : 'angleTotal', 'sketch.what.angle');
      if (n === null || a === null) return;
      let base: SketchData | undefined;
      let center = selPoints[0];
      if (circularCenter === 'origin') {
        const o = ensureOrigin(cur);
        base = o.data;
        center = o.index;
      } else if (selPoints.length !== 1) {
        setMessage(t('sketch.cmd.needPoint'));
        return;
      }
      void runTool({ name: 'circular-pattern', entities: curves, center, count: n, angle: circularStep(n, a, angleMode), constrain: cmdConstrain }, undefined, base);
    }
  };

  return (
    <>
      {ribbonHost ? createPortal(ribbonElement, ribbonHost) : ribbonElement}
      <SketchCanvas
        ref={canvasRef}
        solution={solution}
        preview={preview}
        placement={solution?.placement ?? null}
        body={body}
        dimensions={dimensions}
        curveState={(id) => definitionState(entityRef(id), solution, marks)}
        pointState={(i) => definitionState(pointRef(i), solution, marks)}
        constraintClass={(k) => `sk-c-${constraintState(k, marks)}${data.constraints[k - 1]?.driven ? ' sk-driven' : ''}`}
        selectedEntities={selectedEntities}
        selectedPoints={selectedPoints}
        selectedConstraints={new Set(selectedConstraints)}
        snap={isDrawTool(tool) || tool === 'split' ? hover : null}
        marquee={marquee}
        showRegions={tool === 'regions' || tool === 'select'}
        cursor={tool === 'select' ? 'default' : 'crosshair'}
        onDown={onDown}
        onMove={onMove}
        onUp={onUp}
        onContextMenu={(e, client) => {
          if (pending) return;
          if (tool === 'select') {
            // The right click selects what is under the cursor (unless it is selected already).
            const hit = hitAt(e);
            if (hit && !selection.some((r) => refKey(r) === refKey(hit))) {
              setSelection([hit]);
              setSelectedConstraints([]);
            }
          }
          setMenu(client);
        }}
        onDoubleClick={() => {
          if (tool === 'line' || tool === 'centerline' || VARIABLE_PICKS.includes(tool as DrawTool)) finishChain();
        }}
        onDimensionClick={(k) => {
          setSelection([]);
          setSelectedConstraints(selectedConstraints.includes(k) ? [] : [k]);
        }}
        onDimensionEdit={(k) => {
          const c = data.constraints[k - 1];
          if (!c) return;
          setPending({
            data,
            k,
            text: c.driven ? formatValue(solution?.constraintValues[k - 1] ?? 0) : c.value,
            existing: true,
            at: null,
          });
        }}
        onDimensionMove={(k, x, y) => {
          if (!solution) return;
          const g = dimensionGraphic(data, solution, k, 24 * unitsPerPixel);
          if (g) setOffsets((o) => ({ ...o, [k]: offsetFor(g, { x, y }) }));
        }}
      >
        <div className="sk-hint" data-testid="sketch-hint">
          {hint}
        </div>
        {pending && (
          <form
            className="sk-dim-input"
            style={inputAt ? { position: 'fixed', left: inputAt.x - 50, top: inputAt.y - 14 } : undefined}
            onSubmit={(e) => {
              e.preventDefault();
              void confirmDimension();
            }}
          >
            <input
              autoFocus
              value={pending.text}
              data-testid="dim-input"
              disabled={pending.existing ? Boolean(shown.constraints[pending.k - 1]?.driven) : reference}
              aria-label={t('sketch.dimensionExpression', {
                what: shown.constraints[pending.k - 1] ? constraintCaption(t, shown.constraints[pending.k - 1].type) : t('sketch.dimension'),
              })}
              onChange={(e) => setPending({ ...pending, text: e.target.value })}
              onFocus={(e) => e.target.select()}
            />
            <button type="submit" data-testid="dim-ok">
              {t('sketch.ok')}
            </button>
          </form>
        )}
      </SketchCanvas>
      <div data-testid="sketch-context-menu" style={{ display: 'contents' }}>
        <ContextMenu isOpen={menu !== null} position={menu ?? { x: 0, y: 0 }} actions={menuActions()} onClose={() => setMenu(null)} />
      </div>
      <aside className="pm-right kv-panel sk-panel" data-testid="sketch-panel">
        <h2>{t('sketch.title', { id: featureId })}</h2>
        <div
          className={`sk-status sk-status-${definition}`}
          data-testid="sketch-status"
          data-definition={definition}
          data-dof={solution?.dof ?? ''}
        >
          {definitionCaption(t, definition)}
          {solution ? t('sketch.dof', { dof: solution.dof }) : ''}
          {solution && !solution.converged ? t('sketch.notConverged') : ''}
        </div>
        {message && (
          <div className="sk-message" role="alert" data-testid="sketch-message">
            {message}
          </div>
        )}
        {dxfInserted && (
          <div className="sk-dxf-line" role="status" data-testid="sketch-dxf-inserted">
            {t('sketch.dxf.inserted', { n: dxfInserted.curves, open: dxfInserted.open })}
          </div>
        )}
        {dxfOpen && <DxfImportPanel kernel={kernel} current={() => dataRef.current} onInsert={(r) => void insertDxf(r)} onClose={() => setDxfOpen(false)} />}


        {(tool === 'fillet' || tool === 'chamfer') && (
        <fieldset className="pm-group sk-tools">
          <legend>{t('sketch.editing')}</legend>
          {tool === 'fillet' && paramField('filletRadius', t('sketch.filletRadius'))}
          {tool === 'chamfer' && (
            <>
              {paramField('chamfer1', t('sketch.chamfer1'))}
              {paramField('chamfer2', t('sketch.chamfer2'))}
            </>
          )}
        </fieldset>
        )}

        {tool === 'split' && (
          <fieldset className="pm-group sk-tools" data-testid="sketch-split-params">
            <legend>{t('sketch.tool.split')}</legend>
            <label className="sk-check">
              <input type="checkbox" checked={splitDimension} data-testid="sketch-split-dimension" onChange={(e) => setSplitDimension(e.target.checked)} />
              {t('sketch.split.dimension')}
            </label>
          </fieldset>
        )}

        {tool === 'text' && (
          <fieldset className="pm-group sk-tools" data-testid="sketch-text-params">
            <legend>{t('sketch.tool.text')}</legend>
            <label className="sk-param">
              <span>{t('sketch.text.string')}</span>
              <input value={params.textString} data-testid="sketch-param-textString" onChange={(e) => setParams({ ...params, textString: e.target.value })} />
            </label>
            {paramField('textHeight', t('sketch.text.height'))}
            {paramField('textSlant', t('sketch.text.slant'))}
            {paramField('textSpacing', t('sketch.text.spacing'))}
            {paramField('textAngle', t('sketch.text.angle'))}
            <label className="sk-param">
              <span>{t('sketch.text.alignH')}</span>
              <select value={textAlign.h} data-testid="sketch-text-align-h" onChange={(e) => setTextAlign({ ...textAlign, h: e.target.value as 'left' | 'center' | 'right' })}>
                {(['left', 'center', 'right'] as const).map((v) => (
                  <option key={v} value={v}>
                    {t(`sketch.text.align.${v}`)}
                  </option>
                ))}
              </select>
            </label>
            <label className="sk-param">
              <span>{t('sketch.text.alignV')}</span>
              <select value={textAlign.v} data-testid="sketch-text-align-v" onChange={(e) => setTextAlign({ ...textAlign, v: e.target.value as 'bottom' | 'middle' | 'top' })}>
                {(['bottom', 'middle', 'top'] as const).map((v) => (
                  <option key={v} value={v}>
                    {t(`sketch.text.align.${v}`)}
                  </option>
                ))}
              </select>
            </label>
          </fieldset>
        )}

        {(tool === 'polygon' || tool === 'conic' || tool === 'derive-offset' || tool === 'insert-block' || SLOT_TOOLS.includes(tool)) && (
          <fieldset className="pm-group sk-tools" data-testid="sketch-tool-params">
            <legend>{t(`sketch.tool.${tool}`)}</legend>
            {tool === 'polygon' && (
              <>
                {paramField('sides', t('sketch.polygonSides'))}
                <label className="sk-param">
                  <span>{t('sketch.polygonKind')}</span>
                  <select value={polygonKind} data-testid="sketch-polygon-kind" onChange={(e) => setPolygonKind(e.target.value as 'inscribed' | 'circumscribed')}>
                    <option value="inscribed">{t('sketch.polygonKind.inscribed')}</option>
                    <option value="circumscribed">{t('sketch.polygonKind.circumscribed')}</option>
                  </select>
                </label>
              </>
            )}
            {tool === 'conic' && paramField('rho', t('sketch.conicRho'))}
            {SLOT_TOOLS.includes(tool) && paramField('slotWidth', t('sketch.slotWidth'))}
            {tool === 'derive-offset' && paramField('deriveDistance', t('sketch.deriveDistance'))}
            {tool === 'insert-block' && (
              <>
                <label className="sk-param">
                  <span>{t('sketch.blockChoice')}</span>
                  <select value={blockIndex} data-testid="sketch-block-choice" onChange={(e) => setBlockIndex(Number(e.target.value))}>
                    {(data.blocks ?? []).map((b, i) => (
                      <option key={i} value={i}>
                        {b.name || `${t('sketch.blockChoice')} ${i + 1}`}
                      </option>
                    ))}
                  </select>
                </label>
                {paramField('blockAngle', t('sketch.blockAngle'))}
                {paramField('blockScale', t('sketch.blockScale'))}
              </>
            )}
          </fieldset>
        )}

        {tool === 'select' && editCommand !== null && (
          <fieldset className="pm-group sk-tools" data-testid="sketch-edit-command">
            <legend>{t(`sketch.cmd.${editCommand}`)}</legend>
            <p className="sk-hint" data-testid="sketch-edit-command-hint">
              {t(`sketch.cmd.hint.${editCommand}`)}
            </p>
            <div className="sk-subtools">
              {editCommand === 'offset' && (
                <>
                  {paramField('offset', t('sketch.offsetField'))}
                  <label className="sk-check">
                    <input type="checkbox" checked={offsetBoth} data-testid="sketch-offset-both" onChange={(e) => setOffsetBoth(e.target.checked)} />
                    {t('sketch.offsetBoth')}
                  </label>
                  <label className="sk-param">
                    <span>{t('sketch.offsetCorners')}</span>
                    <select value={offsetCorners} data-testid="sketch-offset-corners" onChange={(e) => setOffsetCorners(e.target.value as 'extend' | 'round')}>
                      <option value="extend">{t('sketch.offsetCorners.extend')}</option>
                      <option value="round">{t('sketch.offsetCorners.round')}</option>
                    </select>
                  </label>
                  <label className="sk-check">
                    <input type="checkbox" checked={wholeChain} data-testid="sketch-cmd-whole-chain" onChange={(e) => setWholeChain(e.target.checked)} />
                    {t('sketch.cmd.wholeChain')}
                  </label>
                </>
              )}
              {editCommand === 'mirror' && (
                <label className="sk-param">
                  <span>{t('sketch.cmd.axis')}</span>
                  <select value={mirrorAxis} data-testid="sketch-cmd-axis" onChange={(e) => setMirrorAxis(e.target.value as 'line' | 'x' | 'y')}>
                    <option value="line">{t('sketch.cmd.axis.line')}</option>
                    <option value="x">{t('sketch.cmd.axis.x')}</option>
                    <option value="y">{t('sketch.cmd.axis.y')}</option>
                  </select>
                </label>
              )}
              {editCommand === 'linear' && (
                <>
                  {paramField('stepX', t('sketch.stepX'))}
                  {paramField('stepY', t('sketch.stepY'))}
                  {paramField('count', t('sketch.count'))}
                  <label className="sk-check">
                    <input type="checkbox" checked={secondDirection} data-testid="sketch-cmd-second" onChange={(e) => setSecondDirection(e.target.checked)} />
                    {t('sketch.cmd.second')}
                  </label>
                  {secondDirection && (
                    <>
                      {paramField('step2X', t('sketch.cmd.step2X'))}
                      {paramField('step2Y', t('sketch.cmd.step2Y'))}
                      {paramField('count2', t('sketch.cmd.count2'))}
                    </>
                  )}
                  <span data-testid="sketch-cmd-total">
                    {t('sketch.cmd.total', {
                      n: gridOffsets([0, 0], Math.max(1, Math.floor(Number(params.count)) || 1), [0, 0], secondDirection ? Math.max(1, Math.floor(Number(params.count2)) || 1) : 1).length,
                    })}
                  </span>
                </>
              )}
              {editCommand === 'circular' && (
                <>
                  <label className="sk-param">
                    <span>{t('sketch.cmd.center')}</span>
                    <select value={circularCenter} data-testid="sketch-cmd-center" onChange={(e) => setCircularCenter(e.target.value as 'point' | 'origin')}>
                      <option value="point">{t('sketch.cmd.center.point')}</option>
                      <option value="origin">{t('sketch.cmd.center.origin')}</option>
                    </select>
                  </label>
                  {paramField('count', t('sketch.count'))}
                  <label className="sk-param">
                    <span>{t('sketch.cmd.angleMode')}</span>
                    <select value={angleMode} data-testid="sketch-cmd-angle-mode" onChange={(e) => setAngleMode(e.target.value as 'step' | 'equal')}>
                      <option value="step">{t('sketch.cmd.angleMode.step')}</option>
                      <option value="equal">{t('sketch.cmd.angleMode.equal')}</option>
                    </select>
                  </label>
                  {angleMode === 'step' ? paramField('angle', t('sketch.angleStep')) : paramField('angleTotal', t('sketch.cmd.angleTotal'))}
                </>
              )}
              {isTransformCommand(editCommand) && (
                <>
                  {editCommand === 'stretch' && (
                    <>
                      {paramField('xfDx', t('sketch.transform.dx'))}
                      {paramField('xfDy', t('sketch.transform.dy'))}
                    </>
                  )}
                  {(editCommand === 'move' || editCommand === 'copy') && (
                    <>
                      <label className="sk-param">
                        <span>{t('sketch.transform.vectorFrom')}</span>
                        <select value={xfVector} data-testid="sketch-xf-vector-mode" onChange={(e) => setXfVector(e.target.value as 'values' | 'points')}>
                          <option value="values">{t('sketch.transform.vector.values')}</option>
                          <option value="points">{t('sketch.transform.vector.points')}</option>
                        </select>
                      </label>
                      {xfVector === 'values' && (
                        <>
                          {paramField('xfDx', t('sketch.transform.dx'))}
                          {paramField('xfDy', t('sketch.transform.dy'))}
                        </>
                      )}
                    </>
                  )}
                  {(editCommand === 'rotate' || editCommand === 'scale') && (
                    <>
                      <label className="sk-param">
                        <span>{t('sketch.transform.center')}</span>
                        <select value={xfCenter} data-testid="sketch-xf-center-mode" onChange={(e) => setXfCenter(e.target.value as 'origin' | 'point' | 'values')}>
                          <option value="origin">{t('sketch.cmd.center.origin')}</option>
                          <option value="point">{t('sketch.cmd.center.point')}</option>
                          <option value="values">{t('sketch.transform.center.values')}</option>
                        </select>
                      </label>
                      {xfCenter === 'values' && (
                        <>
                          {paramField('xfCx', t('sketch.transform.cx'))}
                          {paramField('xfCy', t('sketch.transform.cy'))}
                        </>
                      )}
                      {editCommand === 'rotate' ? paramField('xfAngle', t('sketch.transform.angle')) : paramField('xfFactor', t('sketch.transform.factor'))}
                      <label className="sk-check">
                        <input type="checkbox" checked={xfCopy} data-testid="sketch-xf-copy" onChange={(e) => setXfCopy(e.target.checked)} />
                        {t('sketch.transform.makeCopies')}
                      </label>
                    </>
                  )}
                  {(editCommand === 'copy' || xfCopy) && paramField('xfCount', t('sketch.transform.count'))}
                  <label className="sk-check">
                    <input type="checkbox" checked={xfKeep} data-testid="sketch-xf-keep" onChange={(e) => setXfKeep(e.target.checked)} />
                    {t('sketch.transform.keepRelations')}
                  </label>
                </>
              )}
              {!isTransformCommand(editCommand) && (
                <label className="sk-check">
                  <input type="checkbox" checked={cmdConstrain} data-testid="sketch-cmd-constrain" onChange={(e) => setCmdConstrain(e.target.checked)} />
                  {t('sketch.cmd.constrain')}
                </label>
              )}
              <button type="button" data-testid="sketch-cmd-apply" onClick={runEditCommand}>
                {t('sketch.cmd.apply')}
              </button>
              <button type="button" data-testid="sketch-cmd-close" onClick={() => setEditCommand(null)}>
                {t('sketch.cmd.close')}
              </button>
            </div>
          </fieldset>
        )}

        {checkOpen && (
          <fieldset className="pm-group sk-tools" data-testid="sketch-check-panel">
            <legend>{t('sketch.check.title')}</legend>
            <label className="sk-param">
              <span>{t('sketch.check.feature')}</span>
              <select value={checkFeature} data-testid="sketch-check-feature" onChange={(e) => setCheckFeature(e.target.value as CheckFeature)}>
                {CHECK_FEATURES.map((f) => (
                  <option key={f} value={f}>
                    {t(`sketch.check.feature.${f}`)}
                  </option>
                ))}
              </select>
            </label>
            {checkFeature === 'revolve' && (
              <label className="sk-param">
                <span>{t('sketch.check.axis')}</span>
                <select
                  value={axisEntity ?? ''}
                  data-testid="sketch-check-axis"
                  onChange={(e) => setCheckAxis(e.target.value === '' ? null : Number(e.target.value))}
                >
                  <option value="">{t('sketch.check.axisNone')}</option>
                  {axisCandidates.map((id) => (
                    <option key={id} value={id}>
                      {t('sketch.check.axisLine', { n: id })}
                    </option>
                  ))}
                </select>
              </label>
            )}
            {checkIssues === null && <p data-testid="sketch-check-pending">{t('sketch.check.pending')}</p>}
            {checkIssues !== null && checkIssues.length === 0 && <p data-testid="sketch-check-ok">{t('sketch.check.ok')}</p>}
            {checkIssues !== null && (
              <ul className="sk-constraints" data-testid="sketch-check-issues">
                {checkIssues.map((issue, k) => (
                  <li key={`${issue.code}-${k}`} className="sk-c-conflict" data-testid={`sketch-check-issue-${k + 1}`} data-code={issue.code}>
                    <span>
                      {t(`sketch.check.issue.${issue.code}`, {
                        entities: issue.entities.join(', '),
                        detail: issue.detail,
                        at: issue.location ? `(${formatValue(issue.location[0])}; ${formatValue(issue.location[1])})` : '',
                      })}
                    </span>
                    <button type="button" data-testid={`sketch-check-show-${k + 1}`} onClick={() => showIssue(issue)}>
                      {t('sketch.check.show')}
                    </button>
                  </li>
                ))}
              </ul>
            )}
            <button type="button" data-testid="sketch-check-close" onClick={() => setCheckOpen(false)}>
              {t('sketch.check.close')}
            </button>
          </fieldset>
        )}

        {wholePanel === 'repair' && (
          <RepairPanel
            t={t}
            report={repairReport}
            onRun={runRepair}
            onShow={(issue) => {
              setTool('select');
              setSelection(issue.entities.filter((e) => !isGroupId(e)).map(entityRef));
              if (issue.location) setMessage(t('sketch.check.at', { at: `(${formatValue(issue.location[0])}; ${formatValue(issue.location[1])})` }));
            }}
            onClose={() => setWholePanel(null)}
          />
        )}
        {wholePanel === 'modify' && <ModifyPanel t={t} onApply={applyModify} onClose={() => setWholePanel(null)} />}

        {wholePanel === 'equation' && <EquationPanel t={t} report={equationReport} onRun={runEquation} onClose={() => setWholePanel(null)} />}

        {relationPanel !== null && tool === 'select' && (
          <fieldset className="pm-group sk-tools" data-testid="sketch-relation-panel" data-mode={relationPanel}>
            <legend>
              {relationPanel === 'add' ? t('sketch.relation.addTitle') : t('sketch.relation.listTitle', { count: relationNumbers.length })}
            </legend>
            {selection.length === 0 && <p data-testid="sketch-relation-hint">{t('sketch.relation.needSelection')}</p>}
            {relationPanel === 'add' && selection.length > 0 && (
              <>
                <ConstraintProposals t={t} proposals={proposals} onApply={applyConstraint} />
                {proposals.length === 0 && <p data-testid="sketch-relation-hint">{t('sketch.relation.noProposals')}</p>}
              </>
            )}
            {relationPanel === 'list' && selection.length > 0 && (
              <>
                {relationNumbers.length === 0 && <p data-testid="sketch-relation-hint">{t('sketch.relation.none')}</p>}
                <ul className="sk-constraints" data-testid="sketch-relation-rows">
                  {relationNumbers.map((k) => {
                    const c = data.constraints[k - 1];
                    const st = constraintState(k, marks);
                    return (
                      <li key={k} className={`sk-c-${st}`} data-testid={`relation-row-${k}`} data-state={st} data-type={c.type}>
                        <label>
                          <input
                            type="checkbox"
                            aria-label={t('sketch.relation.check', { k })}
                            data-testid={`relation-check-${k}`}
                            checked={checkedRelations.includes(k)}
                            onChange={() => setCheckedRelations(checkedRelations.includes(k) ? checkedRelations.filter((n) => n !== k) : [...checkedRelations, k])}
                          />
                          #{k} {describeConstraint(c, solution?.constraintValues[k - 1], t)}
                        </label>
                      </li>
                    );
                  })}
                </ul>
                <button
                  type="button"
                  data-testid="sketch-relation-remove-checked"
                  disabled={checkedRelations.length === 0}
                  onClick={() => void removeConstraintNumbers(checkedRelations).then(() => setMessage(t('sketch.relation.removed', { n: checkedRelations.length })))}
                >
                  <Icon name="delete" size={16} />
                  {t('sketch.relation.removeChecked')}
                </button>
                <button
                  type="button"
                  data-testid="sketch-relation-remove-all"
                  disabled={relationNumbers.length === 0}
                  onClick={() => void removeConstraintNumbers(relationNumbers).then(() => setMessage(t('sketch.relation.removed', { n: relationNumbers.length })))}
                >
                  <Icon name="delete" size={16} />
                  {t('sketch.relation.removeAll')}
                </button>
              </>
            )}
            <button type="button" data-testid="sketch-relation-close" onClick={() => setRelationPanel(null)}>
              {t('sketch.relation.close')}
            </button>
          </fieldset>
        )}

        {tool === 'select' && selection.length > 0 && (
          <fieldset className="pm-group sk-tools" data-testid="sketch-selection">
            <legend>
              {t('sketch.selected')} {selPoints.length > 0 ? t('sketch.selectedPoints', { count: selPoints.length }) : ''}{' '}
              {selEntities.length > 0 ? t('sketch.selectedCurves', { count: selEntities.length }) : ''}
            </legend>
            {selText !== null && (
              <div className="sk-subtools" data-testid="sketch-text-edit">
                <label className="sk-param">
                  <span>{t('sketch.text.string')}</span>
                  <input
                    key={`text-${selText}`}
                    defaultValue={data.geometry[selText - 1].text ?? ''}
                    data-testid="sketch-text-string"
                    onBlur={(e) => editText(selText, { text: e.target.value })}
                    onKeyDown={(e) => e.key === 'Enter' && editText(selText, { text: (e.target as HTMLInputElement).value })}
                  />
                </label>
                {(
                  [
                    ['height', 'sketch.text.height'],
                    ['slant', 'sketch.text.slant'],
                    ['spacing', 'sketch.text.spacing'],
                    ['angle', 'sketch.text.angle'],
                  ] as const
                ).map(([field, label]) => (
                  <label className="sk-param" key={`${selText}-${field}`}>
                    <span>{t(label)}</span>
                    <input
                      defaultValue={data.geometry[selText - 1][field] ?? ''}
                      data-testid={`sketch-text-${field}`}
                      onBlur={(e) => editText(selText, { [field]: e.target.value.trim() })}
                      onKeyDown={(e) => e.key === 'Enter' && editText(selText, { [field]: (e.target as HTMLInputElement).value.trim() })}
                    />
                  </label>
                ))}
                <label className="sk-param">
                  <span>{t('sketch.text.alignH')}</span>
                  <select value={data.geometry[selText - 1].alignH ?? 'left'} data-testid="sketch-text-edit-align-h" onChange={(e) => editText(selText, { alignH: e.target.value as 'left' | 'center' | 'right' })}>
                    {(['left', 'center', 'right'] as const).map((v) => (
                      <option key={v} value={v}>
                        {t(`sketch.text.align.${v}`)}
                      </option>
                    ))}
                  </select>
                </label>
                <label className="sk-param">
                  <span>{t('sketch.text.alignV')}</span>
                  <select value={data.geometry[selText - 1].alignV ?? 'bottom'} data-testid="sketch-text-edit-align-v" onChange={(e) => editText(selText, { alignV: e.target.value as 'bottom' | 'middle' | 'top' })}>
                    {(['bottom', 'middle', 'top'] as const).map((v) => (
                      <option key={v} value={v}>
                        {t(`sketch.text.align.${v}`)}
                      </option>
                    ))}
                  </select>
                </label>
              </div>
            )}
            {relationPanel !== 'add' && <ConstraintProposals t={t} proposals={proposals} onApply={applyConstraint} />}
            {selEntities.length > 0 && (
              <button type="button" data-testid="sketch-toggle-construction" onClick={() => void commit(toggleConstruction(data, selEntities))}>
                <Icon name="sketch-construction" size={16} />
                {t('sketch.toggleConstruction')}
              </button>
            )}
            <button type="button" data-testid="sketch-delete" onClick={deleteSelection}>
              <Icon name="delete" size={16} />
              {t('sketch.delete')}
            </button>
            {selEntities.length > 0 && editCommand === null && (
              <div className="sk-subtools">
                {paramField('offset', t('sketch.offsetField'))}
                <label className="sk-check">
                  <input type="checkbox" checked={offsetBoth} data-testid="sketch-offset-both" onChange={(e) => setOffsetBoth(e.target.checked)} />
                  {t('sketch.offsetBoth')}
                </label>
                <label className="sk-param">
                  <span>{t('sketch.offsetCorners')}</span>
                  <select
                    value={offsetCorners}
                    data-testid="sketch-offset-corners"
                    onChange={(e) => setOffsetCorners(e.target.value as 'extend' | 'round')}
                  >
                    <option value="extend">{t('sketch.offsetCorners.extend')}</option>
                    <option value="round">{t('sketch.offsetCorners.round')}</option>
                  </select>
                </label>
                <button
                  type="button"
                  data-testid="sketch-offset"
                  onClick={() => {
                    const d = numberParam('offset', 'sketch.what.offset');
                    if (d !== null) void runTool({ name: 'offset', chain: selEntities, distance: d, bothSides: offsetBoth, corners: offsetCorners });
                  }}
                >
                  <Icon name="sketch-offset" size={16} />
                  {t('sketch.offset')}
                </button>
                <button
                  type="button"
                  data-testid="sketch-mirror"
                  disabled={lastLine === undefined || selEntities.length < 2}
                  title={t('sketch.mirrorHint')}
                  onClick={() =>
                    lastLine !== undefined && void runTool({ name: 'mirror', entities: selEntities.filter((id) => id !== lastLine), axis: lastLine })
                  }
                >
                  <Icon name="sketch-mirror" size={16} />
                  {t('sketch.mirror')}
                </button>
                {paramField('stepX', t('sketch.stepX'))}
                {paramField('stepY', t('sketch.stepY'))}
                {paramField('count', t('sketch.count'))}
                <button
                  type="button"
                  data-testid="sketch-linear-pattern"
                  onClick={() => {
                    const [dx, dy, n] = [numberParam('stepX', 'sketch.what.stepX'), numberParam('stepY', 'sketch.what.stepY'), numberParam('count', 'sketch.what.count')];
                    if (dx !== null && dy !== null && n !== null) void runTool({ name: 'linear-pattern', entities: selEntities, step: [dx, dy], count: n });
                  }}
                >
                  <Icon name="sketch-pattern" size={16} />
                  {t('sketch.linearPattern')}
                </button>
                {paramField('angle', t('sketch.angleStep'))}
                <button
                  type="button"
                  data-testid="sketch-circular-pattern"
                  disabled={selPoints.length !== 1}
                  title={t('sketch.circularHint')}
                  onClick={() => {
                    const [n, a] = [numberParam('count', 'sketch.what.count'), numberParam('angle', 'sketch.what.angle')];
                    if (n !== null && a !== null) void runTool({ name: 'circular-pattern', entities: selEntities, center: selPoints[0], count: n, angle: a });
                  }}
                >
                  <Icon name="pattern-circular" size={16} />
                  {t('sketch.circularPattern')}
                </button>
              </div>
            )}
          </fieldset>
        )}

        {layoutMode && (
          <p className="sk-layout-note" data-testid="sketch-layout-note">
            {t('sketch.layoutNote')}
          </p>
        )}
        {(marks.conflicting.size > 0 || marks.redundant.size > 0) && (
          <section className="sk-conflicts" data-testid="sketch-conflicts">
            {marks.conflicting.size > 0 && <h2>{t('sketch.conflicting')}</h2>}
            <ul>
              {[...marks.conflicting].sort((a, b) => a - b).map((k) => (
                <li key={`c${k}`} className="sk-c-conflict" data-testid={`conflict-${k}`}>
                  <button type="button" onClick={() => setSelectedConstraints([k])}>
                    #{k} {describeConstraint(data.constraints[k - 1], solution?.constraintValues[k - 1], t)}
                  </button>
                </li>
              ))}
            </ul>
            {marks.redundant.size > 0 && <h2>{t('sketch.redundant')}</h2>}
            <ul>
              {[...marks.redundant].sort((a, b) => a - b).map((k) => (
                <li key={`r${k}`} className="sk-c-redundant" data-testid={`redundant-${k}`}>
                  <button type="button" onClick={() => setSelectedConstraints([k])}>
                    #{k} {describeConstraint(data.constraints[k - 1], solution?.constraintValues[k - 1], t)}
                  </button>
                </li>
              ))}
            </ul>
          </section>
        )}

        <section data-testid="sketch-profile">
          <h2>{t('sketch.profile')}</h2>
          {!profile && <p className="pm-hint">{t('sketch.profilePending')}</p>}
          {profile && !profile.hasProfile && <p className="pm-hint">{t('sketch.noProfile')}</p>}
          {profile?.issues.map((i, k) => (
            <p key={k} className="sk-issue">
              {t('sketch.issue', { kind: i.kind, entities: i.entities.join(', '), detail: i.detail })}
            </p>
          ))}
          {profile?.error && <p className="sk-issue">{profile.error}</p>}
          {profile && profile.regions.length > 0 && (
            <p>
              {t('sketch.regions', {
                count: profile.regions.length,
                selected: profile.regions.filter((r) => r.selected).length,
                area: formatValue(profile.regions.filter((r) => r.selected).reduce((s, r) => s + r.area, 0)),
              })}
            </p>
          )}
        </section>

        <section>
          <h2>{t('sketch.constraints', { count: data.constraints.length })}</h2>
          <ul className="sk-constraints" data-testid="sketch-constraints">
            {data.constraints.map((c, i) => {
              const k = i + 1;
              const st = constraintState(k, marks);
              return (
                <li
                  key={k}
                  className={`sk-c-${st}${selectedConstraints.includes(k) ? ' sk-selected' : ''}`}
                  data-testid={`constraint-row-${k}`}
                  data-state={st}
                  data-type={c.type}
                >
                  <button type="button" className="sk-c-name" onClick={() => setSelectedConstraints(selectedConstraints.includes(k) ? [] : [k])}>
                    #{k} {describeConstraint(c, solution?.constraintValues[i], t)}
                  </button>
                  {isDimension(c) && (
                    <label title={t('sketch.drivenHint')}>
                      <input type="checkbox" checked={Boolean(c.driven)} data-testid={`constraint-driven-${k}`} onChange={() => toggleDriven(k)} />
                      {t('sketch.driven')}
                    </label>
                  )}
                  {hasValue(c.type) && !c.driven && masterOf(c) === 0 && (
                    <input
                      className="sk-c-value"
                      defaultValue={c.value}
                      key={`${k}=${c.value}`}
                      data-testid={`constraint-value-${k}`}
                      onBlur={(e) => {
                        const v = e.target.value.trim();
                        if (!v || v === c.value) return;
                        const next = cloneSketch(data);
                        next.constraints[i].value = v;
                        void commit(next);
                      }}
                      onKeyDown={(e) => {
                        if (e.key === 'Enter') (e.target as HTMLInputElement).blur();
                      }}
                    />
                  )}
                  <button
                    type="button"
                    aria-label={t('sketch.removeConstraint', { k })}
                    data-testid={`constraint-remove-${k}`}
                    onClick={() => removeConstraintNumbers([k])}
                  >
                    ×
                  </button>
                </li>
              );
            })}
          </ul>
        </section>
      </aside>
    </>
  );
};

export default SketchEditor;
