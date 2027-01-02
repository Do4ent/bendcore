/**
 * Drawing editor page (docs/ui/DRAWING_UI.md): the drawing document of bendcore_drawing_wasm made
 * from a part or assembly document — sheets with the title block, views (base, projected,
 * axonometric, section, detail), dimensions by picked 2D edges, roughness, form tolerances,
 * datums, technical requirements, update from the model with a report of changed and dangling
 * dimensions, the specification of an assembly, export to PDF/DXF/SVG and save/open; local and
 * stepped sections, chain/baseline and thread dimensions, dragging of dimensions and position
 * shelves, undo/redo of the drawing edits (Ctrl+Z / Ctrl+Y) and printing at 1:1.
 *
 * Every action is a call of the drawing kernel, executed in the WASM worker (docs/ui/APP_SHELL.md):
 * long ones (views with HLR, update from the model, PDF) show the progress indicator and can be
 * cancelled, then the drawing is reloaded from the snapshot taken after the last completed
 * change. The sheet on screen is the kernel's SVG of the
 * sheet and the pickable edges are the kernel's 2D view edges. window.bendcoreDrawingEditor
 * exposes the page state (read-only) for end-to-end tests.
 */

import { amountText } from './groupDocuments';
import React, { useCallback, useEffect, useRef, useState } from 'react';
import type {
  ArrowPlacement,
  CircleDistanceMode,
  ConfigurationTableInfo,
  CutawaySpec,
  DrawingDescription,
  DrawingHandle,
  DimensionNotation,
  DrawingKernel,
  PictureView,
  Point,
  SheetInfo,
  SheetPicture,
  SpecificationTable,
  StalenessReport,
  StandardView,
  TextPlacement,
  UpdateReport,
} from '../../wasm/bendcore_drawing_api.mjs';
import SheetCanvas, { Handle, SheetCanvasHandle } from './SheetCanvas';
import { AssemblyOutlineFlags, showsOutlineFlags } from './AssemblyOutlineFlags';
import { GroupDrawingPanel, GroupSpecificationPanel } from './GroupPanels';
import { ModelItemsPanel } from './ModelItemsPanel';
import { ReferencePanel, referenceViewOf } from './ReferencePanel';
import { FONT_FAMILY, FONT_FILE, defaultDrawingBaseUrl, loadDrawingFrom } from './drawingLoader';
import { printDocument, printHtml } from './printSheet';
import { SCALES, STANDARD_VIEWS } from './labels';
import {
  HATCH_MATERIALS,
  PROJECTION_METHODS,
  SHEET_FORMATS,
  SHEET_STYLES,
  TEXT_FONTS,
  auxiliaryParent,
  isHatchMaterial,
  isProjectionMethod,
  sheetFormatOf,
  sheetFormatValue,
  isSheetStyle,
  isTextFont,
  subassemblyRows,
  toggleDissolved,
} from './documentSettings';
import {
  EdgePick,
  Outline,
  PickState,
  Snap,
  Tool,
  addPick,
  emptyOutline,
  downloadName,
  emptyPicks,
  sheetToViewPoint,
  viewPointToModel,
} from './sheetGeometry';
import type { Remote, WasmClient } from '../worker/wasmClient';
import { isCancelled, isModuleFault } from '../worker/wasmClient';
import { EditJournal, READ_ONLY_METHODS, packJournal, unpackJournal } from '../worker/editJournal';
import { documentFromFileText, saveDocument } from '../app/documentFile';
import { stripHistory } from '../worker/historyFile';
import type { JournalRecord } from '../worker/editJournal';
import { recoverDocument } from '../worker/recovery';
import type { RecoveryEditor } from '../worker/recovery';
import { draftRestoreNotice, historySkipNotice, recoveryFailedNotice, recoveryNotice } from '../app/recoveryNotice';
import type { RecoveryCause } from '../app/recoveryNotice';
import { waitIdle } from '../worker/idle';
import BusyIndicator from '../app/BusyIndicator';
import { useHotkeys } from '../app/hotkeys';
import { useI18n } from '../app/i18n';
import { LibraryMaterialSelect } from '../app/LibraryMaterialSelect';
import type { LibraryMaterial } from '../app/LibraryMaterialSelect';
import type { MessageKey } from '../app/i18n';
import type { DocumentFile, EditorHostProps } from '../app/editorHost';
import { useFaultReport } from '../app/faultReport';
import { DRAWING_FILE_EXTENSION, drawingFileName, packDrawingFile, readDrawingFiles, storedGroupSpecification, unpackDrawingFile } from './drawingFile';
import type { DrawingFileContent, DrawingFileError, GroupSpecificationSettings } from './drawingFile';
import Ribbon from '../app/Ribbon';
import { drawingRibbon } from './drawingRibbon';
import { TOOLS } from './tools/registry';
import { defaultToolParams } from './tools/toolTypes';
import type { ToolContext, ToolParams } from './tools/toolTypes';
import { FreeTablePanel } from './FreeTablePanel';
import './DrawingEditor.css';

type Variable = { name: string; expression: string; value: number | null; error: string | null };

export interface DrawingEditorState {
  status: 'loading' | 'ready' | 'failed';
  error: { code: string; message: string } | null;
  message: string;
  sheet: string | null;
  tool: Tool;
  description: DrawingDescription | null;
  staleness: StalenessReport | null;
  report: UpdateReport | null;
  picks: EdgePick[];
}

declare global {
  interface Window {
    bendcoreDrawingEditor?: DrawingEditorState;
    /** Resolves when no kernel call is in flight and the page has rendered the last result. */
    bendcoreDrawingEditorIdle?: () => Promise<void>;
  }
}

/** Scale of a list value "n:d" ('' — automatic). */
/** The model axis along which the edge of a cutaway runs: the one that neither of its two directions uses. */
function cutawayAxisOf(c: CutawaySpec): string {
  const i = [0, 1, 2].findIndex((k) => Math.abs(c.a[k]) <= 1e-9 && Math.abs(c.b[k]) <= 1e-9);
  return i < 0 ? '?' : 'XYZ'[i];
}

const scaleOf = (v: string): [number, number] | null => (v ? (v.split(':').map(Number) as [number, number]) : null);

const scaleText = ([n, d]: [number, number]) => (n === 5 && d === 2 ? '2,5:1' : n === 2 && d === 5 ? '1:2,5' : `${n}:${d}`);

