/**
 * Part modeling page (docs/ui/PART_MODELING_UI.md): the part document of bendcore_modeling_wasm
 * with a feature tree, operation panels with expression fields and preview, face/edge picking
 * in the kernel viewport, undo/redo (Ctrl+Z / Ctrl+Y), variables, mass properties and
 * save/open of the "bendcore-part" JSON file.
 *
 * Every action is a part document call, executed in the WASM worker (docs/ui/APP_SHELL.md);
 * geometry shown is the kernel's tessellation of the document result. A long call shows the
 * progress indicator and can be cancelled. After a cancel or a module failure the worker is
 * restarted and the document rebuilt from its edit journal with the undo history, or from the
 * snapshot taken after the last completed change outside a transaction (docs/ui/APP_SHELL.md,
 * «Восстановление после прерывания и сбоя»). window.bendcorePartModeler exposes the page state
 * (read-only) and the view projection for end-to-end tests.
 */

import React, { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import type { KernelMesh, MeshGeometry } from '../../wasm/bendcore_kernel_api.mjs';
import type {
  ConfigurationCheck,
  ConfigurationTable,
  DerivedSourceView,
  DocumentState,
  FeatureTypeSpec,
  FeatureView,
  HoleStandards,
  FrameProfileLibrary,
  LibraryMaterial,
  MeasureSpecWithMesh,
  ModelingKernel,
  PartMeshInfo,
  SurfaceBodyInfo,
  PartDocumentHandle,
  PartDocumentProperties,
  FlatPatternView,
  SheetMetalSettings,
  PartMaterial,
  PartMesh,
  SavedMeasurementInfo,
  MateReferenceInfo,
  SavedAnalysisInfo,
  AnalysisKind,
  SavedSectionInfo,
  PartProperties,
  MeasureVariableSpec,
  MeasureVariableView,
  PartProjectVariables,
  RuleView,
  RuleViolation,
  Sketch3DData,
  SketchData,
  TopoReference,
  VariableView,
} from '../../wasm/bendcore_modeling_api.mjs';
import KernelViewport from '../kernel/KernelViewport';
import type { BodyPick, EdgePick, FacePick, KernelViewportHandle, MeshPick, PickMode, ReferenceMeshDisplay, VertexPick } from '../kernel/KernelViewport';
import { CustomMaterialPanel } from '../app/CustomMaterialPanel';
import { SelectionPanel } from '../kernel/SelectionPanel';
import { useElementSelection } from '../kernel/useElementSelection';
import type { BoxResult, SelectOp } from '../kernel/selection';
import { ReferenceMeshPanel } from '../kernel/ReferenceMeshPanel';
import type { ReferenceMeshEdits } from '../kernel/ReferenceMeshPanel';
import { MeasurePanel, SectionPanel } from '../kernel/ViewToolsPanel';
import { SavedMeasurementsPanel, SavedSectionsPanel } from '../kernel/SavedViewsPanel';
import { MateReferencesPanel } from '../kernel/MateReferencesPanel';
import type { MateReferenceTarget, MateReferenceUse } from '../kernel/MateReferencesPanel';
import AnalysisPanel from './AnalysisPanel';
import MoldCheckPanel from './MoldCheckPanel';
import RecognizedPanel from './RecognizedPanel';
import CutListPanel from './CutListPanel';
import MeshPanel from './MeshPanel';
import type { AnalysisHighlight } from './AnalysisPanel';
import type { AnalysisOverlay } from '../kernel/KernelViewport';
import ExportDialog from '../exchange/ExportDialog';
import type { ExportFormat, ExportOptions } from '../exchange/exchange';
import { activeSection, datumPlaneIds, liveSectionSpec, measureOfRow, savedPlane, visibilityEdits } from '../kernel/savedViews';
import { useViewTools } from '../kernel/useViewTools';
import type { ViewTools } from '../kernel/useViewTools';
import { boxOfPositions, meshSnap, unionBox } from '../kernel/viewTools';
import type { MeasureResult } from '../kernel/viewTools';
import FeaturePanel from './FeaturePanel';
import ConfigurationPanel from './ConfigurationPanel';
import { DocumentPropertiesPanel } from './DocumentPropertiesPanel';
import { SheetMetalPanel } from './SheetMetalPanel';
import { kernelMessageLine, localizeKernelError } from '../app/kernelMessages';
import FeatureTree from './FeatureTree';
import SketchEditor from './sketch/SketchEditor';
import Sketch3DEditor from './sketch3d/Sketch3DEditor';
import type { Sketch3DBinding } from './sketch3d/Sketch3DEditor';
import { emptyRefs, emptySketch3D } from './sketch3d/sketch3dModel';
import type { Sketch3DRefs } from './sketch3d/sketch3dModel';
import {
  FeatureForm,
  existingFeatureForm,
  newFeatureForm,
  slotAfterPick,
  toFeatureEdits,
  toFeatureSpec,
  togglePick,
} from './featureForm';
import { firstPickSlot } from './dressUpForm';
import { partRibbon } from './partRibbon';
import Ribbon from '../app/Ribbon';
import { datumGlyphs } from './datumGlyphs';
import { curveGlyphs } from './curveGlyphs';
import { linkSlotForCurve } from './curveForm';
import { defaultModelingBaseUrl, loadModelingFrom } from './modelingLoader';
import type { Remote, WasmClient } from '../worker/wasmClient';
import { freeEdgeNames, hiddenSurfaceIndices, hideSurfaceBodies, problemFaceNames } from './surfaceView';
import { isCancelled, isModuleFault } from '../worker/wasmClient';
import { EditJournal, READ_ONLY_METHODS, packJournal, unpackJournal } from '../worker/editJournal';
import { documentFromFileText, saveDocument } from '../app/documentFile';
import { asPending, buildPending } from './pending';
import type { PartPending } from './pending';
import type { JournalRecord } from '../worker/editJournal';
import { recoverDocument } from '../worker/recovery';
import type { RecoveryEditor, RecoveryOutcome } from '../worker/recovery';
import { draftRestoreNotice, historySkipNotice, recoveryFailedNotice, recoveryNotice } from '../app/recoveryNotice';
import type { RecoveryCause } from '../app/recoveryNotice';
import { waitIdle } from '../worker/idle';
import BusyIndicator from '../app/BusyIndicator';
import { useHotkeys } from '../app/hotkeys';
import { caption, useI18n } from '../app/i18n';
import { downloadText } from '../app/editorHost';
import ParametricsPanel from './ParametricsPanel';
import type { DocumentFile, EditorHostProps } from '../app/editorHost';
import { useFaultReport } from '../app/faultReport';
import { applySketchDimensions, pathSketch, templateProfiles } from './sketchDimensions';
import type { TreeAction } from './treeActions';
import '../kernel/KernelViewer.css';
import './PartModeler.css';
import { KernelMessageText } from '../app/KernelMessageText';

const MESH_PARAMS = { linearDeflection: 0.05, angularDeflection: 0.25 };

/** Material id of a density typed by hand (the file keeps the density only). */
const CUSTOM_MATERIAL = 'custom';
const DEFAULT_DENSITY = '7850';

interface PanelState {
  mode: 'add' | 'edit';
  type: string;
  /** Node being edited, or added by a preview; null before the first preview of a new node. */
  featureId: string | null;
  /** Insertion index of a new node. */
  position: number;
  form: FeatureForm;
  activeSlot: string | null;
}

interface Snapshot {
  features: FeatureView[];
  doc: DocumentState | null;
  variables: VariableView[];
  properties: PartProperties | null;
  configurations: ConfigurationTable | null;
  documentProperties: PartDocumentProperties | null;
  sheetMetal: SheetMetalSettings | null;
  measures: MeasureVariableView[];
  rules: RuleView[];
  violations: RuleViolation[];
  project: PartProjectVariables | null;
  /** Parts inserted with a link (derived parts, A6). */
  derived: DerivedSourceView[];
  /** Surface bodies of the part (B4a): name, area, visibility. */
  surfaces: SurfaceBodyInfo[];
}

interface SelectionInfo {
  kind: 'face' | 'edge';
  index: number;
  name: string;
}

export interface PartModelerState {
  status: 'loading' | 'ready' | 'failed';
  error: { code: string; message: string } | null;
  features: { id: string; type: string; label: string; state: string; messages: string[]; suppressed: boolean }[];
  doc: DocumentState | null;
  /** Curves of the curve nodes (B2a): kind, length, number of drawn points and a point of the first polyline to click. */
  curves: { id: string; kind: string; length: number; closed: boolean; components: number; deviation: number; points: number; middle: [number, number, number] }[];
  /** Variables of the document: name, expression, value (null: the expression failed). */
  variables: { name: string; expression: string; value: number | null }[];
  properties: PartProperties | null;
  /** Surface bodies of the part (B4a) and the number of triangles of the mesh shown (hidden surfaces are not in it). */
  surfaces: { name: string; area: number; faces: number; freeEdges: number; closed: boolean; visible: boolean }[];
  shownTriangles: number;
  /** Level 2 parametrics: measure variables, validation rules, violated rules, project variable set. */
  measures: { name: string; quantity: string; value: number | null; error: string }[];
  rules: { id: string; condition: string; satisfied: boolean; error: string }[];
  violations: { id: string; severity: string; message: string; messageEn: string }[];
  project: { source: string; revision: number; variables: { name: string; value: number | null }[] } | null;
  /** Parts inserted with a link (A6): id, file name, revision, error of the source, bodies, features that use it. */
  derived: { id: string; name: string; revision: number; error: string; bodies: string[]; usedBy: string[] }[];
  density: number | null;
  panel: { mode: string; type: string; featureId: string | null; activeSlot: string | null; picks: Record<string, string[]> } | null;
  selection: SelectionInfo | null;
  /** Shape shown in the viewport (target string of the document API). */
  shownTarget: string;
  /** 3D sketch being edited: its node (null: a new one) and whether it is new. */
  sketch3d: { featureId: string | null; isNew: boolean } | null;
  /** Sketch being edited in the sketch editor. */
  sketchMode: { featureId: string; isNew: boolean } | null;
  /** Material of the part ('custom': density typed by hand) and the library size. */
  material: { id: string; density: number | null; libraryCount: number };
  /** Document properties of the part (designation, name, developer, organization, note; effective). */
  documentProperties: PartDocumentProperties | null;
  /** Measurement and section tools (docs/ui/KERNEL_VIEWPORT.md). */
  tools: ViewTools['state'];
  /** Selection mode, type filters and the selected elements (docs/ui/KERNEL_VIEWPORT.md). */
  elements: {
    mode: string;
    faceTypes: readonly string[];
    edgeTypes: readonly string[];
    boxSelect: boolean;
    faces: number[];
    edges: number[];
    vertices: number[];
    bodies: number[];
    total: number | null;
  };
  /** Configuration table of the document and the last check of its configurations. */
  configurations: ConfigurationTable | null;
  configurationChecks: ConfigurationCheck[] | null;
  /** Reference meshes of the part (docs/ui/PART_MODELING_UI.md, "Справочная сетка"). */
  meshes: PartMeshInfo[];
  /** Saved sections and measurements, as the document lists them (docs/ui/KERNEL_VIEWPORT.md). */
  savedSections: SavedSectionInfo[];
  savedMeasures: SavedMeasurementInfo[];
  /** Saved geometry analyses (B6) and the analysis the panel shows. */
  savedAnalyses: SavedAnalysisInfo[];
  analysisKind: AnalysisKind | null;
  /** Faces and edges an analysis row highlights in the viewport (replace the picked ones while set). */
  analysisHighlight: AnalysisHighlight | null;
  /** Saved measurement drawn in the viewport. */
  shownMeasureId: string | null;
}

export interface PartModelerTestApi {
  getState(): PartModelerState;
  /** Resolves when no kernel call is in flight and the page has rendered the last result. */
  idle(): Promise<void>;
  worldToClient(x: number, y: number, z: number): { x: number; y: number };
}

declare global {
  interface Window {
    bendcorePartModeler?: PartModelerTestApi;
  }
}

function describeError(e: unknown): { code: string; message: string } {
  if (e && typeof e === 'object' && 'code' in e && 'detail' in e) {
    const ke = e as { code: string; detail: string };
    return { code: ke.code, message: ke.detail };
  }
  return { code: 'Error', message: e instanceof Error ? e.message : String(e) };
}

const fmt = (v: number | null | undefined, digits = 3) =>
  v === null || v === undefined ? '—' : Number.isFinite(v) ? Number(v.toFixed(digits)).toString() : String(v);
const fmtVec = (v: number[]) => `(${v.map((c) => fmt(c, 2)).join(', ')})`;

/** Shape the viewport shows: the input of the edited node while picking references, else the result. */
function shownTarget(panel: PanelState | null, sketch3dTarget: string | null = null): string {
  // While a 3D sketch is edited the body its attachments refer to is shown.
  if (sketch3dTarget) return sketch3dTarget;
  if (panel && panel.activeSlot) return panel.featureId ? `before:${panel.featureId}` : 'final';
  return 'final';
}

type PartDoc = Remote<PartDocumentHandle>;

/** Library materials by category, in library order. */
function materialGroups(materials: readonly LibraryMaterial[]): [string, LibraryMaterial[]][] {
  const groups = new Map<string, LibraryMaterial[]>();
  for (const m of materials) groups.set(m.category, [...(groups.get(m.category) ?? []), m]);
  return [...groups.entries()];
}


/** History key of the part (undo and redo transactions): the replay must reproduce it. */
function historyKey(state: DocumentState): string {
  return JSON.stringify([state.undoHistory, state.redoHistory]);
}

/** The material saved in a part file (top-level "material"), or null. */
function materialOfText(text: string): PartMaterial | null {
  try {
    const m = (JSON.parse(text) as { material?: unknown }).material as PartMaterial | undefined;
    return m && typeof m.id === 'string' && typeof m.density === 'number' ? m : null;
  } catch {
    return null;
  }
}

const PartModelerApp: React.FC<EditorHostProps> = ({ active = true, initial = null, initialDirty = false, onChange, onFile, onCreateDrawing, onFault }) => {
  const { t } = useI18n();
  const tRef = useRef(t);
  tRef.current = t;
  const [kernel, setKernel] = useState<WasmClient<ModelingKernel> | null>(null);
  /** The recovery after a module failure (set below; the fault listener calls the latest). */
  const recoverRef = useRef<(cause: RecoveryCause) => Promise<void>>(async () => undefined);
  useFaultReport(kernel as WasmClient<unknown> | null, (f) => void recoverRef.current({ kind: 'fault', ...f }));
  const [notice, setNotice] = useState<string | null>(null);
  const [status, setStatus] = useState<PartModelerState['status']>('loading');
  const [catalog, setCatalog] = useState<FeatureTypeSpec[]>([]);
  const [holeStandards, setHoleStandards] = useState<HoleStandards | null>(null);
  const [snapshot, setSnapshot] = useState<Snapshot>({
    features: [],
    doc: null,
    variables: [],
    properties: null,
    configurations: null,
    documentProperties: null,
    sheetMetal: null,
    measures: [],
    rules: [],
    violations: [],
    project: null,
    derived: [],
    surfaces: [],
  });
  /** Free edges of a failed knit, highlighted in the model shown (kernel indices of `before:<knit>`). */
  const [freeEdges, setFreeEdges] = useState<number[]>([]);
  /** Faces named in the message of a failed replace face or mid surface (kernel indices of `before:<node>`). */
  const [problemFaces, setProblemFaces] = useState<number[]>([]);
  const [flat, setFlat] = useState<{ pattern: FlatPatternView } | { error: string } | null>(null);
  const flatOnRef = useRef(false);
  const [configChecks, setConfigChecks] = useState<ConfigurationCheck[] | null>(null);
  const [mesh, setMesh] = useState<PartMesh | null>(null);
  const [shownBodies, setShownBodies] = useState<number | null>(null);
  const [overlay, setOverlay] = useState<KernelMesh | null>(null);
  const [panel, setPanelState] = useState<PanelState | null>(null);
  const [selectedId, setSelectedId] = useState<string | null>(null);
  const [selection, setSelection] = useState<SelectionInfo | null>(null);
  const [error, setError] = useState<PartModelerState['error']>(null);
  const [density, setDensity] = useState(DEFAULT_DENSITY);
  const [materials, setMaterials] = useState<LibraryMaterial[]>([]);
  const [materialId, setMaterialId] = useState(CUSTOM_MATERIAL);
  const [frameKey, setFrameKey] = useState(0);
  const [fileName, setFileName] = useState(() => initial?.name ?? t('part.newFile'));
  const [newVar, setNewVar] = useState({ name: '', expression: '' });
  const [sketchMode, setSketchMode] = useState<{
    featureId: string;
    isNew: boolean;
    body: KernelMesh | null;
    /** New sketch: how its node was added, to add it again after a restart. */
    origin: { spec: Parameters<PartDocumentHandle['addFeature']>[0]; position: number } | null;
    /** Sketch data and undo steps of a restored sketch. */
    restore: { data: SketchData; history: SketchData[] } | null;
  } | null>(null);
  const [sketchPlane, setSketchPlane] = useState('XY');
  /** 3D sketch being edited (docs/modeling/SKETCH3D.md): the node (null: a new one, added on "Done") and the body its attachments refer to. */
  const [sketch3d, setSketch3d] = useState<{
    featureId: string | null;
    target: string;
    position: number;
    initial: { data: Sketch3DData; refs: Sketch3DRefs<TopoReference> };
  } | null>(null);
  const sketch3dRef = useRef(sketch3d);
  sketch3dRef.current = sketch3d;
  /** Target of the shape shown while a 3D sketch is edited (read by refresh). */
  const sketch3dTargetRef = useRef<string | null>(null);
  /** Glyphs, pick mode and handlers the 3D sketch editor hands to the viewport. */
  const [sketch3dBinding, setSketch3dBinding] = useState<Sketch3DBinding | null>(null);
  const [meshes, setMeshes] = useState<PartMeshInfo[]>([]);
  const [savedSections, setSavedSections] = useState<SavedSectionInfo[]>([]);
  const [savedMeasures, setSavedMeasures] = useState<SavedMeasurementInfo[]>([]);
  const [mateRefs, setMateRefs] = useState<MateReferenceInfo[]>([]);
  const [shownMeasureId, setShownMeasureId] = useState<string | null>(null);
  const [savedAnalyses, setSavedAnalyses] = useState<SavedAnalysisInfo[]>([]);
  const [analysisKind, setAnalysisKind] = useState<AnalysisKind | null>(null);
  /** Panel of the elements recognised in the body (direct editing, B5). */
  const [recognizedOpen, setRecognizedOpen] = useState(false);
  const [cutListOpen, setCutListOpen] = useState(false);
  /** Mesh panel (D2): the node shown, the highlighted region and the facets of it. */
  const [meshPanelOpen, setMeshPanelOpen] = useState(false);
  const [meshNode, setMeshNode] = useState<string | null>(null);
  const [meshHighlight, setMeshHighlight] = useState<{ node: string; region: number } | null>(null);
  const [meshHighlightTriangles, setMeshHighlightTriangles] = useState<{ mesh: string; triangles: Uint32Array } | null>(null);
  const [cutListFrame, setCutListFrame] = useState<string | null>(null);
  const [frameLibrary, setFrameLibrary] = useState<FrameProfileLibrary | null>(null);
  /** The panel of the check before the mould split (D1) is open. */
  const [moldCheckOpen, setMoldCheckOpen] = useState(false);
  const [analysisOverlay, setAnalysisOverlay] = useState<AnalysisOverlay | null>(null);
  const [analysisHighlight, setAnalysisHighlight] = useState<AnalysisHighlight | null>(null);
  /** Export dialog (docs/modeling/EXCHANGE_LEVEL2.md): the format a ribbon command preselects. */
  const [exportDialog, setExportDialog] = useState<{ format?: ExportFormat; pmi: boolean } | null>(null);
  const [meshGeoms, setMeshGeoms] = useState<ReadonlyMap<string, MeshGeometry>>(new Map());
  /** Display meshes by id with the placement they were fetched for. */
  const meshCacheRef = useRef(new Map<string, { placement: string; geometry: MeshGeometry }>());

  const docRef = useRef<PartDoc | null>(null);
  const kernelRef = useRef(kernel);
  kernelRef.current = kernel;
  /** Serialises document bodies: one runs at a time, in click order. */
  const queueRef = useRef<Promise<unknown>>(Promise.resolve());
  /** Document JSON after the last completed change outside a transaction (cancel restores it). */
  const snapshotRef = useRef<string | null>(null);
  /** JSON of the last saved or opened file (dirty = snapshot differs). */
  const savedRef = useRef<string | null>(null);
  /**
   * The next snapshot is the saved state: a file opened with its undo history was rebuilt by replay,
   * and the replayed text may differ from the file's in key order only.
   */
  const baselineRef = useRef(false);
  const fileNameRef = useRef(fileName);
  fileNameRef.current = fileName;
  const hostRef = useRef({ onChange, onFile, onCreateDrawing, onFault });
  hostRef.current = { onChange, onFile, onCreateDrawing, onFault };
  /** Kernel calls of the document since its base (undo history across a worker restart). */
  const journal = useRef(new EditJournal()).current;
  /**
   * A module failure is recovered automatically once; again only after a completed operation
   * (a failure right after the recovery would otherwise restart the module in a loop).
   */
  const autoRecoverRef = useRef(true);
  const openInputRef = useRef<HTMLInputElement | null>(null);
  /** Place of the sketch editor's ribbon (the part ribbon is hidden while a sketch is edited). */
  const [sketchRibbonHost, setSketchRibbonHost] = useState<HTMLDivElement | null>(null);
  const panelRef = useRef<PanelState | null>(null);
  const viewRef = useRef<KernelViewportHandle | null>(null);
  const densityRef = useRef(density);
  densityRef.current = density;
  const materialRef = useRef(materialId);
  materialRef.current = materialId;
  const sketchModeRef = useRef(sketchMode);
  sketchModeRef.current = sketchMode;
  /** A sketch editor is open (set when it opens and closes, ahead of the render). */
  const sketchOpenRef = useRef(false);
  const selectedRef = useRef(selectedId);
  selectedRef.current = selectedId;

  const catalogRef = useRef(catalog);
  catalogRef.current = catalog;
  /** Last snapshot reported to the host (without the unfinished work) and whether it differs from the file. */
  const lastFileRef = useRef<{ file: DocumentFile; dirty: boolean } | null>(null);
  /** Data and undo steps of the sketch being edited (reported by the sketch editor). */
  const sketchDraftRef = useRef<{ data: SketchData; history: SketchData[] } | null>(null);
  const reportTimer = useRef<number | null>(null);
  const reportedAt = useRef(0);

  /** The unfinished work: the open panel and the sketch being edited. */
  const currentPending = (): PartPending | undefined => {
    const sm = sketchModeRef.current;
    const draft = sketchDraftRef.current;
    const sketch =
      sm && draft && sketchOpenRef.current
        ? { featureId: sm.featureId, isNew: sm.isNew, origin: sm.origin, position: sm.origin?.position ?? 0 }
        : null;
    return buildPending(panelRef.current, sketch, draft);
  };

  /** Reports the last snapshot with the unfinished work to the host (draft, "modified" mark). */
  const publish = (file: DocumentFile, dirty: boolean) => {
    lastFileRef.current = { file, dirty };
    const pending = currentPending();
    hostRef.current.onChange?.(pending ? { ...file, pending } : file, dirty || pending !== undefined);
    reportedAt.current = Date.now();
  };

  /** The panel or the sketch changed: the draft is updated, at most every 250 ms (sketch drags). */
  const reportPending = () => {
    if (reportTimer.current !== null) return;
    const wait = 250 - (Date.now() - reportedAt.current);
    const emit = () => {
      reportTimer.current = null;
      const last = lastFileRef.current;
      if (last) publish(last.file, last.dirty);
    };
    if (wait <= 0) emit();
    else reportTimer.current = window.setTimeout(emit, wait);
  };

  const setPanel = (p: PanelState | null) => {
    panelRef.current = p;
    setPanelState(p);
    reportPending();
  };

  const densityValue = (): number | null => {
    const d = Number(densityRef.current);
    return Number.isFinite(d) && d > 0 ? d : null;
  };

  /** The material saved with the part file: library id (or 'custom') and density, kg/m^3. */
  const savedMaterial = (): PartMaterial | undefined => {
    const d = densityValue();
    return d === null ? undefined : { id: materialRef.current, density: d };
  };

  /** Document text with the part's material (the file, the draft and the snapshot carry it). */
  const saveText = (doc: PartDoc, options: { includeCache?: boolean } = {}): Promise<string> => doc.save({ ...options, material: savedMaterial() });

  /** Takes the material of an opened file, or the default one for a file without. */
  const applyFileMaterial = (m: PartMaterial | null) => {
    const id = m ? m.id : CUSTOM_MATERIAL;
    const value = m ? String(m.density) : DEFAULT_DENSITY;
    materialRef.current = id;
    densityRef.current = value;
    setMaterialId(id);
    setDensity(value);
  };

  /** Reads everything shown from the document (after every call that changes it). */
  const refresh = useCallback(async (p: PanelState | null = panelRef.current, selected: string | null = selectedRef.current) => {
    const doc = docRef.current;
    if (!doc) return;
    try {
      const [features, state, variables, properties, shown, configurations, meshList, documentProperties, sectionList, measureList, sheetMetal, measures, rules, violations, project, derived, surfaces, analysisList, mateRefList] = await Promise.all([
        doc.features(),
        doc.state(),
        doc.variables(),
        doc.properties('final', densityValue()),
        doc.tessellate(shownTarget(p, sketch3dTargetRef.current), MESH_PARAMS),
        doc.configurations(),
        doc.meshes(),
        doc.documentProperties(),
        doc.sections(),
        doc.measurements(),
        doc.sheetMetal(),
        doc.measureVariables(),
        doc.rules(),
        doc.violations(),
        doc.projectVariables(),
        doc.derivedSources(),
        doc.surfaceBodies(),
        doc.analyses(),
        doc.mateReferences(),
      ]);
      // Display meshes: fetched again only when the placement of a mesh changed.
      const cache = meshCacheRef.current;
      const geoms = new Map<string, MeshGeometry>();
      for (const m of meshList) {
        const placement = JSON.stringify([m.unit, m.rotation, m.translation]);
        let entry = cache.get(m.id);
        if (!entry || entry.placement !== placement) {
          entry = { placement, geometry: await doc.meshGeometry(m.id) };
          cache.set(m.id, entry);
        }
        geoms.set(m.id, entry.geometry);
      }
      for (const id of [...cache.keys()]) if (!geoms.has(id)) cache.delete(id);
      const sketchId = p?.type === 'Sketch' ? p.featureId : selected;
      const sketch = features.find((f) => f.id === sketchId && f.type === 'Sketch');
      const sketchMesh = sketch?.sketchResult?.hasFaces ? await doc.tessellate(`sketch:${sketch.id}`, MESH_PARAMS) : null;
      // Bodies of the shape shown (the viewport frames new bodies outside the view).
      const target = shownTarget(p, sketch3dTargetRef.current);
      const bodies = target === 'final' ? properties.counts.solids : (await doc.properties(target)).counts.solids;
      if (docRef.current !== doc) return;
      setSnapshot({ features, doc: state, variables, properties, configurations, documentProperties, sheetMetal, measures, rules, violations, project, derived, surfaces });
      if (flatOnRef.current) {
        try {
          setFlat({ pattern: await doc.flatPattern() });
        } catch (e) {
          if (!isCancelled(e)) setFlat({ error: kernelMessageLine(localizeKernelError(tRef.current, e)) });
        }
      }
      setMeshes(meshList);
      setSavedSections(sectionList);
      setSavedMeasures(measureList);
      setSavedAnalyses(analysisList);
      setMateRefs(mateRefList);
      setMeshGeoms(geoms);
      setShownBodies(bodies);
      // Surface bodies: hidden ones leave the mesh of the final shape; a failed knit shows the shape before it with
      // its free edges highlighted (the node is selected in the tree).
      let shownMesh = shown;
      let free: number[] = [];
      const knit = target === 'final' ? features.find((f) => f.id === selected && f.type === 'KnitSurface' && f.state === 'error') : undefined;
      const freeNames = knit ? freeEdgeNames(knit.messages) : [];
      let faces: number[] = [];
      const failed = target === 'final' ? features.find((f) => f.id === selected && (f.type === 'ReplaceFace' || f.type === 'MidSurface') && f.state === 'error') : undefined;
      const faceNames = failed ? problemFaceNames(failed.messages) : [];
      if (failed && faceNames.length > 0) {
        shownMesh = await doc.tessellate(`before:${failed.id}`, MESH_PARAMS);
        faces = (await doc.findElements(`before:${failed.id}`, 'face', faceNames)).filter((i) => i >= 0);
      } else if (knit && freeNames.length > 0) {
        shownMesh = await doc.tessellate(`before:${knit.id}`, MESH_PARAMS);
        free = (await doc.findElements(`before:${knit.id}`, 'edge', freeNames)).filter((i) => i >= 0);
      } else if (target === 'final') {
        shownMesh = hideSurfaceBodies(shown, hiddenSurfaceIndices(surfaces));
      }
      if (docRef.current !== doc) return;
      setFreeEdges(free);
      setProblemFaces(faces);
      setMesh(shownMesh);
      setOverlay(sketchMesh);
    } catch (e) {
      if (!isCancelled(e)) setError(describeError(e));
    }
  }, []);

  /** Takes the snapshot of the document when no transaction is open and reports it as a draft. */
  const takeSnapshot = useCallback(async (doc: PartDoc) => {
    const state = await doc.state();
    if (state.inTransaction) return;
    const text = await saveText(doc);
    if (docRef.current !== doc) return;
    snapshotRef.current = text;
    if (baselineRef.current) {
      baselineRef.current = false;
      savedRef.current = text;
    }
    journal.commit(text, historyKey(state));
    publish({ kind: 'part', name: fileNameRef.current, text, journal: packJournal(journal.record(), text) }, text !== savedRef.current);
  }, []);

  /** Runs a document call; errors go to the error bar, the view is refreshed either way. */
  const run = useCallback(
    (body: (doc: PartDoc) => Promise<void> | void, p?: PanelState | null | (() => PanelState | null)): Promise<boolean> => {
      const task = queueRef.current.then(async () => {
        const doc = docRef.current;
        if (!doc) return false;
        setError(null);
        let ok = true;
        try {
          await body(doc);
        } catch (e) {
          if (isCancelled(e) || docRef.current !== doc) return false;
          setError(describeError(e));
          ok = false;
        }
        setSelection(null);
        await refresh(p === undefined ? panelRef.current : typeof p === 'function' ? p() : p);
        if (ok) {
          await takeSnapshot(doc).catch(() => undefined);
          autoRecoverRef.current = true;
        }
        return ok;
      });
      queueRef.current = task.catch(() => undefined);
      return task;
    },
    [refresh, takeSnapshot],
  );

  /**
   * Makes `raw` the editor's document. Its journal starts empty (a new or opened document), or
   * continues `journalFrom` (the document was rebuilt from that journal).
   */
  const replaceDocument = useCallback(
    async (raw: PartDoc, saved: string | null, disposeOld = true, journalFrom: JournalRecord | null = null) => {
      const old = docRef.current;
      if (journalFrom) journal.adopt(journalFrom);
      else journal.restart();
      const doc = journal.track(raw, READ_ONLY_METHODS.part);
      docRef.current = doc;
      if (old && disposeOld) void old.dispose().catch(() => undefined);
      savedRef.current = saved;
      snapshotRef.current = null;
      setPanel(null);
      sketchOpenRef.current = false;
      sketchDraftRef.current = null;
      setSketchMode(null);
      setSelectedId(null);
      setSelection(null);
      setFrameKey((k) => k + 1);
      await refresh(null, null);
      await takeSnapshot(doc).catch(() => undefined);
    },
    [refresh, takeSnapshot],
  );

  useEffect(() => {
    let cancelled = false;
    let client: WasmClient<ModelingKernel> | null = null;
    (async () => {
      client = await loadModelingFrom(defaultModelingBaseUrl());
      if (cancelled) {
        client.dispose();
        return;
      }
      const cat = await client.root.catalog();
      const standards = await Promise.resolve(client.root.holeStandards()).catch(() => null);
      const library = await client.root.materials();
      const frameProfiles = await Promise.resolve(client.root.frameProfiles()).catch(() => null);
      let doc: PartDoc;
      let restored: { record: JournalRecord | null; outcome: RecoveryOutcome } | null = null;
      const stored = initial?.journal ? unpackJournal(initial.journal, initial.text) : null;
      if (initial && stored) {
        // A draft with its edit journal: rebuilt with the undo history (or loaded from its text).
        let first: WasmClient<ModelingKernel> | null = client;
        const r = await recoverDocument(stored, initial.text, partRecovery(async () => {
          const c = first ?? (await loadModelingFrom(defaultModelingBaseUrl()));
          first = null;
          return c;
        }));
        client = r.client;
        doc = r.doc as PartDoc;
        restored = { record: r.outcome.kind === 'history' ? stored : null, outcome: r.outcome };
        onFile?.(initial);
      } else if (initial) {
        const loaded = await client.root.loadDocument(initial.text);
        doc = loaded.document;
        applyFileMaterial(loaded.material);
        onFile?.(initial);
      } else {
        doc = await client.root.createDocument();
      }
      if (cancelled) return;
      setKernel(client);
      setCatalog(cat);
      setHoleStandards(standards);
      setFrameLibrary(frameProfiles);
      setMaterials(library);
      setStatus('ready');
      baselineRef.current = !!initial && !initialDirty && restored !== null;
      await replaceDocument(doc, initial && !initialDirty ? initial.text : null, true, restored?.record ?? null);
      if (restored) setNotice(draftRestoreNotice(t, restored.outcome, initial?.journalFromFile ? 'file' : 'draft'));
      else if (initial?.historyIgnored !== undefined) setNotice(t('history.ignored', { reason: initial.historyIgnored }));
      // A restored draft keeps its "modified" state: the saved file is unknown.
      if (initial && !initialDirty) savedRef.current = snapshotRef.current;
      const pend = asPending(initial?.pending);
      if (pend) {
        const text = await restorePendingRef.current(pend, cat);
        if (text) setNotice((n) => [n, text].filter(Boolean).join(' '));
      }
    })().catch((e: unknown) => {
      if (cancelled) return;
      setStatus('failed');
      setError(describeError(e));
      // The module failed in its first call (the opened file): nothing completed to recover.
      if (isModuleFault(e)) {
        const f = e as { code: string; detail: string };
        hostRef.current.onFault?.({ module: 'modeling', code: f.code, detail: f.detail, recovering: false });
      }
    });
    return () => {
      cancelled = true;
      docRef.current = null;
      if (reportTimer.current !== null) window.clearTimeout(reportTimer.current);
      client?.dispose();
    };
    // The kernel loads once per editor; `initial` is a mount-time choice.
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, []);

  /** How the recovery loads a part from text and reads it back (src/ui/worker/recovery.ts). */
  const partRecovery = (start: () => Promise<WasmClient<ModelingKernel>>): RecoveryEditor<WasmClient<ModelingKernel>, PartDoc> => ({
    start,
    load: async (client, text) => {
      const loaded = await client.root.loadDocument(text);
      applyFileMaterial(loaded.material);
      return loaded.document;
    },
    current: async (doc, target) => {
      applyFileMaterial(materialOfText(target));
      const state = await doc.state();
      return { snapshot: await saveText(doc), history: historyKey(state) };
    },
    dispose: (doc) => doc.dispose(),
  });

  /**
   * After a cancel (the running call is stopped by terminating the worker) or a module failure:
   * a new worker, the document rebuilt from the journal with its undo history, or loaded from
   * the last snapshot without it. Not restored: the interrupted operation (its calls are listed
   * in the notice), changes of an open panel or sketch (their transaction).
   */
  const recover = useCallback(async (cause: RecoveryCause) => {
    const old = kernelRef.current;
    if (!old) return;
    // Calls in flight in the worker, also queries and calls on the module object (e.g. loadDocument).
    const inFlight = old.pendingCalls().map((c) => c.method);
    if (cause.kind === 'cancel') old.cancel(t('part.cancelledByUser'));
    const record = journal.record();
    const lost = [...journal.lost(), ...inFlight];
    const pendingNow = currentPending();
    const snapshot = snapshotRef.current;
    const saved = savedRef.current;
    // Calls failing with the old worker now end quietly (their run() sees another document).
    docRef.current = null;
    setKernel(null);
    setStatus('loading');
    queueRef.current = Promise.resolve();
    if (cause.kind === 'fault') {
      const info = { module: cause.module, code: cause.code, detail: cause.detail };
      const nothing = record === null && snapshot === null;
      if (nothing || !autoRecoverRef.current) {
        setStatus('failed');
        setError({ code: cause.code, message: recoveryFailedNotice(t, cause, t(nothing ? 'recovery.noSnapshot' : 'recovery.repeated')) });
        hostRef.current.onFault?.({ ...info, recovering: false });
        return;
      }
      autoRecoverRef.current = false;
      hostRef.current.onFault?.({ ...info, recovering: true });
    }
    try {
      const r = await recoverDocument(record, snapshot, partRecovery(() => loadModelingFrom(defaultModelingBaseUrl())));
      const doc = r.doc ?? (await r.client.root.createDocument());
      setKernel(r.client);
      setStatus('ready');
      await replaceDocument(doc, saved, false, r.outcome.kind === 'history' ? record : null);
      savedRef.current = saved;
      setNotice(recoveryNotice(t, cause, r.outcome, lost));
      if (pendingNow) {
        // The open panel or sketch was in the transaction the old worker took with it.
        const text = await restorePendingRef.current(pendingNow, catalogRef.current);
        if (text) setNotice((n) => [n, text].filter(Boolean).join(' '));
      }
    } catch (e) {
      setStatus('failed');
      setError({ code: cause.kind === 'cancel' ? 'Cancelled' : cause.code, message: recoveryFailedNotice(t, cause, describeError(e).message) });
      if (cause.kind === 'fault') hostRef.current.onFault?.({ module: cause.module, code: cause.code, detail: cause.detail, recovering: false });
    }
  }, [replaceDocument, t]);
  recoverRef.current = recover;

  // ------------------------------------------------------------- panel

  const specOf = (type: string) => catalog.find((c) => c.type === type);

  /** Opens the panel of a new feature; `options` presets option values (Extrude in cut mode). */
  const openAdd = (type: string, options?: Record<string, string>) => {
    const spec = specOf(type);
    const doc = docRef.current;
    if (!spec || !doc || panelRef.current) return;
    const position = snapshot.doc?.rollback ?? snapshot.features.length;
    const base = newFeatureForm(spec, snapshot.features, position);
    const form = options ? { ...base, options: { ...base.options, ...options } } : base;
    const p: PanelState = { mode: 'add', type, featureId: null, position, form, activeSlot: firstPickSlot(spec, form) };
    void run((d) => d.beginTransaction(t('part.tx.add', { feature: caption(t, 'part.feature.', type) })), p).then((ok) => ok && setPanel(p));
  };

  const openEdit = (feature: FeatureView) => {
    const spec = specOf(feature.type);
    if (!spec || panelRef.current) return;
    const p: PanelState = {
      mode: 'edit',
      type: feature.type,
      featureId: feature.id,
      position: feature.index,
      form: existingFeatureForm(spec, feature),
      activeSlot: null,
    };
    void run((d) => d.beginTransaction(t('part.tx.edit', { feature: feature.label })), p).then((ok) => ok && setPanel(p));
  };

  /** Applies the form to the document (inside the panel's transaction) and rebuilds. */
  const applyPanel = async (p: PanelState): Promise<PanelState | null> => {
    const doc = docRef.current;
    if (!doc || !kernel) return null;
    let next: PanelState | null = null;
    await run(async (d) => {
      let sketch;
      if (p.form.template) {
        sketch =
          p.form.template.kind === 'path'
            ? pathSketch(p.form.template.path, t)
            : await kernel.root.sketchTemplate(templateProfiles(p.form.template, t));
      }
      if (p.form.dimensions && p.featureId) {
        const current = (await d.feature(p.featureId)).sketch;
        if (current) sketch = applySketchDimensions(current, p.form.dimensions);
      }
      let id = p.featureId;
      if (id === null) id = await d.addFeature(toFeatureSpec(p.form, sketch), p.position);
      else await d.editFeature(id, toFeatureEdits(p.form, sketch));
      await d.rebuild();
      next = { ...p, featureId: id, activeSlot: null };
    }, () => next ?? { ...p, activeSlot: null });
    return next;
  };

  const preview = async () => {
    const p = panelRef.current;
    if (!p) return;
    const next = await applyPanel(p);
    if (next && panelRef.current) setPanel(next);
  };

  const confirm = async () => {
    const p = panelRef.current;
    if (!p) return;
    const next = await applyPanel(p);
    if (!next || !panelRef.current) return;
    if (await run((d) => d.commitTransaction(), null)) setPanel(null);
  };

  const cancel = () => {
    if (!panelRef.current) return;
    setPanel(null);
    void run(async (d) => {
      await d.abortTransaction();
      await d.rebuild();
    }, null);
  };

  const changeForm = (form: FeatureForm) => {
    const p = panelRef.current;
    if (!p) return;
    // A new mode of fillet or chamfer (type, target) asks for its own first pick.
    const spec = specOf(p.type);
    const modeChanged =
      form.options.type !== p.form.options.type ||
      form.options.target !== p.form.options.target ||
      // Base operations: a new end condition, start, second direction or orientation asks for its pick.
      ['extent', 'extent2', 'start', 'orientation'].some((o) => form.options[o] !== p.form.options[o]) ||
      // Loft of level 2 and boundary: the end conditions, the source of the curves, the continuity of a curve.
      ['startCondition', 'endCondition', 'guides', 'centerline', 'boundaryLayout'].some((o) => form.options[o] !== p.form.options[o]) ||
      Object.keys(form.options).some((o) => /^curve\d+(Continuity|Source)$/.test(o) && form.options[o] !== p.form.options[o]);
    setPanel({ ...p, form, activeSlot: spec && modeChanged ? firstPickSlot(spec, form) : p.activeSlot });
  };

  /** Adds the edges that continue the picked edges smoothly to the 'edges' slot (tangent chain). */
  const expandChain = async () => {
    const doc = docRef.current;
    const p = panelRef.current;
    if (!doc || !p) return;
    const known = (p.form.references.edges ?? []).filter((r) => r.index !== null).map((r) => r.index as number);
    if (known.length === 0) return;
    try {
      const indices = await doc.expandEdges(shownTarget(p), 'tangentChain', known);
      const refs = await Promise.all(indices.map(async (index) => ({ ref: await doc.makeReference(shownTarget(p), 'edge', index), index })));
      const current = panelRef.current;
      if (!current) return;
      const before = current.form.references.edges ?? [];
      const merged = [...before, ...refs.filter((r) => !before.some((b) => b.ref.name === r.ref.name))];
      setPanel({ ...current, form: { ...current.form, references: { ...current.form.references, edges: merged } } });
    } catch (e) {
      if (!isCancelled(e)) setError(describeError(e));
    }
  };

  /** Mid surface, manual pairs: the pairs of parallel faces the kernel finds go to the slots 'faces' and 'faces2'. */
  const findMidPairs = async () => {
    const doc = docRef.current;
    const p = panelRef.current;
    if (!doc || !p) return;
    try {
      const threshold = Number(p.form.parameters.threshold ?? '10');
      const pairs = await doc.findMidPairs(shownTarget(p), Number.isFinite(threshold) ? threshold : 10, []);
      if (pairs.length === 0) {
        setError({ code: 'OperationFailed', message: tRef.current('part.panel.midPairsNone') });
        return;
      }
      const target = shownTarget(p);
      const make = async (index: number) => ({ ref: await doc.makeReference(target, 'face', index), index });
      const first = await Promise.all(pairs.map((x) => make(x.first)));
      const second = await Promise.all(pairs.map((x) => make(x.second)));
      const current = panelRef.current;
      if (!current) return;
      setPanel({ ...current, form: { ...current.form, references: { ...current.form.references, faces: first, faces2: second } } });
    } catch (e) {
      if (!isCancelled(e)) setError(describeError(e));
    }
  };

  const activateSlot = (slot: string | null) => {
    const p = panelRef.current;
    if (!p) return;
    const next = { ...p, activeSlot: slot };
    setPanel(next);
    void refresh(next);
  };

  /**
   * Puts the unfinished work of a lost session back (docs/ui/APP_SHELL.md, «Незавершённая панель и
   * эскиз»): a new transaction, then the panel with the typed values or the sketch editor with its
   * data and undo steps. Returns the notice text.
   */
  const restorePending = async (p: PartPending, cat: FeatureTypeSpec[]): Promise<string> => {
    const doc = docRef.current;
    if (!doc) return '';
    const failed = (reason: string) => t('recovery.pendingFailed', { reason });
    try {
      const features = await doc.features();
      if (p.sketch) {
        const sk = p.sketch;
        const position = Math.min(sk.position, features.length);
        let id = sk.featureId;
        if (sk.isNew) {
          const spec = sk.spec;
          if (!spec) return failed(t('recovery.pendingNoSpec'));
          let added: string | null = null;
          const ok = await run(async (d) => {
            await d.beginTransaction(t('part.tx.sketch'));
            try {
              added = await d.addFeature({ ...spec, sketch: sk.data }, position);
              await d.rebuild();
            } catch (e) {
              if (!isCancelled(e)) {
                await d.abortTransaction();
                await d.rebuild();
              }
              throw e;
            }
          }, null);
          if (!ok || !added) return failed(t('recovery.pendingSketchFailed'));
          id = added;
        } else {
          const node = features.find((f) => f.id === id);
          if (!node) return failed(t('recovery.pendingNodeGone', { id }));
          if (!(await run((d) => d.beginTransaction(t('part.tx.editSketch', { feature: node.label })), null))) return failed(t('recovery.pendingSketchFailed'));
        }
        await enterSketch(id, sk.isNew, sk.isNew && sk.spec ? { spec: sk.spec, position } : null, { data: sk.data, history: sk.history });
        return t('recovery.pendingSketch', { points: sk.data.points.length, steps: sk.history.length });
      }
      const panel = p.panel;
      if (!panel) return '';
      if (!cat.some((c) => c.type === panel.type)) return failed(t('recovery.pendingNoType', { type: panel.type }));
      let txName: string;
      if (panel.mode === 'edit') {
        const node = features.find((f) => f.id === panel.featureId);
        if (!node) return failed(t('recovery.pendingNodeGone', { id: panel.featureId ?? '' }));
        txName = t('part.tx.edit', { feature: node.label });
      } else {
        txName = t('part.tx.add', { feature: caption(t, 'part.feature.', panel.type) });
      }
      const restored: PanelState = { ...panel, position: panel.mode === 'add' ? Math.min(panel.position, features.length) : panel.position };
      if (!(await run((d) => d.beginTransaction(txName), restored))) return failed(t('recovery.pendingPanelFailed'));
      setPanel(restored);
      return t('recovery.pendingPanel', { name: caption(t, 'part.feature.', panel.type) });
    } catch (e) {
      return isCancelled(e) ? '' : failed(describeError(e).message);
    }
  };
  const restorePendingRef = useRef(restorePending);
  restorePendingRef.current = restorePending;

  // ------------------------------------------------------------- material

  /** Chooses a library material: its density replaces the field, the mass is recomputed, the file changes. */
  const chooseMaterial = async (id: string) => {
    const doc = docRef.current;
    if (!doc) return;
    materialRef.current = id;
    setMaterialId(id);
    if (id !== CUSTOM_MATERIAL) {
      const m = materials.find((x) => x.id === id);
      if (m) {
        densityRef.current = String(m.density);
        setDensity(String(m.density));
      }
    }
    await refresh();
    await takeSnapshot(doc).catch(() => undefined);
  };

  const [customMaterials, setCustomMaterials] = useState(false);

  /** The user's library has changed: the list, and the saved grade with its density. */
  const reloadMaterials = async (chosen: string | null) => {
    const client = kernel;
    const doc = docRef.current;
    if (!client || !doc) return;
    const list = await client.root.materials();
    setMaterials(list);
    const m = chosen ? list.find((x) => x.id === chosen) : undefined;
    if (!m) return;
    materialRef.current = m.id;
    setMaterialId(m.id);
    densityRef.current = String(m.density);
    setDensity(String(m.density));
    await refresh();
    await takeSnapshot(doc).catch(() => undefined);
  };

  /** A density typed by hand no longer belongs to a library material. */
  const typeDensity = (value: string) => {
    densityRef.current = value;
    materialRef.current = CUSTOM_MATERIAL;
    setDensity(value);
    setMaterialId(CUSTOM_MATERIAL);
  };

  // ------------------------------------------------------------- measurements and section

  const visibleMeshes = useMemo(() => meshes.filter((m) => m.visible), [meshes]);
  const meshBox = useMemo(
    () =>
      unionBox([
        mesh ? boxOfPositions(mesh.positions) : null,
        ...visibleMeshes.map((m) => ({ min: m.properties.min, max: m.properties.max })),
      ]),
    [mesh, visibleMeshes],
  );
  const props0 = snapshot.properties;
  // The picks of a measurement refer to the model and the meshes: dropped when they change.
  const modelKey = useMemo(
    () =>
      JSON.stringify([
        props0?.volume ?? null,
        props0?.counts ?? null,
        props0?.boundingBox ?? null,
        shownBodies,
        meshes.map((m) => [m.id, m.unit, m.rotation, m.translation, m.visible]),
      ]),
    [props0, shownBodies, meshes],
  );
  const referenceMeshes = useMemo<ReferenceMeshDisplay[]>(
    () =>
      visibleMeshes.flatMap((m) => {
        const g = meshGeoms.get(m.id);
        return g
          ? [{ key: m.id, positions: g.positions, indices: g.indices, opacity: m.opacity, highlight: meshHighlightTriangles?.mesh === m.id ? meshHighlightTriangles.triangles : null }]
          : [];
      }),
    [visibleMeshes, meshGeoms, meshHighlightTriangles],
  );
  const visibleMeshIdsRef = useRef<string[]>([]);
  visibleMeshIdsRef.current = visibleMeshes.map((m) => m.id);
  // The saved section that cuts the model replaces the live one; a saved measurement chosen in the list is drawn.
  const cuttingSection = useMemo(() => activeSection(savedSections), [savedSections]);
  const forcedPlane = useMemo(() => (cuttingSection ? savedPlane(cuttingSection) : null), [cuttingSection]);
  const shownMeasure = useMemo(() => {
    const row = savedMeasures.find((m) => m.id === shownMeasureId);
    return row ? measureOfRow(row) : null;
  }, [savedMeasures, shownMeasureId]);
  const tools = useViewTools({
    forcedPlane,
    shownMeasure,
    measure: async (spec) => {
      const doc = docRef.current;
      if (!doc) throw new Error('no document');
      return (await doc.measure(spec as MeasureSpecWithMesh, 'final')) as MeasureResult;
    },
    section: async (plane) => {
      const doc = docRef.current;
      if (!doc) throw new Error('no document');
      // The body's section (area) and the contours of the visible reference meshes.
      const body = (await doc.properties('final')).counts.solids > 0 ? await doc.section(plane, 'final') : { area: 0, polylines: [] };
      const lines = [...body.polylines];
      for (const id of visibleMeshIdsRef.current) lines.push(...(await doc.meshSection(id, plane)).polylines);
      return { area: body.area, polylines: lines };
    },
    box: meshBox,
    modelKey,
  });
  const toolsRef = useRef(tools);
  toolsRef.current = tools;
  const datumPlanes = useMemo(() => datumPlaneIds(snapshot.features), [snapshot.features]);

  // Saved sections and measurements: every edit is a call to the document (file and undo).
  const saveLiveSection = () => {
    const live = toolsRef.current.savableSection;
    if (!live) return;
    const spec = liveSectionSpec(live.section, live.position);
    spec.visible = cuttingSection === null;
    void run(async (d) => {
      await d.addSection(spec);
    }).then((ok) => {
      const sp = toolsRef.current.sectionPanel;
      if (ok && sp) sp.onChange({ ...sp.state, enabled: false });
    });
  };
  const addDatumSection = (datum: string, offset: number) => {
    void run(async (d) => {
      await d.addSection({ plane: 'datum', datum, offset, visible: cuttingSection === null });
    });
  };
  const editSection = (id: string, edits: Parameters<PartDocumentHandle['editSection']>[1]) => {
    void run(async (d) => {
      await d.editSection(id, edits);
    });
  };
  const setSectionVisible = (id: string, visible: boolean) => {
    const edits = visibilityEdits(savedSections, id, visible);
    if (edits.length === 0) return;
    void run(async (d) => {
      await d.beginTransaction(t('saved.tx.section'));
      try {
        for (const e of edits) await d.editSection(e.id, { visible: e.visible });
        await d.commitTransaction();
      } catch (e) {
        await d.abortTransaction().catch(() => undefined);
        await d.rebuild().catch(() => undefined);
        throw e;
      }
    });
  };
  const saveMeasure = () => {
    const spec = toolsRef.current.savableMeasure;
    if (!spec) return;
    void run(async (d) => {
      const id = await d.addMeasurement(spec as Parameters<PartDocumentHandle['addMeasurement']>[0]);
      setShownMeasureId(id);
    }).then((ok) => {
      if (ok) toolsRef.current.measurePanel.onActive(false);
    });
  };
  const sel = useElementSelection({
    modelKey: mesh,
    total: async (kind, indices) => {
      const doc = docRef.current;
      if (!doc) throw new Error('no document');
      // The kernel's own area of every face and length of every edge.
      const parts = await Promise.all(
        indices.map(async (index) =>
          ((await doc.measure({ type: kind === 'face' ? 'area' : 'length', a: { kind, index } } as MeasureSpecWithMesh, 'final')) as MeasureResult).value,
        ),
      );
      return parts.reduce((a, b) => a + b, 0);
    },
  });
  // A pick in the viewport replaces the faces and edges an analysis row highlighted.
  const pickedKey = JSON.stringify([sel.selected.faces, sel.selected.edges]);
  useEffect(() => setAnalysisHighlight(null), [pickedKey]);
  const selRef = useRef(sel);
  selRef.current = sel;
  // The one element picked in the viewport that a mate reference can name.
  const mateRefTarget = useMemo<MateReferenceTarget | null>(() => {
    const { faces, edges, vertices } = sel.selected;
    if (faces.length + edges.length + vertices.length !== 1) return null;
    if (faces.length === 1) return { kind: 'face', index: faces[0] };
    if (edges.length === 1) return { kind: 'edge', index: edges[0] };
    return { kind: 'vertex', index: vertices[0] };
  }, [sel.selected]);

  // ------------------------------------------------------------- reference meshes

  const insertMesh = async (file: File) => {
    const data = new Uint8Array(await file.arrayBuffer());
    void run(async (d) => {
      await d.addMesh({ fileName: file.name, data });
    });
  };

  // ------------------------------------------------------------- bodies as a part, derived parts (A6)

  /** Bodies of the part as a file of a new part that inserts them from this one with a link. */
  const saveBodiesAsPartFile = async () => {
    const doc = docRef.current;
    if (!doc) return;
    try {
      const base = fileNameRef.current.replace(/\.json$/i, '');
      const text = await doc.saveBodiesAsPartText([], base, { includeCache: true });
      downloadText(`${base}.derived.json`, text, 'application/json');
    } catch (e) {
      if (!isCancelled(e)) setError(describeError(e));
    }
  };

  /** A part from a file is inserted with a link: the source goes to the document, a derived-part node uses it. */
  const insertPart = async (file: File) => {
    const json = await file.text();
    void run(async (d) => {
      const id = await d.addDerivedSource({ name: file.name, json });
      await d.addFeature({ type: 'DerivedPart', options: { sourcePart: id } });
      await d.rebuild();
    });
  };

  /** The link: a new version of the source file reaches the derived parts (the source whose name is the file's). */
  const updateLinks = async (file: File) => {
    const json = await file.text();
    const sources = snapshot.derived;
    const target = sources.find((d) => d.name === file.name) ?? (sources.length === 1 ? sources[0] : null);
    if (!target) {
      setNotice(t('part.derived.pickSource', { file: file.name }));
      return;
    }
    void run(async (d) => {
      const changed = await d.updateDerivedSource(target.id, json);
      if (changed) await d.rebuild();
      setNotice(changed ? t('part.derived.updated', { count: 1 }) : t('part.derived.unchanged'));
    });
  };

  /** A STEP / IGES / BRep file becomes the body of the part (direct editing, B5). */
  const importBody = async (file: File) => {
    const name = file.name.toLowerCase();
    const format = name.endsWith('.brep') ? 'brep' : name.endsWith('.iges') || name.endsWith('.igs') ? 'iges' : 'step';
    const bytes = new Uint8Array(await file.arrayBuffer());
    void run(async (d) => {
      await d.importBody(bytes, format);
      await d.rebuild();
    });
  };

  const editMesh = (key: string | number, edits: ReferenceMeshEdits) => {
    const { name, ...rest } = edits;
    void run(async (d) => {
      await d.editMesh(String(key), name === undefined ? rest : { ...rest, label: name });
    });
  };

  const onPickMesh = (pick: MeshPick) => {
    const m = meshes.find((x) => x.id === pick.key);
    toolsRef.current.onPickMesh(pick.key, pick.triangle, pick.point, m ? meshSnap(m.properties.size) : 0);
  };

  // ------------------------------------------------------------- picking

  const activeSlotSpec = () => {
    const p = panelRef.current;
    if (!p || !p.activeSlot) return null;
    return specOf(p.type)?.references.find((r) => r.name === p.activeSlot) ?? null;
  };

  const pickElement = async (kind: 'face' | 'edge' | 'vertex', index: number | null, op?: SelectOp) => {
    const doc = docRef.current;
    if (!doc) return;
    const p = panelRef.current;
    if (!p && toolsRef.current.capturing) {
      // A measurement is being collected: the click picks its element.
      if (kind === 'face') toolsRef.current.onPickFace(index);
      else if (kind === 'edge') toolsRef.current.onPickEdge(index);
      return;
    }
    const slot = activeSlotSpec();
    try {
      if (p && slot) {
        if (index === null || slot.kind !== kind) return;
        const ref = await doc.makeReference(shownTarget(p), kind, index);
        const current = panelRef.current;
        if (!current || current.activeSlot !== slot.name) return;
        const before = current.form.references[slot.name] ?? [];
        const picks = togglePick(before, { ref, index }, slot.multiple);
        const form = { ...current.form, references: { ...current.form.references, [slot.name]: picks } };
        // A pick added to a single slot moves on to the next empty slot of the same kind, so a
        // plane through three points takes three clicks.
        const spec = specOf(current.type);
        const added = picks.length > 0 && picks.length >= before.length;
        const activeSlot = spec && added ? slotAfterPick(spec, form, slot.name) : current.activeSlot;
        setPanel({ ...current, activeSlot, form });
        return;
      }
      // No operation slot: the click edits the selection (Shift adds, Ctrl removes).
      selRef.current.pick(kind, index, op);
    } catch (e) {
      if (!isCancelled(e)) setError(describeError(e));
    }
  };

  const onPickFace = useCallback((pick: FacePick | null) => void pickElement('face', pick ? pick.faceIndex : null, pick?.op), [catalog, kernel]); // eslint-disable-line react-hooks/exhaustive-deps
  const onPickEdge = useCallback((pick: EdgePick | null) => void pickElement('edge', pick ? pick.edgeIndex : null, pick?.op), [catalog, kernel]); // eslint-disable-line react-hooks/exhaustive-deps
  const onPickVertex = useCallback((pick: VertexPick | null) => void pickElement('vertex', pick ? pick.vertexIndex : null, pick?.op), [catalog, kernel]); // eslint-disable-line react-hooks/exhaustive-deps
  const onPickBody = useCallback((pick: BodyPick | null) => selRef.current.pick('body', pick ? pick.bodyIndex : null, pick?.op), []);

  // A box: into the active operation slot (by its kind and the type filters), else the selection.
  const onBoxSelect = async (result: BoxResult, op: SelectOp) => {
    const doc = docRef.current;
    const p = panelRef.current;
    const spec = activeSlotSpec();
    if (!p || !spec) {
      selRef.current.box(result, op);
      return;
    }
    if (!doc) return;
    const found = spec.kind === 'face' ? result.faces : spec.kind === 'edge' ? result.edges : result.vertices;
    if (!spec.multiple && found.length !== 1) {
      if (found.length > 1) setError({ code: 'InvalidInput', message: t('sel.slotSingle', { count: found.length }) });
      return;
    }
    try {
      const refs = await Promise.all(found.map(async (index) => ({ ref: await doc.makeReference(shownTarget(p), spec.kind, index), index })));
      const current = panelRef.current;
      if (!current || current.activeSlot !== spec.name) return;
      const before = current.form.references[spec.name] ?? [];
      const names = new Set(refs.map((r) => r.ref.name));
      const picks =
        op === 'remove'
          ? before.filter((b) => !names.has(b.ref.name))
          : op === 'add'
            ? [...before, ...refs.filter((r) => !before.some((b) => b.ref.name === r.ref.name))]
            : refs;
      setPanel({ ...current, form: { ...current.form, references: { ...current.form.references, [spec.name]: picks } } });
    } catch (e) {
      if (!isCancelled(e)) setError(describeError(e));
    }
  };

  // A single selected face or edge gives the named element of the selection panel.
  useEffect(() => {
    const doc = docRef.current;
    const kind = sel.selected.faces.length === 1 ? 'face' : sel.selected.edges.length === 1 ? 'edge' : null;
    const index = kind === 'face' ? sel.selected.faces[0] : kind === 'edge' ? sel.selected.edges[0] : null;
    if (!doc || kind === null || index === null) {
      setSelection(null);
      return undefined;
    }
    let stale = false;
    doc.element('final', kind, index).then(
      (r) => {
        if (!stale) setSelection({ kind, index, name: r.name });
      },
      () => {
        if (!stale) setSelection(null);
      },
    );
    return () => {
      stale = true;
    };
  }, [sel.selected]);

  // ------------------------------------------------------------- tree, undo, files

  const treeAction = (f: FeatureView, action: TreeAction) => {
    switch (action) {
      case 'edit':
        if (f.type === 'Sketch3D') void editSketch3d(f);
        else openEdit(f);
        return;
      case 'editSketch':
        if (f.type === 'Sketch3D') void editSketch3d(f);
        else void editSketch(f);
        return;
      case 'suppress':
      case 'unsuppress':
        void run(async (d) => {
          await d.setSuppressed(f.id, action === 'suppress');
          await d.rebuild();
        });
        return;
      case 'remove':
        if (selectedId === f.id) setSelectedId(null);
        void run(async (d) => {
          await d.removeFeature(f.id);
          await d.rebuild();
        });
        return;
      case 'moveUp':
      case 'moveDown':
        void run(async (d) => {
          await d.moveFeature(f.id, f.index + (action === 'moveUp' ? -1 : 1));
          await d.rebuild();
        });
        return;
      case 'rollbackHere':
        void run(async (d) => {
          await d.setRollback(f.index + 1);
          await d.rebuild();
        });
        return;
    }
  };

  const undo = useCallback(() => {
    if (panelRef.current || sketchModeRef.current) return;
    void run(async (d) => {
      if ((await d.state()).canUndo) await d.undo();
    });
  }, [run]);

  const redo = useCallback(() => {
    if (panelRef.current || sketchModeRef.current) return;
    void run(async (d) => {
      if ((await d.state()).canRedo) await d.redo();
    });
  }, [run]);

  const newDocument = async () => {
    if (!kernel || panelRef.current) return;
    setError(null);
    try {
      applyFileMaterial(null);
      await replaceDocument(await kernel.root.createDocument(), null);
      setFileName(t('part.newFile'));
    } catch (e) {
      if (!isCancelled(e)) setError(describeError(e));
    }
  };

  const openFile = async (file: File) => {
    if (!kernel || panelRef.current) return;
    setError(null);
    try {
      const opened = documentFromFileText('part', file.name, await file.text());
      const stored = opened.journal ? unpackJournal(opened.journal, opened.text) : null;
      let document: PartDoc;
      let restored: { record: JournalRecord | null; outcome: RecoveryOutcome } | null = null;
      if (stored) {
        // A file with its undo history: rebuilt by replaying its journal (or loaded from its text).
        let first: WasmClient<ModelingKernel> | null = kernel;
        const r = await recoverDocument(stored, opened.text, partRecovery(async () => {
          const c = first ?? (await loadModelingFrom(defaultModelingBaseUrl()));
          first = null;
          return c;
        }));
        document = r.doc as PartDoc;
        restored = { record: r.outcome.kind === 'history' ? stored : null, outcome: r.outcome };
        // After a module failure during the replay the recovery replaced the client (and disposed the old one).
        if (r.client !== kernel) setKernel(r.client);
      } else {
        const loaded = await kernel.root.loadDocument(opened.text);
        document = loaded.document;
        applyFileMaterial(loaded.material);
      }
      setFileName(file.name);
      fileNameRef.current = file.name;
      baselineRef.current = restored !== null;
      await replaceDocument(document, opened.text, true, restored?.record ?? null);
      savedRef.current = snapshotRef.current;
      hostRef.current.onFile?.({ kind: 'part', name: file.name, text: opened.text, journal: opened.journal, journalFromFile: opened.journalFromFile });
      if (restored) setNotice(draftRestoreNotice(t, restored.outcome, 'file'));
      else if (opened.historyIgnored !== undefined) setNotice(t('history.ignored', { reason: opened.historyIgnored }));
    } catch (e) {
      if (!isCancelled(e)) setError(describeError(e));
    }
  };

  const saveFile = async () => {
    const doc = docRef.current;
    if (!doc) return;
    try {
      const text = await saveText(doc);
      const state = await doc.state();
      if (!state.inTransaction) {
        snapshotRef.current = text;
        journal.commit(text, historyKey(state));
      }
      const saved = saveDocument('part', fileName, text, journal);
      downloadText(fileName, saved.fileText, 'application/json');
      savedRef.current = text;
      hostRef.current.onFile?.(saved.file);
      publish(saved.file, false);
      setNotice(historySkipNotice(t, saved.skip));
    } catch (e) {
      if (!isCancelled(e)) setError(describeError(e));
    }
  };

  const createDrawing = async () => {
    const doc = docRef.current;
    if (!doc || !hostRef.current.onCreateDrawing) return;
    try {
      // With the BRep cache the drawing kernel does not rebuild the part.
      const text = await saveText(doc, { includeCache: true });
      hostRef.current.onCreateDrawing({ kind: 'part', name: fileName, text });
    } catch (e) {
      if (!isCancelled(e)) setError(describeError(e));
    }
  };

  const selectNode = (id: string | null) => {
    setSelectedId(id);
    void refresh(panelRef.current, id);
  };

  // ------------------------------------------------------------- sketch editor

  /** Opens the sketch editor on node `id` inside a transaction (docs/ui/SKETCH_EDITOR.md). */
  const enterSketch = async (
    id: string,
    isNew: boolean,
    origin: { spec: Parameters<PartDocumentHandle['addFeature']>[0]; position: number } | null = null,
    restore: { data: SketchData; history: SketchData[] } | null = null,
  ) => {
    const doc = docRef.current;
    if (!doc) return;
    let body: KernelMesh | null = null;
    try {
      body = await doc.tessellate(`before:${id}`, MESH_PARAMS);
    } catch (e) {
      if (isCancelled(e)) return;
      setError(describeError(e));
    }
    sketchDraftRef.current = restore;
    sketchOpenRef.current = true;
    setSketchMode({ featureId: id, isNew, body, origin, restore });
    reportPending();
  };

  const newSketch = async () => {
    const doc = docRef.current;
    if (!doc || panelRef.current || sketchMode) return;
    const position = snapshot.doc?.rollback ?? snapshot.features.length;
    let id: string | null = null;
    let origin: { spec: Parameters<PartDocumentHandle['addFeature']>[0]; position: number } | null = null;
    await run(async (d) => {
      await d.beginTransaction(t('part.tx.sketch'));
      const spec: Parameters<PartDocumentHandle['addFeature']>[0] = {
        type: 'Sketch',
        options: { plane: sketchPlane },
        sketch: { points: [], geometry: [], constraints: [], regions: [] },
      };
      if (sketchPlane === 'face') {
        if (selection?.kind !== 'face') throw new Error(t('part.pickPlanarFace'));
        spec.references = { face: [await d.makeReference('final', 'face', selection.index)] };
      }
      try {
        id = await d.addFeature(spec, position);
        await d.rebuild();
        origin = { spec, position };
      } catch (e) {
        if (isCancelled(e)) throw e;
        await d.abortTransaction();
        await d.rebuild();
        throw e;
      }
    }, null);
    if (id) await enterSketch(id, true, origin);
  };

  const editSketch = async (f: FeatureView) => {
    if (panelRef.current || sketchMode) return;
    if (await run((d) => d.beginTransaction(t('part.tx.editSketch', { feature: f.label })), null)) await enterSketch(f.id, false);
  };

  const closeSketch = () => {
    sketchOpenRef.current = false;
    sketchDraftRef.current = null;
    setSketchMode(null);
    reportPending();
  };

  const exitSketch = (data: SketchData) => {
    const mode = sketchMode;
    if (!mode) return;
    closeSketch();
    setSelectedId(mode.featureId);
    selectedRef.current = mode.featureId;
    void run(async (d) => {
      await d.editFeature(mode.featureId, { sketch: data });
      await d.rebuild();
      await d.commitTransaction();
    }, null);
  };

  // ------------------------------------------------------------- 3D sketch editor (docs/modeling/SKETCH3D.md)

  const refsOf = (f: FeatureView): Sketch3DRefs<TopoReference> => ({
    vertices: f.references.vertices ?? [],
    edges: f.references.edges ?? [],
    faces: f.references.faces ?? [],
  });

  const leaveSketch3d = () => {
    sketch3dTargetRef.current = null;
    setSketch3d(null);
    setSketch3dBinding(null);
  };

  /** A new 3D sketch: the node is added when the editor is done, inside the transaction opened here. */
  const newSketch3d = async () => {
    const doc = docRef.current;
    if (!doc || panelRef.current || sketchModeRef.current || sketch3dRef.current) return;
    const position = snapshot.doc?.rollback ?? snapshot.features.length;
    if (!(await run((d) => d.beginTransaction(t('sketch3d.tx.add')), null))) return;
    sketch3dTargetRef.current = 'final';
    setSketch3d({ featureId: null, target: 'final', position, initial: { data: emptySketch3D(), refs: emptyRefs<TopoReference>() } });
    await run(() => undefined, null);
  };

  const editSketch3d = async (f: FeatureView) => {
    if (panelRef.current || sketchModeRef.current || sketch3dRef.current || !f.sketch3d) return;
    const data = f.sketch3d;
    const refs = refsOf(f);
    if (!(await run((d) => d.beginTransaction(t('sketch3d.tx.edit', { feature: f.label })), null))) return;
    const target = `before:${f.id}`;
    sketch3dTargetRef.current = target;
    setSketch3d({ featureId: f.id, target, position: f.index, initial: { data, refs } });
    await run(() => undefined, null);
  };

  const exitSketch3d = (result: { data: Sketch3DData; refs: Sketch3DRefs<TopoReference> }) => {
    const mode = sketch3dRef.current;
    if (!mode) return;
    leaveSketch3d();
    const references = { vertices: result.refs.vertices, edges: result.refs.edges, faces: result.refs.faces };
    void run(async (d) => {
      let id = mode.featureId;
      if (id === null) id = await d.addFeature({ type: 'Sketch3D', sketch3d: result.data, references }, mode.position);
      else await d.editFeature(id, { sketch3d: result.data, references });
      await d.rebuild();
      await d.commitTransaction();
      setSelectedId(id);
      selectedRef.current = id;
    }, null);
  };

  const cancelSketch3d = () => {
    leaveSketch3d();
    void run(async (d) => {
      await d.abortTransaction();
      await d.rebuild();
    }, null);
  };

  const solveSketch3d = useCallback(
    async (data: Sketch3DData, refs: Sketch3DRefs<TopoReference>) => {
      const doc = docRef.current;
      const mode = sketch3dRef.current;
      if (!doc || !mode) throw new Error(t('part.failed'));
      return doc.solveSketch3D(data, { vertices: refs.vertices, edges: refs.edges, faces: refs.faces }, mode.featureId);
    },
    [t],
  );

  const makeSketch3dReference = useCallback(async (kind: 'vertex' | 'edge' | 'face', index: number) => {
    const doc = docRef.current;
    const mode = sketch3dRef.current;
    if (!doc || !mode) throw new Error('no document');
    return doc.makeReference(mode.target, kind, index);
  }, []);

  const cancelSketch = () => {
    closeSketch();
    void run(async (d) => {
      await d.abortTransaction();
      await d.rebuild();
    }, null);
  };

  useHotkeys(active && !sketchMode && !sketch3d, {
    undo,
    redo,
    save: () => void saveFile(),
    open: () => openInputRef.current?.click(),
    escape: () => cancel(),
    delete: () => {
      const f = snapshot.features.find((x) => x.id === selectedId);
      if (f && !panelRef.current) treeAction(f, 'remove');
    },
    fit: () => setFrameKey((k) => k + 1),
  });

  // ------------------------------------------------------------- test API

  const stateRef = useRef<PartModelerState | null>(null);
  stateRef.current = {
    status,
    error,
    features: snapshot.features.map((f) => ({
      id: f.id,
      type: f.type,
      label: f.label,
      state: f.state,
      messages: f.messages,
      suppressed: f.suppressed,
    })),
    doc: snapshot.doc,
    variables: snapshot.variables.map((v) => ({ name: v.name, expression: v.expression, value: v.value })),
    properties: snapshot.properties,
    surfaces: snapshot.surfaces,
    shownTriangles: mesh ? Math.floor(mesh.indices.length / 3) : 0,
    measures: snapshot.measures.map((m) => ({ name: m.name, quantity: m.quantity, value: m.value, error: m.error })),
    rules: snapshot.rules.map((r) => ({ id: r.id, condition: r.condition, satisfied: r.satisfied, error: r.error })),
    violations: snapshot.violations.map((v) => ({ id: v.id, severity: v.severity, message: v.message, messageEn: v.messageEn })),
    derived: snapshot.derived.map((d) => ({ id: d.id, name: d.name, revision: d.revision, error: d.error, bodies: d.bodies.map((b) => b.name), usedBy: d.usedBy })),
    project: snapshot.project && {
      source: snapshot.project.source,
      revision: snapshot.project.revision,
      variables: snapshot.project.variables.map((v) => ({ name: v.name, value: v.value })),
    },
    density: densityValue(),
    panel: panel && {
      mode: panel.mode,
      type: panel.type,
      featureId: panel.featureId,
      activeSlot: panel.activeSlot,
      picks: Object.fromEntries(Object.entries(panel.form.references).map(([s, l]) => [s, l.map((p) => p.ref.name)])),
    },
    curves: snapshot.features.flatMap((f) =>
      f.curve && f.curve.polylines.length > 0
        ? [
            {
              id: f.id,
              kind: f.curve.kind,
              length: f.curve.length,
              closed: f.curve.closed,
              components: f.curve.components,
              deviation: f.curve.deviation,
              points: f.curve.polylines.reduce((n, l) => n + l.length, 0),
              middle: f.curve.polylines[0][Math.floor(f.curve.polylines[0].length / 2)],
            },
          ]
        : [],
    ),
    selection,
    shownTarget: shownTarget(panel, sketch3d ? sketch3d.target : null),
    sketch3d: sketch3d && { featureId: sketch3d.featureId, isNew: sketch3d.featureId === null },
    sketchMode: sketchMode && { featureId: sketchMode.featureId, isNew: sketchMode.isNew },
    material: { id: materialId, density: densityValue(), libraryCount: materials.length },
    documentProperties: snapshot.documentProperties,
    tools: tools.state,
    elements: {
      mode: sel.filter.mode,
      faceTypes: sel.filter.faceTypes,
      edgeTypes: sel.filter.edgeTypes,
      boxSelect: sel.boxSelect,
      ...sel.selected,
      total: sel.total ? sel.total.value : null,
    },
    configurations: snapshot.configurations,
    configurationChecks: configChecks,
    meshes,
    savedSections,
    savedMeasures,
    savedAnalyses,
    analysisKind,
    analysisHighlight,
    shownMeasureId,
  };
  useEffect(() => {
    window.bendcorePartModeler = {
      getState: () => stateRef.current!,
      idle: () => waitIdle(() => [kernelRef.current]),
      worldToClient: (x, y, z) => {
        if (!viewRef.current) throw new Error('viewport is not mounted');
        return viewRef.current.worldToClient(x, y, z);
      },
    };
    return () => {
      delete window.bendcorePartModeler;
    };
  }, []);

  // ------------------------------------------------------------- render

  const slot = panel ? activeSlotSpec() : null;
  const measuring = !panel && tools.capturing;
  const pickMode: PickMode = measuring ? tools.pickMode : slot ? (slot.kind === 'edge' || slot.kind === 'vertex' ? slot.kind : 'face') : sel.filter.mode;
  const selecting = !measuring && !slot;
  const toolFaces = measuring ? tools.picks.filter((p) => p.kind === 'face').map((p) => p.index) : [];
  const toolEdges = measuring ? tools.picks.filter((p) => p.kind === 'edge').map((p) => p.index) : [];
  const slotPicks = panel && panel.activeSlot ? panel.form.references[panel.activeSlot] ?? [] : [];
  const pickedIndices = slotPicks.map((p) => p.index).filter((i): i is number => i !== null);
  const props = snapshot.properties;
  const docState = snapshot.doc;
  const datums = useMemo(() => datumGlyphs(snapshot.features), [snapshot.features]);
  const curves = useMemo(() => curveGlyphs(snapshot.features, selectedId), [snapshot.features, selectedId]);
  /** A curve picked in the viewport: the link slot of the open panel that takes it, else the node is selected. */
  const onPickCurve = (id: string) => {
    const current = panelRef.current;
    const spec = current ? specOf(current.type) : undefined;
    const slotName = current && spec ? linkSlotForCurve(spec, current.form, snapshot.features, current.position, id) : null;
    if (current && slotName) {
      setPanel({ ...current, form: { ...current.form, links: { ...current.form.links, [slotName]: id } } });
      return;
    }
    if (!current) selectNode(id);
  };
  const busyPanel = panel !== null || sketchMode !== null || sketch3d !== null;
  const panelSpec = panel ? specOf(panel.type) : undefined;
  const panelView = panel?.featureId ? snapshot.features.find((f) => f.id === panel.featureId) ?? null : null;

  const checkConfigurations = () =>
    void run(async (d) => {
      setConfigChecks(await d.checkConfigurations());
    });
  const ribbon = partRibbon(
    t,
    {
      ready: status === 'ready',
      busy: busyPanel,
      catalog,
      canUndo: Boolean(docState?.canUndo),
      canRedo: Boolean(docState?.canRedo),
      undoName: docState?.undoHistory.at(-1)?.name ?? null,
      redoName: docState?.redoHistory.at(-1)?.name ?? null,
      canCreateDrawing: Boolean(onCreateDrawing),
      measuring: tools.measurePanel.active,
      analysis: analysisKind,
      recognized: recognizedOpen,
      cutList: cutListOpen,
      meshPanel: meshPanelOpen,
      hasFrame: snapshot.features.some((f) => f.frame),
      moldCheck: moldCheckOpen,
      section: tools.sectionPanel && !tools.sectionPanel.disabled && !busyPanel ? tools.sectionPanel.state.enabled : null,
      configurationRows: snapshot.configurations?.rows.length ?? 0,
      bodies: snapshot.properties?.counts.solids ?? 0,
      derivedSources: snapshot.derived.length,
      canExport: status === 'ready' && snapshot.properties?.volume != null,
    },
    {
      newDocument: () => void newDocument(),
      openFile: (e) => {
        const file = e.target.files?.[0];
        if (file) void openFile(file);
        e.target.value = '';
      },
      openInputRef,
      save: () => void saveFile(),
      undo,
      redo,
      createDrawing: onCreateDrawing ? () => void createDrawing() : undefined,
      exportModel: (preset) =>
        setExportDialog(preset === 'step-pmi' ? { format: 'step', pmi: true } : { format: preset, pmi: false }),
      drawSketch: () => void newSketch(),
      plane: () => (
        <select
          value={sketchPlane}
          data-testid="sketch-plane"
          title={t('part.sketchPlane')}
          aria-label={t('part.sketchPlane')}
          disabled={status !== 'ready' || busyPanel}
          onChange={(e) => setSketchPlane(e.target.value)}
        >
          <option value="XY">XY</option>
          <option value="XZ">XZ</option>
          <option value="YZ">YZ</option>
          <option value="face">{t('part.selectedFace')}</option>
        </select>
      ),
      addFeature: (type, options) => (type === 'Sketch3D' ? void newSketch3d() : openAdd(type, options)),
      toggleMeasure: () => tools.measurePanel.onActive(!tools.measurePanel.active),
      toggleAnalysis: (kind) => setAnalysisKind((k) => (k === kind ? null : kind)),
      toggleRecognized: () => setRecognizedOpen((o) => !o),
      toggleCutList: () => setCutListOpen((o) => !o),
      toggleMoldCheck: () => setMoldCheckOpen((o) => !o),
      toggleMeshPanel: () => setMeshPanelOpen((o) => !o),
      importBody: (e) => {
        const file = e.target.files?.[0];
        if (file) void importBody(file);
        e.target.value = '';
      },
      toggleSection: () => {
        const sp = tools.sectionPanel;
        if (sp) sp.onChange({ ...sp.state, enabled: !sp.state.enabled });
      },
      insertMesh: (e) => {
        const file = e.target.files?.[0];
        if (file) void insertMesh(file);
        e.target.value = '';
      },
      checkConfigurations,
      saveBodiesAsPart: () => void saveBodiesAsPartFile(),
      insertPart: (e) => {
        const file = e.target.files?.[0];
        if (file) void insertPart(file);
        e.target.value = '';
      },
      updateLinks: (e) => {
        const file = e.target.files?.[0];
        if (file) void updateLinks(file);
        e.target.value = '';
      },
    },
  );

  return (
    <div className="kv-root pm-root">
      <Ribbon
        title={t('part.title')}
        testId="part-ribbon"
        className={sketchMode ? 'pm-ribbon-hidden' : undefined}
        quick={ribbon.quick}
        tabs={ribbon.tabs}
        status={
          <>
            <BusyIndicator client={kernel} onCancel={() => void recover({ kind: 'cancel' })} />
            <span className="kv-status" data-testid="modeling-status">
              {status === 'loading' && t('part.loading')}
              {status === 'ready' && t('part.ready')}
              {status === 'failed' && t('part.failed')}
            </span>
          </>
        }
      />
      <div className="pm-sketch-ribbon" ref={setSketchRibbonHost} />
      {error && (
        <div className="kv-error" role="alert" data-testid="modeling-error">
          <KernelMessageText code={error.code} message={error.message} />
        </div>
      )}
      {notice && (
        <div className="app-notice" role="status" data-testid="modeling-notice">
          {notice}
          <button type="button" onClick={() => setNotice(null)} aria-label={t('notify.dismiss')}>
            ×
          </button>
        </div>
      )}
      <main className="pm-main">
        <aside className="pm-left">
          <FeatureTree
            features={snapshot.features}
            rollback={docState?.rollback ?? null}
            selectedId={selectedId}
            disabled={busyPanel}
            onSelect={selectNode}
            onAction={treeAction}
            onClearRollback={() =>
              void run(async (d) => {
                await d.setRollback(null);
                await d.rebuild();
              })
            }
            surfaces={snapshot.surfaces}
            freeEdgeCount={freeEdges.length}
            problemFaceCount={problemFaces.length}
            onToggleSurface={(name, visible) => void run(async (d) => d.setSurfaceVisible(name, visible))}
          />
          <DocumentPropertiesPanel
            properties={snapshot.documentProperties}
            disabled={busyPanel || status !== 'ready'}
            onChange={(field, value) => void run((d) => d.setDocumentProperties({ [field]: value }))}
          />
          <SheetMetalPanel
            settings={snapshot.sheetMetal}
            flat={flat}
            disabled={busyPanel || status !== 'ready'}
            onChange={(settings) =>
              void run(async (d) => {
                await d.setSheetMetal(settings);
                await d.rebuild();
              })
            }
            onShowFlat={() => {
              flatOnRef.current = true;
              void run(() => undefined);
            }}
            onHideFlat={() => {
              flatOnRef.current = false;
              setFlat(null);
            }}
            onDownload={(kind) => {
              if (!flat || !('pattern' in flat)) return;
              const base = fileNameRef.current.replace(/(\.bcpart)?\.json$/i, '');
              if (kind === 'dxf') downloadText(`${base}.flat.dxf`, flat.pattern.dxf, 'application/dxf');
              else downloadText(`${base}.bends.csv`, `\uFEFF${flat.pattern.bendTableCsv}`, 'text/csv');
            }}
          />
          <ConfigurationPanel
            table={snapshot.configurations}
            variables={snapshot.variables.map((v) => v.name)}
            features={snapshot.features}
            materials={materials}
            checks={configChecks}
            disabled={busyPanel}
            onSetTable={(table) => {
              setConfigChecks(null);
              void run(async (d) => {
                await d.setConfigurations(table);
                await d.rebuild();
              });
            }}
            onSetCell={(row, column, value) => {
              setConfigChecks(null);
              void run(async (d) => {
                await d.setConfigurationCell(row, column, value);
                await d.rebuild();
              });
            }}
            onAddColumn={(column) =>
              void run(async (d) => {
                await d.addConfigurationColumn(column);
              })
            }
            onActivate={(designation) =>
              void run(async (d) => {
                await d.activateConfiguration(designation);
                await d.rebuild();
                // The material of the configuration becomes the material of the page (mass).
                const m = (await d.configurations()).material ?? '';
                const lib = materials.find((x) => x.id === m);
                if (lib) {
                  materialRef.current = lib.id;
                  densityRef.current = String(lib.density);
                  setMaterialId(lib.id);
                  setDensity(String(lib.density));
                }
              })
            }
            onCheck={checkConfigurations}
            onImportCsv={(text) => {
              setConfigChecks(null);
              void run(async (d) => {
                await d.importConfigurationsCsv(text);
                await d.rebuild();
              });
            }}
            onExportCsv={(decimal) =>
              void run(async (d) => {
                const csv = await d.exportConfigurationsCsv({ decimal });
                const base = fileNameRef.current.replace(/(\.bcpart)?\.json$/i, '');
                downloadText(`${base}.configurations.csv`, csv, 'text/csv');
              })
            }
            onImportXlsx={(bytes) => {
              setConfigChecks(null);
              void run(async (d) => {
                await d.importConfigurationsXlsx(bytes);
                await d.rebuild();
              });
            }}
            onExportXlsx={() =>
              void run(async (d) => {
                const bytes = await d.exportConfigurationsXlsx();
                const base = fileNameRef.current.replace(/(\.bcpart)?\.json$/i, '');
                downloadText(`${base}.configurations.xlsx`, bytes, 'application/vnd.openxmlformats-officedocument.spreadsheetml.sheet');
              })
            }
          />
          <ParametricsPanel
            measures={snapshot.measures}
            rules={snapshot.rules}
            violations={snapshot.violations}
            project={snapshot.project}
            features={snapshot.features}
            selection={selection}
            disabled={busyPanel}
            onSetMeasure={(m) =>
              void run(async (d) => {
                const spec: MeasureVariableSpec = { name: m.name, quantity: m.quantity, after: m.after };
                if (m.quantity === 'distance' && m.a && m.b) {
                  spec.a = await d.makeReference('final', m.a.kind, m.a.index);
                  spec.b = await d.makeReference('final', m.b.kind, m.b.index);
                }
                await d.setMeasureVariable(spec);
                await d.rebuild();
              })
            }
            onRemoveMeasure={(name) =>
              void run(async (d) => {
                await d.removeMeasureVariable(name);
                await d.rebuild();
              })
            }
            onSetRule={(rule) =>
              void run(async (d) => {
                await d.setRule(rule);
                await d.rebuild();
              })
            }
            onRemoveRule={(id) =>
              void run(async (d) => {
                await d.removeRule(id);
                await d.rebuild();
              })
            }
            onImportProject={(text, source) =>
              void run(async (d) => {
                const set = await kernelRef.current!.root.projectVariablesFromFile(text);
                await d.attachProjectVariables(set, source);
                await d.rebuild();
              })
            }
            onExportProject={() =>
              void run(async (d) => {
                const project = await d.projectVariables();
                if (!project) return;
                const text = await kernelRef.current!.root.projectVariablesToFile({
                  name: project.name,
                  revision: project.revision,
                  variables: project.variables.map((v) => ({ name: v.name, expression: v.expression, comment: v.comment })),
                });
                downloadText(`${project.name || 'project'}.variables.json`, text, 'application/json');
              })
            }
            onSyncProject={() =>
              void run(async (d) => {
                await d.syncProjectVariables();
                await d.rebuild();
              })
            }
            onDetachProject={() =>
              void run(async (d) => {
                await d.detachProjectVariables();
                await d.rebuild();
              })
            }
          />
          <section className="pm-variables">
            <h2>{t('part.variables')}</h2>
            <table>
              <tbody>
                {snapshot.variables.map((v) => (
                  <tr key={v.name} data-testid={`var-${v.name}`}>
                    <td>{v.name}</td>
                    <td>
                      <input
                        defaultValue={v.expression}
                        key={`${v.name}=${v.expression}`}
                        disabled={busyPanel}
                        onBlur={(e) => {
                          const expr = e.target.value;
                          if (expr !== v.expression) {
                            void run(async (d) => {
                              await d.setVariable(v.name, expr);
                              await d.rebuild();
                            });
                          }
                        }}
                      />
                    </td>
                    <td title={v.error ?? ''}>{v.error ? '!' : `= ${fmt(v.value, 4)}`}</td>
                    <td>
                      <button
                        type="button"
                        aria-label={t('part.removeVariable', { name: v.name })}
                        disabled={busyPanel}
                        onClick={() =>
                          void run(async (d) => {
                            await d.removeVariable(v.name);
                            await d.rebuild();
                          })
                        }
                      >
                        ×
                      </button>
                    </td>
                  </tr>
                ))}
                <tr>
                  <td>
                    <input
                      placeholder={t('part.variableName')}
                      value={newVar.name}
                      data-testid="var-new-name"
                      disabled={busyPanel}
                      onChange={(e) => setNewVar({ ...newVar, name: e.target.value })}
                    />
                  </td>
                  <td>
                    <input
                      placeholder={t('part.variableExpression')}
                      value={newVar.expression}
                      data-testid="var-new-expression"
                      disabled={busyPanel}
                      onChange={(e) => setNewVar({ ...newVar, expression: e.target.value })}
                    />
                  </td>
                  <td colSpan={2}>
                    <button
                      type="button"
                      data-testid="var-add"
                      disabled={busyPanel || !newVar.name.trim() || !newVar.expression.trim()}
                      onClick={async () => {
                        const ok = await run(async (d) => {
                          await d.setVariable(newVar.name.trim(), newVar.expression.trim());
                          await d.rebuild();
                        });
                        if (ok) setNewVar({ name: '', expression: '' });
                      }}
                    >
                      +
                    </button>
                  </td>
                </tr>
              </tbody>
            </table>
          </section>
        </aside>
        {sketchMode && docRef.current && kernel ? (
          <SketchEditor
            doc={docRef.current}
            kernel={kernel.root}
            featureId={sketchMode.featureId}
            body={sketchMode.body}
            onExit={exitSketch}
            onCancel={cancelSketch}
            ribbonHost={sketchRibbonHost}
            restore={sketchMode.restore}
            onDraft={(draft) => {
              sketchDraftRef.current = draft;
              reportPending();
            }}
          />
        ) : (
          <>
          <KernelViewport
            mesh={mesh}
            selectedFace={null}
            selectedFaces={analysisHighlight ? analysisHighlight.faces : measuring ? toolFaces : slot && slot.kind === 'face' ? pickedIndices : problemFaces.length > 0 ? problemFaces : selecting ? sel.selected.faces : []}
            selectedEdges={analysisHighlight ? analysisHighlight.edges : measuring ? toolEdges : slot && slot.kind === 'edge' ? pickedIndices : freeEdges.length > 0 ? freeEdges : selecting ? sel.selected.edges : []}
            selectedBodies={selecting ? sel.selected.bodies : []}
            filter={sel.filter}
            faceTypes={mesh?.faceTypes ?? null}
            edgeTypes={mesh?.edgeTypes ?? null}
            faceBodies={mesh?.faceBodies ?? null}
            boxSelect={!measuring && sel.boxSelect}
            onBoxSelect={(result, op) => void onBoxSelect(result, op)}
            onPickBody={onPickBody}
            clip={tools.viewport.clip}
            sectionLines={tools.viewport.sectionLines}
            measure={tools.viewport.measure}
            pickMode={sketch3d ? sketch3dBinding?.pickMode ?? 'none' : pickMode}
            sketch3d={sketch3d ? sketch3dBinding?.overlay ?? null : null}
            onSketch3dMove={(point) => sketch3dBinding?.move(point)}
            onSketch3dClick={(click) => sketch3dBinding?.click(click)}
            onPick={onPickFace}
            onPickEdge={onPickEdge}
            vertices={mesh?.vertices ?? null}
            onPickVertex={onPickVertex}
            selectedVertices={slot && slot.kind === 'vertex' ? pickedIndices : selecting ? sel.selected.vertices : []}
            datums={datums}
            curves={curves}
            onPickCurve={onPickCurve}
            analysis={analysisOverlay}
            overlay={overlay}
            autoFrame="first"
            frameKey={frameKey}
            bodyCount={shownBodies}
            referenceMeshes={referenceMeshes}
            onPickMesh={measuring && tools.meshPickable ? onPickMesh : null}
            onReady={(h) => {
              viewRef.current = h;
            }}
          />
          <aside className="pm-right kv-panel">
            {sketch3d ? (
              <Sketch3DEditor
                key={sketch3d.featureId ?? 'new'}
                featureId={sketch3d.featureId ?? t('part.feature.Sketch3D')}
                initial={sketch3d.initial}
                solve={solveSketch3d}
                makeReference={makeSketch3dReference}
                hasBody={!!mesh && mesh.faceSpans.length > 0}
                bind={setSketch3dBinding}
                onExit={exitSketch3d}
                onCancel={cancelSketch3d}
              />
            ) : panel && panelSpec ? (
              <FeaturePanel
                mode={panel.mode}
                spec={panelSpec}
                form={panel.form}
                view={panelView}
                features={snapshot.features}
                position={panel.position}
                activeSlot={panel.activeSlot}
                onChange={changeForm}
                onActivateSlot={activateSlot}
                onExpandChain={panel.type === 'Fillet' || panel.type === 'Chamfer' ? () => void expandChain() : undefined}
                onFindMidPairs={panel.type === 'MidSurface' && panel.form.options.pairs === 'manual' ? () => void findMidPairs() : undefined}
                onPreview={() => void preview()}
                onOk={() => void confirm()}
                onCancel={cancel}
                holeStandards={holeStandards}
                onImportCsv={(text, columns, maxRows) => Promise.resolve(kernel!.root.tableFromCsv(text, columns, maxRows))}
                derivedSources={snapshot.derived}
                frameLibrary={frameLibrary}
                meshes={meshes.map((m) => ({ id: m.id, label: m.label }))}
              />
            ) : (
              <p className="pm-hint">{t('part.hint')}</p>
            )}
            {!measuring && (
              <SelectionPanel
                filter={sel.filter}
                onFilter={sel.setFilter}
                boxSelect={sel.boxSelect}
                onBoxSelect={sel.setBoxSelect}
                modes={['face', 'edge', 'vertex', 'body']}
                forcedMode={slot ? slot.kind : null}
                count={slot ? pickedIndices.length : sel.current.length}
                total={slot ? null : sel.total}
                onClear={sel.clear}
              />
            )}
            <section>
              <h2>{t('part.properties')}</h2>
              <dl data-testid="properties">
                <dt>{t('part.volume')}</dt>
                <dd data-testid="prop-volume" data-value={props?.volume ?? ''}>
                  {props?.volume === null || props?.volume === undefined ? t('part.noBody') : fmt(props.volume)}
                </dd>
                <dt>{t('part.material')}</dt>
                <dd>
                  <select
                    value={materialId}
                    data-testid="material"
                    title={t('part.material.saved')}
                    disabled={status !== 'ready' || busyPanel}
                    onChange={(e) => void chooseMaterial(e.target.value)}
                  >
                    <option value={CUSTOM_MATERIAL}>{t('part.material.custom')}</option>
                    {materialGroups(materials).map(([category, items]) => (
                      <optgroup key={category} label={caption(t, 'part.materialCategory.', category)}>
                        {items.map((m) => (
                          <option key={m.id} value={m.id} title={m.verified ? m.source : t('part.material.unverified')}>
                            {m.name}
                          </option>
                        ))}
                      </optgroup>
                    ))}
                    {materialId !== CUSTOM_MATERIAL && !materials.some((m) => m.id === materialId) && (
                      <option value={materialId}>{materialId}</option>
                    )}
                  </select>
                  {materialId !== CUSTOM_MATERIAL && materials.length > 0 && !materials.some((m) => m.id === materialId) && (
                    <p role="alert" data-testid="material-missing">
                      {t('part.material.missing', { id: materialId })}
                    </p>
                  )}
                  <button type="button" data-testid="material-custom-open" disabled={status !== 'ready' || busyPanel} onClick={() => setCustomMaterials((v) => !v)}>
                    {t('material.custom.open')}
                  </button>
                  {customMaterials && kernel && (
                    <CustomMaterialPanel
                      target={kernel.root}
                      onClose={() => setCustomMaterials(false)}
                      onChanged={(id) => void reloadMaterials(id)}
                    />
                  )}
                </dd>
                <dt>{t('part.density')}</dt>
                <dd>
                  <input
                    value={density}
                    data-testid="density"
                    onChange={(e) => typeDensity(e.target.value)}
                    onBlur={() => {
                      void refresh();
                      const doc = docRef.current;
                      if (doc) void takeSnapshot(doc).catch(() => undefined);
                    }}
                  />
                </dd>
                <dt>{t('part.mass')}</dt>
                <dd data-testid="prop-mass" data-value={props?.mass ?? ''}>
                  {fmt(props?.mass, 4)}
                </dd>
                <dt>{t('part.area')}</dt>
                <dd>{fmt(props?.area)}</dd>
                <dt>{t('part.centerOfMass')}</dt>
                <dd>{props?.centerOfMass ? fmtVec(props.centerOfMass) : '—'}</dd>
                <dt>{t('part.box')}</dt>
                <dd>{props?.boundingBox ? `${fmtVec(props.boundingBox.min)} – ${fmtVec(props.boundingBox.max)}` : '—'}</dd>
                <dt>{t('part.facesEdges')}</dt>
                <dd>{props ? `${props.counts.faces} / ${props.counts.edges}` : '—'}</dd>
                {props && props.surfaceBodies > 0 && (
                  <>
                    <dt>{t('part.surfaces.title')}</dt>
                    <dd data-testid="prop-surfaces">{props.surfaceBodies}</dd>
                  </>
                )}
                {selection && (
                  <>
                    <dt>{selection.kind === 'face' ? t('part.face') : t('part.edge')}</dt>
                    <dd data-testid="selection-name">
                      <code>{selection.name}</code>
                    </dd>
                  </>
                )}
              </dl>
            </section>
            <MeasurePanel {...tools.measurePanel} meshHint={visibleMeshes.length > 0} />
            {tools.sectionPanel && <SectionPanel {...tools.sectionPanel} disabled={tools.sectionPanel.disabled || busyPanel} />}
            <SavedSectionsPanel
              rows={savedSections}
              canSaveLive={tools.savableSection !== null && !busyPanel}
              onSaveLive={saveLiveSection}
              datumPlanes={busyPanel ? [] : datumPlanes}
              onAddDatum={addDatumSection}
              onVisible={setSectionVisible}
              onRename={(id, name) => editSection(id, { name })}
              onOffset={(id, offset) => editSection(id, { offset })}
              onFlip={(id, flip) => editSection(id, { flip })}
              onRemove={(id) => void run((d) => d.removeSection(id))}
            />
            {analysisKind && (
              <AnalysisPanel
                kind={analysisKind}
                onKind={setAnalysisKind}
                onClose={() => {
                  setAnalysisKind(null);
                  setAnalysisOverlay(null);
                  setAnalysisHighlight(null);
                }}
                hasBody={(snapshot.properties?.counts.solids ?? 0) > 0}
                features={snapshot.features}
                selection={sel.selected}
                saved={savedAnalyses}
                modelKey={mesh}
                run={(spec, options) => {
                  const doc = docRef.current;
                  if (!doc) return Promise.reject(new Error(t('part.failed')));
                  return doc.runAnalysis(spec, options);
                }}
                save={(spec) =>
                  run(async (d) => {
                    await d.addAnalysis(spec);
                  })
                }
                rename={(id, name) => void run((d) => d.editAnalysis(id, { name }))}
                remove={(id) => void run((d) => d.removeAnalysis(id))}
                onOverlay={setAnalysisOverlay}
                onHighlight={setAnalysisHighlight}
              />
            )}
            {cutListOpen && (
              <CutListPanel
                frames={snapshot.features.filter((f) => f.frame).map((f) => ({ id: f.id, label: f.label || f.id, rows: f.frame!.rows, welds: f.frame!.welds }))}
                selected={cutListFrame}
                onSelect={setCutListFrame}
                onExportCsv={(id) => {
                  const doc = docRef.current;
                  if (!doc) return;
                  void Promise.resolve(doc.exportCutListCsv(id))
                    .then((csv) => downloadText(`${fileNameRef.current.replace(/\.json$/i, '')}.${id}.cutlist.csv`, csv, 'text/csv'))
                    .catch((e) => {
                      if (!isCancelled(e)) setError(describeError(e));
                    });
                }}
                onClose={() => setCutListOpen(false)}
              />
            )}
            {moldCheckOpen && (
              <MoldCheckPanel
                check={(pull, threshold) => {
                  const doc = docRef.current;
                  if (!doc) return Promise.reject(new Error(t('part.failed')));
                  return doc.moldCheck('final', pull, threshold);
                }}
                modelKey={mesh}
                onHighlight={setAnalysisHighlight}
                onClose={() => {
                  setMoldCheckOpen(false);
                  setAnalysisHighlight(null);
                }}
              />
            )}
            {meshPanelOpen && (
              <MeshPanel
                nodes={snapshot.features.filter((f) => f.meshResult).map((f) => ({ id: f.id, label: f.label || f.id, result: f.meshResult! }))}
                meshes={meshes.map((m) => ({ id: m.id, label: m.label, closed: m.properties.closed, volume: m.properties.volume ?? 0 }))}
                selectedNode={meshNode}
                onSelectNode={setMeshNode}
                highlight={meshHighlight}
                onHighlight={(h) => {
                  setMeshHighlight(h);
                  const node = h ? snapshot.features.find((f) => f.id === h.node) : null;
                  const doc = docRef.current;
                  if (!h || !node?.meshResult || !doc) {
                    setMeshHighlightTriangles(null);
                    return;
                  }
                  const mesh = node.meshResult.mesh;
                  void Promise.resolve(doc.meshRegionTriangles(h.node, h.region)).then(
                    (triangles) => setMeshHighlightTriangles({ mesh, triangles }),
                    (e) => {
                      if (!isCancelled(e)) setError(describeError(e));
                    },
                  );
                }}
                onClip={async (id, plane, cap) => {
                  let created = '';
                  await run(async (d) => {
                    created = await d.clipMesh(id, plane, cap);
                  });
                  return created;
                }}
                onDistance={async (a, b) => Promise.resolve(docRef.current!.meshDistance(a, b))}
                onPointDistance={async (id, p) => Promise.resolve(docRef.current!.meshPointDistance(id, p))}
                onRegionArea={async (node, region) => Promise.resolve(docRef.current!.meshRegionArea(node, region))}
                onClose={() => {
                  setMeshPanelOpen(false);
                  setMeshHighlight(null);
                  setMeshHighlightTriangles(null);
                }}
              />
            )}
            {recognizedOpen && (
              <RecognizedPanel
                list={async () => (docRef.current ? await docRef.current.recognizedElements() : [])}
                faceIndices={async (names) => (docRef.current ? await docRef.current.findElements('final', 'face', [...names]) : [])}
                convert={(id) =>
                  run(async (d) => {
                    await d.convertRecognized(id);
                    await d.rebuild();
                  })
                }
                modelKey={mesh}
                onHighlight={setAnalysisHighlight}
                onClose={() => {
                  setRecognizedOpen(false);
                  setAnalysisHighlight(null);
                }}
              />
            )}
            <MateReferencesPanel
              rows={mateRefs}
              target={mateRefTarget}
              onAdd={(name, target, use: MateReferenceUse) => void run(async (d) => { await d.addMateReference({ name, kind: target.kind, index: target.index, use }); })}
              onRename={(id, name) => void run((d) => d.editMateReference(id, { name }))}
              onUse={(id, use) => void run((d) => d.editMateReference(id, { use }))}
              onRemove={(id) => void run((d) => d.removeMateReference(id))}
            />
            <SavedMeasurementsPanel
              rows={savedMeasures}
              canSave={tools.savableMeasure !== null && !busyPanel}
              blockedReason={tools.capturing && tools.picks.some((p) => p.kind === 'mesh') ? t('saved.measures.mesh') : null}
              onSave={saveMeasure}
              shownId={shownMeasureId}
              onShow={setShownMeasureId}
              onRename={(id, label) => void run((d) => d.setMeasurementLabel(id, label))}
              onRemove={(id) => void run((d) => d.removeMeasurement(id))}
            />
            {exportDialog && (
              <ExportDialog
                name={fileName}
                initialFormat={exportDialog.format}
                initialPmi={exportDialog.pmi}
                measurements={savedMeasures}
                onExport={(format: ExportFormat, options: ExportOptions) => {
                  const doc = docRef.current;
                  if (!doc) return Promise.reject(new Error(t('part.failed')));
                  return doc.exportFile(format, options, 'final');
                }}
                onStats={async (options: ExportOptions) => {
                  const doc = docRef.current;
                  if (!doc) throw new Error(t('part.failed'));
                  return doc.meshStats(options, 'final');
                }}
                onClose={() => setExportDialog(null)}
              />
            )}
            <ReferenceMeshPanel
              items={meshes.map((m) => ({
                key: m.id,
                name: m.label,
                fileName: m.fileName,
                unit: m.unit,
                translation: m.translation,
                rotation: m.rotation,
                visible: m.visible,
                opacity: m.opacity,
                report: m.report,
                properties: m.properties,
              }))}
              disabled={status !== 'ready' || busyPanel}
              onInsert={(file) => void insertMesh(file)}
              onEdit={editMesh}
              onRemove={(key) =>
                void run(async (d) => {
                  await d.removeMesh(String(key));
                })
              }
              onSectionSketch={(key, plane, offset) =>
                void run(async (d) => {
                  await d.meshSectionSketch(String(key), plane, offset);
                  await d.rebuild();
                })
              }
            />
          </aside>
          </>
        )}
      </main>
    </div>
  );
};

export default PartModelerApp;
