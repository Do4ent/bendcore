// Ribbon of the part editor (docs/ui/PART_MODELING_UI.md, "Лента"): quick-access commands of the
// document and the tabs "Эскиз", "Операции", "Массивы", "Вспомогательная геометрия", "Анализ".
// The feature commands come from the kernel catalog (toolbarTypes): a known type goes to its
// place in FEATURE_PLACES, a type the kernel adds later to "Операции / Другие операции" with the
// general feature icon and its caption or kernel name. Tested by src/ui/modeling/__tests__/partRibbon.test.ts.

import type { ChangeEvent, ReactNode, Ref } from 'react';
import { caption, isMessageKey } from '../app/i18n';
import type { MessageKey, Translate } from '../app/i18n';
import type { RibbonCommand, RibbonGroup, RibbonItem, RibbonTab } from '../app/ribbonModel';
import { FALLBACK_ICON } from '../icons';
import { toolbarTypes } from './labels';
import { ANALYSIS_KINDS } from './analysisForm';
import type { AnalysisKind } from '../../wasm/bendcore_modeling_api.mjs';

export type PartTabId = 'sketch' | 'features' | 'patterns' | 'reference' | 'frame' | 'analysis';

export interface FeaturePlace {
  tab: PartTabId;
  group: string;
  icon: string;
  size: 'large' | 'small';
}

