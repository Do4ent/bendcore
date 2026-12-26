/**
 * Assembly page (docs/ui/ASSEMBLY_UI.md): the assembly document of bendcore_assembly_wasm with
 * a component/mate tree, mates picked in the viewport, dragging with re-solving, degrees of
 * freedom, interference report with highlighting, BOM, exploded views, fastener library,
 * patterns, undo/redo (Ctrl+Z / Ctrl+Y), JSON and STEP files.
 *
 * Every action is an assembly document call, executed in the WASM worker (docs/ui/APP_SHELL.md):
 * a long one (solve, interference) shows the progress indicator and can be cancelled. After a
 * cancel or a module failure the worker is restarted and the document rebuilt from its edit
 * journal with the undo history, or from the snapshot taken after the last completed change
 * (docs/ui/APP_SHELL.md, «Восстановление после прерывания и сбоя»). The geometry shown is the kernel's tessellation of
 * the part definitions placed by the document. window.bendcoreAssembly exposes the page state
 * (read-only) and view helpers for end-to-end tests.
 */

import { localizeKernelMessage } from '../app/kernelMessages';
import React, { Suspense, lazy, useCallback, useEffect, useMemo, useRef, useState } from 'react';
import type {
  AssemblyDocumentHandle,
  AssemblyKernel,
  AssemblyConfigurationTableInfo,
  AssemblyState,
  MirrorReport,
  NewPartInContextSpec,
  LayoutSweepResult,
  PublicationsInfo,
  PublicationViolationInfo,
  CopyComponentsReport,
  DissolveReport,
  FormSubassemblyReport,
  MoveSpec,
  MoveToParentReport,
  Bom,
  ConfigurationActivation,
  ElementInfo,
  InterferenceReport,
  ClearanceReport,
  CoaxialityReport,
  AnalysisSettings,
  AssemblyComparison,
  CollisionMoveInfo,
  KernelMesh,
  LibraryMaterial,
  MateInfo,
  MateSpec,
  OccurrenceInfo,
  PlacedPart,
  ChainDistribution,
  ChainLink,
  SensorReport,
  SolveReport,
  VisualizationReport,
} from '../../wasm/bendcore_assembly_api.mjs';
import { BomPanel, ExplodePanel, FastenerPanel,
  StandardPartPanel, LibraryPanel, InterferencePanel, MatePanel, MirrorPanel, PatternPanel, PropertiesPanel } from './AssemblyPanels';
import { ClearancePanel, CoaxialityPanel, MassPanel } from './AnalysisPanels';
import { ComparePanel, SensorsPanel, VisualizationPanel } from './LevelTwoPanels';
import { MotionPanel } from './MotionPanel';
import { useMotionStudy } from './useMotionStudy';
import { openProfile } from './openProfile';
import type { OpenProfileReport } from './openProfile';
import { browserVideoFormats } from './videoExport';
import { ComponentOpsPanel } from './ComponentOpsPanel';
import type { PendingCopy } from './ComponentOpsPanel';
import { comparisonCsv, comparisonMarks, visualizationColors } from './levelTwo';
import { DEFAULT_COLLISION, collisionMarks, collisionStatus, createBeeper, hasNewCollision } from './collision';
import type { Beeper } from './collision';
import AssemblyTree, { refLabel } from './AssemblyTree';
import { ContextPanel } from './ContextPanel';
import { AssemblyFeaturesPanel, HoleSeriesPanel } from './AssemblyFeaturesPanel';
import type { OpsPick } from './asmFeatures';
import { SkeletonPanel } from './SkeletonPanel';
import type { SketchData } from '../../wasm/bendcore_modeling_api.mjs';
import { parseSketch } from './sketchData';
// The sketch editor and the modeling module behind it are loaded when the first editor opens.
const SketchHost = lazy(() => import('./SketchHost'));
import { GeneratorsPanel } from './GeneratorsPanel';
import { HarnessPanel } from './HarnessPanel';
import { FramesPanel } from './FramesPanel';
import { RoutingPanel } from './RoutingPanel';
import { ToleranceChainPanel } from './ToleranceChainPanel';
import type { ChainPick } from './ToleranceChainPanel';
import type { RoutePort } from './routing';
import type { ContextPicks, ContextTarget } from './ContextPanel';
import AssemblyConfigurationPanel from './AssemblyConfigurationPanel';
import { assemblyTableInput } from './configurationTable';
import AssemblyViewport, { pathKey } from './AssemblyViewport';
import { MeasurePanel, SectionPanel } from '../kernel/ViewToolsPanel';
import { SavedMeasurementsPanel, SavedSectionsPanel } from '../kernel/SavedViewsPanel';
import { activeSection, liveSectionSpec, measureOfRow, savedPlane } from '../kernel/savedViews';
import { SelectionPanel } from '../kernel/SelectionPanel';
import { combineSelection, defaultFilter } from '../kernel/selection';
import type { SelectOp, SelectionFilter } from '../kernel/selection';
import { combineRefs, placedBox, topLevelIds } from './selectionSet';
import type { ElementRef } from './selectionSet';
import { ReferenceMeshPanel } from '../kernel/ReferenceMeshPanel';
import type { ReferenceMeshEdits } from '../kernel/ReferenceMeshPanel';
import type { MeshPick, ReferenceMeshDisplay } from '../kernel/referenceMeshObject';
import { meshSnap } from '../kernel/viewTools';
import type { MeshGeometry } from '../../wasm/bendcore_kernel_api.mjs';
import { useViewTools } from '../kernel/useViewTools';
import type { ViewTools } from '../kernel/useViewTools';
import type { MeasureResult } from '../kernel/viewTools';
import type { AssemblyBoxResult, AssemblyPick, AssemblyPickMode, AssemblyViewportHandle, PartHighlight, ViewCamera } from './AssemblyViewport';
import { clampProgress, eulerToQuaternion, insertionDirection, quaternionToEuler } from './assemblyMath';
import type { V3 } from './assemblyMath';
import { applyDataLibraries, clearProjectData, setProjectData } from '../app/dataLibrary';
import { defaultAssemblyBaseUrl, loadAssemblyFrom } from './assemblyLoader';
import { addToLibrary, browserStorage, exportLibrary, importLibrary, isLibraryFile, libraryFileSources, libraryItem, readLibrary, removeFromLibrary, writeLibrary, type LibraryItem } from './userLibrary';
import type { MateSuggestion, MatePreview } from '../../wasm/bendcore_assembly_api.mjs';
import type { DragAssist, DragStart } from './AssemblyViewport';
import { movedWorld } from './mateAssist';
import type { Remote, WasmClient } from '../worker/wasmClient';
import { isCancelled, isModuleFault } from '../worker/wasmClient';
import { EditJournal, READ_ONLY_METHODS, packJournal, unpackJournal } from '../worker/editJournal';
import { LargeAssemblyPanel } from './LargeAssemblyPanel';
import { documentFromFileText, saveDocument } from '../app/documentFile';
import type { JournalRecord } from '../worker/editJournal';
import { recoverDocument } from '../worker/recovery';
import type { RecoveryEditor, RecoveryOutcome } from '../worker/recovery';
import { draftRestoreNotice, historySkipNotice, recoveryFailedNotice, recoveryNotice } from '../app/recoveryNotice';
import type { RecoveryCause } from '../app/recoveryNotice';
import { waitIdle } from '../worker/idle';
import { LatestRunner } from '../worker/latestRunner';
import BusyIndicator from '../app/BusyIndicator';
import { useHotkeys } from '../app/hotkeys';
import { caption, useI18n } from '../app/i18n';
import type { DocumentFile, EditorHostProps, PartSource } from '../app/editorHost';
import { defaultComponentProperties } from '../app/templates';
import { useFaultReport } from '../app/faultReport';
import ExportDialog from '../exchange/ExportDialog';
import MassSection from '../exchange/MassSection';
import type { MassResult } from '../exchange/MassSection';
import { IMPORT_ACCEPT, importFormatOf, downloadBytes } from '../exchange/exchange';
import type { ImportFormat } from '../exchange/exchange';
import { handOver } from '../worker/protocol';
import { dofText } from './labels';
import { allowedMateTypes, emptySlots, nextMateSlots } from './mateRules';
import type { Exclusion, MateType, ResolvedDisplay } from '../../wasm/bendcore_assembly_api.mjs';
import { DisplayStatesPanel } from './DisplayStatesPanel';
import { ProjectPanel } from './ProjectPanel';
import type { ProjectSet } from './ProjectPanel';
import { gatherProject, rootFileName, stepSetMain } from './projectFiles';
import { folderRoot, obsoletePaths, pickAndReadFolder, removeObsolete, writeChanged } from './projectFolder';
import type { OpenedFolder } from './projectFolder';
import type { PartDisplay } from './AssemblyViewport';
import Ribbon from '../app/Ribbon';
import { Icon } from '../icons';
import { assemblyRibbon } from './assemblyRibbon';
import { downloadText } from '../app/editorHost';
import type { PickedElement } from './mateRules';
import '../kernel/KernelViewer.css';
import '../modeling/PartModeler.css';
import './Assembly.css';
import { KernelMessageText } from '../app/KernelMessageText';

const MESH_PARAMS = { linearDeflection: 0.05, angularDeflection: 0.25 };

/** A file with a geometry cache is opened lightweight (docs/assembly/LARGE_ASSEMBLIES.md). */
const loadOptionsOf = (text: string) => ({ lightweight: text.includes('"cache":') });

type PanelId =
  | 'project'
  | 'mate'
  | 'fasteners'
  | 'standard'
  | 'generators'
  | 'routing'
  | 'harness'
  | 'chain'
  | 'frames'
  | 'interference'
  | 'clearance'
  | 'coaxiality'
  | 'mass'
  | 'bom'
  | 'explode'
  | 'pattern'
  | 'mirror'
  | 'context'
  | 'skeleton'
  | 'features'
  | 'series'
  | 'components'
  | 'properties'
  | 'configurations'
  | 'compare'
  | 'visualization'
  | 'display'
  | 'sensors'
  | 'motion'
  | 'large';

/** Icons of the pick modes in the ribbon's selection group. */
const PICK_MODE_ICONS = { face: 'pick-face', edge: 'pick-edge', component: 'pick-component', drag: 'drag' } as const;

export interface AssemblyPageState {
  status: 'loading' | 'ready' | 'failed';
  error: { code: string; message: string } | null;
  state: AssemblyState | null;
  panel: PanelId;
  pickMode: AssemblyPickMode;
  mateSlots: (PickedElement | null)[];
  hole: PickedElement | null;
  selectedComponent: number | null;
  /** Measurement tool (docs/ui/KERNEL_VIEWPORT.md). */
  tools: ViewTools['state'];
  /** Saved measurement drawn in the viewport (the lists are in state.sections and state.measurements). */
  shownMeasureId: string | null;
  /** Type filters, box switch and the selected elements and components (docs/ui/ASSEMBLY_UI.md). */
  elements: {
    faceTypes: readonly string[];
    edgeTypes: readonly string[];
    boxSelect: boolean;
    faces: ElementRef[];
    edges: ElementRef[];
    components: number[];
    total: number | null;
  };
  bom: Bom | null;
  interference: InterferenceReport | null;
  /** Analysis reports (docs/assembly/ANALYSIS.md): cleared by every document edit. */
  clearance: ClearanceReport | null;
  coaxiality: CoaxialityReport | null;
  explode: { view: number | null; progress: number };
  /** The configuration table of the panel (loaded while the panel is open). */
  configTable: AssemblyConfigurationTableInfo | null;
  /** Level-2 analysis (docs/assembly/ANALYSIS.md, sections 8-10): refreshed with every state. */
  sensors: SensorReport | null;
  visualization: VisualizationReport | null;
  comparison: AssemblyComparison | null;
  /** Names of the sensors whose alert is new since the last rebuild (the warning banner). */
  sensorAlerts: string[];
  /** Solve report of the last drag step while dragging. */
  dragSolve: SolveReport | null;
  /** Collision info of the last drag step (docs/assembly/COLLISION.md); null when not dragging or detection is off. */
  dragCollision: CollisionMoveInfo | null;
  /** The grabbed point (world) after the last drag step. */
  dragGrabbed: V3 | null;
  /** Number of beeps played since the page was loaded. */
  beeps: number;
  parts: PlacedPart[];
}

declare global {
  interface Window {
    bendcoreAssembly?: {
      getState(): AssemblyPageState;
      worldToClient(x: number, y: number, z: number): { x: number; y: number } | null;
      faceClientPoint(path: number[], faceIndex: number): { x: number; y: number } | null;
      /** Element records of every face of the part at `path` (kernel element() calls). */
      faces(path: number[]): Promise<ElementInfo[]>;
      /** Picks a face as a click on it would (for faces the camera does not see, e.g. an underside; end-to-end tests). */
      pickFace(path: number[], index: number): Promise<void>;
      /** Moves a free component to `position` (a document edit; for the end-to-end tests of the context links). */
      moveComponent(id: number, position: [number, number, number]): Promise<void>;
      /** The layout sketch as the document keeps it (JSON text; null without a layout; end-to-end tests of the editor). */
      layoutSketch(): Promise<string | null>;
      /** Fixes a component (end-to-end tests of the adaptive parts). */
      fixComponent(id: number): Promise<void>;
      /** Adds a mate (end-to-end tests of the adaptive parts). */
      addMate(spec: MateSpec): Promise<void>;
      /**
       * Stages of the last opening of a file (docs/qa/PERFORMANCE.md, section 11.7): the page's own stages and the time
       * the module spent in each call in the worker (the difference of the two is the passage of the result).
       */
      openProfile(): Promise<{ page: OpenProfileReport; worker: { name: string; calls: number; totalMs: number; maxMs: number }[] }>;
      /** Changes the configuration of a component (a document edit; end-to-end tests of the stale envelopes). */
      setConfiguration(id: number, configuration: string): Promise<void>;
      /** Puts the camera of the view where the test wants it (end-to-end tests of the box selection and of the frames). */
      setViewCamera(camera: ViewCamera): void;
      /** Sets the keyframe animation (a document edit; end-to-end tests of the motion frames). */
      setAnimation(animation: Parameters<AssemblyDocumentHandle['setAnimation']>[0]): Promise<void>;
      /** Resolves when no kernel call is in flight and the page has rendered the last result. */
      idle(): Promise<void>;
      /**
       * PNG frames of the motion run or of the keyframe animation (scripts/render_motion_frames.mjs, docs/assembly/MOTION.md):
       * `plan` gives the times of the frames at `fps` (ceil(T * fps) + 1, both ends), `frame` draws the state at a time and
       * returns the canvas as a PNG data URL, read in the same task as the draw call.
       */
      motionFrames: {
        plan(fps: number, source: 'run' | 'animation'): { duration: number; times: number[] };
        frame(time: number, source: 'run' | 'animation'): Promise<{ png: string; width: number; height: number }>;
      };
    };
  }
}

type AssemblyDoc = Remote<AssemblyDocumentHandle>;

/** A file of the project panel: text or bytes. */
function downloadData(name: string, data: string | Uint8Array, type: string): void {
  downloadBytes(name, typeof data === 'string' ? new TextEncoder().encode(data) : data, type);
}