function download(bytes: Uint8Array | string, name: string, type: string) {
  const blob = new Blob([typeof bytes === 'string' ? bytes : bytes.slice().buffer], { type });
  const url = URL.createObjectURL(blob);
  const a = document.createElement('a');
  a.href = url;
  a.download = name;
  document.body.appendChild(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}

/** What "saved" compares: the drawing document and the dissolved sub-assemblies of the session. */
const savedKey = (drawing: string, dissolved: readonly string[], group?: GroupSpecificationSettings | null) =>
  JSON.stringify([drawing, dissolved, storedGroupSpecification(group)]);

/**
 * Loads a drawing on its model and applies the specification settings kept beside it in the file
 * (dissolved sub-assemblies, docs/ui/DRAWING_UI.md, "Файл чертежа").
 */
async function loadWithSettings(
  m: Remote<DrawingKernel>,
  drawing: string,
  model: string,
  dissolvedAssemblies: string[] | undefined,
  groupSpecification?: GroupSpecificationSettings | null,
): Promise<{ drawing: Remote<DrawingHandle>; report: UpdateReport }> {
  const r = await m.load(drawing, model);
  const group = storedGroupSpecification(groupSpecification);
  if ((dissolvedAssemblies && dissolvedAssemblies.length > 0) || group) {
    try {
      const changes = {
        ...(dissolvedAssemblies && dissolvedAssemblies.length > 0 ? { dissolvedAssemblies } : {}),
        ...(group ? { groupSpecification: group } : {}),
      };
      return { drawing: r.drawing, report: await r.drawing.setSettings(changes) };
    } catch (e) {
      await r.drawing.dispose().catch(() => undefined);
      throw e;
    }
  }
  return r;
}

function errorOf(e: unknown): { code: string; message: string } {
  if (e && typeof e === 'object' && 'code' in e && 'detail' in e) {
    return { code: String((e as { code: string }).code), message: String((e as { detail: string }).detail) };
  }
  return { code: 'Error', message: e instanceof Error ? e.message : String(e) };
}

const SPEC_COLUMNS = ['format', 'zone', 'position', 'designation', 'name', 'quantity', 'note'] as const;

type Drawing = Remote<DrawingHandle>;
type DrawingModule = Remote<DrawingKernel>;

/** Kind of a model document from its JSON ("bendcore-assembly" or a part). */
function modelKind(text: string): 'part' | 'assembly' {
  try {
    return JSON.parse(text).format === 'bendcore-assembly' ? 'assembly' : 'part';
  } catch {
    // The kernel reports the parse error.
    return 'part';
  }
}

/** A drawing made from the model `text` named `fileName`. */
function fromModel(k: DrawingModule, text: string, fileName: string): Promise<Drawing> {
  const base = fileName.replace(/(\.part|\.assembly|\.bcpart|\.bcasm)?\.json$/i, '');
  return modelKind(text) === 'assembly'
    ? k.createFromAssembly(text, { path: fileName })
    : k.createFromPart(text, { path: fileName, properties: { name: base } });
}

export default function DrawingEditorApp({
  active = true,
  initial = null,
  initialDirty = false,
  onChange,
  onFile,
  onFault,
}: EditorHostProps = {}): JSX.Element {
  const { t } = useI18n();
  const [kernel, setKernel] = useState<WasmClient<DrawingKernel> | null>(null);
  /** The recovery after a module failure (set below; the fault listener calls the latest). */
  const recoverRef = useRef<(cause: RecoveryCause) => Promise<void>>(async () => undefined);
  useFaultReport(kernel as WasmClient<unknown> | null, (f) => void recoverRef.current({ kind: 'fault', ...f }));
  /** Kernel calls of the drawing since its base (undo history across a worker restart). */
  const journal = useRef(new EditJournal()).current;
  /** A module failure is recovered automatically once; again only after a completed operation. */
  const autoRecoverRef = useRef(true);
  /** Undo/redo state of the drawing from the last refresh (the journal's history key). */
  const historyRef = useRef<unknown>(null);
  const kernelRef = useRef(kernel);
  kernelRef.current = kernel;
  // Kernel material library: the model material and the title block "Material" (docs/ui/DRAWING_UI.md).
  const [materials, setMaterials] = useState<LibraryMaterial[]>([]);
  useEffect(() => {
    if (!kernel) return;
    let live = true;
    kernel.root.materials().then(
      (list) => live && setMaterials(list as LibraryMaterial[]),
      () => live && setMaterials([]),
    );
    return () => {
      live = false;
    };
  }, [kernel]);
  /** Serialises drawing bodies: one runs at a time, in click order. */
  const queueRef = useRef<Promise<unknown>>(Promise.resolve());
  /** Drawing and model JSON after the last completed change (cancel restores them). */
  const snapshotRef = useRef<{
    text: string;
    model: string;
    name: string;
    modelName: string;
    dissolvedAssemblies: string[];
    groupSpecification: GroupSpecificationSettings | null;
  } | null>(null);
  // Group specification of GOST 2.113 (assembly): kept beside the documents in the file.
  const groupSpecRef = useRef<GroupSpecificationSettings | null>(null);
  const savedRef = useRef<string | null>(null);
  /** The next snapshot is the saved state (a file opened with its history: replayed text may differ in key order). */
  const baselineRef = useRef(false);
  /** Dissolved sub-assemblies of the session (the drawing document does not hold them). */
  const dissolvedRef = useRef<string[]>([]);
  const hostRef = useRef({ onChange, onFile, onFault });
  hostRef.current = { onChange, onFile, onFault };
  const [notice, setNotice] = useState<string | null>(null);
  const [status, setStatus] = useState<DrawingEditorState['status']>('loading');
  const [error, setError] = useState<DrawingEditorState['error']>(null);
  const [message, setMessage] = useState(() => t('drawing.loading'));
  const drawingRef = useRef<Drawing | null>(null);
  const [desc, setDesc] = useState<DrawingDescription | null>(null);
  const [picture, setPicture] = useState<SheetPicture | null>(null);
  const [sheetId, setSheetId] = useState<string | null>(null);
  const [tool, setTool] = useState<Tool>('select');
  const [pickState, setPickState] = useState<PickState>(emptyPicks);
  const [selectedView, setSelectedView] = useState<string | null>(null);
  const [variables, setVariables] = useState<Variable[]>([]);
  // Configuration table of a part model (group drawing, GOST 2.113); null — assembly.
  const [configurations, setConfigurations] = useState<ConfigurationTableInfo | null>(null);
  const [staleness, setStaleness] = useState<StalenessReport | null>(null);
  const [report, setReport] = useState<UpdateReport | null>(null);
  const [tab, setTab] = useState<'sheet' | 'specification'>('sheet');
  const [spec, setSpec] = useState<{ table: SpecificationTable | null; reason: string | null }>({ table: null, reason: null });
  const [modelName, setModelName] = useState('');
  const canvas = useRef<SheetCanvasHandle>(null);

  // Tool options.
  const [baseStandard, setBaseStandard] = useState<StandardView>('front');
  const [toolParams, setToolParams] = useState<ToolParams>(() => defaultToolParams(t('drawing.datumDefault')));
  const [outline, setOutline] = useState<Outline>(emptyOutline);
  const [editedTable, setEditedTable] = useState<string | null>(null);
  const [auxAngle, setAuxAngle] = useState('-45');
  const [auxRotated, setAuxRotated] = useState(false);
  const [referenceOpen, setReferenceOpen] = useState(false);
  const [referenceView, setReferenceView] = useState('');
  const [modelItemsView, setModelItemsView] = useState('');
  const [referenceDiameter, setReferenceDiameter] = useState<Record<string, boolean>>({});

  useEffect(() => {
    let cancelled = false;
    let client: WasmClient<DrawingKernel> | null = null;
    loadDrawingFrom(defaultDrawingBaseUrl())
      .then((k) => {
        client = k;
        if (cancelled) {
          k.dispose();
          return;
        }
        setKernel(k);
        setStatus('ready');
        setMessage(t('drawing.ready'));
        if (initial) void openInitial(k, initial);
      })
      .catch((e) => {
        if (cancelled) return;
        setStatus('failed');
        setError(errorOf(e));
        setMessage(t('drawing.loadFailed'));
      });
    return () => {
      cancelled = true;
      drawingRef.current = null;
      client?.dispose();
    };
    // The module loads once per editor; `initial` is a mount-time choice.
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, []);

  const sheet: SheetInfo | null = desc?.sheets.find((s) => s.id === sheetId) ?? null;

  const refresh = useCallback(
    async (wantedSheet?: string | null) => {
      const d = drawingRef.current;
      if (!d) return;
      const description = await d.describe();
      const id =
        wantedSheet && description.sheets.some((s) => s.id === wantedSheet) ? wantedSheet : description.sheets[0]?.id ?? null;
      const pic = id ? await d.sheetPicture(id) : null;
      const vars = description.model.kind === 'part' ? await d.variables() : [];
      const configs = description.model.kind === 'part' ? await d.configurations() : null;
      const stale = await d.checkModel();
      let specification: { table: SpecificationTable | null; reason: string | null };
      try {
        specification = { table: await d.specification(), reason: null };
      } catch (e) {
        if (isCancelled(e)) throw e;
        specification = { table: null, reason: errorOf(e).message };
      }
      if (drawingRef.current !== d) return;
      setDesc(description);
      dissolvedRef.current = description.dissolvedAssemblies;
      groupSpecRef.current = description.groupSpecification;
      historyRef.current = description.history;
      setSheetId(id);
      setPicture(pic);
      setVariables(vars);
      setConfigurations(configs);
      setStaleness(stale);
      setSpec(specification);
    },
    [],
  );

  /** Snapshot of the drawing and its model after a completed change; reported as a draft. */
  const takeSnapshot = useCallback(async (d: Drawing) => {
    const [text, model] = await Promise.all([d.save(), d.saveModel()]);
    if (drawingRef.current !== d) return;
    const names = namesRef.current;
    const dissolvedAssemblies = dissolvedRef.current;
    const groupSpecification = groupSpecRef.current;
    snapshotRef.current = { text, model, name: names.drawing, modelName: names.model, dissolvedAssemblies, groupSpecification };
    const file = packDrawingFile({ drawing: text, model, modelName: names.model, dissolvedAssemblies, groupSpecification: groupSpecification ?? undefined });
    if (baselineRef.current) {
      baselineRef.current = false;
      savedRef.current = savedKey(text, dissolvedAssemblies, groupSpecification);
    }
    journal.commit(file, JSON.stringify(historyRef.current));
    hostRef.current.onChange?.(
      { kind: 'drawing', name: names.drawing, text: file, journal: packJournal(journal.record(), file) },
      savedKey(text, dissolvedAssemblies, groupSpecification) !== savedRef.current,
    );
  }, []);
  /** File name of the drawing (.bcdrw.json) and of the model it was made from. */
  const namesRef = useRef({ drawing: '', model: '' });

  // Runs a kernel action; any failure is shown in the status line and the page is refreshed.
  const sheetIdRef = useRef(sheetId);
  sheetIdRef.current = sheetId;

  const run = useCallback(
    (label: string, action: (d: Drawing) => unknown, keepPicks = false): Promise<boolean> => {
      const task = queueRef.current.then(async () => {
        const d = drawingRef.current;
        if (!d) return false;
        let next = sheetIdRef.current;
        let ok = true;
        try {
          const result = (await action(d)) as { warnings?: string[]; switchTo?: string } | undefined;
          if (result && typeof result.switchTo === 'string') next = result.switchTo;
          setError(null);
          const warnings = result && Array.isArray(result.warnings) && result.warnings.length ? ` (${result.warnings.join('; ')})` : '';
          setMessage(label + warnings);
        } catch (e) {
          if (isCancelled(e) || drawingRef.current !== d) return false;
          setError(errorOf(e));
          setMessage(t('drawing.failedAction', { action: label }));
          ok = false;
        }
        if (!keepPicks) setPickState(emptyPicks);
        try {
          await refresh(next);
          if (ok) {
            await takeSnapshot(d);
            autoRecoverRef.current = true;
          }
        } catch (e) {
          if (!isCancelled(e)) setError(errorOf(e));
        }
        return ok;
      });
      queueRef.current = task.catch(() => undefined);
      return task;
    },
    [refresh, takeSnapshot],
  );

  /**
   * Makes `make`'s drawing the current one; `saved` is the drawing document JSON of the file it was
   * opened from (null: not saved yet). `name` is the drawing file name, `model` the model's.
   */
  const openDrawing = async (
    make: (k: DrawingModule) => Promise<Drawing>,
    name: string,
    model: string,
    saved: string | null = null,
    k: DrawingModule | undefined = kernel?.root,
    journalFrom: JournalRecord | null = null,
  ): Promise<boolean> => {
    if (!k) return false;
    try {
      const d = await make(k);
      const old = drawingRef.current;
      if (old) void old.dispose().catch(() => undefined);
      // The journal starts at the next snapshot (a new drawing), or continues `journalFrom`.
      if (journalFrom) journal.adopt(journalFrom);
      else journal.restart();
      drawingRef.current = journal.track(d, READ_ONLY_METHODS.drawing);
      savedRef.current = saved;
      namesRef.current = { drawing: name, model };
      setModelName(model);
      setReport(null);
      setSelectedView(null);
      setPickState(emptyPicks);
      setTool('select');
      setError(null);
      setMessage(t('drawing.opened', { name }));
      await run(t('drawing.opened', { name }), () => undefined);
      return true;
    } catch (e) {
      if (isCancelled(e)) return false;
      setError(errorOf(e));
      setMessage(t('drawing.openFailed', { name }));
      return false;
    }
  };

  /** Opens drawing file content: the drawing on its embedded model, with the load report. */
  const openContent = async (content: DrawingFileContent, name: string, saved: boolean, k?: DrawingModule): Promise<boolean> => {
    const loaded: { report: UpdateReport | null } = { report: null };
    const ok = await openDrawing(
      async (m) => {
        const r = await loadWithSettings(m, content.drawing, content.model, content.dissolvedAssemblies, content.groupSpecification);
        loaded.report = r.report;
        return r.drawing;
      },
      name,
      content.modelName,
      saved ? savedKey(content.drawing, content.dissolvedAssemblies ?? [], content.groupSpecification) : null,
      k,
    );
    if (loaded.report) setReport(loaded.report);
    return ok;
  };

  const fileError = (e: DrawingFileError) =>
    setError({ code: 'InvalidInput', message: e.code === 'needsModel' ? t('drawing.file.needsModel') : e.detail });

  /** Document given by the shell: a model to draw, or a drawing file. */
  const openInitial = async (client: WasmClient<DrawingKernel>, file: DocumentFile) => {
    const k = client.root;
    const stored = file.kind === 'drawing' && file.journal ? unpackJournal(file.journal, file.text) : null;
    if (stored) {
      // A draft or a file with its edit journal: rebuilt with the undo history (or loaded from its text).
      let first: WasmClient<DrawingKernel> | null = client;
      const source = file.journalFromFile ? 'file' : 'draft';
      try {
        const r = await recoverDocument(stored, file.text, drawingRecovery(async () => {
          const c = first ?? (await loadDrawingFrom(defaultDrawingBaseUrl()));
          first = null;
          return c;
        }));
        if (r.client !== client) setKernel(r.client);
        const doc = r.doc;
        const content = unpackDrawingFile(file.text);
        if (!content.ok) {
          fileError(content.error);
          return;
        }
        if (doc) {
          const saved = file.journalFromFile ? savedKey(content.content.drawing, content.content.dissolvedAssemblies ?? [], content.content.groupSpecification) : null;
          baselineRef.current = saved !== null;
          await openDrawing(async () => doc, file.name, content.content.modelName, saved, r.client.root, r.outcome.kind === 'history' ? stored : null);
          setNotice(draftRestoreNotice(t, r.outcome, source));
          if (file.journalFromFile) hostRef.current.onFile?.({ ...file, journal: undefined });
        }
      } catch (e) {
        if (isCancelled(e)) return;
        setError(errorOf(e));
        setMessage(t('drawing.openFailed', { name: file.name }));
        if (isModuleFault(e)) hostRef.current.onFault?.({ module: 'drawing', code: errorOf(e).code, detail: errorOf(e).message, recovering: false });
      }
      return;
    }
    if (file.kind === 'drawing') {
      const r = unpackDrawingFile(file.text);
      if (!r.ok) {
        fileError(r.error);
        return;
      }
      const ok = await openContent(r.content, file.name, !initialDirty, k);
      if (ok && !initialDirty) hostRef.current.onFile?.(file);
      if (ok && file.historyIgnored !== undefined) setNotice(t('history.ignored', { reason: file.historyIgnored }));
    } else {
      // A new drawing of a part or an assembly document.
      await openDrawing((m) => fromModel(m, file.text, file.name), drawingFileName(file.name), file.name, null, k);
    }
  };

  const onOpenModel = async (files: FileList | null) => {
    if (!files || files.length === 0) return;
    const file = files[0];
    const text = stripHistory(await file.text());
    await openDrawing((k) => fromModel(k, text, file.name), drawingFileName(file.name), file.name);
  };

  /** A drawing file (.bcdrw.json), or an older drawing document chosen with its model file. */
  const onOpenDrawing = async (files: FileList | null) => {
    if (!files || files.length === 0) return;
    const opened = await Promise.all(Array.from(files).map(async (f) => documentFromFileText('drawing', f.name, await f.text())));
    const texts = opened.map((f) => ({ name: f.name, text: f.text }));
    if (opened.length === 1 && opened[0].journal && kernel) {
      // A drawing file with its undo history.
      await openInitial(kernel, opened[0]);
      return;
    }
    const r = readDrawingFiles(texts);
    if (!r.ok) {
      fileError(r.error);
      return;
    }
    const ok = await openContent(r.content, r.name, !r.migrated);
    if (!ok) return;
    if (r.migrated) setMessage(t('drawing.file.migrated', { name: r.name }));
    else hostRef.current.onFile?.({ kind: 'drawing', name: r.name, text: packDrawingFile(r.content) });
  };

  /**
   * Replaces the model of the drawing by a newer file of it: the drawing is loaded on that model
   * (DrawingKernel.load), the report lists the changed and dangling dimensions.
   */
  const onReplaceModel = async (files: FileList | null) => {
    const d = drawingRef.current;
    if (!files || files.length === 0 || !d) return;
    const file = files[0];
    const model = stripHistory(await file.text());
    const drawingText = await d.save();
    const groupSpecification = groupSpecRef.current ?? undefined;
    if (await openContent({ drawing: drawingText, model, modelName: file.name, dissolvedAssemblies: dissolvedRef.current, groupSpecification }, namesRef.current.drawing, false)) {
      setMessage(t('drawing.file.modelReplaced', { name: file.name }));
    }
  };

  // DXF underlay of the current sheet (docs/ui/DRAWING_UI.md, "Подложка DXF"): the file is read
  // by the kernel; scale 1, centred in the frame; the counts and DXF warnings go to the status line.
  const onImportUnderlay = async (files: FileList | null) => {
    const sid = sheetIdRef.current;
    if (!files || files.length === 0 || !sid) return;
    const file = files[0];
    const bytes = new Uint8Array(await file.arrayBuffer());
    await run(t('drawing.underlay.imported', { name: file.name }), async (d) => {
      const r = await d.addUnderlay(sid, bytes, { source: file.name });
      const counts = Object.entries(r.counts)
        .map(([k, n]) => `${k} × ${n}`)
        .join(', ');
      const skipped = Object.entries(r.skipped).map(([k, n]) => `${k} × ${n}`);
      const notes = [t('drawing.underlay.counts', { counts }), ...(skipped.length ? [t('drawing.underlay.skipped', { list: skipped.join(', ') })] : []), ...r.dxfWarnings];
      return { ...r, warnings: [...notes, ...r.warnings] };
    });
  };

  const onSave = async () => {
    const d = drawingRef.current;
    if (!d || !desc) return;
    try {
      const designation = sheet?.titleShown?.designation?.trim() ?? '';
      const [text, model] = await Promise.all([d.save(), d.saveModel()]);
      // Latin letters: Chromium replaces a download name with Cyrillic by "download".
      const base = designation || drawingFileName(namesRef.current.drawing).slice(0, -DRAWING_FILE_EXTENSION.length);
      const name = downloadName(base, '', DRAWING_FILE_EXTENSION.slice(1));
      const dissolvedAssemblies = dissolvedRef.current;
      const groupSpecification = groupSpecRef.current;
      const fileText = packDrawingFile({ drawing: text, model, modelName: namesRef.current.model, dissolvedAssemblies, groupSpecification: groupSpecification ?? undefined });
      journal.commit(fileText, JSON.stringify(historyRef.current));
      const saved = saveDocument('drawing', name, fileText, journal);
      download(saved.fileText, name, 'application/json');
      savedRef.current = savedKey(text, dissolvedAssemblies, groupSpecification);
      namesRef.current = { ...namesRef.current, drawing: name };
      hostRef.current.onFile?.(saved.file);
      hostRef.current.onChange?.(saved.file, false);
      setMessage(t('drawing.file.saved', { name }));
      setNotice(historySkipNotice(t, saved.skip));
    } catch (e) {
      if (!isCancelled(e)) setError(errorOf(e));
    }
  };

  /**
   * How the recovery loads a drawing from its file text (drawing, model and settings) and reads
   * it back (src/ui/worker/recovery.ts).
   */
  const drawingRecovery = (start: () => Promise<WasmClient<DrawingKernel>>): RecoveryEditor<WasmClient<DrawingKernel>, Drawing> => ({
    start,
    load: async (client, text) => {
      const r = unpackDrawingFile(text);
      if (!r.ok) throw new Error(r.error.detail);
      const c = r.content;
      return (await loadWithSettings(client.root, c.drawing, c.model, c.dissolvedAssemblies, c.groupSpecification)).drawing;
    },
    current: async (d, target) => {
      const r = unpackDrawingFile(target);
      const [text, model, description] = await Promise.all([d.save(), d.saveModel(), d.describe()]);
      const snapshot = packDrawingFile({
        drawing: text,
        model,
        modelName: r.ok ? r.content.modelName : namesRef.current.model,
        dissolvedAssemblies: description.dissolvedAssemblies,
        groupSpecification: description.groupSpecification ?? undefined,
      });
      return { snapshot, history: JSON.stringify(description.history) };
    },
    dispose: (d) => d.dispose(),
  });

  /**
   * After a cancel (e.g. a long HLR; the worker is terminated) or a module failure: a new worker,
   * the drawing rebuilt from the journal with its undo history, or loaded from the last snapshot
   * with its model. Not restored: the interrupted operation (its calls are listed in the notice),
   * the report of an update from the model.
   */
  const recover = async (cause: RecoveryCause) => {
    const old = kernelRef.current;
    if (!old) return;
    // Calls in flight in the worker, also queries and calls on the module object (e.g. loadDocument).
    const inFlight = old.pendingCalls().map((c) => c.method);
    if (cause.kind === 'cancel') old.cancel(t('drawing.cancelledByUser'));
    const record = journal.record();
    const lost = [...journal.lost(), ...inFlight];
    const snap = snapshotRef.current;
    const snapText = snap
      ? packDrawingFile({ drawing: snap.text, model: snap.model, modelName: snap.modelName, dissolvedAssemblies: snap.dissolvedAssemblies, groupSpecification: snap.groupSpecification ?? undefined })
      : null;
    const saved = savedRef.current;
    // Calls failing with the old worker now end quietly (their run() sees another drawing).
    drawingRef.current = null;
    setKernel(null);
    setStatus('loading');
    queueRef.current = Promise.resolve();
    if (cause.kind === 'fault') {
      const info = { module: cause.module, code: cause.code, detail: cause.detail };
      if (!autoRecoverRef.current) {
        setStatus('failed');
        setError({ code: cause.code, message: recoveryFailedNotice(t, cause, t('recovery.repeated')) });
        hostRef.current.onFault?.({ ...info, recovering: false });
        return;
      }
      autoRecoverRef.current = false;
      hostRef.current.onFault?.({ ...info, recovering: true });
    }
    try {
      const r = await recoverDocument(record, snapText, drawingRecovery(() => loadDrawingFrom(defaultDrawingBaseUrl())));
      setKernel(r.client);
      setStatus('ready');
      const doc = r.doc;
      if (doc && snap) {
        await openDrawing(async () => doc, snap.name, snap.modelName, saved, r.client.root, r.outcome.kind === 'history' ? record : null);
      } else {
        setDesc(null);
        setPicture(null);
      }
      setNotice(recoveryNotice(t, cause, r.outcome, lost));
    } catch (e) {
      setStatus('failed');
      setError({ code: cause.kind === 'cancel' ? 'Cancelled' : cause.code, message: recoveryFailedNotice(t, cause, errorOf(e).message) });
      if (cause.kind === 'fault') hostRef.current.onFault?.({ module: cause.module, code: cause.code, detail: cause.detail, recovering: false });
    }
  };
  recoverRef.current = recover;

  const onExport = async (format: 'pdf' | 'dxf' | 'svg') => {
    const d = drawingRef.current;
    if (!d || !sheet) return;
    try {
      await queueRef.current;
      const designation = sheet.titleShown?.designation ?? '';
      if (format === 'pdf') {
        download(await d.exportPdf(), downloadName(designation, '', 'pdf'), 'application/pdf');
      } else {
        const bytes = await d.exportSheet(sheet.id, format);
        download(bytes, downloadName(designation, `_${sheet.id}`, format), format === 'dxf' ? 'application/dxf' : 'image/svg+xml');
      }
      setError(null);
      setMessage(t('drawing.exported', { format: format.toUpperCase() }));
    } catch (e) {
      if (isCancelled(e)) return;
      setError(errorOf(e));
      setMessage(t('drawing.exportFailed', { format: format.toUpperCase() }));
    }
  };

  /** The current sheet alone as a 1:1 PDF (page = sheet format) for printing. */
  const onExportSheetPdf = async () => {
    const d = drawingRef.current;
    if (!d || !sheet) return;
    try {
      await queueRef.current;
      download(await d.exportSheet(sheet.id, 'pdf'), downloadName(sheet.titleShown?.designation ?? '', `_${sheet.id}`, 'pdf'), 'application/pdf');
      setError(null);
      setMessage(t('drawing.exported', { format: 'PDF' }));
    } catch (e) {
      if (isCancelled(e)) return;
      setError(errorOf(e));
    }
  };

  // ---- tools (src/ui/drawing/tools): the editor keeps the state, the active tool reacts to it

  const toolCtx: ToolContext = {
    t,
    sheetId: sheetId ?? '',
    picture,
    params: toolParams,
    setParams: (patch) => setToolParams((prev) => ({ ...prev, ...patch })),
    pickState,
    outline,
    setOutline,
    viewBreaks: (view) => sheet?.views.find((v) => v.id === view)?.breaks ?? [],
    setMessage,
    run,
  };
  const toolCtxRef = useRef(toolCtx);
  toolCtxRef.current = toolCtx;

  const onEdgeClick = (pick: EdgePick) => {
    const next = addPick(pickState, tool, pick);
    if (next.message) setMessage(t(next.message));
    if (next.ready) {
      if (sheetId && next.picks.length > 0) TOOLS[tool].createFromPicks?.(toolCtx, next);
    } else {
      setPickState(next);
    }
  };

  useEffect(() => {
    const onKey = (e: KeyboardEvent) => {
      if ((e.target as HTMLElement)?.tagName === 'INPUT' || (e.target as HTMLElement)?.tagName === 'TEXTAREA') return;
      if (e.key === 'Escape') {
        setPickState(emptyPicks);
        setTool('select');
      } else if (e.key === 'Enter') {
        TOOLS[tool].onEnter?.(toolCtxRef.current);
      }
    };
    window.addEventListener('keydown', onKey);
    return () => window.removeEventListener('keydown', onKey);
  }, [tool]);

  const onSheetClick = (p: Point, view: PictureView | null, snap?: Snap | null) => {
    if (!sheetId) return;
    TOOLS[tool].onSheetClick?.(toolCtx, p, view, snap);
  };

  const switchTool = (next: Tool) => {
    setTool(next);
    setPickState(emptyPicks);
    setOutline(emptyOutline);
  };

  const onUndoRedo = (undo: boolean) => {
    if (!drawingRef.current) return;
    const history = desc?.history;
    if (undo ? !history?.canUndo : !history?.canRedo) return;
    let label = '';
    void run(t(undo ? 'drawing.done.undo' : 'drawing.done.redo', { label: '' }), async (d) => {
      const r = undo ? await d.undo() : await d.redo();
      label = r.label;
      return r;
    }).then((ok) => {
      if (ok) setMessage(t(undo ? 'drawing.done.undo' : 'drawing.done.redo', { label }));
    });
  };

  /** Prints the current sheet at 1:1: the kernel's SVG in a document with @page = sheet format. */
  const onPrint = async () => {
    const d = drawingRef.current;
    if (!d || !sheet) return;
    try {
      await queueRef.current;
      const bytes = await d.exportSheet(sheet.id, 'svg');
      const svg = new TextDecoder().decode(bytes);
      const w = sheet.width ?? picture?.width ?? 0;
      const h = sheet.height ?? picture?.height ?? 0;
      const html = printDocument(svg, w, h, sheet.titleShown?.designation || 'bendcore', {
        family: FONT_FAMILY,
        url: new URL(FONT_FILE, defaultDrawingBaseUrl()).href,
      });
      printHtml(html);
      setError(null);
      setMessage(t('drawing.done.printed', { sheet: sheet.id, width: w, height: h }));
    } catch (e) {
      if (isCancelled(e)) return;
      setError(errorOf(e));
    }
  };

  const onUpdate = () => {
    let r: UpdateReport | null = null;
    void run(t('drawing.done.update'), async (d) => {
      r = await d.updateFromModel();
      setReport(r);
    }).then((ok) => {
      const rep = r as UpdateReport | null;
      if (!ok || !rep) return;
      setMessage(
        rep.modelChanged
          ? t('drawing.done.updated', { revision: rep.revision, stale: rep.stale.length, dangling: rep.dangling.length })
          : t('drawing.done.modelSame'),
      );
    });
  };

  useHotkeys(active, {
    undo: () => onUndoRedo(true),
    redo: () => onUndoRedo(false),
    save: () => void onSave(),
    open: () => openDrawingInput.current?.click(),
    escape: () => {
      setTool('select');
      setPickState(emptyPicks);
      setOutline(emptyOutline);
      setSelectedView(null);
    },
    delete: () => {
      const id = selectedView;
      const sid = sheetIdRef.current;
      if (!id || !sid) return;
      void run(t('drawing.done.viewRemoved'), async (d) => {
        await d.removeView(sid, id);
        setSelectedView(null);
      });
    },
  });
  const openDrawingInput = useRef<HTMLInputElement | null>(null);

  // State for tests.
  useEffect(() => {
    window.bendcoreDrawingEditorIdle = () => waitIdle(() => [kernelRef.current]);
    return () => {
      delete window.bendcoreDrawingEditorIdle;
    };
  }, []);
  useEffect(() => {
    window.bendcoreDrawingEditor = {
      status,
      error,
      message,
      sheet: sheetId,
      tool,
      description: desc,
      staleness,
      report,
      picks: pickState.picks,
    };
  }, [status, error, message, sheetId, tool, desc, staleness, report, pickState]);

  const hasBase = !!sheet?.views.some((v) => v.kind === 'base');
  // Positions of the specification and the balloons that show them on this sheet.
  const specPositions = (spec.table?.sections ?? []).flatMap((s) => s.items.filter((i) => i.position > 0).map((i) => i.position));
  const balloonCount = (position: number) => (sheet?.balloons ?? []).filter((b) => b.text === String(position)).length;
  const missingPositions = specPositions.filter((p) => balloonCount(p) === 0);
  const subassemblies = desc?.model.kind === 'assembly' ? subassemblyRows(spec.table, desc.dissolvedAssemblies) : [];
  const selected = sheet?.views.find((v) => v.id === selectedView) ?? null;
  const drawing = drawingRef.current;
  // Draggable points: dimension texts and the shelves of manual and automatic positions.
  const handles: Handle[] = [
    ...(sheet?.dimensions ?? []).filter((d) => d.state === 'ok' && d.labelPosition).map((d) => ({ kind: 'dimension' as const, id: d.id, at: d.labelPosition! })),
    ...(sheet?.positions ?? []).filter((b) => b.state === 'ok' && b.shelf).map((b) => ({ kind: 'balloon' as const, id: b.id, at: b.shelf! })),
    ...(sheet?.balloons ?? [])
      .filter((b) => b.id === null && b.view)
      .map((b) => ({ kind: 'autoBalloon' as const, id: `${b.view}-${b.definition}`, at: b.at, view: b.view!, definition: b.definition })),
    // Free axes and free hatching contours are tied to the sheet by their points only: the points are dragged.
    ...(sheet?.centerItems ?? []).flatMap((c) => (c.state === 'ok' ? (c.points ?? []) : []).map((at, index) => ({ kind: 'centerEnd' as const, id: c.id, at, index }))),
    ...(sheet?.areaHatches ?? []).flatMap((a) => (a.state === 'ok' ? (a.points ?? []) : []).map((at, index) => ({ kind: 'hatchVertex' as const, id: a.id, at, index }))),
    // Free geometry of the sheet: the points that do not follow the model are dragged (a bound point follows the model).
    ...(sheet?.sheetShapes ?? []).flatMap((h) =>
      (h.state === 'ok' ? h.points : []).flatMap((at, index) => (h.anchored[index] ? [] : [{ kind: 'shapePoint' as const, id: h.id, at, index }])),
    ),
  ];
  const onMoveHandle = (h: Handle, x: number, y: number) => {
    const sid = sheetIdRef.current;
    if (!sid) return;
    if (h.kind === 'dimension') run(t('drawing.done.dimMoved'), (d) => d.moveDimension(sid, h.id, x, y));
    else if (h.kind === 'centerEnd') run(t('drawing.done.centerMoved'), (d) => d.setCenterItem(sid, h.id, { point: { index: h.index === 1 ? 1 : 0, at: [x, y] } }));
    else if (h.kind === 'shapePoint') run(t('drawing.done.shapeMoved'), (d) => d.setSheetShape(sid, h.id, { point: { index: h.index ?? 0, at: [x, y] } }));
    else if (h.kind === 'hatchVertex') run(t('drawing.done.areaHatchMoved'), (d) => d.setAreaHatch(sid, h.id, { point: { index: h.index ?? 0, at: [x, y] } }));
    else if (h.kind === 'autoBalloon') run(t('drawing.done.balloonMoved'), (d) => d.setAutoBalloon(sid, h.view!, h.definition!, { at: [x, y] }));
    else run(t('drawing.done.balloonMoved'), (d) => d.setBalloon(sid, h.id, { at: [x, y] }));
  };
  const history = desc?.history;

  const arrangeDimensions = () => {
    if (!sheet || !selected) return;
    const sid = sheet.id;
    const vid = selected.id;
    run(t('drawing.done.dimsArranged'), async (d) => {
      const r = await d.arrangeDimensions(sid, vid);
      const left = r.crossings + r.collisions;
      return { ...r, warnings: left > 0 ? [...r.warnings, t('drawing.arrangeLeft', { count: left })] : r.warnings };
    });
  };
  const arrangeBalloons = () => {
    if (!sheet) return;
    const sid = sheet.id;
    run(t('drawing.done.balloonsArranged'), async (d) => {
      const r = await d.arrangeBalloons(sid);
      const notes = r.views.flatMap((v) => [
        ...(v.ordered ? [] : [t('drawing.balloonsUnordered', { view: v.view })]),
        ...(v.crossings > 0 ? [t('drawing.balloonsCrossing', { view: v.view, count: v.crossings })] : []),
      ]);
      return { ...r, warnings: [...r.warnings, ...notes] };
    });
  };
  const ribbon = drawingRibbon(
    t,
    {
      kernel: Boolean(kernel),
      drawing: Boolean(drawing && sheet),
      tool,
      canUndo: Boolean(history?.canUndo),
      canRedo: Boolean(history?.canRedo),
      undoLabel: history?.undoLabel ?? '',
      redoLabel: history?.redoLabel ?? '',
      hasBase,
      assembly: desc?.model.kind === 'assembly',
      auxiliaryReady: auxAngle.trim() !== '' && Number.isFinite(Number(auxAngle.replace(',', '.'))),
      canArrangeDimensions: Boolean(sheet && selected && sheet.dimensions.some((x) => x.view === selected.id)),
      canArrangeBalloons: desc?.model.kind === 'assembly' && (sheet?.balloons ?? []).length > 0,
      referenceOpen,
      hasFlat: Boolean(sheet?.views.some((v) => v.kind === 'flat')),
      hasBendTable: Boolean(sheet?.bendTable),
      hasSelectedView: Boolean(selected),
      modelChanged: Boolean(staleness?.modelChanged),
      picture: Boolean(picture),
      tab,
    },
    {
      openModel: (e) => void onOpenModel(e.target.files),
      openDrawing: (e) => void onOpenDrawing(e.target.files),
      openDrawingRef: openDrawingInput,
      replaceModel: (e) => void onReplaceModel(e.target.files),
      importUnderlay: (e) => {
        void onImportUnderlay(e.target.files);
        e.target.value = '';
      },
      save: () => void onSave(),
      undo: () => onUndoRedo(true),
      redo: () => onUndoRedo(false),
      setTool: switchTool,
      baseStandard: () => (
        <select value={baseStandard} aria-label={t('ribbon.tip.baseView')} disabled={!drawing || hasBase} onChange={(e) => setBaseStandard(e.target.value as StandardView)}>
          {STANDARD_VIEWS.map((v) => (
            <option key={v} value={v}>{t('drawing.viewOf', { side: t(`drawing.side.${v}`) })}</option>
          ))}
        </select>
      ),
      addBase: () => sheet && run(t('drawing.done.baseView'), (d) => d.addView(sheet.id, { kind: 'base', standard: baseStandard })),
      addProjected: (side) =>
        sheet && run(t('drawing.done.projected', { side: t(`drawing.side.${side}`) }), (d) => d.addView(sheet.id, { kind: 'projected', standard: side })),
      addAxonometric: (kind) => sheet && run(t(kind === 'isometric' ? 'drawing.done.isometric' : 'drawing.done.dimetric'), (d) => d.addView(sheet.id, { kind: 'axonometric', axonometry: kind })),
      auxiliaryFields: () => (
        <>
          <label title={t('drawing.auxiliaryHint')}>
            {t('drawing.auxiliaryAngle')}
            <input value={auxAngle} size={4} onChange={(e) => setAuxAngle(e.target.value)} data-testid="aux-angle" disabled={!drawing || !hasBase} />
          </label>
          <label className="dr-check">
            <input type="checkbox" checked={auxRotated} onChange={(e) => setAuxRotated(e.target.checked)} data-testid="aux-rotated" disabled={!drawing || !hasBase} />
            {t('drawing.auxiliaryRotated')}
          </label>
        </>
      ),
      addAuxiliary: () => {
        if (!sheet) return;
        const parent = auxiliaryParent(sheet.views, selectedView);
        const arrowAngle = Number(auxAngle.replace(',', '.'));
        const rotated = auxRotated;
        void run(t('drawing.done.auxiliary', { id: parent ?? '' }), (d) => d.addView(sheet.id, { kind: 'auxiliary', parent: parent ?? undefined, arrowAngle, rotated }));
      },
      addFlat: () => sheet && run(t('drawing.done.flat'), (d) => d.addView(sheet.id, { kind: 'flat' })),
      addBendTable: () => {
        const flat = sheet?.views.find((v) => v.kind === 'flat');
        if (sheet && flat) run(t('drawing.done.bendTable'), (d) => d.setBendTable(sheet.id, flat.id));
      },
      addHoleNotes: () => sheet && selected && run(t('drawing.done.holeNotes'), (d) => d.addHoleNotes(sheet.id, selected.id, {})),
      addHoleTable: () => sheet && selected && run(t('drawing.done.holeTable'), (d) => d.addHoleTable(sheet.id, selected.id, {})),
      update: onUpdate,
      fit: () => canvas.current?.fit(),
      arrangeDimensions,
      arrangeBalloons,
      toggleReference: () => setReferenceOpen((o) => !o),
      showTab: setTab,
      exportFile: (format) => void onExport(format),
      exportSheetPdf: () => void onExportSheetPdf(),
      print: () => void onPrint(),
    },
  );

  return (
    <div className="dr-root">
      <Ribbon title={t('drawing.title')} testId="drawing-ribbon" quick={ribbon.quick} tabs={ribbon.tabs} status={<BusyIndicator client={kernel} onCancel={() => void recover({ kind: 'cancel' })} />} />

      <div className="dr-main">
        <aside className="dr-left">
          {sheet && desc && drawing && (
            <>
              <h2>{t('drawing.sheets')}</h2>
              <div className="dr-sheet-tabs">
                {desc.sheets.map((s) => (
                  <button key={s.id} className={s.id === sheetId ? 'dr-active' : ''} onClick={() => refresh(s.id)}>
                    {s.id} · {s.name}
                  </button>
                ))}
                <button onClick={() => run(t('drawing.done.sheetAdded'), async (d) => ({ switchTo: await d.addSheet({}) }))} title={t('drawing.addSheet')} data-testid="add-sheet">+</button>
              </div>
              <div className="dr-row">
                <label title={t('drawing.sheetFormatHint')}>
                  {t('drawing.format')}
                  <select
                    value={sheetFormatValue(sheet.format, sheet.multiplier ?? 1)}
                    data-testid="sheet-format"
                    onChange={(e) => {
                      const f = sheetFormatOf(e.target.value);
                      if (!f) return;
                      run(t('drawing.done.format'), (d) => d.setSheet(sheet.id, { format: f.format, multiplier: f.multiplier }));
                    }}
                  >
                    {SHEET_FORMATS.map((f) => {
                      const base = t(`drawing.sheetFormat.${f.format}` as MessageKey);
                      const name = f.multiplier === 1 ? base : t('drawing.sheetFormat.multiple', { base, n: f.multiplier });
                      return (
                        <option key={f.value} value={f.value}>
                          {t('drawing.sheetFormatOption', { name, w: f.size[0], h: f.size[1] })}
                        </option>
                      );
                    })}
                  </select>
                </label>
                <label>
                  <select
                    value={sheet.orientation}
                    data-testid="sheet-orientation"
                    onChange={(e) => {
                      const orientation = e.target.value as SheetInfo['orientation'];
                      run(t('drawing.done.orientation'), (d) => d.setSheet(sheet.id, { orientation }));
                    }}
                  >
                    <option value="landscape">{t('drawing.landscape')}</option>
                    <option value="portrait">{t('drawing.portrait')}</option>
                  </select>
                </label>
                <label>
                  {t('drawing.scale')}
                  <select
                    value={sheet.scale ? sheet.scale.ratio.join(':') : ''}
                    data-testid="sheet-scale"
                    onChange={(e) => {
                      const scale = scaleOf(e.target.value);
                      run(t('drawing.done.sheetScale'), (d) => d.setSheet(sheet.id, { scale }));
                    }}
                  >
                    <option value="">{t('drawing.scaleAuto', { scale: sheet.computedScale?.label ?? '' })}</option>
                    {SCALES.map((s) => (
                      <option key={s.join(':')} value={s.join(':')}>{scaleText(s)}</option>
                    ))}
                  </select>
                </label>
              </div>
              <div className="dr-row">
                <label title={t('drawing.textFontHint')}>
                  {t('drawing.textFont')}
                  <select
                    value={desc.textFont}
                    data-testid="text-font"
                    onChange={(e) => {
                      const textFont = e.target.value;
                      if (!isTextFont(textFont)) return;
                      run(t('drawing.done.textFont', { font: t(`drawing.textFont.${textFont}`) }), (d) => d.setSettings({ textFont }));
                    }}
                  >
                    {TEXT_FONTS.map((f) => (
                      <option key={f} value={f}>{t(`drawing.textFont.${f}`)}</option>
                    ))}
                  </select>
                </label>
              </div>
              <div className="dr-row">
                <label title={t('drawing.sheetStyleHint')}>
                  {t('drawing.sheetStyle')}
                  <select
                    value={desc.sheetStyle}
                    data-testid="sheet-style"
                    onChange={(e) => {
                      const sheetStyle = e.target.value;
                      if (!isSheetStyle(sheetStyle)) return;
                      run(t('drawing.done.sheetStyle', { style: t(`drawing.sheetStyle.${sheetStyle}`) }), (d) => d.setSettings({ sheetStyle }));
                    }}
                  >
                    {SHEET_STYLES.map((f) => (
                      <option key={f} value={f}>{t(`drawing.sheetStyle.${f}`)}</option>
                    ))}
                  </select>
                </label>
                <label title={t('drawing.projectionHint')}>
                  {t('drawing.projection')}
                  <select
                    value={desc.projection}
                    data-testid="projection-method"
                    onChange={(e) => {
                      const projection = e.target.value;
                      if (!isProjectionMethod(projection)) return;
                      run(t('drawing.done.projection', { method: t(`drawing.projection.${projection}`) }), (d) => d.setSettings({ projection }));
                    }}
                  >
                    {PROJECTION_METHODS.map((f) => (
                      <option key={f} value={f}>{t(`drawing.projection.${f}`)}</option>
                    ))}
                  </select>
                </label>
              </div>
              <div className="dr-row">
                <label className="dr-check" title={t('drawing.zonesHint')}>
                  <input
                    type="checkbox"
                    checked={!!desc.zones?.enabled}
                    data-testid="sheet-zones"
                    onChange={() => {
                      const enabled = !desc.zones?.enabled;
                      run(t(enabled ? 'drawing.done.zones' : 'drawing.done.zonesOff'), (d) => d.setSettings({ zones: { enabled } }));
                    }}
                  />
                  {t('drawing.zones')}
                </label>
                {desc.zones?.enabled && (
                  <label>
                    {t('drawing.zoneField')}
                    <select
                      value={String(desc.zones.fieldLength)}
                      data-testid="sheet-zone-length"
                      onChange={(e) => {
                        const fieldLength = Number(e.target.value);
                        run(t('drawing.done.zoneField', { length: fieldLength }), (d) => d.setSettings({ zones: { fieldLength } }));
                      }}
                    >
                      {[25, 50, 75].map((l) => (
                        <option key={l} value={String(l)}>{l}</option>
                      ))}
                    </select>
                  </label>
                )}
              </div>
              {desc.sheets.length > 1 && (
                <button onClick={() => run(t('drawing.done.sheetRemoved'), (d) => d.removeSheet(sheet.id))}>{t('drawing.removeSheet', { id: sheet.id })}</button>
              )}

              <h2>{t('drawing.views')}</h2>
              <ul className="dr-list" data-testid="view-list">
                {sheet.views.map((v) => (
                  <li key={v.id} className={v.id === selectedView ? 'dr-selected' : ''} onClick={() => setSelectedView(v.id)}>
                    <span>{v.id}</span> {t(`drawing.viewKind.${v.kind}`)}
                    {v.label ? ` ${v.kind === 'auxiliary' && v.rotationDeg ? t('drawing.viewRotatedLabel', { letter: v.label }) : v.label}` : ''}{' '}
                    <span className="dr-muted">{v.computedScale?.label}</span>
                  </li>
                ))}
              </ul>
              {selected && (
                <div className="dr-box" data-testid="view-properties">
                  <div>
                    {selected.id}: {t(`drawing.viewKind.${selected.kind}`)}
                    {selected.inGroup ? t('drawing.inGroup') : ''}
                  </div>
                  {!selected.inGroup && (
                    <label>
                      {t('drawing.viewScale')}
                      <select
                        data-testid="view-scale"
                        value={selected.scale ? selected.scale.ratio.join(':') : ''}
                        onChange={(e) => {
                          const scale = scaleOf(e.target.value);
                          run(t('drawing.done.viewScale'), (d) => d.setView(sheet.id, selected.id, { scale }));
                        }}
                      >
                        <option value="">{t('drawing.scaleAuto', { scale: selected.computedScale?.label ?? '' })}</option>
                        {SCALES.map((s) => (
                          <option key={s.join(':')} value={s.join(':')}>{scaleText(s)}</option>
                        ))}
                      </select>
                    </label>
                  )}
                  <label className="dr-check">
                    <input type="checkbox" checked={selected.hidden} onChange={(e) => run(t('drawing.done.hidden'), (d) => d.setView(sheet.id, selected.id, { hidden: !selected.hidden }))} />
                    {t('drawing.hiddenLines')}
                  </label>
                  {selected.kind === 'flat' && (
                    <div data-testid="flat-properties">
                      <label>
                        {t('drawing.flatRotation')}
                        <select
                          data-testid="flat-rotation"
                          value={selected.flatRotation ?? 0}
                          onChange={(e) => {
                            const flatRotation = Number(e.target.value);
                            run(t('drawing.done.flatChanged'), (d) => d.setView(sheet.id, selected.id, { flatRotation }));
                          }}
                        >
                          {[0, 90, 180, 270].map((deg) => (
                            <option key={deg} value={deg}>{deg}°</option>
                          ))}
                        </select>
                      </label>
                      <label className="dr-check">
                        <input
                          type="checkbox"
                          data-testid="flat-flip"
                          checked={Boolean(selected.flatFlip)}
                          onChange={(e) => {
                            const flatFlip = e.target.checked;
                            run(t('drawing.done.flatChanged'), (d) => d.setView(sheet.id, selected.id, { flatFlip }));
                          }}
                        />
                        {t('drawing.flatFlip')}
                      </label>
                      <label className="dr-check">
                        <input
                          type="checkbox"
                          data-testid="flat-bend-lines"
                          checked={selected.bendLines !== false}
                          onChange={(e) => {
                            const bendLines = e.target.checked;
                            run(t('drawing.done.flatChanged'), (d) => d.setView(sheet.id, selected.id, { bendLines }));
                          }}
                        />
                        {t('drawing.flatBendLines')}
                      </label>
                    </div>
                  )}
                  {(selected.kind === 'base' || selected.kind === 'projected' || selected.kind === 'auxiliary') && (
                    <label className="dr-check">
                      <input
                        type="checkbox"
                        data-testid="view-welds"
                        checked={selected.welds !== false}
                        onChange={(e) => {
                          const welds = e.target.checked;
                          run(t('drawing.done.weldsChanged'), (d) => d.setView(sheet.id, selected.id, { welds }));
                        }}
                      />
                      {t('drawing.showWelds')}
                    </label>
                  )}
                  {selected.kind === 'auxiliary' && (
                    <label className="dr-check">
                      <input
                        type="checkbox"
                        checked={!!selected.rotated}
                        data-testid="view-rotated"
                        onChange={() => run(t('drawing.done.rotated'), (d) => d.setView(sheet.id, selected.id, { rotated: !selected.rotated }))}
                      />
                      {t('drawing.auxiliaryRotated')}
                    </label>
                  )}
                  {desc.model.kind === 'assembly' && (
                    <label className="dr-check" title={t('drawing.autoBalloonsHint')}>
                      <input
                        type="checkbox"
                        checked={selected.autoBalloons}
                        data-testid="view-auto-balloons"
                        onChange={(e) => run(t('drawing.done.autoBalloons'), (d) => d.setView(sheet.id, selected.id, { autoBalloons: !selected.autoBalloons }))}
                      />
                      {t('drawing.autoBalloons')}
                    </label>
                  )}
                  {showsOutlineFlags(desc.model.kind, selected.kind) && (
                    <AssemblyOutlineFlags
                      t={t}
                      fasteners={!!selected.fasteners}
                      springs={!!selected.springs}
                      onToggle={(flag) =>
                        run(t(flag === 'fasteners' ? 'drawing.done.fasteners' : 'drawing.done.springs'), (d) =>
                          d.setView(sheet.id, selected.id, flag === 'fasteners' ? { fasteners: !selected.fasteners } : { springs: !selected.springs }),
                        )
                      }
                    />
                  )}
                  {desc.model.kind === 'assembly' && (
                    <label className="dr-check">
                      {t('drawing.balloonLine')}{' '}
                      <select
                        value={selected.balloonLine ?? 'auto'}
                        data-testid="view-balloon-line"
                        onChange={(e) => {
                          // Read now: the controlled select shows the kernel state again before the queued call runs.
                          const balloonLine = e.target.value as 'auto' | 'right' | 'left' | 'above' | 'below';
                          run(t('drawing.done.balloonLine'), (d) => d.setView(sheet.id, selected.id, { balloonLine }));
                        }}
                      >
                        {(['auto', 'right', 'left', 'above', 'below'] as const).map((l) => (
                          <option key={l} value={l}>
                            {t(`drawing.balloonLine.${l}` as MessageKey)}
                          </option>
                        ))}
                      </select>
                    </label>
                  )}
                  {(selected.kind === 'base' || selected.kind === 'projected') && selected.localSections.length === 0 && (
                    <>
                      <label className="dr-check" title={t('drawing.halfSectionHint')}>
                        <input
                          type="checkbox"
                          data-testid="view-half-section"
                          checked={selected.halfSection != null}
                          onChange={(e) => {
                            if (!e.target.checked) {
                              run(t('drawing.done.halfSectionOff'), (d) => d.setView(sheet.id, selected.id, { halfSection: null }));
                              return;
                            }
                            // The vertical axis through the middle of the picture, in the plane through the model origin (as the section tools).
                            const pv = picture?.views.find((v) => v.id === selected.id);
                            if (!pv) return;
                            const mid: Point = [(pv.bounds.minX + pv.bounds.maxX) / 2, (pv.bounds.minY + pv.bounds.maxY) / 2];
                            const point = viewPointToModel(pv, sheetToViewPoint(pv, mid));
                            run(t('drawing.done.halfSection'), (d) => d.setView(sheet.id, selected.id, { halfSection: { point } }));
                          }}
                        />{' '}
                        {t('drawing.halfSection')}
                      </label>
                      {selected.halfSection != null && (
                        <>
                          <label className="dr-check">
                            {t('drawing.halfAxis')}{' '}
                            <select
                              value={selected.halfSection.horizontal ? 'horizontal' : 'vertical'}
                              data-testid="view-half-axis"
                              onChange={(e) => {
                                const horizontal = e.target.value === 'horizontal';
                                const cur = selected.halfSection;
                                if (!cur) return;
                                run(t('drawing.done.halfSection'), (d) =>
                                  d.setView(sheet.id, selected.id, { halfSection: { point: cur.point, horizontal, flip: cur.flip === true } }),
                                );
                              }}
                            >
                              <option value="vertical">{t('drawing.halfAxisVertical')}</option>
                              <option value="horizontal">{t('drawing.halfAxisHorizontal')}</option>
                            </select>
                          </label>
                          <label className="dr-check">
                            <input
                              type="checkbox"
                              data-testid="view-half-flip"
                              checked={selected.halfSection.flip === true}
                              onChange={(e) => {
                                const flip = e.target.checked;
                                const cur = selected.halfSection;
                                if (!cur) return;
                                run(t('drawing.done.halfSection'), (d) =>
                                  d.setView(sheet.id, selected.id, { halfSection: { point: cur.point, horizontal: cur.horizontal === true, flip } }),
                                );
                              }}
                            />{' '}
                            {t(selected.halfSection.horizontal ? 'drawing.halfFlipHorizontal' : 'drawing.halfFlipVertical')}
                          </label>
                        </>
                      )}
                    </>
                  )}
                  {selected.kind === 'section' && (
                    <label className="dr-check" title={t('drawing.blackenBelowHint')}>
                      <input
                        type="checkbox"
                        data-testid="view-blacken"
                        checked={selected.blackenBelow != null}
                        onChange={(e) => {
                          const blackenBelow = e.target.checked ? 2 : null;
                          run(t('drawing.done.blackenBelow', { value: blackenBelow === null ? '-' : `${blackenBelow} mm` }), (d) =>
                            d.setView(sheet.id, selected.id, { blackenBelow }),
                          );
                        }}
                      />{' '}
                      {t('drawing.blackenBelow')}
                    </label>
                  )}
                  {selected.kind === 'section' && selected.sectionKind === 'slice' && (selected.sectionPath ?? []).length === 0 && (
                    <>
                      <label className="dr-check" title={t('drawing.sectionOverlayHint')}>
                        <input
                          type="checkbox"
                          data-testid="view-section-overlay"
                          checked={selected.sectionOverlay === true}
                          onChange={(e) => {
                            const sectionOverlay = e.target.checked;
                            run(t('drawing.done.sectionOverlay'), (d) => d.setView(sheet.id, selected.id, { sectionOverlay }));
                          }}
                        />{' '}
                        {t('drawing.sectionOverlay')}
                      </label>
                      <label className="dr-check">
                        {t('drawing.sectionRotation')}{' '}
                        <input
                          type="number"
                          size={4}
                          min={-360}
                          max={360}
                          step={15}
                          data-testid="view-section-rotation"
                          value={selected.sectionRotation ?? 0}
                          onChange={(e) => {
                            const sectionRotation = Number(e.target.value);
                            if (!Number.isFinite(sectionRotation)) return;
                            run(t('drawing.done.sectionRotation'), (d) => d.setView(sheet.id, selected.id, { sectionRotation }));
                          }}
                        />
                      </label>
                    </>
                  )}
                  {selected.kind === 'section' && (selected.sectionPath ?? []).length > 0 && (
                    <label className="dr-check" title={t('drawing.sectionFlipHint')}>
                      <input
                        type="checkbox"
                        data-testid="view-section-flip"
                        checked={selected.sectionFlip === true}
                        onChange={(e) => {
                          const sectionFlip = e.target.checked;
                          run(t('drawing.done.sectionFlip'), (d) => d.setView(sheet.id, selected.id, { sectionFlip }));
                        }}
                      />{' '}
                      {t('drawing.sectionFlip')}
                    </label>
                  )}
                  {selected.kind === 'section' && (selected.sectionPath ?? []).length === 0 && (
                    <label className="dr-check" title={t('drawing.ribsUnhatchedHint')}>
                      <input
                        type="checkbox"
                        data-testid="view-ribs-unhatched"
                        checked={selected.ribsUnhatched === true}
                        onChange={(e) => {
                          const ribsUnhatched = e.target.checked;
                          run(t(ribsUnhatched ? 'drawing.done.ribsUnhatchedOn' : 'drawing.done.ribsUnhatchedOff'), (d) =>
                            d.setView(sheet.id, selected.id, { ribsUnhatched }),
                          );
                        }}
                      />{' '}
                      {t('drawing.ribsUnhatched')}
                    </label>
                  )}
                  {(selected.kind === 'section' || (selected.localSections ?? []).length > 0) && (
                    <label className="dr-check" title={t('drawing.hatchMaterialHint')}>
                      {t('drawing.hatchMaterial')}{' '}
                      <select
                        value={selected.hatchMaterial ?? ''}
                        data-testid="view-hatch-material"
                        onChange={(e) => {
                          const v = e.target.value;
                          const hatchMaterial = isHatchMaterial(v) ? v : null;
                          const label = hatchMaterial ? t(`drawing.hatchMaterial.${hatchMaterial}`) : t('drawing.hatchMaterial.auto');
                          run(t('drawing.done.hatchMaterial', { material: label }), (d) => d.setView(sheet.id, selected.id, { hatchMaterial }));
                        }}
                      >
                        <option value="">
                          {selected.hatchMaterialsShown && !selected.hatchMaterial
                            ? t('drawing.hatchMaterial.autoShown', {
                                materials: selected.hatchMaterialsShown.map((m) => t(`drawing.hatchMaterial.${m}`)).join(', '),
                              })
                            : t('drawing.hatchMaterial.auto')}
                        </option>
                        {HATCH_MATERIALS.map((m) => (
                          <option key={m} value={m}>{t(`drawing.hatchMaterial.${m}`)}</option>
                        ))}
                      </select>
                    </label>
                  )}
                  {selected.cutaway != null && (
                    <div className="dr-row" data-testid={`cutaway-${selected.id}`}>
                      {t('drawing.cutawayItem', { axis: cutawayAxisOf(selected.cutaway) })}
                      <button title={t('drawing.remove')} onClick={() => run(t('drawing.done.cutawayRemoved'), (d) => d.setView(sheet.id, selected.id, { cutaway: null }))}>×</button>
                    </div>
                  )}
                  {(selected.breaks ?? []).map((b, i) => {
                    // A changed field replaces the break with this number (one undo step); a wrong value is refused by the kernel.
                    const apply = (patch: Partial<(typeof selected.breaks)[number]>) =>
                      run(t('drawing.done.viewBreakChanged'), (d) =>
                        d.setView(sheet.id, selected.id, { breaks: selected.breaks.map((o, k) => (k === i ? { ...o, ...patch } : o)) }),
                      );
                    const field = (name: 'from' | 'to' | 'gap') => (
                      <input
                        data-testid={`view-break-${selected.id}-${i}-${name}`}
                        defaultValue={b[name] ?? ''}
                        key={`${name}-${b[name]}`}
                        size={5}
                        onBlur={(e) => {
                          const value = Number(e.target.value.replace(',', '.'));
                          if (e.target.value.trim() !== '' && Number.isFinite(value) && value !== b[name]) apply({ [name]: value });
                        }}
                        onKeyDown={(e) => {
                          if (e.key === 'Enter') (e.target as HTMLInputElement).blur();
                        }}
                      />
                    );
                    return (
                      <div key={i} className="dr-row" data-testid={`view-break-${selected.id}-${i}`}>
                        {t(`drawing.break.axis.${b.axis}` as MessageKey)}: {t('drawing.break.from')} {field('from')} {t('drawing.break.to')} {field('to')}{' '}
                        {t('drawing.break.gap')} {field('gap')}
                        <select
                          data-testid={`view-break-${selected.id}-${i}-style`}
                          value={b.style}
                          onChange={(e) => apply({ style: e.target.value as 'straight' | 'wavy' | 'zigzag' })}
                        >
                          {(['wavy', 'straight', 'zigzag'] as const).map((s) => (
                            <option key={s} value={s}>
                              {t(`drawing.break.style.${s}` as MessageKey)}
                            </option>
                          ))}
                        </select>
                        <button
                          title={t('drawing.remove')}
                          data-testid={`view-break-${selected.id}-${i}-remove`}
                          onClick={() => run(t('drawing.done.viewBreakRemoved'), (d) => d.setView(sheet.id, selected.id, { breaks: selected.breaks.filter((_, k) => k !== i) }))}
                        >
                          ×
                        </button>
                      </div>
                    );
                  })}
                  {(selected.crop ?? []).length > 0 && (
                    <div className="dr-row" data-testid={`view-crop-${selected.id}`}>
                      {t('drawing.cropItem', { count: selected.crop.length })}
                      <button title={t('drawing.remove')} onClick={() => run(t('drawing.done.viewCropRemoved'), (d) => d.setView(sheet.id, selected.id, { crop: null }))}>×</button>
                    </div>
                  )}
                  {(selected.localSections ?? []).map((ls, i) => (
                    <div key={i} className="dr-row" data-testid={`local-section-${selected.id}-${i}`}>
                      {t(ls.breakStyle === 'zigzag' ? 'drawing.localItemZigzag' : 'drawing.localItem', { index: i + 1, depth: ls.depth })}
                      <button title={t('drawing.remove')} onClick={() => run(t('drawing.done.localSectionRemoved'), (d) => d.removeLocalSection(sheet.id, selected.id, i))}>×</button>
                    </div>
                  ))}
                  {selected.position && (
                    <button onClick={() => run(t('drawing.done.autoPosition'), (d) => d.setView(sheet.id, selected.id, { position: null }))}>{t('drawing.autoPosition')}</button>
                  )}
                  <button
                    onClick={() =>
                      run(t('drawing.done.viewRemoved'), async (d) => {
                        await d.removeView(sheet.id, selected.id);
                        setSelectedView(null);
                      })
                    }
                  >
                    {t('drawing.removeView')}
                  </button>
                </div>
              )}

              <h2>{t('drawing.tool')}</h2>
              <div className="dr-box" data-testid="tool-options">
                {TOOLS[tool].options(toolCtx)}
              </div>

              {tool === 'modelItems' && (
                <ModelItemsPanel
                  sheet={sheet}
                  list={desc.modelItems ?? { items: [], features: [] }}
                  view={referenceViewOf(sheet, modelItemsView, selectedView)}
                  setView={setModelItemsView}
                  params={toolParams}
                  setParams={(patch) => setToolParams((prev) => ({ ...prev, ...patch }))}
                  run={run}
                  t={t}
                />
              )}

              {referenceOpen && (
                <ReferencePanel
                  sheet={sheet}
                  measurements={desc.measurements ?? []}
                  view={referenceViewOf(sheet, referenceView, selectedView)}
                  setView={setReferenceView}
                  diameter={referenceDiameter}
                  setDiameter={setReferenceDiameter}
                  run={run}
                  t={t}
                />
              )}

              <h2>{t('drawing.annotations')}</h2>
              <ul className="dr-list" data-testid="annotation-list">
                {sheet.dimensions.map((d) => (
                  <li
                    key={d.id}
                    className={d.state === 'dangling' ? 'dr-dangling' : ''}
                    data-testid={`dimension-${d.id}`}
                    data-value={d.value}
                    data-group={d.group ?? ''}
                    data-reference={d.reference ? 'true' : 'false'}
                    data-measurement={d.measurement ?? ''}
                  >
                    <span>{d.id}</span> {t(`drawing.dimType.${d.type}`)} <strong>{d.text}</strong>
                    {d.reference && (
                      <span className="dr-muted">
                        {' '}{t('drawing.reference.mark')}{d.measurement ? ` ${t('drawing.reference.fromMeasurement', { id: d.measurement })}` : ''}
                      </span>
                    )}
                    {d.group && (
                      <span className="dr-muted" title={t('drawing.groupHint')}>
                        {' '}{t(d.groupMode === 'baseline' ? 'drawing.groupBaseline' : 'drawing.groupChain', { group: d.group })}
                      </span>
                    )}
                    {d.state === 'dangling' && <span className="dr-muted">{t('drawing.dangling', { reason: d.reason ?? '' })}</span>}
                    {desc.group.enabled && (
                      <input
                        className="dr-tol"
                        key={`letter-${d.groupLetter}`}
                        size={2}
                        placeholder="A"
                        defaultValue={d.groupLetter}
                        title={t('drawing.group.letterHint')}
                        data-testid={`dimension-letter-${d.id}`}
                        onKeyDown={(e) => {
                          if (e.key === 'Enter') (e.target as HTMLInputElement).blur();
                        }}
                        onBlur={(e) => {
                          const groupLetter = e.target.value.trim().toUpperCase();
                          if (groupLetter !== d.groupLetter) run(t('drawing.done.groupLetter', { id: d.id }), (h) => h.setDimension(sheet.id, d.id, { groupLetter }));
                        }}
                      />
                    )}
                    {!d.reference && (
                      <input
                        className="dr-tol"
                        placeholder={t('drawing.tolerancePlaceholder')}
                        defaultValue={d.tolerance ?? ''}
                        title={t('drawing.toleranceHint')}
                        onBlur={(e) => {
                          if ((e.target.value || null) !== d.tolerance) run(t('drawing.done.dimTolerance'), (h) => h.setDimension(sheet.id, d.id, { tolerance: e.target.value || null }));
                        }}
                      />
                    )}
                    {!d.reference && (
                      <select
                        className="dr-tol"
                        data-testid={`dimension-notation-${d.id}`}
                        title={t('drawing.notation')}
                        value={d.notation ?? 'none'}
                        onChange={(e) => {
                          const notation = e.target.value as DimensionNotation; // read before the asynchronous run
                          run(t('drawing.done.dimProperty'), (h) => h.setDimension(sheet.id, d.id, { notation }));
                        }}
                      >
                        {(['none', 'sphere', 'square', 'thickness', 'depth'] as const).map((n) => (
                          <option key={n} value={n}>
                            {t(`drawing.notation.${n}` as MessageKey)}
                          </option>
                        ))}
                      </select>
                    )}
                    {(d.type === 'horizontal' || d.type === 'vertical' || d.type === 'aligned' || d.type === 'circleDistance') && (
                      <>
                        {d.type !== 'circleDistance' && (
                          <label title={t('drawing.halfHint')}>
                            <input
                              type="checkbox"
                              data-testid={`dimension-half-${d.id}`}
                              checked={d.half ?? false}
                              onChange={(e) => {
                                const half = e.target.checked; // read before the asynchronous run
                                run(t('drawing.done.dimProperty'), (h) => h.setDimension(sheet.id, d.id, { half }));
                              }}
                            />
                            {t('drawing.half')}
                          </label>
                        )}
                        {d.type !== 'circleDistance' && d.half && (
                          <label>
                            <input
                              type="checkbox"
                              data-testid={`dimension-diameter-sign-${d.id}`}
                              checked={(d.prefix ?? '').includes('⌀')}
                              onChange={(e) => {
                                // W2-4: the diameter with one arrow on a half section; the other text of the prefix stays.
                                const rest = (d.prefix ?? '').replace('⌀', '');
                                const prefix = e.target.checked ? `${rest}⌀` : rest;
                                run(t('drawing.done.dimProperty'), (h) => h.setDimension(sheet.id, d.id, { prefix }));
                              }}
                            />
                            {t('drawing.halfDiameter')}
                          </label>
                        )}
                        {d.type === 'circleDistance' && (
                          <select
                            className="dr-tol"
                            data-testid={`dimension-mode-${d.id}`}
                            value={d.circleMode ?? 'centers'}
                            onChange={(e) => {
                              const circleMode = e.target.value as CircleDistanceMode;
                              run(t('drawing.done.dimProperty'), (h) => h.setDimension(sheet.id, d.id, { circleMode }));
                            }}
                          >
                            {(['centers', 'nearest', 'farthest'] as const).map((m) => (
                              <option key={m} value={m}>
                                {t(`drawing.circleMode.${m}` as MessageKey)}
                              </option>
                            ))}
                          </select>
                        )}
                        <select
                          className="dr-tol"
                          data-testid={`dimension-arrows-${d.id}`}
                          title={t('drawing.arrows')}
                          value={d.arrows ?? 'auto'}
                          onChange={(e) => {
                            const arrows = e.target.value as ArrowPlacement;
                            run(t('drawing.done.dimProperty'), (h) => h.setDimension(sheet.id, d.id, { arrows }));
                          }}
                        >
                          {(['auto', 'inside', 'outside'] as const).map((m) => (
                            <option key={m} value={m}>
                              {t('drawing.arrows')}: {t(`drawing.arrows.${m}` as MessageKey)}
                            </option>
                          ))}
                        </select>
                        <select
                          className="dr-tol"
                          data-testid={`dimension-text-${d.id}`}
                          title={t('drawing.textPlacement')}
                          value={d.textPlacement ?? 'auto'}
                          onChange={(e) => {
                            const textPlacement = e.target.value as TextPlacement;
                            run(t('drawing.done.dimProperty'), (h) => h.setDimension(sheet.id, d.id, { textPlacement }));
                          }}
                        >
                          {(['auto', 'between', 'extension', 'shelf'] as const).map((m) => (
                            <option key={m} value={m}>
                              {t('drawing.textPlacement')}: {t(`drawing.textPlacement.${m}` as MessageKey)}
                            </option>
                          ))}
                        </select>
                      </>
                    )}
                    <button title={t('drawing.remove')} onClick={() => run(t('drawing.done.dimRemoved'), (h) => h.removeAnnotation(sheet.id, d.id))}>×</button>
                  </li>
                ))}
                {[...sheet.roughness.map((r) => ({ ...r, label: t('drawing.roughnessItem', { parameter: r.spec.parameter ?? '', value: r.spec.value ?? '' }) })),
                  ...sheet.tolerances.map((x) => ({ ...x, label: `${t(`drawing.char.${x.characteristic}`)} ${x.tolerance} ${x.datums.join(' ')}` })),
                  ...sheet.datums.map((b) => ({ ...b, label: t('drawing.datumItem', { letter: b.letter }) }))].map((a) => (
                  <li key={a.id} className={a.state === 'dangling' ? 'dr-dangling' : ''}>
                    <span>{a.id}</span> {a.label}
                    <button title={t('drawing.remove')} onClick={() => run(t('drawing.done.symbolRemoved'), (h) => h.removeAnnotation(sheet.id, a.id))}>×</button>
                  </li>
                ))}
                {sheet.bendTable && (
                  <li
                    key="bend-table"
                    className={sheet.bendTable.state === 'dangling' ? 'dr-dangling' : ''}
                    data-testid="bend-table"
                    data-rows={sheet.bendTable.table?.rows.length ?? 0}
                    data-state={sheet.bendTable.state ?? ''}
                  >
                    <span>{sheet.bendTable.view}</span> {t('drawing.bendTableItem', { count: sheet.bendTable.table?.rows.length ?? 0 })}
                    <button title={t('drawing.remove')} onClick={() => run(t('drawing.done.bendTableRemoved'), (h) => h.setBendTable(sheet.id, ''))}>×</button>
                  </li>
                )}
                {(sheet.holeTables ?? []).map((h) => (
                  <li key={h.id} className={h.state === 'dangling' ? 'dr-dangling' : ''} data-testid={`hole-table-${h.id}`} data-count={h.count ?? 0} data-state={h.state ?? ''}>
                    <span>{h.id}</span> {h.state === 'ok' ? t('drawing.holeTableItem', { count: h.count ?? 0 }) : t('drawing.holeTableDangling', { id: h.view })}
                    <select
                      data-testid={`hole-marking-${h.id}`}
                      value={h.marking}
                      onChange={(e) => {
                        const marking = e.target.value as 'perHole' | 'byType';
                        run(t('drawing.done.holeTableChanged'), (d) => d.setHoleTable(sheet.id, h.id, { marking }));
                      }}
                    >
                      <option value="perHole">{t('drawing.holeMarking.perHole')}</option>
                      <option value="byType">{t('drawing.holeMarking.byType')}</option>
                    </select>
                    <label className="dr-check">
                      <input
                        type="checkbox"
                        checked={h.marks}
                        data-testid={`hole-marks-${h.id}`}
                        onChange={(e) => {
                          const marks = e.target.checked;
                          run(t('drawing.done.holeTableChanged'), (d) => d.setHoleTable(sheet.id, h.id, { marks }));
                        }}
                      />
                      {t('drawing.holeMarks')}
                    </label>
                    <button title={t('drawing.remove')} onClick={() => run(t('drawing.done.holeTableRemoved'), (d) => d.removeAnnotation(sheet.id, h.id))}>×</button>
                  </li>
                ))}
                {(sheet.coordinateTables ?? []).map((c) => (
                  <li key={c.id} className={c.state === 'dangling' ? 'dr-dangling' : ''} data-testid={`coordinate-table-${c.id}`} data-count={c.count} data-state={c.state ?? ''}>
                    <span>{c.id}</span> {c.state === 'ok' ? t('drawing.coordinateTableItem', { count: c.count }) : t('drawing.coordinateTableDangling', { id: c.view })}
                    <button title={t('drawing.remove')} onClick={() => run(t('drawing.done.coordinateTableRemoved'), (d) => d.removeAnnotation(sheet.id, c.id))}>×</button>
                  </li>
                ))}
                {(sheet.holeNotes ?? []).map((n) => (
                  <li key={n.id} className={n.state === 'dangling' ? 'dr-dangling' : ''} data-testid={`hole-notes-${n.id}`} data-notes={(n.notes ?? []).join('|')} data-state={n.state ?? ''}>
                    <span>{n.id}</span> {n.state === 'ok' ? t('drawing.holeNotesItem', { notes: (n.notes ?? []).join('; ') }) : t('drawing.holeTableDangling', { id: n.view })}
                    <button title={t('drawing.remove')} onClick={() => run(t('drawing.done.holeNotesRemoved'), (d) => d.removeAnnotation(sheet.id, n.id))}>×</button>
                  </li>
                ))}
                {(sheet.centerItems ?? []).map((c) => (
                  <li key={c.id} className={c.state === 'dangling' ? 'dr-dangling' : ''} data-testid={`center-item-${c.id}`} data-kind={c.kind} data-state={c.state ?? ''}>
                    <span>{c.id}</span> {c.state === 'dangling' ? t('drawing.centerItemDangling', { id: c.id, kind: c.kind }) : t('drawing.centerItem', { kind: c.kind, view: c.view })}
                    <button title={t('drawing.remove')} onClick={() => run(t('drawing.done.centerRemoved'), (d) => d.removeAnnotation(sheet.id, c.id))}>×</button>
                  </li>
                ))}
                {(sheet.areaHatches ?? []).map((a) => (
                  <li key={a.id} className={a.state === 'dangling' ? 'dr-dangling' : ''} data-testid={`area-hatch-${a.id}`} data-area={a.area ?? ''} data-state={a.state ?? ''}>
                    <span>{a.id}</span> {a.state === 'dangling' ? t('drawing.areaHatchDangling', { id: a.id }) : t('drawing.areaHatchItem', { view: a.view, area: (a.area ?? 0).toFixed(1) })}
                    <button title={t('drawing.remove')} onClick={() => run(t('drawing.done.areaHatchRemoved'), (d) => d.removeAnnotation(sheet.id, a.id))}>×</button>
                  </li>
                ))}
                {(sheet.sheetShapes ?? []).map((h) => (
                  <li key={h.id} className={h.state === 'dangling' ? 'dr-dangling' : ''} data-testid={`sheet-shape-${h.id}`} data-kind={h.kind} data-state={h.state ?? ''} data-points={JSON.stringify(h.points)} data-view={h.view}>
                    <span>{h.id}</span> {h.state === 'dangling' ? t('drawing.shapeDangling', { id: h.id }) : t('drawing.shapeItem', { kind: t(`drawing.shape.kind.${h.kind}` as MessageKey), type: t(`drawing.shape.lineType.${h.lineType}` as MessageKey) })}
                    <button title={t('drawing.remove')} onClick={() => run(t('drawing.done.shapeRemoved'), (d) => d.removeAnnotation(sheet.id, h.id))}>×</button>
                  </li>
                ))}
                {(sheet.freeTables ?? []).map((f) => (
                  <li key={f.id} data-testid={`free-table-${f.id}`} data-state={f.state ?? ''} data-chunks={JSON.stringify(f.chunks.map((c) => [c.sheet, c.column, c.lastRow - c.firstRow + 1]))}>
                    <span>{f.id}</span> {t('drawing.freeTableItem', { rows: f.cells.length, cols: f.cells[0]?.length ?? 0 })}
                    <button data-testid={`free-table-edit-${f.id}`} onClick={() => setEditedTable(f.id)}>{t('drawing.table.edit')}</button>
                    <button title={t('drawing.remove')} onClick={() => run(t('drawing.done.freeTableRemoved'), (d) => d.removeAnnotation(sheet.id, f.id))}>×</button>
                  </li>
                ))}
                {(sheet.sectionHatches ?? []).map((h) => (
                  <li key={h.id} className={h.state === 'dangling' ? 'dr-dangling' : ''} data-testid={`section-hatch-${h.id}`} data-state={h.state ?? ''} data-regions={(h.regions ?? []).join(',')}>
                    <span>{h.id}</span> {h.state === 'dangling' ? t('drawing.sectionHatchDangling', { id: h.id }) : t('drawing.sectionHatchItem', { view: h.view, count: (h.regions ?? []).length })}
                    <button title={t('drawing.remove')} onClick={() => run(t('drawing.done.sectionHatchRemoved'), (d) => d.removeAnnotation(sheet.id, h.id))}>×</button>
                  </li>
                ))}
                {(sheet.threadNotes ?? []).map((n) => (
                  <li key={n.id} className={n.state === 'dangling' ? 'dr-dangling' : ''} data-testid={`thread-${n.id}`} data-text={n.text ?? ''}>
                    <span>{n.id}</span> {t('drawing.threadItem')} <strong>{n.text}</strong>
                    {n.state === 'dangling' && <span className="dr-muted">{t('drawing.dangling', { reason: n.reason ?? '' })}</span>}
                    <input
                      className="dr-tol"
                      placeholder={t('drawing.threadTolerance')}
                      defaultValue={n.toleranceField}
                      data-testid={`thread-tolerance-${n.id}`}
                      onKeyDown={(e) => {
                        if (e.key === 'Enter') (e.target as HTMLInputElement).blur();
                      }}
                      onBlur={(e) => {
                        if (e.target.value.trim() !== n.toleranceField)
                          run(t('drawing.done.threadChanged'), (h) => h.setThreadNote(sheet.id, n.id, { toleranceField: e.target.value.trim() }));
                      }}
                    />
                    <button title={t('drawing.remove')} onClick={() => run(t('drawing.done.threadRemoved'), (h) => h.removeAnnotation(sheet.id, n.id))}>×</button>
                  </li>
                ))}
                {(sheet.positions ?? []).map((p) => (
                  <li key={p.id} className={p.state === 'dangling' ? 'dr-dangling' : ''} data-testid={`balloon-${p.id}`} data-number={p.text ?? ''} data-state={p.state ?? ''}>
                    <span>{p.id}</span> {p.state === 'ok' ? t('drawing.balloonItem', { number: p.text ?? '' }) : t('drawing.balloonDangling')}
                    {p.at && (
                      <button title={t('drawing.balloonDefault')} onClick={() => run(t('drawing.done.balloonShelf'), (h) => h.setBalloon(sheet.id, p.id, { at: null }))}>
                        ↺
                      </button>
                    )}
                    <button title={t('drawing.remove')} onClick={() => run(t('drawing.done.balloonRemoved'), (h) => h.removeAnnotation(sheet.id, p.id))}>×</button>
                  </li>
                ))}
              </ul>
              {(() => {
                const f = (sheet.freeTables ?? []).find((x) => x.id === editedTable);
                return (
                  f && (
                    <FreeTablePanel
                      key={`${sheet.id}/${f.id}`}
                      t={t}
                      sheetId={sheet.id}
                      table={f}
                      sheetsNeeded={desc?.tableSheetsNeeded ?? 0}
                      run={run}
                      onClose={() => setEditedTable(null)}
                    />
                  )
                );
              })()}
              {(sheet.underlays ?? []).length > 0 && (
                <>
                  <h2>{t('drawing.underlay.title')}</h2>
                  <ul className="dr-list" data-testid="underlay-list">
                    {(sheet.underlays ?? []).map((u) => (
                      <li key={u.id} data-testid={`underlay-${u.id}`} data-entities={u.entities} data-scale={u.scale}>
                        <span>{u.id}</span> {u.source || t('drawing.underlay.title')} · {t('drawing.underlay.entities', { count: u.entities })}
                        {(['x', 'y', 'scale'] as const).map((field) => (
                          <label key={`${field}-${u.scale}-${u.position.join(',')}`} className="dr-inline">
                            {t(`drawing.underlay.${field}`)}
                            <input
                              className="dr-tol"
                              data-testid={`underlay-${field}-${u.id}`}
                              defaultValue={String(field === 'scale' ? u.scale : u.position[field === 'x' ? 0 : 1])}
                              onKeyDown={(e) => {
                                if (e.key === 'Enter') (e.target as HTMLInputElement).blur();
                              }}
                              onBlur={(e) => {
                                const v = Number(e.target.value.replace(',', '.'));
                                const old = field === 'scale' ? u.scale : u.position[field === 'x' ? 0 : 1];
                                if (!Number.isFinite(v) || v === old) return;
                                const changes =
                                  field === 'scale' ? { scale: v } : { position: (field === 'x' ? [v, u.position[1]] : [u.position[0], v]) as [number, number] };
                                run(t('drawing.underlay.changed'), (h) => h.setUnderlay(sheet.id, u.id, changes));
                              }}
                            />
                          </label>
                        ))}
                        <button title={t('drawing.remove')} data-testid={`underlay-remove-${u.id}`} onClick={() => run(t('drawing.underlay.removed'), (h) => h.removeUnderlay(sheet.id, u.id))}>
                          ×
                        </button>
                      </li>
                    ))}
                  </ul>
                </>
              )}
              <TechnicalRequirements
                key={`${sheet.id}-${sheet.technicalRequirements.join('|')}`}
                items={sheet.technicalRequirements}
                onApply={(items) => run(t('drawing.done.requirements'), (d) => d.setSheet(sheet.id, { technicalRequirements: items }))}
              />
              <label className="dr-check" title={t('drawing.generalTolerancesHint')}>
                {t('drawing.generalTolerances')}{' '}
                <select
                  data-testid="general-tolerances"
                  value={sheet.generalTolerances?.linear ?? ''}
                  onChange={(e) => {
                    const linear = e.target.value as '' | 'f' | 'm' | 'c' | 'v'; // read before the asynchronous run
                    run(t('drawing.done.generalTolerances'), (d) => d.setSheet(sheet.id, { generalTolerances: linear ? { linear } : null }));
                  }}
                >
                  <option value="">{t('drawing.generalTolerances.none')}</option>
                  {(['f', 'm', 'c', 'v'] as const).map((c) => (
                    <option key={c} value={c}>
                      {t(`drawing.generalTolerances.${c}` as MessageKey)}
                    </option>
                  ))}
                </select>
              </label>
              <label className="dr-check">
                <input
                  type="checkbox"
                  checked={!!sheet.roughnessRemainder}
                  onChange={(e) =>
                    run(t('drawing.done.remainder'), (d) => d.setSheet(sheet.id, { roughnessRemainder: !sheet.roughnessRemainder ? { value: toolParams.rough.value, parameter: toolParams.rough.parameter } : null }))
                  }
                />
                {t('drawing.remainder', { parameter: toolParams.rough.parameter, value: toolParams.rough.value })}
              </label>
            </>
          )}
        </aside>

        <section className="dr-center">
          <div className="dr-tabs">
            <button className={tab === 'sheet' ? 'dr-active' : ''} onClick={() => setTab('sheet')} data-testid="tab-sheet">{t('drawing.tab.sheet')}</button>
            <button className={tab === 'specification' ? 'dr-active' : ''} onClick={() => setTab('specification')} data-testid="tab-specification">
              {t('drawing.tab.specification')}
            </button>
            {sheet && <span className="dr-muted">{t('drawing.sheetInfo', { name: sheet.name ?? '', scale: sheet.computedScale?.label ?? '', model: modelName })}</span>}
          </div>
          {tab === 'sheet' && picture && (
            <SheetCanvas
              ref={canvas}
              picture={picture}
              tool={tool}
              picks={pickState.picks}
              selectedView={selectedView}
              onSelectView={setSelectedView}
              onEdgeClick={onEdgeClick}
              onSheetClick={onSheetClick}
              onMoveView={(view, x, y) => run(t('drawing.done.viewMoved'), (d) => d.moveView(sheetId!, view, x, y))}
              handles={handles}
              onMoveHandle={onMoveHandle}
              outline={TOOLS[tool].usesOutline?.(toolParams) ? outline : null}
              snapEnabled={toolParams.shapeSnap}
            />
          )}
          {tab === 'sheet' && !picture && <div className="dr-empty">{status === 'loading' ? t('drawing.loadingShort') : t('drawing.noDrawing')}</div>}
          {tab === 'specification' && (
            <div className="dr-spec" data-testid="specification">
              {spec.table ? (
                <table>
                  <thead>
                    <tr>
                      {SPEC_COLUMNS.map((c) => (
                        <th key={c}>{t(`drawing.spec.${c}`)}</th>
                      ))}
                      <th>{t('drawing.spec.onSheet')}</th>
                      <th title={t('drawing.spec.massHint')}>{t('drawing.spec.mass')}</th>
                    </tr>
                  </thead>
                  <tbody>
                    {spec.table.sections.flatMap((s) => [
                      <tr key={`h-${s.section}`} className="dr-spec-section"><td colSpan={9}>{s.title}</td></tr>,
                      ...s.items.map((it, i) => (
                        <tr key={`${s.section}-${i}`} data-testid={it.position ? `spec-position-${it.position}` : undefined} data-balloons={it.position ? balloonCount(it.position) : undefined}>
                          <td>{it.format}</td><td>{it.zone}</td><td>{it.position || ''}</td><td>{it.designation}</td><td>{it.name}</td><td>{it.quantity ?? (it.amount != null ? amountText(it.amount) : '')}</td><td>{it.note}</td>
                          <td>{it.position ? balloonCount(it.position) : ''}</td>
                          <td data-testid={it.position ? `spec-mass-${it.position}` : undefined} data-value={it.mass ?? ''}>
                            {it.mass === null || it.mass === undefined ? '' : specMassText(it.mass)}
                          </td>
                        </tr>
                      )),
                    ])}
                  </tbody>
                </table>
              ) : (
                <p className="dr-muted">{spec.reason ?? t('drawing.noDrawing')}</p>
              )}
              {spec.table && sheet && (
                <div className="dr-muted" data-testid="balloon-summary">
                  {t('drawing.balloonsCount', { count: sheet.balloons.length, total: specPositions.length })}
                  {missingPositions.length > 0 && <div data-testid="balloon-missing">{t('drawing.balloonsMissing', { list: missingPositions.join(', ') })}</div>}
                </div>
              )}
              {desc?.model.kind === 'assembly' && spec.table && (
                <label className="dr-check" title={t('drawing.spec.massInNoteHint')}>
                  <input
                    type="checkbox"
                    checked={desc.specificationMassInNote}
                    data-testid="spec-mass-in-note"
                    onChange={() => {
                      const on = !desc.specificationMassInNote;
                      run(t(on ? 'drawing.done.massInNoteOn' : 'drawing.done.massInNoteOff'), (d) => d.setSettings({ specificationMassInNote: on }));
                    }}
                  />
                  {t('drawing.spec.massInNote')}
                </label>
              )}
              {desc?.model.kind === 'assembly' && <GroupSpecificationPanel desc={desc} table={spec.table} run={run} t={t} />}
              {desc?.model.kind === 'assembly' && spec.table && (
                <div className="dr-box" data-testid="subassemblies">
                  <h2>{t('drawing.subassemblies')}</h2>
                  {subassemblies.length === 0 && <div className="dr-muted">{t('drawing.subassembliesNone')}</div>}
                  {subassemblies.map((sa) => (
                    <label key={sa.key} className="dr-check" title={t('drawing.dissolvedHint')}>
                      <input
                        type="checkbox"
                        checked={sa.dissolved}
                        data-testid={`dissolve-${sa.key}`}
                        onChange={() => {
                          const on = !sa.dissolved;
                          const dissolvedAssemblies = toggleDissolved(desc.dissolvedAssemblies, sa.key, on);
                          run(t(on ? 'drawing.done.dissolved' : 'drawing.done.notDissolved', { name: sa.label }), (d) => d.setSettings({ dissolvedAssemblies }));
                        }}
                      />
                      {sa.position > 0 ? `${sa.position}. ` : ''}
                      {sa.label} — {t('drawing.dissolved')}
                    </label>
                  ))}
                </div>
              )}
              {desc?.model.kind === 'assembly' && sheet && (
                <label className="dr-check">
                  <input type="checkbox" checked={sheet.partsList} onChange={(e) => run(t('drawing.done.partsList'), (d) => d.setSheet(sheet.id, { partsList: !sheet.partsList }))} />
                  {t('drawing.partsList')}
                </label>
              )}
            </div>
          )}
        </section>

        <aside className="dr-right">
          {sheet && desc && drawing && (
            <>
              <h2>{t('drawing.model')}</h2>
              {variables.length > 0 && (
                <table className="dr-vars" data-testid="variables">
                  <tbody>
                    {variables.map((v) => (
                      <tr key={v.name}>
                        <td>{v.name}</td>
                        <td>
                          <input
                            key={`${v.name}=${v.expression}`}
                            defaultValue={v.expression}
                            data-testid={`variable-${v.name}`}
                            onKeyDown={(e) => {
                              if (e.key === 'Enter') (e.target as HTMLInputElement).blur();
                            }}
                            onBlur={(e) => {
                              if (e.target.value !== v.expression) run(t('drawing.done.variable', { name: v.name }), (d) => d.setVariable(v.name, e.target.value));
                            }}
                          />
                        </td>
                        <td className="dr-muted">{v.value ?? v.error}</td>
                      </tr>
                    ))}
                  </tbody>
                </table>
              )}
              {desc.model.kind === 'part' && (
                <ModelPropertiesForm
                  key={JSON.stringify(desc.model.properties)}
                  properties={desc.model.properties}
                  materials={materials}
                  onApply={(p) =>
                    run(t('drawing.done.properties'), async (d) => {
                      const r = await d.setModelProperties(p);
                      setReport(r);
                    })
                  }
                />
              )}

              {desc.model.kind === 'part' && <GroupDrawingPanel desc={desc} configurations={configurations} run={run} t={t} />}

              <h2>{t('drawing.update')}</h2>
              <div className={`dr-box ${staleness?.modelChanged ? 'dr-stale' : ''}`} data-testid="update-panel">
                <div data-testid="model-state">
                  {staleness?.modelChanged
                    ? t('drawing.modelChanged', { views: staleness.staleViews.length, dimensions: staleness.dimensions.length })
                    : t('drawing.modelSame')}
                </div>
                {report && (
                  <div className="dr-report" data-testid="update-report">
                    <div>
                      {t('drawing.report.revision', { revision: report.revision, computed: report.viewsComputed, cached: report.viewsFromCache })}
                    </div>
                    <div>{t('drawing.report.stale', { count: report.stale.length })}</div>
                    <ul data-testid="report-stale">
                      {report.stale.map((s) => (
                        <li key={s}>{s}</li>
                      ))}
                    </ul>
                    <div>{t('drawing.report.dangling', { count: report.dangling.length })}</div>
                    <ul data-testid="report-dangling">
                      {report.dangling.map((s) => (
                        <li key={s} className="dr-dangling">{s}</li>
                      ))}
                    </ul>
                    {report.warnings.length > 0 && <div className="dr-muted">{report.warnings.join('; ')}</div>}
                  </div>
                )}
              </div>

              <h2>{t('drawing.titleBlock')}</h2>
              <TitleBlockForm
                key={`${sheet.id}-${desc.sheetStyle}-${JSON.stringify(sheet.title)}`}
                sheet={sheet}
                materials={materials}
                iso={desc.sheetStyle === 'iso7200'}
                onApply={(title) => run(t('drawing.done.title'), (d) => d.setSheet(sheet.id, { title }))}
              />
            </>
          )}
        </aside>
      </div>

      {notice && (
        <div className="app-notice" role="status" data-testid="drawing-notice">
          {notice}
          <button type="button" onClick={() => setNotice(null)} aria-label={t('notify.dismiss')}>
            ×
          </button>
        </div>
      )}
      <footer className={`dr-status${error ? ' dr-error' : ''}`} data-testid="status" role={error ? 'alert' : 'status'}>
        {message}
        {error ? ` — ${error.code}: ${error.message}` : ''}
      </footer>
    </div>
  );
}

function TechnicalRequirements(props: { items: string[]; onApply(items: string[]): void }) {
  const { t } = useI18n();
  const [text, setText] = useState(props.items.join('\n'));
  return (
    <div className="dr-box">
      <div>{t('drawing.requirements')}</div>
      <textarea rows={3} value={text} onChange={(e) => setText(e.target.value)} data-testid="technical-requirements" />
      <button onClick={() => props.onApply(text.split('\n').map((s) => s.trim()).filter(Boolean))}>{t('drawing.apply')}</button>
    </div>
  );
}

/** Mass of a specification row, kg: 3 decimals below 1 kg, 2 below 100 kg (as the title block). */
function specMassText(kg: number): string {
  return kg.toFixed(kg < 1 ? 3 : kg < 100 ? 2 : 1).replace('.', ',');
}

function ModelPropertiesForm(props: {
  properties: DrawingDescription['model']['properties'];
  materials: readonly LibraryMaterial[];
  onApply(p: Partial<DrawingDescription['model']['properties']>): void;
}) {
  const { t } = useI18n();
  const [p, setP] = useState({ ...props.properties, density: props.properties.density === null ? '' : String(props.properties.density) });
  return (
    <div className="dr-box dr-form">
      <label>{t('drawing.prop.designation')} <input value={p.designation} onChange={(e) => setP({ ...p, designation: e.target.value })} data-testid="model-designation" /></label>
      <label>{t('drawing.prop.name')} <input value={p.name} onChange={(e) => setP({ ...p, name: e.target.value })} /></label>
      <label>
        {t('drawing.prop.material')}{' '}
        <LibraryMaterialSelect
          materials={props.materials}
          value={p.material}
          testId="model-material-library"
          onChoose={(m) => setP({ ...p, material: m.name, density: String(m.density) })}
        />{' '}
        <input value={p.material} onChange={(e) => setP({ ...p, material: e.target.value })} data-testid="model-material" />
      </label>
      <label>{t('drawing.prop.density')} <input value={p.density} onChange={(e) => setP({ ...p, density: e.target.value })} size={6} data-testid="model-density" /></label>
      <button onClick={() => props.onApply({ ...p, density: p.density.trim() === '' ? null : Number(p.density) })} data-testid="model-apply">{t('drawing.apply')}</button>
    </div>
  );
}

const TITLE_ROWS: (keyof Pick<SheetInfo['title'], 'designation' | 'name' | 'material' | 'mass' | 'litera' | 'organization'>)[] = [
  'designation',
  'name',
  'material',
  'mass',
  'litera',
  'organization',
];
const SIGNATURES: (keyof Pick<SheetInfo['title'], 'developer' | 'checker' | 'techControl' | 'normControl' | 'approver'>)[] = [
  'developer',
  'checker',
  'techControl',
  'normControl',
  'approver',
];

// Fields of the ISO 7200 title block (the shared ones are the ESKD fields of TitleFields).
const ISO_ROWS: (keyof Pick<
  SheetInfo['title'],
  'organization' | 'designation' | 'name' | 'documentType' | 'documentStatus' | 'revision' | 'issueDate' | 'language' | 'department'
>)[] = ['organization', 'designation', 'name', 'documentType', 'documentStatus', 'revision', 'issueDate', 'language', 'department'];
const ISO_SIGNATURES: (keyof Pick<SheetInfo['title'], 'developer' | 'approver'>)[] = ['developer', 'approver'];

function TitleBlockForm(props: { sheet: SheetInfo; iso: boolean; materials: readonly LibraryMaterial[]; onApply(title: SheetInfo['title']): void }) {
  const { t } = useI18n();
  const [title, setTitle] = useState(props.sheet.title);
  const shown = props.sheet.titleShown;
  if (props.iso) {
    const isoShown: Record<string, unknown> = { ...(props.sheet.isoTitleShown ?? {}) };
    isoShown.organization = isoShown.legalOwner;
    isoShown.designation = isoShown.identification;
    isoShown.name = isoShown.title;
    return (
      <div className="dr-box dr-form" data-testid="title-block-iso">
        {ISO_ROWS.map((k) => (
          <label key={k}>
            {t(`drawing.title.iso.${k}`)}
            <input
              value={title[k] ?? ''}
              placeholder={String(isoShown[k] ?? '')}
              onChange={(e) => setTitle({ ...title, [k]: e.target.value })}
              data-testid={`title-iso-${k}`}
            />
          </label>
        ))}
        {ISO_SIGNATURES.map((k) => (
          <label key={k}>
            {t(`drawing.title.iso.${k}`)}
            <input value={title[k].surname} onChange={(e) => setTitle({ ...title, [k]: { ...title[k], surname: e.target.value } })} data-testid={`title-iso-${k}`} />
          </label>
        ))}
        <button onClick={() => props.onApply(title)} data-testid="title-apply">{t('drawing.apply')}</button>
      </div>
    );
  }
  return (
    <div className="dr-box dr-form" data-testid="title-block">
      {TITLE_ROWS.map((k) => (
        <label key={k}>
          {t(`drawing.title.${k}`)}
          <input
            value={title[k]}
            placeholder={shown && k in shown ? String((shown as Record<string, unknown>)[k] ?? '') : ''}
            onChange={(e) => setTitle({ ...title, [k]: e.target.value })}
            data-testid={`title-${k}`}
          />
          {k === 'material' && (
            <LibraryMaterialSelect
              materials={props.materials}
              value={title.material}
              testId="title-material-library"
              onChoose={(m) => setTitle({ ...title, material: m.name })}
            />
          )}
        </label>
      ))}
      {SIGNATURES.map((k) => (
        <label key={k}>
          {t(`drawing.title.${k}`)}
          <input value={title[k].surname} placeholder={t('drawing.title.surname')} onChange={(e) => setTitle({ ...title, [k]: { ...title[k], surname: e.target.value } })} data-testid={`title-${k}`} />
          <input value={title[k].date} placeholder={t('drawing.title.date')} size={5} onChange={(e) => setTitle({ ...title, [k]: { ...title[k], date: e.target.value } })} />
        </label>
      ))}
      <button onClick={() => props.onApply(title)} data-testid="title-apply">{t('drawing.apply')}</button>
    </div>
  );
}