/** Place of each feature type the editor knows on the ribbon. */
export const FEATURE_PLACES: Record<string, FeaturePlace> = {
  Sketch: { tab: 'sketch', group: 'sketch', icon: 'sketch', size: 'large' },
  Sketch3D: { tab: 'sketch', group: 'sketch', icon: 'sketch3d', size: 'large' },
  Extrude: { tab: 'features', group: 'body', icon: 'extrude', size: 'large' },
  Revolve: { tab: 'features', group: 'body', icon: 'revolve', size: 'large' },
  Sweep: { tab: 'features', group: 'body', icon: 'sweep', size: 'small' },
  Loft: { tab: 'features', group: 'body', icon: 'loft', size: 'small' },
  Boundary: { tab: 'features', group: 'body', icon: 'boundary', size: 'small' },
  PlanarSurface: { tab: 'features', group: 'surfaces', icon: 'surface-planar', size: 'large' },
  FillSurface: { tab: 'features', group: 'surfaces', icon: 'surface-fill', size: 'large' },
  OffsetSurface: { tab: 'features', group: 'surfaces', icon: 'surface-offset', size: 'small' },
  ExtendSurface: { tab: 'features', group: 'surfaces', icon: 'surface-extend', size: 'small' },
  KnitSurface: { tab: 'features', group: 'surfaces', icon: 'surface-knit', size: 'small' },
  ThickenSurface: { tab: 'features', group: 'surfaces', icon: 'surface-thicken', size: 'small' },
  TrimSurface: { tab: 'features', group: 'surfaces', icon: 'surface-trim', size: 'small' },
  CutWithSurface: { tab: 'features', group: 'surfaces', icon: 'surface-cut', size: 'small' },
  ReplaceFace: { tab: 'features', group: 'surfaces', icon: 'surface-replace', size: 'small' },
  RuledSurface: { tab: 'features', group: 'surfaces', icon: 'surface-ruled', size: 'small' },
  DeleteFace: { tab: 'features', group: 'surfaces', icon: 'surface-delete-face', size: 'small' },
  MidSurface: { tab: 'features', group: 'surfaces', icon: 'surface-mid', size: 'small' },
  MoldScale: { tab: 'features', group: 'mold', icon: 'mold-shrink', size: 'large' },
  PartingLine: { tab: 'features', group: 'mold', icon: 'mold-line', size: 'large' },
  PartingSurface: { tab: 'features', group: 'mold', icon: 'mold-surface', size: 'large' },
  MoldSplit: { tab: 'features', group: 'mold', icon: 'mold-split', size: 'large' },
  Wrap: { tab: 'features', group: 'textRelief', icon: 'wrap', size: 'large' },
  Emboss: { tab: 'features', group: 'textRelief', icon: 'emboss', size: 'large' },
  Hole: { tab: 'features', group: 'holes', icon: 'hole', size: 'large' },
  ThreadedHole: { tab: 'features', group: 'holes', icon: 'hole-threaded', size: 'large' },
  HoleWizard: { tab: 'features', group: 'holes', icon: 'hole', size: 'large' },
  SteppedHole: { tab: 'features', group: 'holes', icon: 'hole', size: 'small' },
  CosmeticThread: { tab: 'features', group: 'holes', icon: 'hole-threaded', size: 'small' },
  Fillet: { tab: 'features', group: 'edges', icon: 'fillet', size: 'large' },
  Chamfer: { tab: 'features', group: 'edges', icon: 'chamfer', size: 'large' },
  Shell: { tab: 'features', group: 'modify', icon: 'shell', size: 'small' },
  Draft: { tab: 'features', group: 'modify', icon: 'draft', size: 'small' },
  Rib: { tab: 'features', group: 'modify', icon: 'rib', size: 'small' },
  GearTeeth: { tab: 'features', group: 'special', icon: 'gear-rim', size: 'large' },
  SheetBaseFlange: { tab: 'features', group: 'sheetMetal', icon: 'sheet-base', size: 'large' },
  SheetRip: { tab: 'features', group: 'sheetMetal', icon: 'sheet-rip', size: 'small' },
  SheetInsertBends: { tab: 'features', group: 'sheetMetal', icon: 'sheet-insert-bends', size: 'small' },
  SheetWeldCorner: { tab: 'features', group: 'sheetMetal', icon: 'sheet-weld-corner', size: 'small' },
  SheetTab: { tab: 'features', group: 'sheetMetal', icon: 'sheet-tab', size: 'small' },
  SheetConvert: { tab: 'features', group: 'sheetMetal', icon: 'sheet-convert', size: 'large' },
  SheetEdgeFlange: { tab: 'features', group: 'sheetMetal', icon: 'sheet-edge-flange', size: 'large' },
  SheetContourFlange: { tab: 'features', group: 'sheetMetal', icon: 'sheet-contour-flange', size: 'small' },
  SheetHem: { tab: 'features', group: 'sheetMetal', icon: 'sheet-hem', size: 'small' },
  SheetSketchedBend: { tab: 'features', group: 'sheetMetal', icon: 'sheet-bend', size: 'small' },
  SheetJog: { tab: 'features', group: 'sheetMetal', icon: 'sheet-jog', size: 'small' },
  SheetNormalCut: { tab: 'features', group: 'sheetMetal', icon: 'sheet-cut', size: 'small' },
  SheetCornerRelief: { tab: 'features', group: 'sheetMetal', icon: 'sheet-relief', size: 'small' },
  SheetCloseCorner: { tab: 'features', group: 'sheetMetal', icon: 'sheet-corner', size: 'small' },
  SheetForm: { tab: 'features', group: 'sheetMetal', icon: 'sheet-form', size: 'small' },
  SheetUnfold: { tab: 'features', group: 'sheetMetal', icon: 'sheet-unfold', size: 'large' },
  SheetFold: { tab: 'features', group: 'sheetMetal', icon: 'sheet-fold', size: 'large' },
  SheetNoBends: { tab: 'features', group: 'sheetMetal', icon: 'sheet-no-bends', size: 'small' },
  BodyBoolean: { tab: 'features', group: 'bodies', icon: 'boolean', size: 'small' },
  SplitBody: { tab: 'features', group: 'bodies', icon: 'body-split', size: 'small' },
  MoveBody: { tab: 'features', group: 'bodies', icon: 'body-move', size: 'small' },
  ScaleBody: { tab: 'features', group: 'bodies', icon: 'body-scale', size: 'small' },
  MirrorPart: { tab: 'features', group: 'bodies', icon: 'part-mirror', size: 'small' },
  DerivedPart: { tab: 'features', group: 'bodies', icon: 'part-derived', size: 'small' },
  DeleteBody: { tab: 'features', group: 'bodies', icon: 'body-delete', size: 'small' },
  LinearPattern: { tab: 'patterns', group: 'featurePatterns', icon: 'pattern-linear', size: 'large' },
  CircularPattern: { tab: 'patterns', group: 'featurePatterns', icon: 'pattern-circular', size: 'large' },
  Mirror: { tab: 'patterns', group: 'featurePatterns', icon: 'mirror', size: 'large' },
  CurvePattern: { tab: 'patterns', group: 'featurePatterns', icon: 'pattern-linear', size: 'small' },
  SketchPointPattern: { tab: 'patterns', group: 'featurePatterns', icon: 'pattern-linear', size: 'small' },
  TablePattern: { tab: 'patterns', group: 'featurePatterns', icon: 'pattern-linear', size: 'small' },
  FillPattern: { tab: 'patterns', group: 'featurePatterns', icon: 'pattern-linear', size: 'small' },
  VariationalPattern: { tab: 'patterns', group: 'featurePatterns', icon: 'pattern-linear', size: 'small' },
  BodyLinearPattern: { tab: 'patterns', group: 'bodyPatterns', icon: 'pattern-linear-body', size: 'small' },
  BodyCircularPattern: { tab: 'patterns', group: 'bodyPatterns', icon: 'pattern-circular-body', size: 'small' },
  BodyMirror: { tab: 'patterns', group: 'bodyPatterns', icon: 'mirror-body', size: 'small' },
  DatumPlane: { tab: 'reference', group: 'datums', icon: 'plane', size: 'large' },
  DatumAxis: { tab: 'reference', group: 'datums', icon: 'axis', size: 'large' },
  DatumPoint: { tab: 'reference', group: 'datums', icon: 'point', size: 'large' },
  Helix: { tab: 'reference', group: 'curves', icon: 'curve-helix', size: 'large' },
  CurveThroughPoints: { tab: 'reference', group: 'curves', icon: 'curve-points', size: 'small' },
  ProjectedCurve: { tab: 'reference', group: 'curves', icon: 'curve-project', size: 'small' },
  IntersectionCurve: { tab: 'reference', group: 'curves', icon: 'curve-intersection', size: 'small' },
  CompositeCurve: { tab: 'reference', group: 'curves', icon: 'curve-composite', size: 'small' },
  EquationCurve: { tab: 'reference', group: 'curves', icon: 'curve-equation', size: 'small' },
  SplitLine: { tab: 'features', group: 'modify', icon: 'split-line', size: 'small' },
  Spring: { tab: 'features', group: 'special', icon: 'spring', size: 'large' },
  ModeledThread: { tab: 'features', group: 'holes', icon: 'thread-modeled', size: 'large' },
  DatumCsys: { tab: 'reference', group: 'datums', icon: 'csys', size: 'large' },
  DeleteFaceHeal: { tab: 'features', group: 'directEdit', icon: 'direct-delete-face', size: 'large' },
  OffsetFaces: { tab: 'features', group: 'directEdit', icon: 'direct-offset-face', size: 'large' },
  MoveFace: { tab: 'features', group: 'directEdit', icon: 'direct-move-face', size: 'large' },
  FaceDimension: { tab: 'features', group: 'directEdit', icon: 'direct-dimension', size: 'small' },
  ChangeFilletRadius: { tab: 'features', group: 'directEdit', icon: 'direct-fillet', size: 'small' },
  ChangeChamfer: { tab: 'features', group: 'directEdit', icon: 'direct-chamfer', size: 'small' },
  EditHole: { tab: 'features', group: 'directEdit', icon: 'direct-hole', size: 'small' },
  EditBoss: { tab: 'features', group: 'directEdit', icon: 'direct-boss', size: 'small' },
  MeshToBody: { tab: 'features', group: 'mesh', icon: 'mesh-body', size: 'large' },
  MeshFitSurfaces: { tab: 'features', group: 'mesh', icon: 'mesh-fit', size: 'large' },
  MeshBoolean: { tab: 'features', group: 'mesh', icon: 'mesh-boolean', size: 'large' },
  Frame: { tab: 'frame', group: 'frameMembers', icon: 'frame', size: 'large' },
  TrimExtendMember: { tab: 'frame', group: 'frameMembers', icon: 'frame-trim', size: 'large' },
  EndCap: { tab: 'frame', group: 'frameWeld', icon: 'frame-cap', size: 'large' },
  Gusset: { tab: 'frame', group: 'frameWeld', icon: 'frame-gusset', size: 'large' },
  Plate: { tab: 'frame', group: 'frameWeld', icon: 'frame-plate', size: 'large' },
  Weld: { tab: 'frame', group: 'frameWeld', icon: 'frame-weld', size: 'large' },
};