function download(name: string, text: string, type: string): void {
  const url = URL.createObjectURL(new Blob([text], { type }));
  const a = document.createElement('a');
  a.href = url;
  a.download = name;
  document.body.appendChild(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}

/** Short content hash of a text (change detection of the sibling tabs). */
const hashText = (text: string): string => {
  let h = 2166136261;
  for (let i = 0; i < text.length; i++) h = Math.imul(h ^ text.charCodeAt(i), 16777619) >>> 0;
  return h.toString(36);
};

const baseName = (file: string) => file.replace(/\.[^.]+$/, '');

function findOccurrence(list: OccurrenceInfo[], id: number): OccurrenceInfo | null {
  for (const o of list) {
    if (o.id === id) return o;
  }
  return null;
}

export interface AssemblyAppProps extends EditorHostProps {
  /** Parts the shell can insert without a file dialog (open part tabs, recent part files). */
  partLibrary?: PartSource[];
  /** Assembly template: material and density of inserted parts that have none of their own. */
  defaultMaterial?: { name: string; density: number } | null;
  /** STEP/IGES assembly opened at start ("Import STEP/IGES" of the shell) instead of `initial`. */
  importFile?: { name: string; format: ImportFormat; bytes: Uint8Array } | null;
}

/**
 * Imports STEP or IGES file bytes as a new assembly document (structure, names, colours); the
 * module reads them without a copy. `own`: the buffer is the caller's to give away, it is moved
 * to the worker (docs/ui/APP_SHELL.md, «Байты файла в ядро»).
 */
const importAssembly = (kernel: Remote<AssemblyKernel>, format: ImportFormat, bytes: Uint8Array, own = false) => {
  const data = own ? handOver(bytes) : bytes;
  return format === 'iges' ? kernel.importIges(data) : kernel.importStep(data);
};

const AssemblyApp: React.FC<AssemblyAppProps> = ({
  active = true,
  initial = null,
  initialDirty = false,
  onChange,
  onFile,
  onOpenPart,
  onFault,
  partLibrary,
  defaultMaterial = null,
  importFile = null,
  exportRequest,
  siblingFiles,
}) => {
  const { t, lang } = useI18n();
  const [kernel, setKernel] = useState<WasmClient<AssemblyKernel> | null>(null);
  // Kernel material library for the component properties (docs/ui/ASSEMBLY_UI.md, «Материал»).
  const [materials, setMaterials] = useState<LibraryMaterial[]>([]);
  useEffect(() => {
    if (!kernel) return;
    let live = true;
    kernel.root.materials().then(
      (list) => live && setMaterials(list),
      () => live && setMaterials([]),
    );
    return () => {
      live = false;
    };
  }, [kernel]);
  /** The recovery after a module failure (set below; the fault listener calls the latest). */
  const recoverRef = useRef<(cause: RecoveryCause) => Promise<void>>(async () => undefined);
  useFaultReport(kernel as WasmClient<unknown> | null, (f) => void recoverRef.current({ kind: 'fault', ...f }));
  /** Kernel calls of the document since its base (undo history across a worker restart). */
  const journal = useRef(new EditJournal()).current;
  /** A module failure is recovered automatically once; again only after a completed operation. */
  const autoRecoverRef = useRef(true);
  const kernelRef = useRef(kernel);
  kernelRef.current = kernel;
  const docRef = useRef<AssemblyDoc | null>(null);
  /** Serialises document bodies: one runs at a time, in click order. */
  const queueRef = useRef<Promise<unknown>>(Promise.resolve());
  /** Document JSON after the last completed change (cancel restores it). */
  const snapshotRef = useRef<string | null>(null);
  const savedRef = useRef<string | null>(null);
  /** The next snapshot is the saved state (a file opened with its history: replayed text may differ in key order). */
  const baselineRef = useRef(false);
  /** Part JSON of definitions inserted from bendcore parts ("open component part"). */
  const partsRef = useRef<PartSource[]>(initial?.parts ?? []);
  const defaultMaterialRef = useRef(defaultMaterial);
  defaultMaterialRef.current = defaultMaterial;
  const hostRef = useRef({ onChange, onFile, onOpenPart, onFault });
  hostRef.current = { onChange, onFile, onOpenPart, onFault };
  const openInputRef = useRef<HTMLInputElement | null>(null);
  const dragRunner = useRef(new LatestRunner()).current;
  const [notice, setNotice] = useState<string | null>(null);
  /** Last text registered per subassembly source from the sibling tabs (not registered again while equal). */
  const registeredRef = useRef(new Map<string, string>());
  const [sensorReport, setSensorReport] = useState<SensorReport | null>(null);
  const [sensorAlerts, setSensorAlerts] = useState<string[]>([]);
  const [vizReport, setVizReport] = useState<VisualizationReport | null>(null);
  const [vizSelection, setVizSelection] = useState<number[] | null>(null);
  const [comparison, setComparison] = useState<AssemblyComparison | null>(null);
  const [compareBase, setCompareBase] = useState<string | null>(null);
  const [compareTol, setCompareTol] = useState({ position: 1e-6, angle: 1e-6 });
  const [selectedChange, setSelectedChange] = useState<number | null>(null);
  /** Text of the base assembly of the comparison; refresh compares the current document with it. */
  const compareTextRef = useRef<string | null>(null);
  const compareTolRef = useRef(compareTol);
  compareTolRef.current = compareTol;
  const [libraryChoice, setLibraryChoice] = useState('');
  const [userLibrary, setUserLibrary] = useState<LibraryItem[]>(() => readLibrary(browserStorage()));
  const userLibraryRef = useRef(userLibrary);
  userLibraryRef.current = userLibrary;
  /** Library parts are sources of the module: registered before any document is loaded. */
  const registerLibrary = async (root: Remote<AssemblyKernel>) => {
    for (const item of userLibraryRef.current) await root.registerPartSource(item.source, item.text);
  };
  const [status, setStatus] = useState<'loading' | 'ready' | 'failed'>('loading');
  const [error, setError] = useState<{ code: string; message: string } | null>(null);
  const [state, setState] = useState<AssemblyState | null>(null);
  const [meshes, setMeshes] = useState<Record<string, KernelMesh>>({});
  const meshesRef = useRef(meshes);
  meshesRef.current = meshes;
  const [parts, setParts] = useState<PlacedPart[]>([]);
  const [panel, setPanel] = useState<PanelId>('mate');
  const [pickMode, setPickMode] = useState<AssemblyPickMode>('face');
  const [mateSlots, setMateSlots] = useState<(PickedElement | null)[]>(emptySlots);
  const [editingMate, setEditingMate] = useState<MateInfo | null>(null);
  const [assistNote, setAssistNote] = useState<string | null>(null);
  const [suggestion, setSuggestion] = useState<MateSuggestion | null>(null);
  const [suggestionError, setSuggestionError] = useState<string | null>(null);
  const [previewing, setPreviewing] = useState<MatePreview | null>(null);
  const [mateNeed, setMateNeed] = useState(2);
  /** Mate type chosen on the ribbon, passed to the mate panel (serial: the same type chosen again). */
  const [mateRequest, setMateRequest] = useState<{ type: MateType; serial: number } | null>(null);
  const [hole, setHole] = useState<PickedElement | null>(null);
  /** Part in context (docs/assembly/IN_CONTEXT.md): what the next click fills and the faces picked so far. */
  const [ctxTarget, setCtxTarget] = useState<ContextTarget>('base');
  const [ctxPicks, setCtxPicks] = useState<ContextPicks>({});
  const [opsPick, setOpsPick] = useState<OpsPick | null>(null);
  const [smartReport, setSmartReport] = useState<{ designation: string; length: number; required: number } | null>(null);
  const [skelPick, setSkelPick] = useState<{ path: number[]; kind: 'face' | 'edge'; index: number; label: string } | null>(null);
  const [routePick, setRoutePick] = useState<RoutePort | null>(null);
  const [chainPick, setChainPick] = useState<ChainPick | null>(null);
  const [published, setPublished] = useState<PublicationsInfo | null>(null);
  const [layoutSweep, setLayoutSweep] = useState<LayoutSweepResult | null>(null);
  const [selectedComponent, setSelectedComponent] = useState<number | null>(null);
  /** Nested occurrence picked in the tree (path of two or more ids), for exploded-view steps. */
  const [selectedNested, setSelectedNested] = useState<number[] | null>(null);
  useEffect(() => {
    // The nested pick belongs to the selected top-level component only.
    setSelectedNested((n) => (n && n[0] !== selectedComponent ? null : n));
  }, [selectedComponent]);
  const [bomMode, setBomMode] = useState<'flat' | 'structured'>('flat');
  const [bom, setBom] = useState<Bom | null>(null);
  const [configTable, setConfigTable] = useState<AssemblyConfigurationTableInfo | null>(null);
  const [activation, setActivation] = useState<ConfigurationActivation | null>(null);
  const [interference, setInterference] = useState<InterferenceReport | null>(null);
  const [showTouching, setShowTouching] = useState(false);
  const [showThreads, setShowThreads] = useState(false);
  const [selectedPair, setSelectedPair] = useState<number | null>(null);
  const [clearance, setClearance] = useState<ClearanceReport | null>(null);
  const [clearanceBodies, setClearanceBodies] = useState<'parts' | 'groups'>('parts');
  const [showContacts, setShowContacts] = useState(false);
  const [selectedClearance, setSelectedClearance] = useState<number | null>(null);
  const [coaxiality, setCoaxiality] = useState<CoaxialityReport | null>(null);
  const [onlyDeviations, setOnlyDeviations] = useState(false);
  const [selectedCoaxial, setSelectedCoaxial] = useState<number | null>(null);
  const [massSelection, setMassSelection] = useState<number[] | null>(null);
  const [explode, setExplode] = useState<{ view: number | null; progress: number }>({ view: null, progress: 0 });
  /** Explode lines of the shown view (flat xyz lists) and the resolved display state of the parts. */
  const [explodeLines, setExplodeLines] = useState<Float32Array[]>([]);
  const [resolvedDisplay, setResolvedDisplay] = useState<ResolvedDisplay[]>([]);
  // Large assemblies: parts hidden by the previewed rules, and the use of the geometry cache.
  const [excluded, setExcluded] = useState<Exclusion[] | null>(null);
  const [largeCache, setLargeCache] = useState(() => !!initial?.text.includes('"cache":'));
  const largeCacheRef = useRef(largeCache);
  largeCacheRef.current = largeCache;
  const [playing, setPlaying] = useState<'explode' | 'assemble' | null>(null);
  const playToken = useRef(0);
  const [dragSolve, setDragSolve] = useState<SolveReport | null>(null);
  const [dragCollision, setDragCollision] = useState<CollisionMoveInfo | null>(null);
  const [dragGrabbed, setDragGrabbed] = useState<V3 | null>(null);
  const [beeps, setBeeps] = useState(0);
  const beeperRef = useRef<Beeper | null>(null);
  const lastContactsRef = useRef<CollisionMoveInfo['contacts']>([]);
  const [frameKey, setFrameKey] = useState(0);
  const viewportRef = useRef<AssemblyViewportHandle | null>(null);
  const [refGeoms, setRefGeoms] = useState<ReadonlyMap<number, MeshGeometry>>(new Map());
  /** World meshes of the reference meshes by id with the placement they were fetched for. */
  const refCacheRef = useRef(new Map<number, { placement: string; geometry: MeshGeometry }>());
  const refMeshList = state?.referenceMeshes ?? [];
  const toolsModelKey = useMemo(
    () => [parts, refMeshList.map((m) => [m.id, m.unit, m.placement.matrix, m.visible])],
    // parts and the mesh list stand for the model.
    // eslint-disable-next-line react-hooks/exhaustive-deps
    [parts, JSON.stringify(refMeshList.map((m) => [m.id, m.unit, m.placement.matrix, m.visible]))],
  );
  const explodeRef = useRef(explode);
  explodeRef.current = explode;
  // The section slider ranges over the placed parts (world coordinates).
  const sectionBox = useMemo(
    () =>
      placedBox(
        parts.flatMap((p) => {
          const m = p.mesh ? meshes[p.mesh] : undefined;
          return m ? [{ positions: m.positions, matrix: p.world.matrix }] : [];
        }),
      ),
    [parts, meshes],
  );
  // Saved sections and measurements (docs/ui/ASSEMBLY_UI.md): the section that cuts replaces the live one.
  const savedSections = state?.sections ?? [];
  const savedMeasures = state?.measurements ?? [];
  const [shownMeasureId, setShownMeasureId] = useState<string | null>(null);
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
      return (await doc.measure(spec as Parameters<typeof doc.measure>[0])) as MeasureResult;
    },
    // The kernel cuts every placed part (in the view shown) by the plane.
    section: async (plane) => {
      const doc = docRef.current;
      if (!doc) throw new Error('no document');
      const ex = explodeRef.current;
      const r = await doc.section(plane, 0.05, ex.view !== null ? { view: ex.view, progress: ex.progress } : {});
      return { area: r.area, polylines: r.polylines };
    },
    withPath: true,
    box: sectionBox,
    modelKey: toolsModelKey,
  });
  // Selection: type filters, box, faces and edges (Shift/Ctrl/box) and components.
  const [selFilter, setSelFilter] = useState<SelectionFilter>(defaultFilter());
  const [boxSelect, setBoxSelect] = useState(false);
  const [selFaces, setSelFaces] = useState<ElementRef[]>([]);
  const [selEdges, setSelEdges] = useState<ElementRef[]>([]);
  const [selComponents, setSelComponents] = useState<number[]>([]);
  /** Mates of a copy that wait for the new references chosen on the model, step by step (section 19.3). */
  const [pendingCopy, setPendingCopy] = useState<PendingCopy | null>(null);
  /** World point of the last click on the model: the points of the move and rotation panel. */
  const [lastPoint, setLastPoint] = useState<[number, number, number] | null>(null);
  const [selTotal, setSelTotal] = useState<number | null>(null);
  const toolsRef = useRef(tools);
  toolsRef.current = tools;

  const saveLiveSection = () => {
    const live = toolsRef.current.savableSection;
    if (!live || live.section.axis === undefined) return;
    const spec = liveSectionSpec(live.section, live.position);
    spec.visible = cuttingSection === null;
    void run(async (d) => {
      await d.addSection(spec as Parameters<AssemblyDoc['addSection']>[0]);
    }).then((ok) => {
      const sp = toolsRef.current.sectionPanel;
      if (ok && sp) sp.onChange({ ...sp.state, enabled: false });
    });
  };
  const editSection = (id: string, edits: Parameters<AssemblyDoc['editSection']>[1]) => {
    void run(async (d) => {
      await d.editSection(id, edits);
    });
  };
  const setSectionVisible = (id: string, visible: boolean) => {
    // One section cuts at a time: turning one on turns the visible one off; both are one history step per call.
    const others = visible ? savedSections.filter((r) => r.id !== id && r.visible) : [];
    void run(async (d) => {
      for (const r of others) await d.editSection(r.id, { visible: false });
      await d.editSection(id, { visible });
    });
  };
  const saveMeasure = () => {
    const spec = toolsRef.current.savableMeasure;
    if (!spec) return;
    void run(async (d) => {
      const id = await d.addMeasurement(spec as Parameters<AssemblyDoc['addMeasurement']>[0]);
      setShownMeasureId(id);
    }).then((ok) => {
      if (ok) toolsRef.current.measurePanel.onActive(false);
    });
  };

  const fail = (e: unknown) => {
    const err = e as { code?: string; detail?: string; message?: string };
    setError({ code: err.code ?? 'Error', message: err.detail ?? err.message ?? String(e) });
  };

  /** State read by the last refresh of a document; the snapshot after an edit reuses it (no second read). */
  const freshStateRef = useRef<{ doc: AssemblyDoc; st: Awaited<ReturnType<AssemblyDoc['state']>> } | null>(null);

  /** Re-reads the document: state, placements, new meshes; BOM when its panel is open. */
  const refresh = useCallback(
    async (opts: { explode?: { view: number | null; progress: number }; panel?: PanelId; bomMode?: 'flat' | 'structured' } = {}) => {
      const doc = docRef.current;
      if (!doc) return;
      const st = await openProfile.time('state', () => doc.state());
      if (docRef.current !== doc) return;
      // World meshes of the reference meshes, fetched again when the placement changed.
      const cache = refCacheRef.current;
      const geoms = new Map<number, MeshGeometry>();
      for (const m of st.referenceMeshes) {
        const placement = JSON.stringify([m.unit, m.placement.matrix]);
        let entry = cache.get(m.id);
        if (!entry || entry.placement !== placement) {
          entry = { placement, geometry: await doc.meshGeometry(m.id) };
          cache.set(m.id, entry);
        }
        geoms.set(m.id, entry.geometry);
      }
      for (const id of [...cache.keys()]) if (!geoms.has(id)) cache.delete(id);
      if (docRef.current !== doc) return;
      setRefGeoms(geoms);
      setState(st);
      freshStateRef.current = { doc, st };
      const ex = opts.explode ?? explode;
      const view = ex.view !== null && ex.view < st.explodedViews.length ? ex.view : null;
      const tess = await openProfile.time('tessellate', () =>
        doc.tessellate({
          params: MESH_PARAMS,
          // Cached meshes with levels of detail: lightweight documents and the panel's choice.
          lod: largeCacheRef.current || st.pendingGeometry > 0,
          skip: Object.keys(meshesRef.current),
          ...(view !== null ? { view, progress: ex.progress } : {}),
        }),
      );
      const used = new Set(tess.occurrences.map((o) => o.mesh).filter((k): k is string => !!k));
      const next: Record<string, KernelMesh> = {};
      for (const k of used) next[k] = tess.meshes[k] ?? meshesRef.current[k];
      meshesRef.current = next;
      setMeshes(next);
      setParts(tess.occurrences);
      // Explode lines follow the shown view; the display state follows the document.
      if (view !== null && st.explodedViews[view].showLines !== false) {
        const lines = await doc.explodeLines({ view, progress: ex.progress });
        if (docRef.current !== doc) return;
        setExplodeLines(lines.map((l) => Float32Array.from(l.points.flat())));
      } else {
        setExplodeLines([]);
      }
      setResolvedDisplay(st.activeDisplayState ? await doc.resolveDisplay(st.activeDisplayState) : []);
      if ((opts.panel ?? panel) === 'bom') setBom(await doc.bom(opts.bomMode ?? bomMode));
      if ((opts.panel ?? panel) === 'configurations') setConfigTable(await doc.configurationTable());
      // Level-2 analysis follows every rebuild: sensors (a new alert is a warning), colouring, comparison.
      if (st.sensors.length > 0) {
        const rep = await doc.sensors();
        if (docRef.current !== doc) return;
        setSensorReport(rep);
        const fresh = rep.sensors.filter((x) => x.newlyAlerted).map((x) => x.name);
        if (fresh.length > 0) setSensorAlerts(fresh);
        else if (rep.alerts === 0) setSensorAlerts([]);
      } else {
        setSensorReport(null);
        setSensorAlerts([]);
      }
      setVizReport(st.visualization.mode === 'none' ? null : await doc.visualization());
      if (compareTextRef.current !== null) {
        setComparison(
          await doc.compare(compareTextRef.current, {
            positionTolerance: compareTolRef.current.position,
            angleTolerance: compareTolRef.current.angle,
          }),
        );
      }
    },
    [explode, panel, bomMode],
  );

  const takeSnapshot = useCallback(async (doc: AssemblyDoc) => {
    const text = await openProfile.time('snapshot.save', () => doc.save());
    if (docRef.current !== doc) return;
    snapshotRef.current = text;
    // The refresh that follows an edit has just read the state; read it again only when it did not.
    const fresh = freshStateRef.current;
    freshStateRef.current = null;
    const st = fresh && fresh.doc === doc ? fresh.st : await openProfile.time('snapshot.state', () => doc.state());
    if (docRef.current !== doc) return;
    if (baselineRef.current) {
      baselineRef.current = false;
      savedRef.current = text;
    }
    await openProfile.time('snapshot.journal', () => journal.commit(text, JSON.stringify(st.history)));
    await openProfile.time('snapshot.host', () =>
      hostRef.current.onChange?.(
        { kind: 'assembly', name: `${(st.edit.depth > 0 ? st.edit.root : st.name) || 'assembly'}.bcasm.json`, text, parts: partsRef.current, journal: packJournal(journal.record(), text) },
        text !== savedRef.current,
      ),
    );
  }, []);

  /** Registers a subassembly source in the module; the journal keeps it for a new worker. */
  const registerSource = async (root: Remote<AssemblyKernel>, name: string, text: string) => {
    await root.registerSource(name, text);
    journal.noteModuleCall('registerSource', [name, text]);
  };

  /** Runs a document edit and refreshes; edits invalidate the interference report. */
  const refreshRef = useRef(refresh);
  refreshRef.current = refresh;

  const run = useCallback(
    (action: (doc: AssemblyDoc) => Promise<unknown> | unknown, opts?: Parameters<typeof refresh>[0]): Promise<boolean> => {
      const task = queueRef.current.then(async () => {
        const doc = docRef.current;
        if (!doc) return false;
        try {
          freshStateRef.current = null;
          await action(doc);
          setError(null);
          setInterference(null);
          setSelectedPair(null);
          setClearance(null);
          setSelectedClearance(null);
          setCoaxiality(null);
          setSelectedCoaxial(null);
          await refreshRef.current(opts);
          await takeSnapshot(doc).catch(() => undefined);
          autoRecoverRef.current = true;
          return true;
        } catch (e) {
          if (isCancelled(e) || docRef.current !== doc) return false;
          fail(e);
          try {
            await refreshRef.current(opts);
          } catch {
            /* the state read failed too: keep the error of the action */
          }
          return false;
        }
      });
      queueRef.current = task.catch(() => undefined);
      return task;
    },
    [takeSnapshot],
  );

  // ---- sketch editor of the layout and of the cut contour (docs/ui/SKETCH_EDITOR.md, "Из сборки")
  /** The open editor: the sketch to start from, what it is for and what "Done" does with the data. */
  const [sketchSession, setSketchSession] = useState<{
    purpose: 'layout' | 'cut';
    initial: string | null;
    hint: string | null;
    done: (data: SketchData) => void;
  } | null>(null);
  const [sketchRibbonHost, setSketchRibbonHost] = useState<HTMLDivElement | null>(null);
  /** The layout sketch as the document keeps it (read when the skeleton panel is open and the layout changes). */
  const [layoutText, setLayoutText] = useState<string | null>(null);
  const [layoutMessage, setLayoutMessage] = useState<string | null>(null);
  const [violations, setViolations] = useState<PublicationViolationInfo[] | null>(null);
  const hasLayout = Boolean(state?.layout);
  useEffect(() => {
    let cancelled = false;
    if (!hasLayout || panel !== 'skeleton') {
      setLayoutText(null);
      return undefined;
    }
    void Promise.resolve(docRef.current?.layoutSketch())
      .then((text) => !cancelled && setLayoutText(text ?? null))
      .catch(() => undefined);
    return () => {
      cancelled = true;
    };
  }, [state, hasLayout, panel]);

  // ---- materials and standard tables (docs/assembly/STANDARD_DATA.md)
  const [outdatedParts, setOutdatedParts] = useState(0);
  const [tablesRevision, setTablesRevision] = useState(0);
  useEffect(() => {
    const doc = docRef.current;
    if (!doc || !state) return undefined;
    let live = true;
    Promise.resolve(doc.outdatedStandardParts()).then((l) => live && setOutdatedParts(l.length), () => undefined);
    return () => {
      live = false;
    };
  }, [state, tablesRevision]);
  /** Loads the user and project data into the module again; returns the problems of the files. */
  const reloadData = async () => {
    const k = kernelRef.current;
    if (!k) return;
    const problems = await applyDataLibraries(k.root, true);
    setMaterials(await k.root.materials());
    setTablesRevision((n) => n + 1);
    if (problems.length) setNotice(problems.join('; '));
  };
  const applyProjectData = async (files: ProjectSet['files']) => {
    setProjectData(files);
    await reloadData();
  };
  const forgetProjectData = async () => {
    clearProjectData();
    await reloadData();
  };
  const updateStandard = async () => {
    let result: { updated: number[]; failed: string[]; brokenMates: number[] } | null = null;
    await run(async (d) => {
      result = await d.updateStandardParts();
    });
    const r = result as { updated: number[]; failed: string[]; brokenMates: number[] } | null;
    if (r) setNotice(t('assembly.standard.updated', { count: r.updated.length, failed: r.failed.length, broken: r.brokenMates.length }));
  };

  /**
   * Makes `raw` the editor's document. Its journal starts empty (the next snapshot is its base),
   * or continues `journalFrom` (the document was rebuilt from that journal).
   */
  const replaceDocument = useCallback((raw: AssemblyDoc, saved: string | null, disposeOld = true, journalFrom: JournalRecord | null = null) => {
    const old = docRef.current;
    if (old && disposeOld) void old.dispose().catch(() => undefined);
    if (journalFrom) journal.adopt(journalFrom);
    else journal.restart();
    docRef.current = journal.track(raw, READ_ONLY_METHODS.assembly);
    savedRef.current = saved;
    snapshotRef.current = saved;
    meshesRef.current = {};
    setMeshes({});
    setMateSlots(emptySlots());
    setHole(null);
    setSelectedComponent(null);
    setInterference(null);
    setClearance(null);
    setCoaxiality(null);
    setExplode({ view: null, progress: 0 });
    setFrameKey((k) => k + 1);
  }, []);

  useEffect(() => {
    let cancelled = false;
    let client: WasmClient<AssemblyKernel> | null = null;
    (async () => {
      client = await loadAssemblyFrom(defaultAssemblyBaseUrl());
      if (cancelled) {
        client.dispose();
        return;
      }
      await registerLibrary(client.root);
      let doc: AssemblyDoc;
      let restored: { record: JournalRecord | null; outcome: RecoveryOutcome } | null = null;
      const stored = !importFile && initial?.journal ? unpackJournal(initial.journal, initial.text) : null;
      if (importFile) {
        doc = await importAssembly(client.root, importFile.format, importFile.bytes);
      } else if (initial && stored) {
        // A draft with its edit journal: rebuilt with the undo history (or loaded from its text).
        let first: WasmClient<AssemblyKernel> | null = client;
        const r = await recoverDocument(stored, initial.text, assemblyRecovery(async () => {
          const c = first ?? (await loadAssemblyFrom(defaultAssemblyBaseUrl()));
          first = null;
          return c;
        }));
        client = r.client;
        doc = r.doc as AssemblyDoc;
        restored = { record: r.outcome.kind === 'history' ? stored : null, outcome: r.outcome };
        hostRef.current.onFile?.(initial);
      } else if (initial) {
        doc = (await client.root.loadDocument(initial.text, loadOptionsOf(initial.text))).document;
        hostRef.current.onFile?.(initial);
      } else {
        doc = await client.root.createDocument(t('assembly.defaultName'));
      }
      if (cancelled) return;
      setKernel(client);
      baselineRef.current = !!initial && !initialDirty && restored !== null;
      replaceDocument(doc, initial && !initialDirty ? initial.text : null, true, restored?.record ?? null);
      snapshotRef.current = initial?.text ?? (await doc.save());
      if (restored) setNotice(draftRestoreNotice(t, restored.outcome, initial?.journalFromFile ? 'file' : 'draft'));
      else if (initial?.historyIgnored !== undefined) setNotice(t('history.ignored', { reason: initial.historyIgnored }));
      setStatus('ready');
    })().catch((e) => {
      if (cancelled) return;
      setStatus('failed');
      fail(e);
      // The module failed in its first call (the opened file): nothing completed to recover.
      if (isModuleFault(e)) {
        const f = e as { code: string; detail: string };
        hostRef.current.onFault?.({ module: 'assembly', code: f.code, detail: f.detail, recovering: false });
      }
    });
    return () => {
      cancelled = true;
      docRef.current = null;
      client?.dispose();
    };
    // The module loads once per editor; `initial` is a mount-time choice.
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, []);

  useEffect(() => {
    if (status === 'ready') void run(() => undefined);
    // First state after the module loaded.
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [status]);

  /** How the recovery loads an assembly from text and reads it back (src/ui/worker/recovery.ts). */
  const loadReportRef = useRef<Awaited<ReturnType<AssemblyKernel['loadDocument']>>['report'] | null>(null);
  const assemblyRecovery = (start: () => Promise<WasmClient<AssemblyKernel>>): RecoveryEditor<WasmClient<AssemblyKernel>, AssemblyDoc> => ({
    start,
    load: async (client, text) => {
      for (const p of partsRef.current) await client.root.registerSource(p.name, p.text);
      await registerLibrary(client.root);
      const loaded = await client.root.loadDocument(text, loadOptionsOf(text));
      loadReportRef.current = loaded.report;
      return loaded.document;
    },
    current: async (doc) => {
      const text = await doc.save();
      return { snapshot: text, history: JSON.stringify((await doc.state()).history) };
    },
    dispose: (doc) => doc.dispose(),
  });

  /**
   * After a cancel (the running call is stopped by terminating the worker) or a module failure:
   * a new worker, the document rebuilt from the journal with its undo history, or loaded from
   * the last snapshot without it. Not restored: the interrupted operation (its calls are listed
   * in the notice), the interference report, the exploded view position.
   */
  const recover = async (cause: RecoveryCause) => {
    const old = kernelRef.current;
    if (!old) return;
    // Calls in flight in the worker, also queries and calls on the module object (e.g. loadDocument).
    const inFlight = old.pendingCalls().map((c) => c.method);
    if (cause.kind === 'cancel') old.cancel(t('assembly.cancelledByUser'));
    dragRunner.clear();
    const record = journal.record();
    const lost = [...journal.lost(), ...inFlight];
    const moduleCalls = journal.moduleEntries();
    const snapshot = snapshotRef.current;
    const saved = savedRef.current;
    // Calls failing with the old worker now end quietly (their run() sees another document).
    docRef.current = null;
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
      const r = await recoverDocument(record, snapshot, assemblyRecovery(() => loadAssemblyFrom(defaultAssemblyBaseUrl())), moduleCalls);
      const doc = r.doc ?? (await r.client.root.createDocument(t('assembly.defaultName')));
      setKernel(r.client);
      replaceDocument(doc, saved, false, r.outcome.kind === 'history' ? record : null);
      snapshotRef.current = snapshot;
      setStatus('ready');
      setNotice(recoveryNotice(t, cause, r.outcome, lost));
    } catch (e) {
      setStatus('failed');
      setError({ code: cause.kind === 'cancel' ? 'Cancelled' : cause.code, message: recoveryFailedNotice(t, cause, (e as Error).message) });
      if (cause.kind === 'fault') hostRef.current.onFault?.({ module: cause.module, code: cause.code, detail: cause.detail, recovering: false });
    }
  };
  recoverRef.current = recover;

  // ---------------------------------------------------------------- files

  /**
   * Reads the chosen files. STEP/IGES stay bytes (the buffer is read once and later moved to the
   * worker, never decoded to text); the other files are text, the undo history a file carries is
   * split off: the kernel gets its own text.
   */
  const readFiles = async (list: FileList | null) => {
    const files = list ? [...list] : [];
    return Promise.all(
      files.map(async (f) => {
        if (importFormatOf(f.name)) {
          return { name: f.name, text: '', bytes: new Uint8Array(await f.arrayBuffer()), file: null };
        }
        const file = documentFromFileText('assembly', f.name, await f.text());
        return { name: f.name, text: file.text, bytes: null, file };
      }),
    );
  };

  const onInsertParts = async (e: React.ChangeEvent<HTMLInputElement>) => {
    const files = await readFiles(e.target.files);
    e.target.value = '';
    for (const f of files) await insertPart(f.name, f.bytes ?? f.text);
    setFrameKey((k) => k + 1);
  };

  /** Inserts a part file (bendcore part JSON or STEP); the first part is fixed. */
  const insertPart = (fileName: string, source: string | Uint8Array) =>
    run(async (doc) => {
      const exchange = importFormatOf(fileName);
      const first = (await doc.state()).occurrences.length === 0;
      const name = baseName(fileName.replace(/\.bcpart\.json$/i, '.json'));
      const text = typeof source === 'string' ? source : '';
      const properties = defaultComponentProperties(text, defaultMaterialRef.current ?? null);
      // STEP/IGES: the file bytes, moved to the worker and read by the module without a copy.
      const data = typeof source === 'string' ? source : handOver(source);
      const r = await doc.insertPart({ name, format: exchange ?? 'part-json', data, fixed: first, beside: !first, matchReferences: !first, ...(properties ? { properties } : {}) });
      if (!exchange) partsRef.current = [...partsRef.current.filter((p) => p.definition !== r.definition), { definition: r.definition, name: fileName, text }];
      const matched = r.referenceMates?.mates.length ?? 0;
      if (matched > 0) setAssistNote(t('assembly.auto.referenceMates', { count: matched }));
    });

  const addLibraryPart = async (fileName: string, text: string) => {
    if (!kernel) return;
    const description = await kernel.root.describeLibraryPart(text);
    const item = libraryItem(fileName, text, description);
    const next = addToLibrary(browserStorage(), userLibraryRef.current, item);
    await kernel.root.registerPartSource(item.source, item.text);
    setUserLibrary(next);
    // A part inserted from this library item before is compared with the new text of its file (state.externalChanges).
    if (docRef.current) await run(() => undefined);
  };

  /** Items of a library file, checked by the kernel; the library is stored first, so a refusal of the storage changes nothing. */
  const importLibraryFile = async (text: string, replace: boolean) => {
    if (!kernel) throw new Error('the kernel is not ready');
    const { items, report } = await importLibrary(text, userLibraryRef.current, kernel.root, { replace });
    if (report.added.length + report.replaced.length > 0) {
      writeLibrary(browserStorage(), items);
      for (const item of items) if (report.added.includes(item.source) || report.replaced.includes(item.source)) await kernel.root.registerPartSource(item.source, item.text);
      setUserLibrary(items);
    }
    return report;
  };

  /** A size of a library part: beside the assembly, mated by references like a part file. */
  const insertLibraryPart = (item: LibraryItem, configuration: string) =>
    void run(async (doc) => {
      const first = (await doc.state()).occurrences.length === 0;
      const r = await doc.insertPart({
        name: item.title,
        format: 'part-json',
        data: item.text,
        source: item.source,
        configuration,
        fixed: first,
        beside: !first,
        matchReferences: !first,
      });
      partsRef.current = [...partsRef.current.filter((p) => p.definition !== r.definition), { definition: r.definition, name: item.title, text: item.text }];
      const matched = r.referenceMates?.mates.length ?? 0;
      if (matched > 0) setAssistNote(t('assembly.auto.referenceMates', { count: matched }));
    });

  /** "Open component part": the part JSON the selected component was inserted from. */
  const openComponentPart = () => {
    const occ = state && selectedComponent !== null ? findOccurrence(state.occurrences, selectedComponent) : null;
    if (!occ) {
      setNotice(t('notify.selectComponent'));
      return;
    }
    const source = partsRef.current.find((p) => p.definition === occ.definition);
    if (!source) {
      setNotice(t('notify.componentNotPart', { name: occ.name, format: occ.kind === 'assembly' ? 'assembly' : 'STEP / BRep' }));
      return;
    }
    hostRef.current.onOpenPart?.({ kind: 'part', name: source.name, text: source.text });
  };

  const onInsertSubassembly = async (e: React.ChangeEvent<HTMLInputElement>) => {
    const files = await readFiles(e.target.files);
    e.target.value = '';
    if (!kernel) return;
    for (const f of files) {
      if (f.bytes) {
        setError({ code: 'InvalidInput', message: t('exchange.unknownFormat', { name: f.name }) });
        continue;
      }
      await run(async (doc) => {
        await registerSource(kernel.root, f.name, f.text);
        const first = (await doc.state()).occurrences.length === 0;
        await doc.insertSubassembly({ source: f.name, name: baseName(f.name), fixed: first, beside: !first });
      });
    }
    setFrameKey((k) => k + 1);
  };

  const onOpen = async (e: React.ChangeEvent<HTMLInputElement>) => {
    openProfile.begin();
    await kernelRef.current?.root.resetCallTimings();
    const files = await openProfile.time('readFiles', () => readFiles(e.target.files));
    e.target.value = '';
    if (!kernel || files.length === 0) return;
    try {
      await openProfile.time('registerSources', async () => {
        await registerLibrary(kernel.root);
        // Every chosen file is available as a subassembly source; the first one is opened.
        for (const f of files) if (!f.bytes) await registerSource(kernel.root, f.name, f.text);
      });
      const opened = files[0].file;
      if (!opened) throw new Error(t('exchange.unknownFormat', { name: files[0].name }));
      const stored = opened.journal ? unpackJournal(opened.journal, opened.text) : null;
      let doc: AssemblyDoc;
      let report: Awaited<ReturnType<typeof kernel.root.loadDocument>>['report'];
      let restored: { record: JournalRecord | null; outcome: RecoveryOutcome } | null = null;
      await forgetProjectData();
      if (stored) {
        // A file with its undo history: rebuilt by replaying its journal (or loaded from its text).
        let first: WasmClient<AssemblyKernel> | null = kernel;
        const r = await recoverDocument(stored, opened.text, assemblyRecovery(async () => {
          const c = first ?? (await loadAssemblyFrom(defaultAssemblyBaseUrl()));
          first = null;
          return c;
        }));
        doc = r.doc as AssemblyDoc;
        restored = { record: r.outcome.kind === 'history' ? stored : null, outcome: r.outcome };
        if (r.client !== kernel) setKernel(r.client);
        // The report of loading the base (sources that are missing); a snapshot load replaced it.
        report = loadReportRef.current ?? (await r.client.root.loadDocument(opened.text, loadOptionsOf(opened.text))).report;
      } else {
        const loaded = await openProfile.time('loadDocument', () => kernel.root.loadDocument(opened.text, loadOptionsOf(opened.text)));
        setLargeCache(loadOptionsOf(opened.text).lightweight);
        setExcluded(null);
        doc = loaded.document;
        report = loaded.report;
      }
      partsRef.current = [];
      baselineRef.current = restored !== null;
      replaceDocument(doc, opened.text, true, restored?.record ?? null);
      await openProfile.time('refresh', () => run(() => undefined, { explode: { view: null, progress: 0 } }));
      const missing = report.sources.filter((s) => s.status === 'Missing' || s.status === 'AssemblyMissing');
      if (missing.length) setError({ code: t('assembly.sourceError'), message: missing.map((s) => `${s.source}: ${s.message}`).join('; ') });
      else setError(null);
      if (restored) setNotice(draftRestoreNotice(t, restored.outcome, 'file'));
      else if (opened.historyIgnored !== undefined) setNotice(t('history.ignored', { reason: opened.historyIgnored }));
      hostRef.current.onFile?.({ kind: 'assembly', name: files[0].name, text: files[0].text, journal: opened.journal, journalFromFile: opened.journalFromFile });
    } catch (err) {
      fail(err);
    }
  };

  const onImportStep = async (e: React.ChangeEvent<HTMLInputElement>) => {
    const files = await readFiles(e.target.files);
    e.target.value = '';
    if (!kernel || files.length === 0) return;
    const format = importFormatOf(files[0].name);
    if (!format) {
      setError({ code: 'InvalidInput', message: t('exchange.unknownFormat', { name: files[0].name }) });
      return;
    }
    try {
      partsRef.current = [];
      await forgetProjectData();
      replaceDocument(await importAssembly(kernel.root, format, files[0].bytes ?? new Uint8Array(), true), null);
      setError(null);
      await run(() => undefined, { explode: { view: null, progress: 0 } });
    } catch (err) {
      fail(err);
    }
  };

  const onNew = async () => {
    if (!kernel) return;
    try {
      partsRef.current = [];
      await forgetProjectData();
      replaceDocument(await kernel.root.createDocument(t('assembly.defaultName')), null);
      setError(null);
      await run(() => undefined, { explode: { view: null, progress: 0 } });
    } catch (e) {
      if (!isCancelled(e)) fail(e);
    }
  };

  /** Opens the subassembly of an occurrence for editing in place. */
  const onEditSubassembly = (occurrence: number) => {
    const def = state?.occurrences.find((o) => o.id === occurrence)?.definition;
    if (def === undefined) return;
    setSelectedComponent(null);
    setMateSlots(emptySlots());
    void run((d) => d.editSubassembly(def), { panel: 'mate' });
  };

  /** Leaves the subassembly being edited: `commit` writes it into the definition, otherwise the edit is discarded. */
  const onFinishEdit = (commit: boolean) => {
    setSelectedComponent(null);
    setMateSlots(emptySlots());
    void run((d) => d.finishSubassembly(commit));
  };

  // ---------------------------------------------------------------- part in context

  /** Opens the part of the occurrence for editing in the context of the assembly. */
  const onEditInContext = (occurrence: number) => {
    setSelectedComponent(occurrence);
    setPanel('context');
    void run(async (d) => {
      if ((await d.state()).context) await d.contextClose(true);
      await d.contextOpen(occurrence);
    });
  };

  /** Leaves the part: the operations are already written (each one is a history step). */
  const onCloseContext = (commit: boolean) => {
    void run((d) => d.contextClose(commit));
  };

  /**
   * One operation on the part being edited: it is written into the part document at once (one undo step of the
   * assembly) and the part stays active, so the geometry on the screen is the rebuilt one.
   */
  const contextStep = (action: (d: AssemblyDoc) => Promise<unknown>) => {
    const occurrence = state?.context?.occurrence;
    if (occurrence === undefined) return;
    void run(async (d) => {
      await action(d);
      await d.contextClose(true);
      await d.contextOpen(occurrence);
    });
  };

  const onCreatePartInContext = (spec: NewPartInContextSpec) => {
    let made: { occurrence: number } | null = null;
    void run(async (d) => {
      if ((await d.state()).context) await d.contextClose(true);
      made = await d.createPartInContext(spec);
    }).then((ok) => {
      if (ok && made) {
        setSelectedComponent((made as { occurrence: number }).occurrence);
        setCtxPicks({});
        setCtxTarget('base');
        setNotice(t('assembly.context.created'));
      }
    });
  };

  const onAddContextLink = (kind: 'face' | 'edges') => {
    const link = ctxPicks.link;
    const elements = kind === 'face' ? (link ? [{ index: link.index }] : []) : selEdges.map((e) => ({ index: e.index }));
    const source = kind === 'face' ? link?.path : selEdges[0]?.path;
    if (!source || elements.length === 0) return;
    contextStep(async (d) => {
      await d.contextAddLink({ source, kind, elements });
    });
  };

  const onReloadSource = (definition: number) => {
    void run((d) => d.reloadSubassembly(definition));
  };
  /** The file of a part changed: its geometry, cache and mates are renewed as one undo step. */
  const onReloadPart = (definition: number) => {
    void run((d) => d.reloadPart(definition));
  };

  // A file of an external subassembly changed in another open editor: its text replaces the registered one.
  const [laterSources, setLaterSources] = useState<string[]>([]);
  const registeredPartsRef = useRef(new Map<string, string>());
  const siblingKey = (siblingFiles ?? []).map((f) => `${f.name}\n${f.text.length}\n${hashText(f.text)}`).join('\u0000');
  const partsKey = (partLibrary ?? []).map((p) => `${p.name}\n${p.text.length}\n${hashText(p.text)}`).join('\u0000');
  useEffect(() => {
    if (!kernel || !state || (!siblingFiles?.length && !partLibrary?.length)) return;
    const sources = [...new Set(state.definitions.filter((d) => d.external && d.assemblySource).map((d) => d.assemblySource!))];
    const stem = (n: string) => n.replace(/^.*[\\/]/, '').replace(/(\.bcasm|\.part)?\.json$/i, '');
    let changed = false;
    void (async () => {
      // Part files: the open part documents (and the files of the library) replace the registered text of the part of
      // the same name; the change of the file is then found by the hash (state.externalChanges) and offered as an update.
      for (const def of state.definitions) {
        const src = def.partSource;
        if (!src) continue;
        const open = (partLibrary ?? []).find((p) => stem(p.name) === stem(src));
        if (!open) continue;
        // The text registered so far: what this effect registered last, else the text the part was inserted from.
        const known = registeredPartsRef.current.get(src) ?? partsRef.current.find((p) => p.definition === def.id)?.text;
        if (known === open.text) {
          registeredPartsRef.current.set(src, open.text);
          continue;
        }
        registeredPartsRef.current.set(src, open.text);
        try {
          await kernel.root.registerPartSource(src, open.text);
          changed = true;
        } catch {
          /* not a part document: ignored */
        }
      }
      for (const src of sources) {
        const sib = (siblingFiles ?? []).find((f) => stem(f.name) === stem(src));
        if (!sib) continue;
        const known = registeredRef.current.get(src);
        if (known === sib.text) continue;
        registeredRef.current.set(src, sib.text);
        try {
          await registerSource(kernel.root, src, sib.text);
          changed = true;
        } catch {
          /* not an assembly document: ignored */
        }
      }
      if (changed) await run(() => undefined);
    })();
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [siblingKey, partsKey, kernel, state?.definitions.length]);

  // ---------------------------------------------------------------- project files (docs/assembly/EXCHANGE.md)
  const [projectSet, setProjectSet] = useState<ProjectSet | null>(null);
  const addedRef = useRef<ProjectSet['files']>([]);
  // The opened project folder (File System Access API); null with the file picker path.
  const [projectFolder, setProjectFolder] = useState<OpenedFolder | null>(null);

  /** A project action: errors go to the error line, the set is the current one. */
  const onProject = async (action: (k: Remote<AssemblyKernel>, set: ProjectSet | null) => Promise<unknown>) => {
    if (!kernel) return;
    try {
      setError(null);
      await queueRef.current;
      await action(kernel.root, projectSet);
    } catch (e) {
      if (!isCancelled(e)) fail(e);
    }
  };

  const gatherSet = async (added: ProjectSet['files']) => {
    const doc = docRef.current!;
    addedRef.current = added;
    const text = await doc.save();
    const st = await doc.state();
    // DefinitionInfo.partSource is the name of a registered source: gatherProject needs its text.
    const definitions = await Promise.all(st.definitions.map(async (d) => (d.partSource ? { ...d, partSource: await kernel!.root.partSourceText(d.partSource) } : d)));
    const gathered = gatherProject(st.name, text, definitions, partsRef.current, added, userLibraryRef.current.length > 0 ? exportLibrary(userLibraryRef.current) : null);
    // Parts stored in the assembly get the reference to their document file.
    const files = gathered.bindings.length > 0 ? (await kernel!.root.projectBind(gathered.files, gathered.bindings)).files : gathered.files;
    await applyProjectData(files);
    setProjectSet({ root: gathered.root, files, inspection: await kernel!.root.projectInspect(files), changed: [] });
    return { root: gathered.root, files };
  };

  /** The set after a rename or retarget; the bindings of the gathered parts are applied first. */
  const changeSet = async (
    k: Remote<AssemblyKernel>,
    set: ProjectSet | null,
    change: Promise<{ files: ProjectSet['files']; changed: string[] }>,
    root: string,
  ) => {
    const { files, changed } = await change;
    addedRef.current = files.filter((f) => f.path !== root);
    setProjectSet({ root, files, inspection: await k.projectInspect(files), changed: [...new Set([...(set?.changed ?? []), ...changed])].filter((p) => files.some((f) => f.path === p)) });
  };

  /** Opens the assembly `root` of a file set; the other documents become its sources. */
  const openProjectSet = async (k: Remote<AssemblyKernel>, files: ProjectSet['files'], root: string) => {
    const { files: kinds } = await k.projectInspect(files);
    const textOf = (path: string) => {
      const data = files.find((f) => f.path === path)!.data;
      return typeof data === 'string' ? data : new TextDecoder().decode(data);
    };
    await applyProjectData(files);
    await registerLibrary(k);
    // The library file of the set: its parts are sources before the assembly is loaded.
    for (const f of kinds) {
      if (f.kind !== 'data' || !isLibraryFile(textOf(f.path))) continue;
      try {
        for (const s of await libraryFileSources(textOf(f.path), k)) await k.registerPartSource(s.source, s.text);
      } catch (e) {
        setNotice(t('assembly.library.fileDamaged', { path: f.path, message: e instanceof Error ? e.message : String(e) }));
      }
    }
    for (const f of kinds) {
      if (f.path === root) continue;
      if (f.kind === 'part') await k.registerPartSource(f.path, textOf(f.path));
      else if (f.kind === 'assembly') await registerSource(k, f.path, textOf(f.path));
    }
    const rootText = textOf(root);
    const loaded = await k.loadDocument(rootText, loadOptionsOf(rootText));
    partsRef.current = [];
    baselineRef.current = false;
    replaceDocument(loaded.document, rootText);
    const st = await loaded.document.state();
    partsRef.current = await Promise.all(
      st.definitions
        .filter((d) => d.kind === 'part' && d.source && !d.external && d.partSource)
        .map(async (d) => ({ definition: d.id, name: d.source.split('#')[0].replace(/^.*\//, ''), text: (await k.partSourceText(d.partSource!)) ?? '' })),
    );
    await run(() => undefined, { explode: { view: null, progress: 0 } });
    const missing = loaded.report.sources.filter((s) => s.status === 'Missing' || s.status === 'AssemblyMissing' || s.status === 'MissingEmbedded');
    if (missing.length) setError({ code: t('assembly.sourceError'), message: missing.map((s) => `${s.source}: ${s.message}`).join('; ') });
  };

  const onSave = async () => {
    const doc = docRef.current;
    if (!doc) return;
    try {
      const text = await doc.save({ geometryCache: largeCacheRef.current });
      const st = await doc.state();
      const name = `${(st.edit.depth > 0 ? st.edit.root : st.name) || 'assembly'}.json`;
      // Files of external subassemblies edited in place are saved with the assembly (section 17).
      for (const f of await doc.pendingSources()) {
        download(f.source.replace(/^.*[\\/]/, ''), f.text, 'application/json');
        await doc.sourceSaved(f.source, f.text);
      }
      savedRef.current = text;
      snapshotRef.current = text;
      journal.commit(text, JSON.stringify(st.history));
      const saved = saveDocument('assembly', name, text, journal, { parts: partsRef.current });
      download(name, saved.fileText, 'application/json');
      hostRef.current.onFile?.(saved.file);
      hostRef.current.onChange?.(saved.file, false);
      setNotice(historySkipNotice(t, saved.skip));
    } catch (e) {
      if (!isCancelled(e)) fail(e);
    }
  };

  // Export dialog (docs/ui/DATA_EXCHANGE.md); "Export…" of the shell opens it too.
  const [exporting, setExporting] = useState(false);
  const exportSeen = useRef(exportRequest ?? 0);
  useEffect(() => {
    if (exportRequest === undefined || exportRequest === exportSeen.current) return;
    exportSeen.current = exportRequest;
    setExporting(true);
  }, [exportRequest]);

  /** Top-level components of the current selection: the groups of a new sensor. */
  const sensorSelection = useMemo(
    () => [...new Set([...(selectedComponent !== null ? [selectedComponent] : []), ...selComponents])],
    [selectedComponent, selComponents],
  );

  /** Motion study, playback and keyframes (docs/assembly/MOTION.md). */
  const motion = useMotionStudy({
    docRef,
    queueRef,
    viewportRef,
    state,
    parts,
    setParts,
    restore: async () => {
      await refreshRef.current().catch((e: unknown) => !isCancelled(e) && fail(e));
    },
    exec: (action) => run((d) => action(d)),
    explode,
    setExplode: (view, progress) => {
      const ex = { view, progress };
      setExplode(ex);
      refreshRef.current({ explode: ex }).catch((e: unknown) => !isCancelled(e) && fail(e));
    },
    fail,
  });
  const motionRef = useRef(motion);
  motionRef.current = motion;
  const videoFormats = useMemo(() => browserVideoFormats(), []);
  const exportVideo = async (format: { mime: string; extension: 'webm' | 'mp4' }) => {
    const blob = await motion.exportVideo(format, state?.animation.fps ?? 30);
    await motion.stop();
    if (!blob) return;
    const url = URL.createObjectURL(blob);
    const a = document.createElement('a');
    a.href = url;
    a.download = `${state?.name || 'assembly'}.${format.extension}`;
    document.body.appendChild(a);
    a.click();
    a.remove();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
  };

  const recompare = async () => {
    await queueRef.current;
    const doc = docRef.current;
    const text = compareTextRef.current;
    if (!doc || text === null) return;
    try {
      setComparison(
        await doc.compare(text, { positionTolerance: compareTolRef.current.position, angleTolerance: compareTolRef.current.angle }),
      );
      setSelectedChange(null);
      setError(null);
    } catch (e) {
      if (!isCancelled(e)) fail(e);
    }
  };
  const loadCompareBase = async (file: File) => {
    compareTextRef.current = await file.text();
    setCompareBase(baseName(file.name));
    await recompare();
  };
  const clearCompare = () => {
    compareTextRef.current = null;
    setCompareBase(null);
    setComparison(null);
    setSelectedChange(null);
  };

  const loadMassReport = async () => {
    await queueRef.current;
    const doc = docRef.current;
    if (!doc) throw new Error('no document');
    return doc.massProperties();
  };

  /** Thresholds and modes of the analysis panels: saved in the file, one undo step. */
  const setAnalysis = (changes: Partial<AnalysisSettings>) => run((d) => d.setAnalysisSettings(changes));

  const loadMass = async (): Promise<MassResult> => {
    const doc = docRef.current;
    if (!doc) return { kind: 'empty', reason: 'noBody' };
    await queueRef.current;
    const r = await doc.massProperties();
    if (r.parts === 0) return { kind: 'empty', reason: 'noBody' };
    if (!r.mass) return { kind: 'empty', reason: 'none', volume: r.volume, missing: r.partsWithoutDensity };
    return { kind: 'ok', props: r.mass, volume: r.volume, missing: r.partsWithoutDensity };
  };

  /** Mass properties of the selected part component: its material density, world coordinates. */
  const loadComponentMass = async (): Promise<MassResult> => {
    const doc = docRef.current;
    if (!doc || selectedComponent === null) return { kind: 'empty', reason: 'noBody' };
    await queueRef.current;
    const r = await doc.massProperties();
    const own = r.components.filter((c) => c.path[c.path.length - 1] === selectedComponent);
    if (own.length !== 1) return { kind: 'empty', reason: 'noBody' };
    const c = own[0];
    if (!c.mass) return { kind: 'empty', reason: 'noDensity', volume: c.volume };
    return { kind: 'ok', props: c.mass, volume: c.volume };
  };

  // ---------------------------------------------------------------- picking and drag

  const pickedElement = useCallback(
    async (pick: AssemblyPick): Promise<PickedElement | null> => {
      const doc = docRef.current;
      if (!doc || !state) return null;
      try {
        const info = await doc.element({ path: pick.path, kind: pick.kind, index: pick.index });
        if (state.pendingGeometry > 0) {
          // The pick parsed the part: only the counter is refreshed (a full state is slow on large assemblies).
          const pending = await doc.pendingGeometry();
          setState((s) => (s ? { ...s, pendingGeometry: pending } : s));
        }
        return {
          ref: { path: pick.path, kind: pick.kind, index: pick.index },
          geometry: info.geometry,
          entity: info.entity,
          label: refLabel(state, { path: pick.path, kind: pick.kind, index: pick.index }, t),
        };
      } catch (e) {
        if (!isCancelled(e)) fail(e);
        return null;
      }
    },
    [state],
  );

  const onPickRef = useRef<((pick: AssemblyPick | null) => Promise<void>) | null>(null);
  const onPick = async (pick: AssemblyPick | null) => {
    if (toolsRef.current.capturing) {
      // A measurement is being collected: the click picks its element.
      if (pick && pick.kind === 'face') toolsRef.current.onPickFace(pick.index, pick.path);
      else if (pick) toolsRef.current.onPickEdge(pick.index, pick.path);
      return;
    }
    if (!pick) {
      setSelectedComponent(null);
      setSelFaces([]);
      setSelEdges([]);
      return;
    }
    setLastPoint(pick.point);
    if (pendingCopy && pick.kind !== undefined && !(pick.op && pick.op !== 'replace')) {
      // The step of a copy waits for the new reference of the free side of its mate.
      const item = pendingCopy.items[pendingCopy.index];
      const side = item.freeSides[0] ?? 0;
      const ref = { path: pick.path, kind: pick.kind, index: pick.index, use: 'auto' as const };
      const spec = { ...item.spec, definition: item.definition ?? 0 } as unknown as MateSpec & { definition: number };
      if (side === 0) spec.a = ref;
      else if (side === 1) spec.b = ref;
      else spec.extra = (spec.extra ?? []).map((e, k) => (k === side - 2 ? ref : e));
      void completePending(spec);
      return;
    }
    if (pick.op && pick.op !== 'replace') {
      // Shift adds, Ctrl removes: the click edits the selection set, mate slots stay.
      const found = [{ path: pick.path, index: pick.index }];
      if (pick.kind === 'face') setSelFaces((c) => combineRefs(c, found, pick.op as SelectOp));
      else setSelEdges((c) => combineRefs(c, found, pick.op as SelectOp));
      return;
    }
    setSelFaces([]);
    setSelEdges([]);
    setSelectedComponent(pick.path[0]);
    const element = await pickedElement(pick);
    if (!element) return;
    if (panel === 'fasteners' || panel === 'pattern') setHole(element);
    else if (panel === 'mate') setMateSlots((s) => nextMateSlots(s, element, mateNeed));
    else if (panel === 'context' && pick.kind === 'face') {
      setCtxPicks((c) => ({ ...c, [ctxTarget]: { path: pick.path, index: pick.index, label: element.label } }));
    }
    else if (panel === 'skeleton' && (pick.kind === 'face' || pick.kind === 'edge')) {
      setSkelPick({ path: pick.path, kind: pick.kind, index: pick.index, label: element.label });
    }
    else if ((panel === 'routing' || panel === 'harness') && pick.kind === 'face') setRoutePick({ component: pick.path, face: pick.index, label: element.label });
    else if (panel === 'chain' && (pick.kind === 'face' || pick.kind === 'edge')) {
      setChainPick({ path: pick.path, kind: pick.kind, index: pick.index, label: element.label });
    }
    else if ((panel === 'features' || panel === 'series') && (pick.kind === 'face' || pick.kind === 'edge')) {
      setOpsPick({ path: pick.path, kind: pick.kind, index: pick.index, label: element.label });
    }
    else if (panel === 'components') setMateSlots((s) => nextMateSlots(s, element, 2));
  };


  // ---------------------------------------------------------------- component operations (section 19)

  /** Top-level components the operations of the components panel act on. */
  const opsSelection = useMemo(
    () => (selComponents.length > 0 ? selComponents : selectedComponent !== null ? [selectedComponent] : []),
    [selComponents, selectedComponent],
  );

  const advancePending = () =>
    setPendingCopy((p) => (p && p.index + 1 < p.items.length ? { items: p.items, index: p.index + 1 } : null));

  /** Adds the mate of the current copy step; a refused mate keeps the step (the error is on the page). */
  const completePending = async (spec: MateSpec & { definition?: number }) => {
    const ok = await run((d) => d.addMate(spec));
    if (ok) advancePending();
  };

  const onFormSubassembly = (spec: { components: number[][]; name: string; flexible: boolean }) => {
    let report: FormSubassemblyReport | null = null;
    void run(async (d) => {
      report = await d.formSubassembly({ components: spec.components, ...(spec.name ? { name: spec.name } : {}), flexible: spec.flexible });
    }).then((ok) => {
      if (!ok || !report) return;
      const r = report as FormSubassemblyReport;
      setSelComponents([]);
      setSelectedNested(null);
      setSelectedComponent(r.occurrence);
      setNotice(withLost(t('assembly.ops.sub.formed', { inner: r.internalMates.length, outer: r.externalMates.length }), r.lostConfigurations));
    });
  };

  // Appends the configurations whose positions the new parent could not keep.
  const withLost = (message: string, lost: string[]) =>
    lost.length === 0
      ? message
      : `${message}. ${t('assembly.ops.lostConfigurations', { list: lost.map((k) => k || t('assembly.config.base')).join(', ') })}`;

  const onDissolveSubassembly = (path: number[]) => {
    let report: DissolveReport | null = null;
    void run(async (d) => {
      report = await d.dissolveSubassembly(path);
    }).then((ok) => {
      if (!ok || !report) return;
      const r = report as DissolveReport;
      setSelComponents([]);
      setSelectedNested(null);
      setSelectedComponent(null);
      setNotice(withLost(t('assembly.ops.sub.dissolved', { n: r.occurrences.length, m: r.mates.length }), r.lostConfigurations));
    });
  };

  const onMoveToLevel = (source: number[], parent: number[]) => {
    let report: MoveToParentReport | null = null;
    void run(async (d) => {
      report = await d.moveToParent({ source, parent });
    }).then((ok) => {
      if (!ok || !report) return;
      const r = report as MoveToParentReport;
      setSelectedNested(r.path.length > 1 ? r.path : null);
      setSelectedComponent(r.path[0]);
      setNotice(withLost(t('assembly.ops.level.moved', { n: r.rewritten.length, m: r.dropped.length }), r.lostConfigurations));
    });
  };

  const onCopyComponents = (spec: Parameters<React.ComponentProps<typeof ComponentOpsPanel>['onCopy']>[0]) => {
    let report: CopyComponentsReport | null = null;
    void run(async (d) => {
      report = await d.copyComponents(spec);
    }).then((ok) => {
      if (!ok || !report) return;
      const r = report as CopyComponentsReport;
      setPendingCopy(r.pending.length > 0 ? { items: r.pending, index: 0 } : null);
      setNotice(t('assembly.ops.copy.done', { n: r.copies.length, m: r.mates.length, p: r.pending.length }));
    });
  };

  const onMoveComponents = (spec: MoveSpec & { components: number[][] }) => {
    void run((d) => d.moveComponents(spec));
  };

  const onAlignComponent = (spec: { type: MateSpec['type']; alignment: MateSpec['alignment'] }) => {
    const [a, b] = mateSlots;
    if (!a || !b) return;
    const mate = { type: spec.type, a: a.ref, b: b.ref, alignment: spec.alignment } as MateSpec;
    void run((d) => d.alignComponent({ occurrence: a.ref.path[0], mates: [mate] })).then((ok) => {
      if (!ok) return;
      setMateSlots(emptySlots());
      setNotice(t('assembly.ops.align.done'));
    });
  };

  onPickRef.current = onPick;

  const onPickComponent = (path: number[] | null, op: SelectOp) => {
    if (path === null) {
      if (op === 'replace') {
        setSelComponents([]);
        setSelectedComponent(null);
      }
      return;
    }
    setSelComponents((c) => combineSelection(c, [path[0]], op));
    if (op === 'replace') setSelectedComponent(path[0]);
  };

  const onBoxSelect = (result: AssemblyBoxResult, op: SelectOp) => {
    if (pickMode === 'component') setSelComponents((c) => combineSelection(c, topLevelIds(result.components), op));
    else if (pickMode === 'edge') setSelEdges((c) => combineRefs(c, result.edges, op));
    else setSelFaces((c) => combineRefs(c, result.faces, op));
  };

  const clearSelection = () => {
    setSelFaces([]);
    setSelEdges([]);
    setSelComponents([]);
    setSelectedComponent(null);
  };

  // The kernel's total area of the selected faces / length of the selected edges.
  useEffect(() => {
    setSelTotal(null);
    const doc = docRef.current;
    const list = pickMode === 'edge' ? selEdges : pickMode === 'face' ? selFaces : [];
    if (!doc || list.length === 0) return undefined;
    let stale = false;
    const kind = pickMode === 'edge' ? 'edge' : 'face';
    Promise.all(
      list.map(
        async (r) =>
          (
            (await doc.measure({ type: kind === 'face' ? 'area' : 'length', a: { path: r.path, kind, index: r.index } } as Parameters<typeof doc.measure>[0])) as MeasureResult
          ).value,
      ),
    ).then(
      (v) => {
        if (!stale) setSelTotal(v.reduce((a, b) => a + b, 0));
      },
      () => undefined,
    );
    return () => {
      stale = true;
    };
  }, [pickMode, selFaces, selEdges]);

  // The model changed (parts replaced): selected elements refer to old geometry.
  useEffect(() => {
    setSelFaces([]);
    setSelEdges([]);
  }, [toolsModelKey]);

  // Auto mates: the picked pair A (moving) and B (target) is recognised in the kernel.
  const slotA = mateSlots[0]?.ref;
  const slotB = mateSlots[1]?.ref;
  const slotKey = slotA && slotB ? JSON.stringify([slotA, slotB]) : '';
  useEffect(() => {
    setSuggestion(null);
    setSuggestionError(null);
    setPreviewing(null);
    const doc = docRef.current;
    if (!doc || !slotA || !slotB || slotA.path[0] === slotB.path[0]) return;
    let cancelled = false;
    void queueRef.current.then(async () => {
      try {
        const r = await doc.suggestMates({ a: slotA, b: slotB });
        if (!cancelled) setSuggestion(r);
      } catch (e) {
        if (!cancelled && !isCancelled(e)) setSuggestionError(e instanceof Error ? e.message : String(e));
      }
    });
    return () => {
      cancelled = true;
    };
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [slotKey]);
  // The preview only moves the drawn parts: the document is not touched, run() would refresh them back.
  const previewSuggestion = async () => {
    const doc = docRef.current;
    if (!doc || !suggestion || !slotA) return;
    const occurrence = slotA.path[0];
    try {
      await queueRef.current;
      const result = await doc.previewMates({ occurrence, mates: suggestion.mates });
      const from = state?.occurrences.find((o) => o.id === occurrence)?.placement;
      if (!from) return;
      setError(null);
      setPreviewing(result);
      setParts((list) =>
        list.map((p) => (p.path[0] === occurrence ? { ...p, world: { ...p.world, matrix: movedWorld(p.world.matrix, from, result.placement) } } : p)),
      );
    } catch (e) {
      if (!isCancelled(e)) fail(e);
    }
  };
  const applySuggestion = () =>
    run(async (doc) => {
      if (!suggestion || !slotA) return;
      await doc.applyMates({ occurrence: slotA.path[0], mates: suggestion.mates });
      setMateSlots(emptySlots());
    });
  const cancelPreview = () => {
    setPreviewing(null);
    void run(() => undefined);
  };

  const onDragStart = async (path: number[], face: number, point: V3): Promise<DragStart> => {
    const doc = docRef.current;
    if (!doc) return false;
    try {
      await queueRef.current;
      const entity = (await doc.element({ path, kind: 'face', index: face })).entity;
      // A part of a flexible subassembly is grabbed itself; a rigid subassembly moves as a whole.
      if (state?.occurrences.find((o) => o.id === path[0])?.flexible && path.length > 1) await doc.dragBeginComponent(path, point);
      else await doc.dragBegin(path[0], point);
      setSelectedComponent(path[0]);
      setError(null);
      return { planeNormal: entity?.type === 'plane' && entity.direction ? (entity.direction as V3) : null };
    } catch (e) {
      if (!isCancelled(e)) fail(e);
      return false;
    }
  };
  /** Drag steps are solved at the rate the worker answers; the newest target wins. */
  const onDragMove = (target: V3) => {
    const doc = docRef.current;
    if (!doc) return;
    dragRunner.schedule(async () => {
      try {
        // Only the parts that moved come back: merged into the list by path.
        const r = await doc.dragMove(target, { changedOnly: true });
        const moved = new Map(r.placements.map((p) => [p.path.join('/'), p]));
        if (moved.size > 0) setParts((list) => list.map((p) => moved.get(p.path.join('/')) ?? p));
        setDragSolve(r.solve);
        setDragCollision(r.collision);
        setDragGrabbed(r.grabbed as V3);
        if (r.collision) {
          if (r.collision.sound && hasNewCollision(lastContactsRef.current, r.collision.contacts)) {
            beeperRef.current ??= createBeeper();
            if (beeperRef.current.beep()) setBeeps((n) => n + 1);
          }
          lastContactsRef.current = r.collision.contacts;
        }
      } catch (e) {
        if (!isCancelled(e)) fail(e);
      }
    });
  };
  const onDragEnd = (assist?: DragAssist) => {
    void dragRunner.settled().then(async () => {
      setDragSolve(null);
      setDragCollision(null);
      setDragGrabbed(null);
      lastContactsRef.current = [];
      await run((doc) => doc.dragEnd());
      if (assist) await autoMate(assist);
    });
  };
  /** Alt-drag: the grabbed face and the face under the cursor are recognised and mated (one undo step). */
  const autoMate = (assist: DragAssist) =>
    run(async (doc) => {
      const a = { path: assist.moving.path, kind: 'face' as const, index: assist.moving.index };
      const b = { path: assist.target.path, kind: 'face' as const, index: assist.target.index };
      const suggestion = await doc.suggestMates({ a, b });
      await doc.applyMates({ occurrence: assist.moving.path[0], mates: suggestion.mates });
      setAssistNote(t('assembly.auto.done', { kind: caption(t, 'assembly.auto.kind.', suggestion.kind.replace('+', '-')) }));
    });

  // ---------------------------------------------------------------- keyboard

  useHotkeys(active && !sketchSession, {
    undo: () =>
      void run(async (d) => {
        if ((await d.state()).history.canUndo) await d.undo();
      }),
    redo: () =>
      void run(async (d) => {
        if ((await d.state()).history.canRedo) await d.redo();
      }),
    save: () => void onSave(),
    open: () => openInputRef.current?.click(),
    escape: () => {
      setMateSlots(emptySlots());
      setHole(null);
      setSelectedComponent(null);
    },
    delete: () => {
      const id = selectedComponent;
      if (id === null) return;
      setSelectedComponent(null);
      setMateSlots(emptySlots());
      void run((d) => d.removeOccurrence(id));
    },
    fit: () => setFrameKey((k) => k + 1),
  });

  // ---------------------------------------------------------------- panels

  const switchPanel = (p: PanelId) => {
    setPanel(p);
    if (p === 'bom') {
      docRef.current?.bom(bomMode).then(setBom, (e: unknown) => !isCancelled(e) && fail(e));
    }
    if (p === 'configurations') {
      docRef.current?.configurationTable().then(setConfigTable, (e: unknown) => !isCancelled(e) && fail(e));
    }
    // The explode animation of the view belongs to its panel: it must not run under the motion playback.
    if (p !== 'explode') {
      playToken.current += 1;
      setPlaying(null);
    }
    if (p !== 'motion' && (motion.playing || motion.run !== null)) {
      void motion.stop();
      motion.setHidden(new Set());
    }
    if (explode.view !== null && p !== 'explode' && p !== 'motion') {
      const ex = { view: null, progress: 0 };
      setExplode(ex);
      refresh({ explode: ex, panel: p }).catch((e: unknown) => !isCancelled(e) && fail(e));
    }
  };

  const onExplode = (view: number | null, progress: number) => {
    const v = view === null ? undefined : state?.explodedViews[view];
    const ex = { view, progress: view === null ? 0 : clampProgress(progress, v?.fullProgress ?? v?.steps.length ?? 0) };
    playToken.current += 1;
    setPlaying(null);
    setExplode(ex);
    refresh({ explode: ex }).catch((e: unknown) => !isCancelled(e) && fail(e));
  };

  /** Animation of the view: explode (0 to full) or assemble (full to 0) frame by frame, stoppable. */
  const onPlay = (mode: 'explode' | 'assemble' | null) => {
    playToken.current += 1;
    if (mode === null || explode.view === null) {
      setPlaying(null);
      return;
    }
    const token = playToken.current;
    const view = explode.view;
    setPlaying(mode);
    void (async () => {
      try {
        const doc = docRef.current;
        if (!doc) return;
        const anim = await doc.explodeAnimation({ view, fps: 10, assemble: mode === 'assemble' });
        const delay = anim.frames.length > 1 ? (anim.duration * 1000) / (anim.frames.length - 1) : 0;
        for (const progress of anim.frames) {
          if (playToken.current !== token) return;
          const started = performance.now();
          const ex = { view, progress };
          setExplode(ex);
          await refresh({ explode: ex });
          const rest = delay - (performance.now() - started);
          if (rest > 0) await new Promise((r) => setTimeout(r, rest));
        }
      } catch (e) {
        if (!isCancelled(e)) fail(e);
      } finally {
        if (playToken.current === token) setPlaying(null);
      }
    })();
  };

  const displayMap = useMemo(() => {
    const out: Record<string, PartDisplay> = {};
    for (const r of resolvedDisplay) {
      const c = r.color;
      out[pathKey(r.path)] = {
        visible: r.visible,
        color: c ? (Math.round(c[0] * 255) << 16) | (Math.round(c[1] * 255) << 8) | Math.round(c[2] * 255) : null,
        opacity: r.opacity,
        style: r.style,
      };
    }
    for (const e of excluded ?? []) {
      const k = pathKey(e.path);
      out[k] = { ...(out[k] ?? { color: null, opacity: 1, style: 'shaded' as const }), visible: false };
    }
    return out;
  }, [resolvedDisplay, excluded]);

  const highlights = useMemo(() => {
    const h: Record<string, PartHighlight> = {};
    // Differences from the base assembly (the lowest priority: every check and the selection override them).
    const marks = comparisonMarks(comparison, parts);
    for (const [k, mark] of Object.entries(marks)) h[k] = mark;
    if (comparison && selectedChange !== null) {
      const c = comparison.changes[selectedChange];
      if (c && c.kind !== 'removed') for (const p of parts) if (c.pathB.every((id, k) => p.path[k] === id)) h[pathKey(p.path)] = 'selected';
    }
    if (panel === 'visualization' && vizSelection) {
      for (const p of parts) if (vizSelection.every((id, k) => p.path[k] === id)) h[pathKey(p.path)] = 'selected';
    }
    if (selectedComponent !== null) {
      for (const p of parts) if (p.path[0] === selectedComponent) h[pathKey(p.path)] = 'selected';
    }
    for (const id of selComponents) {
      for (const p of parts) if (p.path[0] === id) h[pathKey(p.path)] = 'selected';
    }
    if (panel === 'mass' && massSelection) {
      for (const p of parts) if (massSelection.every((id, k) => p.path[k] === id)) h[pathKey(p.path)] = 'selected';
    }
    if (interference) {
      interference.pairs.forEach((pair, i) => {
        if (selectedPair !== null && selectedPair !== i) return;
        const contact = pair.kind === 'touching' || pair.kind === 'coincidentFaces';
        if (contact && !showTouching && selectedPair === null) return;
        if (pair.kind === 'fastenerThread' && !showThreads && selectedPair === null) return;
        const mark: PartHighlight = pair.kind === 'interference' ? 'interference' : pair.kind === 'fastenerThread' ? 'thread' : 'touching';
        for (const idx of [pair.a, pair.b]) {
          const k = pathKey(interference.parts[idx].path);
          if (h[k] !== 'interference') h[k] = mark;
        }
      });
    }
    if (clearance && panel === 'clearance') {
      clearance.pairs.forEach((pair, i) => {
        if (selectedClearance !== null && selectedClearance !== i) return;
        if (pair.kind === 'contact' && !showContacts && selectedClearance === null) return;
        for (const idx of [pair.a, pair.b])
          for (const path of clearance.bodies[idx].paths) h[pathKey(path)] = pair.kind === 'violation' ? 'clearance' : 'touching';
      });
    }
    if (coaxiality && panel === 'coaxiality') {
      coaxiality.pairs.forEach((pair, i) => {
        if (selectedCoaxial !== null && selectedCoaxial !== i) return;
        if (pair.ok && onlyDeviations && selectedCoaxial === null) return;
        for (const idx of [pair.a, pair.b]) h[pathKey(coaxiality.holes[idx].path)] = pair.ok ? 'thread' : 'interference';
      });
    }
    // Colliding parts of the drag (the strongest mark: the user must see it while dragging).
    if (dragCollision) Object.assign(h, collisionMarks(dragCollision.contacts, pathKey));
    return h;
  }, [selectedComponent, selComponents, parts, interference, selectedPair, showTouching, showThreads, panel, massSelection, clearance, selectedClearance, showContacts, coaxiality, selectedCoaxial, onlyDeviations, comparison, selectedChange, vizSelection, dragCollision]);

  const partColors = useMemo(() => visualizationColors(vizReport), [vizReport]);

  // ---------------------------------------------------------------- reference meshes

  const referenceMeshes = useMemo<ReferenceMeshDisplay[]>(
    () =>
      refMeshList.flatMap((m) => {
        const g = refGeoms.get(m.id);
        return m.visible && g ? [{ key: m.id, positions: g.positions, indices: g.indices, opacity: m.opacity }] : [];
      }),
    // refGeoms changes with every refresh that touches the meshes.
    // eslint-disable-next-line react-hooks/exhaustive-deps
    [refGeoms, state],
  );

  const insertMesh = async (file: File) => {
    const data = new Uint8Array(await file.arrayBuffer());
    const ok = await run((d) => d.insertMesh({ fileName: file.name, data }));
    if (ok && parts.length === 0) setFrameKey((k) => k + 1);
  };

  const editMesh = (key: string | number, edits: ReferenceMeshEdits) => {
    const m = refMeshList.find((x) => x.id === key);
    if (!m) return;
    const changes: Parameters<AssemblyDoc['setMesh']>[1] = {};
    if (edits.name !== undefined) changes.name = edits.name;
    if (edits.unit !== undefined) changes.unit = edits.unit;
    if (edits.visible !== undefined) changes.visible = edits.visible;
    if (edits.opacity !== undefined) changes.opacity = edits.opacity;
    if (edits.translation || edits.rotation) {
      changes.placement = {
        position: edits.translation ?? m.placement.position,
        rotation: edits.rotation ? eulerToQuaternion(edits.rotation) : m.placement.rotation,
      };
    }
    void run((d) => d.setMesh(m.id, changes));
  };

  const onPickMesh = (pick: MeshPick) => {
    const m = refMeshList.find((x) => x.id === pick.key);
    toolsRef.current.onPickMesh(pick.key, pick.triangle, pick.point, m?.properties ? meshSnap(m.properties.size) : 0);
  };

  const selectedRefs = useMemo(
    () =>
      tools.capturing
        ? tools.picks.flatMap((p) => (p.kind === 'mesh' ? [] : [{ path: p.path ?? [], kind: p.kind, index: p.index }]))
        : [
            mateSlots[0]?.ref,
            mateSlots[1]?.ref,
            panel === 'fasteners' || panel === 'pattern' ? hole?.ref : undefined,
            ...selFaces.map((r) => ({ path: r.path, kind: 'face' as const, index: r.index })),
            ...selEdges.map((r) => ({ path: r.path, kind: 'edge' as const, index: r.index })),
          ].filter((r): r is NonNullable<typeof r> => !!r),
    [mateSlots, hole, panel, tools.capturing, tools.picks, selFaces, selEdges],
  );

  const selectedOccurrence = state && selectedComponent !== null ? findOccurrence(state.occurrences, selectedComponent) : null;

  // Publications of the selected component, read again after every document change.
  const publicationKey = panel === 'skeleton' && selectedOccurrence?.kind === 'part' ? selectedOccurrence.id : null;
  useEffect(() => {
    const doc = docRef.current;
    if (publicationKey === null || !doc) {
      setPublished(null);
      return undefined;
    }
    let current = true;
    void doc.publications(publicationKey).then(
      (p) => current && setPublished(p),
      () => current && setPublished(null),
    );
    return () => {
      current = false;
    };
  }, [publicationKey, state]);
  const selectedDefinition =
    state && selectedOccurrence ? state.definitions.find((d) => d.id === selectedOccurrence.definition) ?? null : null;

  // ---------------------------------------------------------------- test hook

  const pageState = useRef<AssemblyPageState | null>(null);
  pageState.current = {
    status,
    error,
    state,
    panel,
    pickMode,
    mateSlots,
    hole,
    selectedComponent,
    tools: tools.state,
    shownMeasureId,
    elements: {
      faceTypes: selFilter.faceTypes,
      edgeTypes: selFilter.edgeTypes,
      boxSelect,
      faces: selFaces,
      edges: selEdges,
      components: selComponents,
      total: selTotal,
    },
    bom,
    interference,
    clearance,
    coaxiality,
    explode,
    configTable,
    sensors: sensorReport,
    visualization: vizReport,
    comparison,
    sensorAlerts,
    dragSolve,
    dragCollision,
    dragGrabbed,
    beeps,
    parts,
  };
  useEffect(() => {
    window.bendcoreAssembly = {
      getState: () => pageState.current!,
      worldToClient: (x, y, z) => viewportRef.current?.worldToClient(x, y, z) ?? null,
      faceClientPoint: (path, face) => viewportRef.current?.faceClientPoint(path, face) ?? null,
      idle: () => waitIdle(() => [kernelRef.current]),
      motionFrames: {
        plan: (fps, source) => motionRef.current!.framePlan(fps, source),
        frame: (time, source) => motionRef.current!.frameImage(time, source),
      },
      pickFace: async (path, index) => {
        await onPickRef.current?.({ path, kind: 'face', index, point: [0, 0, 0] } as AssemblyPick);
      },
      moveComponent: async (id, position) => {
        await run((d) => d.setOccurrence(id, { placement: { position } }));
      },
      layoutSketch: async () => (await docRef.current?.layoutSketch()) ?? null,
      fixComponent: async (id) => {
        await run((d) => d.setComponent([id], { fixed: true }));
      },
      addMate: async (spec) => {
        await run((d) => d.addMate(spec));
      },
      setViewCamera: (camera) => viewportRef.current?.setCamera(camera),
      setConfiguration: async (id, configuration) => {
        await run((d) => d.setOccurrence(id, { configuration }));
      },
      openProfile: async () => ({ page: openProfile.report(), worker: (await kernelRef.current?.root.callTimings()) ?? [] }),
      setAnimation: async (animation) => {
        await run((d) => d.setAnimation(animation));
      },
      faces: async (path) => {
        const doc = docRef.current;
        if (!doc) return [];
        const st = await doc.state();
        let list = st.occurrences;
        let occ: OccurrenceInfo | undefined;
        for (const id of path) {
          occ = list.find((o) => o.id === id);
          list = occ?.children ?? [];
        }
        const def = occ ? st.definitions.find((d) => d.id === occ!.definition) : undefined;
        const out: ElementInfo[] = [];
        for (let i = 0; i < (def?.faces ?? 0); ++i) out.push(await doc.element({ path, kind: 'face', index: i }));
        return out;
      },
    };
    return () => {
      delete window.bendcoreAssembly;
    };
  }, []);

  const solve = dragSolve ?? state?.solve ?? null;
  const collision = collisionStatus(dragCollision);
  useEffect(() => () => beeperRef.current?.dispose(), []);
  const history = state?.history;

  const ribbon = assemblyRibbon(
    t,
    {
      ready: status === 'ready',
      hasParts: parts.length > 0,
      canUndo: Boolean(history?.canUndo),
      canRedo: Boolean(history?.canRedo),
      undoLabel: history?.undoLabel ?? null,
      redoLabel: history?.redoLabel ?? null,
      panel,
      canOpenComponentPart: selectedComponent !== null,
      allowedMates: mateSlots[0] && mateSlots[1] ? allowedMateTypes(mateSlots[0], mateSlots[1]) : null,
      measuring: tools.measurePanel.active,
      section: tools.sectionPanel && !tools.sectionPanel.disabled ? tools.sectionPanel.state.enabled : null,
      collision: state?.collision ?? DEFAULT_COLLISION,
    },
    {
      newDocument: () => void onNew(),
      open: (e) => void onOpen(e),
      openInputRef,
      save: () => void onSave(),
      importModel: (e) => void onImportStep(e),
      exportModel: () => setExporting(true),
      insertParts: (e) => void onInsertParts(e),
      insertSubassembly: (e) => void onInsertSubassembly(e),
      openComponentPart: onOpenPart ? openComponentPart : undefined,
      library:
        partLibrary && partLibrary.length > 0
          ? () => (
              <span className="as-library" title={t('ribbon.tip.library')}>
                <select value={libraryChoice} onChange={(e) => setLibraryChoice(e.target.value)} data-testid="library-part">
                  <option value="">{t('assembly.libraryPart')}</option>
                  {partLibrary.map((p, i) => (
                    <option key={`${p.name}:${i}`} value={String(i)}>
                      {p.name}
                    </option>
                  ))}
                </select>
                <button
                  type="button"
                  disabled={status !== 'ready' || libraryChoice === ''}
                  data-testid="library-insert"
                  onClick={() => {
                    const p = partLibrary[Number(libraryChoice)];
                    if (p) void insertPart(p.name, p.text).then(() => setFrameKey((k) => k + 1));
                  }}
                >
                  {t('assembly.insert')}
                </button>
              </span>
            )
          : undefined,
      pickModes: () => (
        <span className="as-modes" role="radiogroup" title={t('ribbon.tip.pickMode')}>
          {(['face', 'edge', 'component', 'drag'] as const).map((m) => (
            <label key={m}>
              <input type="radio" name="pick-mode" checked={pickMode === m} onChange={() => setPickMode(m)} data-testid={`mode-${m}`} />
              <Icon name={PICK_MODE_ICONS[m]} size={16} />
              {t(`assembly.mode.${m}`)}
            </label>
          ))}
        </span>
      ),
      undo: () => void run(async (d) => {
        if ((await d.state()).context) await d.contextClose(false);
        await d.undo();
      }),
      redo: () => void run(async (d) => {
        if ((await d.state()).context) await d.contextClose(false);
        await d.redo();
      }),
      solve: () => void run((d) => d.solve()),
      showPanel: switchPanel,
      mateType: (m) => {
        switchPanel('mate');
        setMateRequest({ type: m, serial: Date.now() });
      },
      setCollision: (changes) => void run((d) => d.setCollision(changes)),
      toggleMeasure: () => tools.measurePanel.onActive(!tools.measurePanel.active),
      toggleSection: () => {
        const sp = tools.sectionPanel;
        if (sp) sp.onChange({ ...sp.state, enabled: !sp.state.enabled });
      },
    },
    { importAccept: IMPORT_ACCEPT, partAccept: `.json,${IMPORT_ACCEPT}` },
  );

  return (
    <div className="kv-root pm-root as-root" data-testid="assembly-page">
      <Ribbon
        title={t('assembly.title')}
        testId="assembly-ribbon"
        className={sketchSession ? 'pm-ribbon-hidden' : undefined}
        quick={ribbon.quick}
        tabs={ribbon.tabs}
        status={
          <>
            <BusyIndicator client={kernel} onCancel={() => void recover({ kind: 'cancel' })} />
            <span className="kv-status" data-testid="status">
              {status === 'loading' && t('assembly.loading')}
              {status === 'failed' && t('assembly.failed')}
              {status === 'ready' && collision.kind !== 'free' && (
                <>
                  <span className="as-bad" data-testid="collision-status" data-kind={collision.kind}>
                    {collision.kind === 'pushing'
                      ? t('assembly.collision.pushing', { count: collision.pushed.length })
                      : t(collision.kind === 'stopped' ? 'assembly.collision.stopped' : 'assembly.collision.colliding', { pairs: collision.pairs.join(', ') })}
                  </span>
                  {' · '}
                </>
              )}
              {status === 'ready' && solve && (
                <>
                  <span data-testid="total-dof">{dofText(solve.totalDof, t, lang)}</span>
                  {' · '}
                  <span className={solve.success ? 'as-ok' : 'as-bad'} data-testid="solve-status">
                    {solve.success ? t('assembly.solved') : t('assembly.conflicts')}
                  </span>
                </>
              )}
            </span>
          </>
        }
      />
      {assistNote && (
        <div className="as-note" role="status" data-testid="assist-note" onClick={() => setAssistNote(null)}>
          {assistNote}
        </div>
      )}
      {error && (
        <div className="kv-error" role="alert" data-testid="error">
          <KernelMessageText code={error.code} message={error.message} />
        </div>
      )}
      {state && state.context && (
        <div className="app-notice" role="status" data-testid="context-bar" data-occurrence={state.context.occurrence}>
          <span data-testid="context-name-bar">
            {t('assembly.context.editing', { name: state.context.name })}
          </span>
          <button type="button" data-testid="context-bar-finish" onClick={() => onCloseContext(true)}>
            {t('assembly.context.finish')}
          </button>
        </div>
      )}
      {state && state.edit.depth > 0 && (
        <div className="app-notice" role="status" data-testid="edit-bar" data-depth={state.edit.depth}>
          <span data-testid="edit-path">
            {t('assembly.edit.editing')}: {[state.edit.root, ...state.edit.levels.map((l) => l.name)].join(' › ')}
          </span>
          <button type="button" data-testid="finish-edit" onClick={() => onFinishEdit(true)}>
            {t('assembly.edit.finish')}
          </button>
          <button type="button" data-testid="discard-edit" onClick={() => onFinishEdit(false)}>
            {t('assembly.edit.discard')}
          </button>
        </div>
      )}
      {state && state.edit.depth === 0 && state.externalChanges.some((c) => (c.state === 'Changed' || c.state === 'Conflict' || c.state === 'Missing') && !laterSources.includes(c.source)) && (
        <div className="app-notice" role="alert" data-testid="external-changes">
          {state.externalChanges
            .filter((c) => (c.state === 'Changed' || c.state === 'Conflict' || c.state === 'Missing') && !laterSources.includes(c.source))
            .map((c) => (
              <span key={c.definition} data-testid={`external-change-${c.definition}`} data-state={c.state} data-kind={c.kind}>
                {c.kind === 'part'
                  ? t(c.state === 'Conflict' ? 'assembly.large.partConflict' : 'assembly.large.partChanged', { name: c.name, source: c.source })
                  : t(`assembly.edit.change.${c.state}`, { name: c.name, source: c.source })}{' '}
                {c.state !== 'Missing' && (
                  <button
                    type="button"
                    data-testid={`reload-${c.definition}`}
                    onClick={() => (c.kind === 'part' ? onReloadPart(c.definition) : onReloadSource(c.definition))}
                  >
                    {c.kind === 'part' ? t('assembly.large.updateCache') : t('assembly.edit.reload')}
                  </button>
                )}
                <button type="button" data-testid={`later-${c.definition}`} onClick={() => setLaterSources((l) => [...l, c.source])}>
                  {t('assembly.edit.later')}
                </button>
              </span>
            ))}
        </div>
      )}
      {exporting && docRef.current && (
        <ExportDialog
          name={state?.name || t('assembly.defaultName')}
          onExport={(format, options) => docRef.current!.exportFile(format, options)}
          onSaved={(name, size) => setNotice(t('exchange.saved', { name, size }))}
          onClose={() => setExporting(false)}
        />
      )}
      {sensorAlerts.length > 0 && (
        <div className="app-notice" role="alert" data-testid="sensor-warning">
          {t('assembly.sensors.warning', { list: sensorAlerts.join(', ') })}
          <button type="button" onClick={() => setSensorAlerts([])} aria-label={t('notify.dismiss')}>
            ×
          </button>
        </div>
      )}
      {notice && (
        <div className="app-notice" role="status" data-testid="assembly-notice">
          {notice}
          <button type="button" onClick={() => setNotice(null)} aria-label={t('notify.dismiss')}>
            ×
          </button>
        </div>
      )}
      <div className="pm-sketch-ribbon" ref={setSketchRibbonHost} />
      {sketchSession && (
        <div className="kv-main as-sketch-main" data-testid="assembly-sketch" data-purpose={sketchSession.purpose}>
          <Suspense fallback={<p data-testid="sketch-host-loading">{t('assembly.skeleton.sketchLoading')}</p>}>
            <SketchHost
              initial={sketchSession.initial}
              ribbonHost={sketchRibbonHost}
              layoutMode={sketchSession.purpose === 'layout'}
              hint={sketchSession.hint}
              onDone={sketchSession.done}
              onCancel={() => setSketchSession(null)}
              onFailed={(message) => setError({ code: 'SketchHost', message })}
            />
          </Suspense>
        </div>
      )}
      <div className="kv-main" style={sketchSession ? { display: 'none' } : undefined}>
        <aside className="pm-left">
          {state && (
            <AssemblyTree
              state={state}
              onOpenFeatures={setPanel}
              selectedComponent={selectedComponent}
              onSelectComponent={(id) => {
                setSelComponents([]);
                setSelectedComponent(id);
              }}
              selectedMany={selComponents}
              onToggleComponent={(id) => {
                const base = selComponents.length > 0 ? selComponents : selectedComponent !== null ? [selectedComponent] : [];
                setSelComponents(base.includes(id) ? base.filter((x) => x !== id) : [...base, id]);
              }}
              selectedNested={selectedNested}
              onSelectNested={setSelectedNested}
              onEditSubassembly={onEditSubassembly}
              onEditInContext={onEditInContext}
              activeContext={state.context?.occurrence ?? null}
              onMoveToLevel={onMoveToLevel}
              onSetFlexible={(id, flexible) => void run((d) => d.setOccurrence(id, { flexible }))}
              onSetFixed={(id, fixed) => void run((d) => d.setOccurrence(id, { fixed }))}
              onSetSuppressed={(id, suppressed) => void run((d) => d.setOccurrence(id, { suppressed }))}
              onRemoveComponent={(id) => {
                if (selectedComponent === id) setSelectedComponent(null);
                setMateSlots(emptySlots());
                void run((d) => d.removeOccurrence(id));
              }}
              onSelectMate={async (m: MateInfo) => {
                const el = (r: MateInfo['a']) =>
                  r.index !== undefined && r.kind && r.kind !== 'vertex'
                    ? pickedElement({ path: r.path, kind: r.kind, index: r.index, point: [0, 0, 0] })
                    : Promise.resolve(null);
                setPanel('mate');
                setEditingMate(m);
                const slots = await Promise.all([el(m.a), el(m.b), ...(m.extra ?? []).map(el)]);
                setMateSlots([...slots, ...emptySlots()].slice(0, emptySlots().length));
              }}
              onSuppressMate={(id, s) => void run((d) => d.setMateSuppressed(id, s))}
              onRemoveMate={(id) => void run((d) => d.removeMate(id))}
              onAddFolder={(name) => void run(async (d) => { await d.addMateFolder({ name }); })}
              onRenameFolder={(id, name) => void run((d) => d.renameMateFolder(id, name))}
              onRemoveFolder={(id) => void run((d) => d.removeMateFolder(id))}
              onSuppressFolder={(id, sup) => void run((d) => d.setMateFolderSuppressed(id, sup))}
              onMoveMate={(mate, folder) => void run((d) => d.moveMateToFolder(mate, folder))}
              onRemovePattern={(id) => void run((d) => d.removePattern(id))}
              onSkipPattern={(id, keys) => void run((d) => d.setPatternSkip(id, keys))}
              onExplodePattern={(id) => void run((d) => d.explodePattern(id))}
              sensors={sensorReport}
              onSelectSensors={() => setPanel('sensors')}
            />
          )}
          {!tools.capturing && (
            <SelectionPanel
              filter={selFilter}
              onFilter={setSelFilter}
              boxSelect={boxSelect}
              onBoxSelect={setBoxSelect}
              modes={[]}
              activeMode={pickMode === 'component' ? 'body' : pickMode === 'edge' ? 'edge' : 'face'}
              bodyLabel="component"
              count={pickMode === 'component' ? selComponents.length : pickMode === 'edge' ? selEdges.length : selFaces.length}
              total={selTotal === null ? null : { kind: pickMode === 'edge' ? 'length' : 'area', value: selTotal }}
              onClear={clearSelection}
            />
          )}
          <MeasurePanel {...tools.measurePanel} meshHint={refMeshList.some((m) => m.visible)} />
          {tools.sectionPanel && <SectionPanel {...tools.sectionPanel} />}
          <SavedSectionsPanel
            rows={savedSections}
            canSaveLive={tools.savableSection !== null}
            onSaveLive={saveLiveSection}
            onVisible={setSectionVisible}
            onRename={(id, name) => editSection(id, { name })}
            onOffset={(id, offset) => editSection(id, { offset })}
            onFlip={(id, flip) => editSection(id, { flip })}
            onRemove={(id) => void run((d) => d.removeSection(id))}
          />
          <SavedMeasurementsPanel
            rows={savedMeasures}
            canSave={tools.savableMeasure !== null}
            blockedReason={tools.capturing && tools.picks.some((p) => p.kind === 'mesh') ? t('saved.measures.mesh') : null}
            onSave={saveMeasure}
            shownId={shownMeasureId}
            onShow={setShownMeasureId}
            onRename={(id, label) => void run((d) => d.setMeasurementLabel(id, label))}
            onRemove={(id) => void run((d) => d.removeMeasurement(id))}
          />
          <ReferenceMeshPanel
            items={refMeshList.map((m) => ({
              key: m.id,
              name: m.name,
              fileName: m.fileName,
              unit: m.unit,
              translation: m.placement.position,
              rotation: quaternionToEuler(m.placement.rotation),
              visible: m.visible,
              opacity: m.opacity,
              report: m.report,
              properties: m.properties,
            }))}
            disabled={status !== 'ready'}
            onInsert={(file) => void insertMesh(file)}
            onEdit={editMesh}
            onRemove={(key) => void run((d) => d.removeMesh(Number(key)))}
          />
        </aside>
        <AssemblyViewport
          referenceMeshes={referenceMeshes}
          onPickMesh={tools.capturing && tools.meshPickable ? onPickMesh : null}
          meshes={meshes}
          parts={motion.visible(parts)}
          pickMode={tools.capturing ? tools.pickMode : pickMode}
          selected={selectedRefs}
          measure={tools.viewport.measure}
          highlights={highlights}
          partColors={partColors}
          activeOccurrence={state?.context?.occurrence ?? null}
          onPick={(pick) => void onPick(pick)}
          filter={selFilter}
          onPickComponent={onPickComponent}
          boxSelect={!tools.capturing && boxSelect && pickMode !== 'drag'}
          onBoxSelect={onBoxSelect}
          clip={tools.viewport.clip}
          sectionLines={tools.viewport.sectionLines}
          display={displayMap}
          explodeLines={explodeLines}
          onDragStart={onDragStart}
          onDragMove={onDragMove}
          onDragEnd={onDragEnd}
          onReady={(h) => {
            viewportRef.current = h;
          }}
          frameKey={frameKey}
        />
        <aside className={`kv-panel pm-right as-right ${panel === 'bom' || panel === 'configurations' || panel === 'mass' ? 'as-right-wide' : ''}`}>
          {panel === 'mate' && (
            <MatePanel
              slots={mateSlots}
              requestedType={mateRequest}
              editing={(editingMate && state?.mates.find((x) => x.id === editingMate.id)) || null}
              suggestion={suggestion}
              suggestionError={suggestionError}
              previewing={previewing}
              onPreview={() => void previewSuggestion()}
              onApplySuggestion={() => void applySuggestion()}
              onCancelPreview={cancelPreview}
              onUpdateRefs={(id, spec) => void run((d) => d.editMate(id, spec)).then((ok) => ok && (setEditingMate(null), setMateSlots(emptySlots())))}
              onNeed={setMateNeed}
              onClearSlot={(i) => setMateSlots((s) => s.map((x, k) => (k === i ? null : x)))}
              onAdd={(spec: MateSpec) => {
                void run((d) => d.addMate(spec)).then((ok) => ok && setMateSlots(emptySlots()));
              }}
            />
          )}
          {panel === 'fasteners' && kernel && (
            <FastenerPanel
              kernel={kernel.root}
              hole={hole}
              onClearHole={() => setHole(null)}
              onInsert={(spec) => {
                if (!hole?.entity?.direction || hole.entity.radius === undefined) return;
                const view = viewportRef.current?.viewDirection() ?? [0, 0, -1];
                const insertion = insertionDirection(hole.entity.direction as V3, view);
                void run((d) =>
                    d.insertFasteners({
                      part: hole.ref.path,
                      insertion,
                      radius: hole.entity!.radius!,
                      tolerance: 1e-6,
                      holes: spec.allHoles ? undefined : [hole.ref.index!],
                      screw: spec.screw,
                      headWashers: spec.headWashers,
                      nutWashers: spec.nutWashers,
                      nut: spec.nut,
                    }),
                  ).then((ok) => ok && setHole(null));
              }}
            />
          )}
          {panel === 'standard' && kernel && (
            <>
              <StandardPartPanel
                kernel={kernel.root}
                onInsert={(spec) => void run((d) => d.insertStandardPart({ ...spec, beside: true }))}
                outdated={outdatedParts}
                onUpdate={() => void updateStandard()}
                onTablesChanged={() => setTablesRevision((n) => n + 1)}
              />
              <LibraryPanel
                items={userLibrary}
                openParts={partLibrary ?? []}
                onAdd={addLibraryPart}
                onRemove={(source) => setUserLibrary(removeFromLibrary(browserStorage(), userLibraryRef.current, source))}
                onInsert={insertLibraryPart}
                onImport={importLibraryFile}
                onExport={() => download('library.bclib.json', exportLibrary(userLibraryRef.current), 'application/json')}
              />
            </>
          )}
          {panel === 'frames' && state && (
            <FramesPanel
              frames={state.occurrences.filter((o) => state.definitions.some((d) => d.id === o.definition && d.frame))}
              onInsert={(data, components) => void run((d) => d.insertFrame({ data, components })).then((ok) => ok && setFrameKey((k) => k + 1))}
              onUpdate={(occurrence, data) => void run((d) => d.updateFrame({ occurrence, data })).then((ok) => ok && setFrameKey((k) => k + 1))}
            />
          )}
          {panel === 'routing' && kernel && state && (
            <RoutingPanel
              kernel={kernel.root}
              records={state.pipeRoutes}
              components={state.occurrences.map((o) => ({ id: o.id, name: o.name }))}
              pick={routePick}
              revision={state}
              onReport={async (route) => {
                const doc = docRef.current;
                if (!doc) throw new Error('no document');
                return doc.pipeReport(route);
              }}
              onCreate={(params) => void run((d) => d.createPipeRoute({ params })).then((ok) => ok && setFrameKey((k) => k + 1))}
              onUpdate={(route, params) => void run((d) => d.updatePipeRoute({ route, params })).then((ok) => ok && setFrameKey((k) => k + 1))}
              onDownload={download}
            />
          )}
          {panel === 'harness' && kernel && state && (
            <HarnessPanel
              kernel={kernel.root}
              connectors={state.connectors}
              records={state.harnesses}
              pick={routePick}
              revision={state}
              onReport={async (harness) => {
                const doc = docRef.current;
                if (!doc) throw new Error('no document');
                return doc.harnessReport(harness);
              }}
              onInsert={(params) => void run((d) => d.insertConnector({ params })).then((ok) => ok && setFrameKey((k) => k + 1))}
              onCreate={(params) => void run((d) => d.createHarness({ params })).then((ok) => ok && setFrameKey((k) => k + 1))}
              onUpdate={(harness, params) => void run((d) => d.updateHarness({ harness, params })).then((ok) => ok && setFrameKey((k) => k + 1))}
              onDownload={download}
            />
          )}
          {panel === 'generators' && kernel && state && (
            <GeneratorsPanel
              kernel={kernel.root}
              records={state.generators}
              onCreate={(kind, params) => void run((d) => d.createGenerator({ kind, params })).then((ok) => ok && setFrameKey((k) => k + 1))}
              onUpdate={(generator, params) => {
                const notes: string[] = [];
                void run(async (d) => {
                  const r = await d.updateGenerator({ generator, params });
                  for (const n of r.notes ?? []) notes.push(localizeKernelMessage(t, 'message', n).text ?? n);
                }).then((ok) => {
                  if (!ok) return;
                  setFrameKey((k) => k + 1);
                  if (notes.length) setNotice(notes.join('; '));
                });
              }}
              onDownload={download}
            />
          )}
          {panel === 'interference' && state && (
            <InterferencePanel
              report={interference}
              showTouching={showTouching}
              showThreads={showThreads}
              fastenerFilter={state.analysis.fastenerFilter}
              separateCoincidentFaces={state.analysis.separateCoincidentFaces}
              selectedPair={selectedPair}
              onCheck={async () => {
                try {
                  await queueRef.current;
                  const settings = state.analysis;
                  setInterference(
                    (await docRef.current?.interference({
                      fastenerFilter: settings.fastenerFilter,
                      separateCoincidentFaces: settings.separateCoincidentFaces,
                      volumeTolerance: settings.interferenceVolumeTolerance,
                      sortByVolume: true,
                    })) ?? null,
                  );
                  setSelectedPair(null);
                  setError(null);
                } catch (e) {
                  if (!isCancelled(e)) fail(e);
                }
              }}
              onShowTouching={setShowTouching}
              onShowThreads={setShowThreads}
              onFastenerFilter={(on) => void setAnalysis({ fastenerFilter: on })}
              onSeparateCoincidentFaces={(on) => void setAnalysis({ separateCoincidentFaces: on })}
              onSelectPair={setSelectedPair}
            />
          )}
          {panel === 'clearance' && state && (
            <ClearancePanel
              settings={state.analysis}
              report={clearance}
              bodies={clearanceBodies}
              showContacts={showContacts}
              selectedPair={selectedClearance}
              onBodies={(m) => {
                setClearanceBodies(m);
                setClearance(null);
                setSelectedClearance(null);
              }}
              onShowContacts={setShowContacts}
              onThreshold={(mm) => void setAnalysis({ clearanceThreshold: mm })}
              onCheck={async () => {
                try {
                  await queueRef.current;
                  const groups =
                    clearanceBodies === 'groups'
                      ? state.occurrences.map((o) => ({ name: o.name, members: [[o.id]] }))
                      : undefined;
                  setClearance(
                    (await docRef.current?.clearance({ threshold: state.analysis.clearanceThreshold, groups, includeContacts: true })) ?? null,
                  );
                  setSelectedClearance(null);
                  setError(null);
                } catch (e) {
                  if (!isCancelled(e)) fail(e);
                }
              }}
              onSelectPair={setSelectedClearance}
            />
          )}
          {panel === 'coaxiality' && state && (
            <CoaxialityPanel
              settings={state.analysis}
              report={coaxiality}
              onlyDeviations={onlyDeviations}
              selectedPair={selectedCoaxial}
              onOnlyDeviations={setOnlyDeviations}
              onSettings={(changes) => void setAnalysis(changes)}
              onCheck={async () => {
                try {
                  await queueRef.current;
                  setCoaxiality((await docRef.current?.coaxiality()) ?? null);
                  setSelectedCoaxial(null);
                  setError(null);
                } catch (e) {
                  if (!isCancelled(e)) fail(e);
                }
              }}
              onSelectPair={setSelectedCoaxial}
            />
          )}
          {panel === 'mass' && state && (
            <MassPanel
              load={loadMassReport}
              version={state}
              total={<MassSection load={loadMass} version={state} />}
              selectedPath={massSelection}
              onSelect={setMassSelection}
            />
          )}
          {panel === 'compare' && (
            <ComparePanel
              report={comparison}
              baseName={compareBase}
              positionTolerance={compareTol.position}
              angleTolerance={compareTol.angle}
              selected={selectedChange}
              onLoadBase={(file) => void loadCompareBase(file)}
              onClear={clearCompare}
              onTolerances={(position, angle) => {
                compareTolRef.current = { position, angle };
                setCompareTol({ position, angle });
                void recompare();
              }}
              onSelect={setSelectedChange}
              onDownload={() => comparison && download(`${compareBase ?? 'comparison'}.compare.csv`, comparisonCsv(comparison), 'text/csv')}
            />
          )}
          {panel === 'visualization' && state && (
            <VisualizationPanel
              settings={state.visualization}
              report={vizReport}
              selectedPath={vizSelection}
              onSettings={(changes) => void run((d) => d.setVisualization(changes))}
              onSelect={setVizSelection}
            />
          )}
          {panel === 'chain' && state && (
            <ToleranceChainPanel
              pick={chainPick}
              revision={state}
              onRead={async () => (docRef.current ? (await docRef.current.chains()).chains : [])}
              onBuild={async (a, b, empty, type) => {
                let id: string | null = null;
                const ok = await run(async (d) => {
                  const chain = empty ? { a, b, risk: 3, type, links: [] } : (await d.buildChain({ a, b })).chain;
                  id = (await d.addChain(chain)).id;
                });
                return ok ? id : null;
              }}
              onDistribute={async (spec) => {
                let out: ChainDistribution | null = null;
                const ok = await run(async (d) => {
                  out = await d.chainDistribute(spec);
                });
                return ok ? out : null;
              }}
              onEdit={(id, chain) => void run((d) => d.editChain(id, chain))}
              onRemove={(id) => void run((d) => d.removeChain(id))}
              onLink={async (from, to) => {
                let link: ChainLink | null = null;
                const ok = await run(async (d) => {
                  link = (await d.manualChainLink({ from, to })).link;
                });
                return ok ? link : null;
              }}
              onExport={(id, format) =>
                void run(async (d) => {
                  const { text } = await d.chainReport({ id, format, russian: lang === 'ru' });
                  const type = format === 'csv' ? 'text/csv' : format === 'svg' ? 'image/svg+xml' : 'application/dxf';
                  download(`${id}.${format}`, text, type);
                })
              }
            />
          )}
          {panel === 'sensors' && state && (
            <SensorsPanel
              state={state}
              report={sensorReport}
              selection={sensorSelection}
              onAdd={(spec) => void run((d) => d.addSensor(spec))}
              onEdit={(id, changes) => void run((d) => d.editSensor(id, changes))}
              onRemove={(id) => void run((d) => d.removeSensor(id))}
            />
          )}
          {panel === 'motion' && state && (
            <MotionPanel
              state={state}
              motion={motion}
              selection={sensorSelection}
              videoFormats={videoFormats}
              onAddMotor={(spec) => void run((d) => d.addMotor(spec))}
              onEditMotor={(id, changes) => void run((d) => d.editMotor(id, changes))}
              onRemoveMotor={(id) => void run((d) => d.removeMotor(id))}
              onStudy={(changes) => void run((d) => d.setMotionStudy(changes))}
              onMeasure={async (mate) => {
                try {
                  await queueRef.current;
                  return (await docRef.current?.measureMate(mate))?.value ?? null;
                } catch (e) {
                  if (!isCancelled(e)) fail(e);
                  return null;
                }
              }}
              onDownload={download}
              onVideo={(format) => void exportVideo(format)}
            />
          )}
          {panel === 'bom' && (
            <BomPanel
              bom={bom}
              mode={bomMode}
              onMode={(m) => {
                setBomMode(m);
                docRef.current?.bom(m).then(setBom, (e: unknown) => !isCancelled(e) && fail(e));
              }}
            />
          )}
          {panel === 'explode' && state && (
            <ExplodePanel
              state={state}
              view={explode.view}
              progress={explode.progress}
              selectedComponent={selectedComponent}
              selectedNested={selectedNested}
              playing={playing}
              onSelectView={(v) => onExplode(v, 0)}
              onProgress={(p) => onExplode(explode.view, p)}
              onPlay={onPlay}
              onShowLines={(i, show) => {
                const v = state.explodedViews[i];
                void run((d) => d.setExplodedView(i, { ...v, showLines: show }));
              }}
              onAnimation={(i, animation) => {
                const v = state.explodedViews[i];
                void run((d) => d.setExplodedView(i, { ...v, animation }));
              }}
              onAutoView={(options) => {
                let index = -1;
                let collisions = 0;
                void run(async (d) => {
                  const auto = await d.autoExplodedView({
                    mode: options.mode,
                    gap: options.gap,
                    distance: options.distance,
                    avoidCollisions: options.avoidCollisions,
                    ...(options.mode === 'radial' ? { pivot: options.pivot, axis: options.axis } : {}),
                  });
                  collisions = auto.pathCollisions.length;
                  index = await d.addExplodedView(auto);
                }).then((ok) => {
                  if (!ok) return;
                  onExplode(index, 0);
                  if (collisions > 0) setNotice(t('assembly.explode.collisions', { n: collisions }));
                });
              }}
              onAddView={(view) => {
                let index = -1;
                void run(async (d) => {
                  index = await d.addExplodedView(view);
                }).then((ok) => ok && onExplode(index, 0));
              }}
              onRemoveView={(i) => {
                const ex = { view: null, progress: 0 };
                setExplode(ex);
                void run((d) => d.removeExplodedView(i));
              }}
            />
          )}
          {panel === 'display' && state && (
            <DisplayStatesPanel
              state={state}
              selectedPath={selectedNested ?? (selectedComponent !== null ? [selectedComponent] : null)}
              disabled={state.dragging !== null}
              onAdd={(name) => void run((d) => d.addDisplayState({ name, entries: [] }))}
              onSet={(name, st) => void run((d) => d.setDisplayState(name, st))}
              onRemove={(name) => void run((d) => d.removeDisplayState(name))}
              onActivate={(name) => void run((d) => d.activateDisplayState(name))}
            />
          )}
          {panel === 'large' && state && (
            <LargeAssemblyPanel
              state={state}
              selected={selectedComponent}
              disabled={state.dragging !== null}
              cache={largeCache}
              excluded={excluded}
              onCache={(on) => {
                setLargeCache(on);
                largeCacheRef.current = on;
                void run(() => undefined);
              }}
              onPreview={(rules) => {
                if (rules === null) setExcluded(null);
                else void run(async (d) => setExcluded(await d.evaluateRules(rules)));
              }}
              onResolveAll={() => void run((d) => d.loadGeometry())}
              onSaveRepresentation={(name, rules) => void run((d) => d.setRepresentation({ name, rules }))}
              onRemoveRepresentation={(id) => void run((d) => d.removeRepresentation(id))}
              onShrinkwrap={(occurrence, rules, minFeature) => void run((d) => d.shrinkwrap(occurrence, { rules, minFeature }))}
              onReloadPart={onReloadPart}
              onUpdateShell={(definition) => void run((d) => d.updateShrinkwrap(definition))}
              onExportSupplier={(rules, minFeature) =>
                void run(async (d) => {
                  const r = await d.exportSupplierStep({ rules, minFeature });
                  download(`${state.name || 'assembly'}.supplier.step`, r.step, 'application/step');
                })
              }
            />
          )}
          {panel === 'project' && state && (
            <ProjectPanel
              state={state}
              disabled={state.dragging !== null}
              set={projectSet}
              onGather={(added) => void onProject(async () => { await gatherSet(added); })}
              onRename={(from, to) => void onProject((k, set) => changeSet(k, set, k.projectRename(set!.files, from, to), from === set!.root ? to : set!.root))}
              onRetarget={(oldTarget, newTarget) => void onProject((k, set) => changeSet(k, set, k.projectRetarget(set!.files, oldTarget, newTarget), set!.root))}
              folder={projectFolder ? { name: projectFolder.handle.name, obsolete: projectSet ? obsoletePaths(projectFolder, projectSet.files) : [] } : null}
              onOpenFolder={() => void onProject(async (k) => {
                const picked = await pickAndReadFolder();
                if (!picked) return;
                const root = folderRoot(await k.projectInspect(picked.files));
                if (!root) throw new Error(t('assembly.project.folderNoAssembly'));
                addedRef.current = picked.files.filter((f) => f.path !== root);
                setProjectFolder(picked.folder);
                setProjectSet({ root, files: picked.files, inspection: await k.projectInspect(picked.files), changed: [] });
                await openProjectSet(k, picked.files, root);
              })}
              onWriteFolder={() => void onProject(async (_k, set) => {
                if (!projectFolder || !set) return;
                const written = await writeChanged(projectFolder, set.files, set.changed);
                setProjectSet({ ...set, changed: set.changed.filter((p) => !written.includes(p)) });
                setNotice(t('assembly.project.folderWritten', { count: written.length }));
              })}
              onRemoveObsolete={() => void onProject(async (_k, set) => {
                if (!projectFolder || !set) return;
                const removed = await removeObsolete(projectFolder, obsoletePaths(projectFolder, set.files));
                setProjectSet({ ...set });
                setNotice(t('assembly.project.folderRemoved', { count: removed.length }));
              })}
              onSaveChanged={() => {
                for (const f of projectSet?.files ?? []) {
                  if (projectSet!.changed.includes(f.path)) downloadData(f.path.replace(/^.*\//, ''), f.data, 'application/json');
                }
              }}
              onOpenSet={() => void onProject(async (k, set) => openProjectSet(k, set!.files, set!.root))}
              onPack={(options) => void onProject(async (k) => {
                const gathered = projectSet && projectSet.changed.length > 0 ? projectSet : await gatherSet(addedRef.current);
                const zip = await k.projectPack(gathered.files, gathered.root, options);
                downloadData(`${options.prefix ?? ''}${gathered.root.replace(/\.bcasm\.json$/, '')}${options.suffix ?? ''}.zip`, zip, 'application/zip');
              })}
              onUnpack={(file) => void onProject(async (k) => {
                const { root, files } = await k.projectUnpack(new Uint8Array(await file.arrayBuffer()));
                addedRef.current = files.filter((f) => f.path !== root);
                setProjectFolder(null);
                setProjectSet({ root, files, inspection: await k.projectInspect(files), changed: [] });
                await openProjectSet(k, files, root);
              })}
              onExportStepSet={(pmi) => void onProject(async () => {
                const stem = rootFileName(state.name).replace(/\.bcasm\.json$/, '');
                const { files, warnings } = await docRef.current!.exportStepSetReport({ stem, pmi });
                for (const f of files) downloadData(f.name, f.data, 'application/step');
                if (warnings.length) setNotice(warnings.join('; '));
              })}
              onImportStepSet={(files) => void onProject(async (k) => {
                const main = stepSetMain(files);
                if (!main) throw new Error(t('assembly.project.noStep'));
                partsRef.current = [];
                await forgetProjectData();
                replaceDocument(await k.importStepSet(files, main), null);
                await run(() => undefined, { explode: { view: null, progress: 0 } });
              })}
              onExportStepState={(displayState, stateLayers) => void onProject(async () => {
                const text = await docRef.current!.exportStep({ schema: 'AP242', displayState, stateLayers });
                downloadData(`${state.name || 'assembly'}.${displayState}.step`, text, 'application/step');
              })}
              onExportGltf={(binary) => void onProject(async () => {
                const bytes = await docRef.current!.exportFile(binary ? 'glb' : 'gltf');
                downloadData(`${state.name || 'assembly'}.${binary ? 'glb' : 'gltf'}`, bytes, binary ? 'model/gltf-binary' : 'model/gltf+json');
              })}
            />
          )}
          {panel === 'pattern' && (
            <PatternPanel seed={selectedOccurrence} hole={hole} onAdd={(spec) => void run((d) => d.addPattern(spec))} />
          )}
          {panel === 'context' && state && (
            <ContextPanel
              state={state}
              occurrence={selectedOccurrence}
              target={ctxTarget}
              onTarget={setCtxTarget}
              picks={ctxPicks}
              edges={selEdges}
              onCreate={onCreatePartInContext}
              onOpen={onEditInContext}
              onClose={onCloseContext}
              onRebuild={() => {
                let rebuilt = 0;
                void run(async (d) => {
                  rebuilt = (await d.rebuildInContext()).rebuilt.length;
                }).then((ok) => ok && setNotice(t('assembly.context.rebuilt', { n: rebuilt })));
              }}
              onSolveAdaptive={() => {
                let found: { converged: boolean; residualNorm: number; warnings: string[] } | null = null;
                void run(async (d) => {
                  found = await d.solveAdaptive();
                }).then((ok) => {
                  if (!ok || !found) return;
                  const r = found as { converged: boolean; residualNorm: number; warnings: string[] };
                  const state = r.converged ? t('assembly.adaptive.solved') : t('assembly.adaptive.notSolved', { r: r.residualNorm.toPrecision(3) });
                  const warnings = r.warnings.map((w) => localizeKernelMessage(t, 'message', w).text ?? w);
                  setNotice([state, ...warnings].join(' '));
                });
              }}
              onAdaptive={(variable, adaptive, bounds) =>
                contextStep(async (d) => {
                  await d.contextAdaptive(variable, adaptive, bounds);
                })
              }
              onVariable={(name, expression) =>
                contextStep(async (d) => {
                  await d.contextVariable(name, expression);
                })
              }
              onBindLength={(extrude, variable) =>
                contextStep(async (d) => {
                  await d.contextEditFeature(extrude, { parameters: { distance: variable } });
                })
              }
              onRefresh={() => contextStep(async (d) => { await d.contextRefresh(true); })}
              onAddLink={onAddContextLink}
              onLink={(reference, op) => contextStep(async (d) => { await d.contextLink(reference, op); })}
              onUpTo={(extrude, reference) =>
                contextStep(async (d) => {
                  await d.contextEditFeature(extrude, { options: { extent: 'upToFace', limitExternal: reference } });
                })
              }
              onDatum={(reference, offset) =>
                contextStep(async (d) => {
                  await d.contextAddFeature({
                    type: 'DatumPlane',
                    options: { method: 'external', external: reference },
                    parameters: { offset: String(offset) },
                  });
                })
              }
              onProject={(sketch, reference) =>
                contextStep(async (d) => {
                  await d.contextProjectEdges(sketch, reference, true);
                })
              }
            />
          )}
          {panel === 'features' && state && (
            <AssemblyFeaturesPanel
              state={state}
              pick={opsPick}
              onAdd={(spec) => void run((d) => d.addAssemblyFeature(spec))}
              onEdit={(id, spec) => void run((d) => d.editAssemblyFeature(id, spec))}
              onSuppress={(id, suppressed) => void run((d) => d.suppressAssemblyFeature(id, suppressed))}
              onRemove={(id) => void run((d) => d.removeAssemblyFeature(id))}
              onOpenSketch={(initial, hint, done) =>
                setSketchSession({
                  purpose: 'cut',
                  initial,
                  hint,
                  done: (data) => {
                    setSketchSession(null);
                    done(data);
                  },
                })
              }
            />
          )}
          {panel === 'series' && state && kernel && (
            <HoleSeriesPanel
              kernel={kernel.root}
              state={state}
              pick={opsPick}
              report={smartReport}
              onAdd={(spec) => void run((d) => d.addHoleSeries(spec))}
              onUpdate={(id, spec) => void run((d) => d.updateHoleSeries(id, spec))}
              onAutoUpdate={(id, autoUpdate) => void run((d) => d.setHoleSeriesAutoUpdate(id, autoUpdate))}
              onRemove={(id) => {
                setSmartReport(null);
                void run((d) => d.removeHoleSeries(id));
              }}
              onFastener={(id, spec) =>
                void run(async (d) => {
                  const r = await d.smartFastener(id, spec);
                  setSmartReport({ designation: r.designation, length: r.length, required: r.required });
                })
              }
            />
          )}
          {panel === 'skeleton' && state && (
            <SkeletonPanel
              state={state}
              occurrence={selectedOccurrence}
              published={published}
              pick={skelPick && skelPick.path[0] === selectedComponent ? skelPick : null}
              sweep={layoutSweep}
              onInsertSkeleton={(file) =>
                void file.text().then((text) =>
                  run((d) => d.addSkeleton({ name: baseName(file.name), document: text })).then((ok) => ok && setFrameKey((k) => k + 1)),
                )
              }
              onPublishFeature={(name, feature) => void run((d) => d.publish({ occurrence: selectedComponent!, name, feature }))}
              onPublishElement={(name, element) =>
                void run((d) => d.publish({ occurrence: selectedComponent!, name, element: { kind: element.kind, index: element.index } }))
              }
              onRename={(publication, name) => void run((d) => d.editPublication(published!.definition, publication, 'rename', name))}
              onRemove={(publication) => void run((d) => d.editPublication(published!.definition, publication, 'remove'))}
              onNewPart={(spec) =>
                void run(async (d) => {
                  if ((await d.state()).context) await d.contextClose(true);
                  await d.partFromSkeleton(spec);
                })
              }
              onCopy={(source, ids, linked) =>
                contextStep(async (d) => {
                  await d.contextCopyGeometry(source, ids, linked);
                })
              }
              onRebuild={() => {
                let rebuilt = 0;
                void run(async (d) => {
                  if ((await d.state()).context) await d.contextClose(true);
                  rebuilt = (await d.rebuildInContext()).rebuilt.length;
                }).then((ok) => ok && setNotice(t('assembly.context.rebuilt', { n: rebuilt })));
              }}
              onLoadLayout={(file) => {
                setLayoutSweep(null);
                void file.text().then((text) => run((d) => d.setLayout(text)));
              }}
              onDrive={(constraint, value) => void run((d) => d.driveLayout(constraint, value))}
              onSweep={(constraint, from, to, steps) => {
                let found: LayoutSweepResult | null = null;
                void run(async (d) => {
                  found = await d.sweepLayout(constraint, from, to, steps);
                }).then((ok) => ok && setLayoutSweep(found));
              }}
              onLayoutParts={(thickness, options) =>
                void run((d) => d.layoutParts(thickness, options?.levels, options?.block)).then((ok) => ok && setFrameKey((k) => k + 1))
              }
              layoutSketch={layoutText ? parseSketch(layoutText) : null}
              onEditLayout={() =>
                setSketchSession({
                  purpose: 'layout',
                  initial: layoutText,
                  hint: t('assembly.layout.sketchHint'),
                  done: (data) => {
                    setSketchSession(null);
                    setLayoutSweep(null);
                    void run((d) => d.setLayout(JSON.stringify(data))).then((ok) => ok && setFrameKey((k) => k + 1));
                  },
                })
              }
              onLayoutDragPreview={(instance, local, target) => docRef.current!.layoutDragPreview(instance, local, target)}
              onLayoutDrag={async (instance, local, target) => {
                const ok = await run((d) => d.layoutDrag(instance, local, target));
                if (ok) setFrameKey((k) => k + 1);
              }}
              layoutMessage={layoutMessage}
              onLayoutMessage={setLayoutMessage}
              onSkeletonSize={(definition, size) => void run((d) => d.skeletonSize(definition, size)).then((ok) => ok && setFrameKey((k) => k + 1))}
              onStrictPublications={(on) => void run((d) => d.strictPublications(on))}
              violations={violations}
              onCheckViolations={() => void run(async (d) => setViolations(await d.publicationViolations()))}
              onRebind={(definition, reference, publication) =>
                void run(async (d) => {
                  const r = await d.rebindLink(definition, reference, publication);
                  setViolations(r.violations);
                })
              }
              onRemoveLayout={() => {
                setLayoutSweep(null);
                void run((d) => d.removeLayout());
              }}
            />
          )}
          {panel === 'mirror' && (
            <MirrorPanel
              occurrence={selectedOccurrence}
              onMirror={(spec) => {
                let report: MirrorReport | null = null;
                void run(async (d) => {
                  report = await d.mirrorComponent(spec);
                }).then((ok) => {
                  if (ok && report) {
                    const r = report as MirrorReport;
                    setNotice(t(r.mode === 'rotated' ? 'assembly.mirror.doneRotated' : 'assembly.mirror.doneNew', { symmetry: r.symmetry }));
                  }
                });
              }}
            />
          )}
          {panel === 'components' && state && (
            <ComponentOpsPanel
              occurrences={state.occurrences}
              selected={opsSelection}
              nested={selectedNested}
              lastPoint={lastPoint}
              pending={pendingCopy}
              alignSlots={[mateSlots[0]?.label ?? null, mateSlots[1]?.label ?? null]}
              onForm={onFormSubassembly}
              onDissolve={onDissolveSubassembly}
              onMoveToLevel={onMoveToLevel}
              onCopy={onCopyComponents}
              onPendingKeep={() => {
                const item = pendingCopy?.items[pendingCopy.index];
                if (item) void completePending({ ...item.spec, definition: item.definition ?? 0 } as unknown as MateSpec);
              }}
              onPendingSkip={advancePending}
              onPendingStop={() => setPendingCopy(null)}
              onMove={onMoveComponents}
              onAlign={onAlignComponent}
            />
          )}
          {panel === 'properties' && (
            <PropertiesPanel
              occurrence={selectedOccurrence}
              definition={selectedDefinition}
              onRename={(name) => selectedOccurrence && void run((d) => d.setOccurrence(selectedOccurrence.id, { name }))}
              onProperties={(p) => selectedDefinition && void run((d) => d.setProperties(selectedDefinition.id, p))}
              onConfiguration={(configuration) =>
                selectedOccurrence && void run((d) => d.setOccurrence(selectedOccurrence.id, { configuration }))
              }
              materials={materials}
            />
          )}
          {panel === 'properties' && state && selectedOccurrence?.kind === 'part' && (
            <MassSection key={selectedComponent} load={loadComponentMass} version={state} title={t('assembly.props.componentMass')} testId="component-mass" />
          )}
          {panel === 'properties' && state && <MassSection load={loadMass} version={state} />}
          {panel === 'configurations' && state && (
            <AssemblyConfigurationPanel
              table={configTable}
              state={state}
              activation={activation}
              disabled={state.dragging !== null}
              onSetTable={(change) => {
                setActivation(null);
                // The edit is applied when its turn in the queue comes, to the table as it is then.
                void run(async (d) => d.setConfigurationTable(change(assemblyTableInput(await d.configurationTable()))));
              }}
              onActivate={(designation) =>
                void run(async (d) => {
                  setActivation(await d.activateConfiguration(designation));
                })
              }
              onUndo={() => {
                setActivation(null);
                void run((d) => d.undo());
              }}
              onImportCsv={(text) => {
                setActivation(null);
                void run(async (d) => {
                  await d.setConfigurationTable(assemblyTableInput(await d.configurationsFromCsv(text)));
                });
              }}
              onExportCsv={(decimal) =>
                void run(async (d) => {
                  const csv = await d.configurationsToCsv({ decimal });
                  downloadText(`${state.name || 'assembly'}.configurations.csv`, csv, 'text/csv');
                })
              }
              onImportXlsx={(bytes) => {
                setActivation(null);
                void run(async (d) => {
                  await d.setConfigurationTable(assemblyTableInput(await d.configurationsFromXlsx(bytes)));
                });
              }}
              onExportXlsx={() =>
                void run(async (d) => {
                  const bytes = await d.configurationsToXlsx();
                  downloadText(
                    `${state.name || 'assembly'}.configurations.xlsx`,
                    bytes,
                    'application/vnd.openxmlformats-officedocument.spreadsheetml.sheet',
                  );
                })
              }
            />
          )}
        </aside>
      </div>
    </div>
  );
};

export default AssemblyApp;