/** Feature types that only the commands of the ribbon add (their data come from a file, not from the form). */
export const FILE_ONLY_TYPES: ReadonlySet<string> = new Set(['ImportBody']);

/** Place of a catalog type the editor does not know (a feature the kernel adds later). */
export const OTHER_PLACE: FeaturePlace = { tab: 'features', group: 'other', icon: FALLBACK_ICON, size: 'small' };

/** Groups of each tab in order. */
export const PART_GROUPS: Record<PartTabId, string[]> = {
  sketch: ['sketch'],
  features: ['body', 'surfaces', 'textRelief', 'holes', 'edges', 'modify', 'special', 'sheetMetal', 'bodies', 'directEdit', 'mold', 'mesh', 'other'],
  patterns: ['featurePatterns', 'bodyPatterns'],
  reference: ['datums', 'curves', 'referenceData'],
  frame: ['frameMembers', 'frameWeld', 'frameCutList'],
  analysis: ['measure', 'geometryAnalysis', 'configurations', 'exchange'],
};

export interface CatalogType {
  type: string;
  /** Allowed values of the type's options (Extrude: mode boss / cut). */
  options?: { name: string; allowed?: readonly string[] }[];
}

export interface PartRibbonState {
  ready: boolean;
  /** A feature panel or the sketch editor is open. */
  busy: boolean;
  catalog: readonly CatalogType[];
  canUndo: boolean;
  canRedo: boolean;
  undoName: string | null;
  redoName: string | null;
  canCreateDrawing: boolean;
  measuring: boolean;
  /** null: the section tool is unavailable (no model). */
  section: boolean | null;
  configurationRows: number;
  /** Analysis shown in the panel (B6); null: the panel is closed. */
  analysis?: AnalysisKind | null;
  /** The cut list panel (C2a) is open. */
  cutList?: boolean;
  /** Part has a frame node (the cut list can be shown). */
  hasFrame?: boolean;
  /** The mesh panel (D2) is open; the part has reference meshes. */
  meshPanel?: boolean;
  hasMeshes?: boolean;
  /** The panel of recognised elements (B5) is open. */
  recognized?: boolean;
  /** The panel of the check before the mould split (D1) is open. */
  moldCheck?: boolean;
  /** The part has bodies / inserted parts with a link (A6). */
  bodies?: number;
  derivedSources?: number;
  /** A body exists that can be written to a file. */
  canExport: boolean;
}

export interface PartRibbonActions {
  newDocument(): void;
  openFile(e: ChangeEvent<HTMLInputElement>): void;
  openInputRef?: Ref<HTMLInputElement>;
  save(): void;
  undo(): void;
  redo(): void;
  createDrawing?: () => void;
  /** Opens the export dialog; the format preselects glTF (glb), OBJ, or STEP with PMI. */
  exportModel(preset?: 'glb' | 'obj-zip' | 'step-pmi'): void;
  drawSketch(): void;
  /** Sketch plane choice (rendered by the editor). */
  plane(): ReactNode;
  addFeature(type: string, options?: Record<string, string>): void;
  toggleMeasure(): void;
  toggleSection(): void;
  /** Opens the panel of a geometry analysis (docs/modeling/ANALYSIS_LEVEL2.md); a second click closes it. */
  toggleAnalysis?: (kind: AnalysisKind) => void;
  insertMesh(e: ChangeEvent<HTMLInputElement>): void;
  checkConfigurations(): void;
  /** Bodies of level 2 (A6): the part's bodies as a separate file with a link, an inserted part, an updated link. */
  saveBodiesAsPart(): void;
  insertPart(e: ChangeEvent<HTMLInputElement>): void;
  updateLinks(e: ChangeEvent<HTMLInputElement>): void;
  /** Direct editing (B5): a STEP / IGES / BRep file becomes the body of the part; the panel of recognised elements. */
  importBody?: (e: ChangeEvent<HTMLInputElement>) => void;
  toggleRecognized?: () => void;
  /** Mesh to B-rep (D2): opens or closes the mesh panel. */
  toggleMeshPanel?: () => void;
  /** Frames (C2a): opens or closes the cut list panel. */
  toggleCutList?: () => void;
  /** Opens the panel of the check before the mould split (docs/modeling/MOLDS.md); a second click closes it. */
  toggleMoldCheck?: () => void;
}

function featureTip(t: Translate, type: string): string {
  const key = `ribbon.tip.feature.${type}`;
  return isMessageKey(key) ? t(key as MessageKey) : t('ribbon.tip.feature', { name: caption(t, 'part.feature.', type) });
}

/** The quick-access commands and the tabs of the part editor. */
export function partRibbon(t: Translate, s: PartRibbonState, a: PartRibbonActions): { quick: RibbonCommand[]; tabs: RibbonTab[] } {
  const docOff = !s.ready || s.busy;
  const quick: RibbonCommand[] = [
    { id: 'new', testId: 'doc-new', icon: 'new', label: t('part.new'), tip: t('ribbon.tip.new'), disabled: docOff, onClick: a.newDocument },
    {
      id: 'open',
      kind: 'file',
      testId: 'doc-open',
      icon: 'open',
      label: t('part.open'),
      tip: t('ribbon.tip.open'),
      hotkey: 'Ctrl+O',
      accept: '.json,application/json',
      disabled: docOff,
      inputRef: a.openInputRef,
      onFiles: a.openFile,
    },
    { id: 'save', testId: 'doc-save', icon: 'save', label: t('part.save'), tip: t('ribbon.tip.save'), hotkey: 'Ctrl+S', disabled: !s.ready, onClick: a.save },
    {
      id: 'undo',
      testId: 'undo',
      icon: 'undo',
      label: t('part.undo'),
      tip: s.undoName ? t('part.undoNamed', { name: s.undoName }) : t('ribbon.tip.undo'),
      hotkey: 'Ctrl+Z',
      disabled: s.busy || !s.canUndo,
      onClick: a.undo,
    },
    {
      id: 'redo',
      testId: 'redo',
      icon: 'redo',
      label: t('part.redo'),
      tip: s.redoName ? t('part.redoNamed', { name: s.redoName }) : t('ribbon.tip.redo'),
      hotkey: 'Ctrl+Y',
      disabled: s.busy || !s.canRedo,
      onClick: a.redo,
    },
  ];
  if (s.canCreateDrawing && a.createDrawing) {
    quick.splice(3, 0, {
      id: 'createDrawing',
      testId: 'doc-create-drawing',
      icon: 'create-drawing',
      label: t('action.createDrawing'),
      tip: t('ribbon.tip.createDrawing'),
      disabled: docOff,
      onClick: a.createDrawing,
    });
  }

  const groups: Record<string, RibbonItem[]> = {};
  const push = (group: string, item: RibbonItem) => {
    (groups[group] ??= []).push(item);
  };
  push('sketch', { kind: 'custom', id: 'sketchPlane', render: a.plane });
  push('sketch', {
    id: 'drawSketch',
    testId: 'sketch-draw',
    icon: 'sketch-on-plane',
    label: t('part.drawSketch'),
    tip: t('ribbon.tip.drawSketch'),
    size: 'large',
    disabled: docOff,
    onClick: a.drawSketch,
  });
  for (const type of toolbarTypes(s.catalog.map((c) => c.type))) {
    if (FILE_ONLY_TYPES.has(type)) continue;
    const place = FEATURE_PLACES[type] ?? OTHER_PLACE;
    push(place.group, {
      id: `feature:${type}`,
      testId: `add-${type}`,
      icon: place.icon,
      label: caption(t, 'part.feature.', type),
      tip: featureTip(t, type),
      size: place.size,
      disabled: docOff,
      onClick: () => a.addFeature(type),
    });
    // Extrude in cut mode: the same kernel feature with the option preset.
    const mode = type === 'Extrude' ? s.catalog.find((c) => c.type === type)?.options?.find((o) => o.name === 'mode') : undefined;
    if (mode?.allowed?.includes('cut')) {
      push(place.group, {
        id: 'cut',
        testId: 'add-cut',
        icon: 'cut',
        label: t('ribbon.cut'),
        tip: t('ribbon.tip.cut'),
        size: 'large',
        disabled: docOff,
        onClick: () => a.addFeature(type, { mode: 'cut' }),
      });
    }
  }
  push('bodies', {
    id: 'saveBodiesAsPart',
    testId: 'ribbon-save-bodies-as-part',
    icon: 'part-save',
    label: t('ribbon.saveBodiesAsPart'),
    tip: t('ribbon.tip.saveBodiesAsPart'),
    size: 'small',
    disabled: docOff || !(s.bodies && s.bodies > 0),
    onClick: a.saveBodiesAsPart,
  });
  push('bodies', {
    id: 'insertPart',
    kind: 'file',
    testId: 'ribbon-insert-part',
    icon: 'insert-part',
    label: t('ribbon.insertLinkedPart'),
    tip: t('ribbon.tip.insertLinkedPart'),
    size: 'small',
    accept: '.json,application/json',
    disabled: docOff,
    onFiles: a.insertPart,
  });
  push('bodies', {
    id: 'updateLinks',
    kind: 'file',
    testId: 'ribbon-update-links',
    icon: 'link-update',
    label: t('ribbon.updateLinks'),
    tip: t('ribbon.tip.updateLinks'),
    size: 'small',
    accept: '.json,application/json',
    disabled: docOff || !(s.derivedSources && s.derivedSources > 0),
    onFiles: a.updateLinks,
  });
  push('directEdit', {
    id: 'importBody',
    kind: 'file',
    testId: 'ribbon-import-body',
    icon: 'direct-import',
    label: t('ribbon.importBody'),
    tip: t('ribbon.tip.importBody'),
    size: 'large',
    accept: '.step,.stp,.iges,.igs,.brep',
    disabled: docOff || !a.importBody,
    onFiles: (e) => a.importBody?.(e),
  });
  push('directEdit', {
    id: 'recognized',
    testId: 'ribbon-recognized',
    icon: 'direct-recognize',
    label: t('ribbon.recognized'),
    tip: t('ribbon.tip.recognized'),
    size: 'large',
    active: Boolean(s.recognized),
    disabled: docOff || !a.toggleRecognized,
    onClick: () => a.toggleRecognized?.(),
  });
  push('mesh', {
    id: 'meshPanel',
    testId: 'ribbon-mesh-panel',
    icon: 'mesh-panel',
    label: t('ribbon.meshPanel'),
    tip: t('ribbon.tip.meshPanel'),
    size: 'large',
    active: Boolean(s.meshPanel),
    disabled: !s.ready || !a.toggleMeshPanel,
    onClick: () => a.toggleMeshPanel?.(),
  });
  push('frameCutList', {
    id: 'frameCutList',
    testId: 'ribbon-frame-cutlist',
    icon: 'frame-cutlist',
    label: t('ribbon.frameCutList'),
    tip: t('ribbon.tip.frameCutList'),
    size: 'large',
    active: Boolean(s.cutList),
    disabled: !s.ready || !s.hasFrame || !a.toggleCutList,
    onClick: () => a.toggleCutList?.(),
  });
  push('mold', {
    id: 'moldCheck',
    testId: 'ribbon-mold-check',
    icon: 'mold-check',
    label: t('ribbon.moldCheck'),
    tip: t('ribbon.tip.moldCheck'),
    size: 'large',
    active: Boolean(s.moldCheck),
    disabled: (docOff && !s.moldCheck) || !a.toggleMoldCheck,
    onClick: () => a.toggleMoldCheck?.(),
  });
  push('referenceData', {
    id: 'insertMesh',
    kind: 'file',
    testId: 'ribbon-insert-mesh',
    icon: 'reference-mesh',
    label: t('ribbon.insertMesh'),
    tip: t('ribbon.tip.insertMesh'),
    size: 'large',
    accept: '.stl,.3mf,.obj',
    disabled: docOff,
    onFiles: a.insertMesh,
  });
  push('measure', {
    id: 'measure',
    testId: 'ribbon-measure',
    icon: 'measure',
    label: t('ribbon.measure'),
    tip: t('ribbon.tip.measure'),
    size: 'large',
    active: s.measuring,
    disabled: !s.ready || (s.busy && !s.measuring),
    onClick: a.toggleMeasure,
  });
  push('measure', {
    id: 'section',
    testId: 'ribbon-section',
    icon: 'section-view',
    label: t('ribbon.section'),
    tip: t('ribbon.tip.section'),
    size: 'large',
    active: s.section === true,
    disabled: s.section === null,
    onClick: a.toggleSection,
  });
  for (const kind of ANALYSIS_KINDS) {
    push('geometryAnalysis', {
      id: `analysis:${kind}`,
      testId: `ribbon-analysis-${kind}`,
      icon: `analysis-${kind}`,
      label: t(`ribbon.analysis.${kind}` as MessageKey),
      tip: t(`ribbon.tip.analysis.${kind}` as MessageKey),
      size: kind === 'draft' || kind === 'thickness' || kind === 'check' || kind === 'zebra' ? 'large' : 'small',
      active: s.analysis === kind,
      disabled: docOff && s.analysis !== kind,
      onClick: () => a.toggleAnalysis?.(kind),
    });
  }
  push('configurations', {
    id: 'checkConfigurations',
    testId: 'ribbon-check-configurations',
    icon: 'parameters-table',
    label: t('ribbon.checkConfigurations'),
    tip: t('ribbon.tip.checkConfigurations'),
    size: 'large',
    disabled: docOff || s.configurationRows === 0,
    onClick: a.checkConfigurations,
  });
  const exportOff = !s.ready || s.busy || !s.canExport;
  const exportItems: [string, string, string, 'export-model' | 'export-mesh' | 'export-pmi', 'glb' | 'obj-zip' | 'step-pmi' | undefined, 'large' | 'small'][] = [
    ['exportModel', 'ribbon-export', 'ribbon.exportModel', 'export-model', undefined, 'large'],
    ['exportGltf', 'ribbon-export-gltf', 'ribbon.exportGltf', 'export-mesh', 'glb', 'small'],
    ['exportObj', 'ribbon-export-obj', 'ribbon.exportObj', 'export-mesh', 'obj-zip', 'small'],
    ['exportStepPmi', 'ribbon-export-step-pmi', 'ribbon.exportStepPmi', 'export-pmi', 'step-pmi', 'small'],
  ];
  for (const [id, testId, label, icon, preset, size] of exportItems) {
    push('exchange', {
      id,
      testId,
      icon,
      label: t(label as MessageKey),
      tip: t(`ribbon.tip.${id}` as MessageKey),
      size,
      disabled: exportOff,
      onClick: () => a.exportModel(preset),
    });
  }

  const tabs: RibbonTab[] = (Object.keys(PART_GROUPS) as PartTabId[]).map((tab) => ({
    id: tab,
    label: t(`ribbon.tab.${tab}`),
    groups: PART_GROUPS[tab].map(
      (g): RibbonGroup => ({ id: g, label: t(`ribbon.group.${g}` as MessageKey), items: groups[g] ?? [] }),
    ),
  }));
  return { quick, tabs };
}
