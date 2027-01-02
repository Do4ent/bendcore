// Types of bendcore_drawing_api.mjs (docs/ui/DRAWING_UI.md). Sheet coordinates are millimetres
// with the origin in the lower left corner and y up; the SVG text of sheetPicture() has y down.

import { KernelError } from './bendcore_kernel_api.mjs';

export { KernelError };

export type GostFormat = 'A0' | 'A1' | 'A2' | 'A3' | 'A4';
export type Orientation = 'portrait' | 'landscape';
export type ViewKind = 'base' | 'projected' | 'axonometric' | 'section' | 'detail' | 'auxiliary' | 'flat';
/** Projection method (GOST 2.305 / ISO 128-30: first angle = method E, third angle = method A). */
export type ProjectionMethod = 'firstAngle' | 'thirdAngle';
/** Sheet style: ESKD (GOST 2.104 title block) or ISO (ISO 5457 frame, ISO 7200 title block). */
export type SheetStyle = 'eskd' | 'iso7200';
export type SheetSide = 'above' | 'below' | 'leftOf' | 'rightOf';
export type StandardView = 'front' | 'top' | 'left' | 'right' | 'bottom' | 'rear';
export type DimensionType =
  | 'horizontal' | 'vertical' | 'aligned' | 'radius' | 'diameter' | 'angle'
  // Level 2 (format v5)
  | 'chamfer' | 'arcLength' | 'circleDistance' | 'ordinate' | 'taper' | 'slope';
export type DimensionKind = 'chamfer' | 'arcLength' | 'circleDistance' | 'ordinate' | 'taper' | 'slope';
export type CircleDistanceMode = 'centers' | 'nearest' | 'farthest';
export type ArrowPlacement = 'auto' | 'inside' | 'outside';
export type TextPlacement = 'auto' | 'between' | 'extension' | 'shelf';
export type DimensionNotation = 'none' | 'sphere' | 'square' | 'thickness' | 'depth';
export type GeometricCharacteristic =
  | 'straightness' | 'flatness' | 'roundness' | 'cylindricity' | 'lineProfile' | 'surfaceProfile'
  | 'parallelism' | 'perpendicularity' | 'angularity' | 'position' | 'coaxiality' | 'symmetry'
  | 'circularRunout' | 'totalRunout';
export type RoughnessMethod = 'unspecified' | 'materialRemoval' | 'noMaterialRemoval';
/** [num, den] from the GOST 2.302 series, e.g. [1, 2] or [2, 1]. */
export type ScaleRatio = [number, number];
export type Point = [number, number];

export interface ScaleInfo {
  ratio: ScaleRatio;
  label: string;
}
export interface Bounds {
  minX: number;
  minY: number;
  maxX: number;
  maxY: number;
}
export interface SignatureRow {
  surname: string;
  date: string;
}
export interface TitleFields {
  designation: string;
  name: string;
  material: string;
  mass: string;
  litera: string;
  organization: string;
  developer: SignatureRow;
  checker: SignatureRow;
  techControl: SignatureRow;
  normControl: SignatureRow;
  approver: SignatureRow;
  /** ISO 7200 fields (legal owner = organization, creator = developer, approver = approver). */
  documentType: string;
  documentStatus: string;
  revision: string;
  /** YYYY-MM-DD (ISO 8601). */
  issueDate: string;
  /** ISO 639 code; empty - ru. */
  language: string;
  department: string;
}
export type TitleFieldsInput = Partial<Omit<TitleFields, 'developer' | 'checker' | 'techControl' | 'normControl' | 'approver'>> & {
  developer?: Partial<SignatureRow>;
  checker?: Partial<SignatureRow>;
  techControl?: Partial<SignatureRow>;
  normControl?: Partial<SignatureRow>;
  approver?: Partial<SignatureRow>;
};
export interface ModelProperties {
  designation: string;
  name: string;
  material: string;
  /** kg/m³; null - the mass is not computed */
  density: number | null;
}
export interface RoughnessSpec {
  method?: RoughnessMethod;
  parameter?: string;
  value?: string;
  process?: string;
}

/**
 * Half view and half section of a symmetric part (format v9): the plane through `point` parallel to the view cuts the part; the part
 * on one side of the axis of symmetry is shown cut, the other half shows the outside. The axis is vertical (the section is to the
 * right of it) or horizontal (below it); `flip` takes the other side.
 */
export interface HalfSectionSpec {
  point: [number, number, number];
  horizontal?: boolean;
  flip?: boolean;
}
/**
 * Cutaway of a quarter (format v9): the wedge `{p : (p - point).a >= 0 and (p - point).b >= 0}` is cut out of the body and both of its
 * faces are hatched; `a` and `b` are perpendicular directions of the model that point toward the viewer or lie in the plane of the view.
 */
export interface CutawaySpec {
  point: [number, number, number];
  a: [number, number, number];
  b: [number, number, number];
}
export type BreakStyle = 'wavy' | 'zigzag';
/** A break of a view (format v12): the strip from..to (mm of the model in view coordinates) along the axis is removed. */
export interface ViewBreakSpec {
  axis: 'x' | 'y';
  from: number;
  to: number;
  style?: 'straight' | 'wavy' | 'zigzag';
  /** Gap of the picture, mm of the sheet; default 5. */
  gap?: number | null;
}

export interface ViewInfo {
  id: string;
  kind: ViewKind;
  parent: string;
  side: SheetSide | null;
  toward: [number, number, number];
  right: [number, number, number];
  scale: ScaleInfo | null;
  position: Point | null;
  hidden: boolean;
  centerLines: boolean;
  autoBalloons: boolean;
  /** Line of the position shelves (ГОСТ 2.109): auto — right, else left, above, below. */
  balloonLine: 'auto' | 'right' | 'left' | 'above' | 'below';
  /** Rolling bearings in a section through the axis — conventionally (ГОСТ 2.420). */
  bearings: boolean;
  bearingSymbol: 'diagonals' | 'rollingElement';
  /** Outline images of the standard fasteners of an assembly (ГОСТ 2.315) in place of the model lines; format v6, off by default. */
  fasteners: boolean;
  /** Compression springs of an assembly by ГОСТ 2.401 (sections of the wire, tangents; abbreviated above 4 turns); format v6, off by default. */
  springs: boolean;
  /** Material symbol of the section figures set by hand (ГОСТ 2.306); null — by the part material. */
  hatchMaterial: HatchMaterial | null;
  /** Format v9: a figure of a section narrower than this width on the sheet (mm) is filled instead of hatched; null - off. */
  blackenBelow: number | null;
  /** Format v9 (section views): the figures of ribs and thin walls are not hatched in a longitudinal section. */
  ribsUnhatched: boolean;
  /** Format v9: side faces of thin walls chosen by hand (setRibFaces). */
  ribFaces: number;
  /** Automatic centre marks and axes hidden by the user in this view (format v8). */
  centerSuppressed: number;
  /** Section views: material symbols drawn (by part or by hand). */
  hatchMaterialsShown?: HatchMaterial[];
  /** Section views (format v9): area of the whole figure and of its hatched part, mm2 of the model. */
  sectionAreaMm2?: number;
  hatchedAreaMm2?: number;
  /** flat: rotation of the flat pattern in the view plane (0, 90, 180, 270 degrees). */
  flatRotation?: number;
  /** flat: seen from side B of the sheet (the bend directions swap). */
  flatFlip?: boolean;
  /** flat: bend lines (GOST 2.303 line 9) with numbered leaders. */
  bendLines?: boolean;
  /** Weld marks by GOST 2.312 on the view (default true). */
  welds?: boolean;
  inGroup: boolean;
  computedScale?: ScaleInfo;
  label?: string;
  bounds?: Bounds;
  fromCache?: boolean;
  axonometry?: 'isometric' | 'dimetric';
  planePoint?: [number, number, number];
  sectionKind?: 'cut' | 'slice';
  markView?: string;
  detailCenter?: Point;
  detailRadius?: number;
  /** Stepped section: further plane points (ГОСТ 2.305). */
  stepPoints?: [number, number, number][];
  /** Section by a path (format v9): the cutting line in the coordinates of markView, mm of the model; empty for the other sections. */
  sectionPath?: Point[];
  sectionFlip?: boolean;
  /** Section (slice) drawn on its marking view at the trace of the plane, at the scale of that view (format v9). */
  sectionOverlay?: boolean;
  /** Section (slice): the picture turned counter-clockwise by this angle, degrees (format v9). */
  sectionRotation?: number;
  /** Half view and half section (format v9): the axis of symmetry point (mm of the model), its direction and the side; null - whole view. */
  halfSection: HalfSectionSpec | null;
  /** Breaks of the view (format v12) and the crop contour, view coordinates; empty when there are none. */
  breaks: Required<ViewBreakSpec>[];
  crop: [number, number][];
  /** Cutaway of a quarter (format v9); null - none. */
  cutaway: CutawaySpec | null;
  /** Local sections of the view: boundary in view coordinates (model mm), depth from the front. */
  localSections: LocalSectionInfo[];
  /** Auxiliary view (GOST 2.305, 5.4-5.6): turned so that the parent's up is up on the sheet. */
  rotated?: boolean;
  /** Designation letter of a section, a detail or an auxiliary view (absent when the view has none, e.g. an overlaid section). */
  letter?: string;
  /** Auxiliary view: rotation from the arrow orientation (0 - not rotated). */
  rotationDeg?: number;
  /** Auxiliary view: arrow on the parent view, sheet mm. */
  arrow?: { tip: Point; tail: Point; direction: Point; letterPosition: Point };
}
/** DXF underlay of a sheet (docs/drawing/DXF_IMPORT.md, "Подложка листа чертежа"). */
export interface UnderlayInfo {
  id: string;
  /** File name of the DXF (for display). */
  source: string;
  /** Sheet point the DXF origin is placed at, mm. */
  position: Point;
  /** Sheet mm per DXF mm. */
  scale: number;
  entities: number;
  /** Bounds on the sheet, mm. */
  bounds?: { min: Point; max: Point };
}
export interface UnderlayImportResult {
  id: string;
  /** Entities taken by kind: LINE, ARC, CIRCLE, POLYLINE, SPLINE, TEXT. */
  counts: Record<string, number>;
  /** Not taken: entity kinds bendcore does not read, "paper space", "layer off", "empty text". */
  skipped: Record<string, number>;
  dxfWarnings: string[];
  underlay: UnderlayInfo;
}
export interface LocalSectionInfo {
  points: Point[];
  spline: boolean;
  depth: number;
  /** The line of the boundary: wavy (GOST 2.303) or zigzag (a thin line with breaks); format v9. */
  breakStyle: BreakStyle;
}
export interface ThreadNoteInfo {
  id: string;
  view: string;
  toleranceField: string;
  offset: number;
  leaderAngle: number;
  /** The designation on a shelf of a leader instead of a dimension line (GOST 2.311, p. 5). */
  leader: boolean;
  leaderLength: number;
  state: 'ok' | 'dangling' | null;
  /** "M10×1,25LH-6H" */
  text?: string;
  reason?: string;
  labelPosition?: Point;
}
export interface TableInfo {
  caption: string;
  header: string[];
  rows: string[][];
}
export interface BendTableInfo {
  /** The flat pattern view the table belongs to. */
  view: string;
  state: 'ok' | 'dangling' | null;
  table?: TableInfo;
}
export interface HoleTableInfo {
  id: string;
  view: string;
  marking: 'perHole' | 'byType';
  marks: boolean;
  decimals: number;
  threadTolerance: string;
  originShift: Point;
  hasFace: boolean;
  hasOrigin: boolean;
  state: 'ok' | 'dangling' | null;
  table?: TableInfo;
  count?: number;
  /** Origin of the coordinates on the view (model mm). */
  origin?: Point;
}
export interface CoordinateTableInfo {
  id: string;
  view: string;
  caption: string;
  decimals: number;
  /** Number of points (without the origin). */
  count: number;
  state: 'ok' | 'dangling' | null;
  table?: TableInfo;
  origin?: Point;
}
export interface HoleNotesInfo {
  id: string;
  view: string;
  decimals: number;
  threadTolerance: string;
  hasFace: boolean;
  state: 'ok' | 'dangling' | null;
  /** Texts of the notes, one per group of identical holes ("2 отв. ⌀6,6"). */
  notes?: string[];
}
export type CenterKind = 'mark' | 'axisEdges' | 'axisPoints' | 'pitchCircle' | 'free';
/** Manual centre line (format v8). */
export interface CenterItemInfo {
  id: string;
  view: string;
  kind: CenterKind;
  layer: string;
  radius: number | null;
  state: 'ok' | 'dangling' | null;
  /** Free axis: its two end points on the sheet (mm); the editor drags them. */
  points?: Point[];
}
export type SheetShapeKind = 'line' | 'circle' | 'arc' | 'polyline';
export type SheetShapeLineType = 'solidThick' | 'solidThin' | 'dashed' | 'dashDotThin' | 'dashDotThick' | 'dashDotDot';
/** Free geometry of the sheet (format v10). */
export interface SheetShapeInfo {
  id: string;
  /** Empty: fixed on the sheet; otherwise the view whose plane holds the points. */
  view: string;
  kind: SheetShapeKind;
  lineType: SheetShapeLineType;
  /** Layer name; empty - GEOMETRY. */
  layer: string;
  closed: boolean;
  state: 'ok' | 'dangling' | null;
  /** The points on the sheet (mm, resolved); empty while dangling. */
  points: Point[];
  /** Per point: true when it follows the model (only a free point is dragged). */
  anchored: boolean[];
}
/** A point of a free shape: a point of the sheet, or a point of the model (picture edge index) plus an offset in mm of the model. */
export type SheetShapePoint = { at: Point } | { edge: number; end: 'start' | 'end' | 'center'; offset?: Point };
/** Hatching of an area of a view (format v8). */
export interface AreaHatchInfo {
  id: string;
  view: string;
  angle: number;
  /** true: a free contour; false: the closed area of a seed point that follows the model. */
  free: boolean;
  spacing: number | null;
  /** Format v9: mm of the sheet along the normal of the lines; null - 0. */
  shift: number | null;
  material: HatchMaterial | null;
  layer: string;
  state: 'ok' | 'dangling' | null;
  /** Area of the region, mm2 of the model in the view plane, and the pitch used on the sheet, mm. */
  area?: number;
  usedSpacing?: number;
  /** Free contour: its vertices on the sheet (mm); the editor drags them. */
  points?: Point[];
}
/** Manual hatching of the figure of a section (format v9). Empty (null) values keep the automatic ones (ГОСТ 2.306). */
export interface SectionHatchSpec {
  id?: string;
  /** Default: 'seed' with `at`, 'part' with `part`, else 'view'. */
  target?: 'view' | 'seed' | 'part';
  /** Seed: a point of the sheet (mm) inside a figure of the section. */
  at?: Point;
  part?: number;
  angle?: number | null;
  spacing?: number | null;
  shift?: number | null;
  material?: HatchMaterial | null;
  hatched?: boolean;
  layer?: string;
}
export interface SectionHatchInfo {
  id: string;
  view: string;
  target: 'view' | 'seed' | 'part';
  part: number;
  angle: number | null;
  spacing: number | null;
  shift: number | null;
  material: HatchMaterial | null;
  /** false: the region is not hatched (the outline stays). */
  hatched: boolean;
  layer: string;
  state: 'ok' | 'dangling' | null;
  /** Indices of the regions of the section the item applies to. */
  regions?: number[];
}
export interface GeneralTolerancesInfo {
  linear: 'f' | 'm' | 'c' | 'v';
  geometric?: 'H' | 'K' | 'L';
  /** The line in the technical requirements ("Общие допуски по ГОСТ 30893.1-m"). */
  line: string;
}
export interface HoleTableSpec {
  id?: string;
  marking?: 'perHole' | 'byType';
  marks?: boolean;
  decimals?: number;
  threadTolerance?: string;
  originShift?: Point;
  /** addHoleTable: index of a view edge whose face is the entry face (default: all faces towards the viewer). */
  faceEdge?: number | null;
  /** addHoleTable: index of a view edge whose centre/start is the origin of the coordinates. */
  originEdge?: number | null;
  /** setHoleTable: go back to the default origin / all faces. */
  resetOrigin?: boolean;
  resetFace?: boolean;
}
export interface HistoryInfo {
  canUndo: boolean;
  canRedo: boolean;
  undoLabel: string;
  redoLabel: string;
  undoDepth: number;
  redoDepth: number;
}
export interface DimensionInfo {
  id: string;
  view: string;
  type: DimensionType;
  offset: number;
  tolerance: string | null;
  toleranceDisplay: 'classOnly' | 'deviations' | 'classAndDeviations';
  textOverride: string | null;
  decimals: number;
  lastValue: number | null;
  state?: 'ok' | 'dangling';
  /** mm of the model, degrees for angles */
  value?: number;
  text?: string;
  reason?: string;
  labelPosition?: Point;
  /** First dimension line segment on the sheet (mm). */
  dimensionLine?: [Point, Point];
  /** Chain / baseline group (ГОСТ 2.307) the dimension belongs to; null — a single dimension. */
  group: string | null;
  groupMode?: 'chain' | 'baseline' | 'ordinate';
  groupSpacing?: number;
  /** Group drawing (GOST 2.113): letter set by the user (empty — assigned in order). */
  groupLetter: string;
  /** Reference dimension (GOST 2.307: «60*»; ISO 129-1: «(60)»), no tolerance. */
  reference: boolean;
  /** The element of the model the dimension was made from (format v8), present only when set. */
  source?: { kind: ModelItemKind; nodeId: string; key: string };
  /** Level 2 (format v5), present only when set. */
  half?: boolean;
  /** Text before the number (W2-4: "⌀" of a diameter shown by a half dimension). */
  prefix?: string;
  circleMode?: CircleDistanceMode;
  arrows?: ArrowPlacement;
  textPlacement?: TextPlacement;
  ordinateY?: boolean;
  notation?: DimensionNotation;
  /** Angle: the supplementary angle is dimensioned. */
  supplementary: boolean;
  /** Source measurement of a reference dimension (id in the part / assembly document); null — none. */
  measurement: string | null;
}
/** Saved measurement of the model shown by the drawing (part or assembly document). */
export interface ModelMeasurementInfo {
  id: string;
  label: string;
  type: 'distance' | 'angle' | 'radius' | 'area' | 'length';
  /** mm, mm2 or degrees; dangling — the last value found */
  value: number;
  diameter: number;
  unit: string;
  dangling: boolean;
  /** dangling: why; otherwise non-empty when the element is not found in the drawing model */
  reason: string;
}
export interface SymbolInfo {
  id: string;
  view: string;
  at: number;
  state: 'ok' | 'dangling' | null;
}
export interface SheetInfo {
  id: string;
  format: GostFormat;
  multiplier: number;
  orientation: Orientation;
  scale: ScaleInfo | null;
  title: TitleFields;
  views: ViewInfo[];
  dimensions: DimensionInfo[];
  roughness: (SymbolInfo & { spec: RoughnessSpec })[];
  tolerances: (SymbolInfo & { characteristic: GeometricCharacteristic; tolerance: string; diameterZone: boolean; datums: string[] })[];
  datums: (SymbolInfo & { letter: string })[];
  roughnessRemainder: RoughnessSpec | null;
  technicalRequirements: string[];
  partsList: boolean;
  /** Operations that need no dimension on the sheet (the completeness report does not list them). */
  completenessIgnored: string[];
  /** Positions on the sheet: automatic ones of the views (id null) and the manual ones (id). */
  balloons: {
    id: string | null;
    /** View of the position (null only for files described before an update). */
    view: string | null;
    /** Automatic position whose shelf was moved by hand (setAutoBalloon). */
    moved?: boolean;
    definition: number;
    text: string;
    at: Point;
    target: Point;
  }[];
  /** Manual positions (addBalloon); state null before the first update. */
  positions: {
    id: string;
    view: string;
    /** Shelf point given by the user; null — the default place. */
    at: Point | null;
    /** The shelf is placed by arrangeBalloons together with the automatic positions of the view. */
    arranged: boolean;
    state: 'ok' | 'dangling' | null;
    definition?: number;
    /** Number from the specification. */
    text?: string;
    target?: Point;
    shelf?: Point;
  }[];
  threadNotes: ThreadNoteInfo[];
  /** Bend table of the sheet (flat pattern views of a sheet metal part, GOST 2.109). */
  bendTable: BendTableInfo | null;
  holeTables: HoleTableInfo[];
  /** Format v5: coordinate tables, simplified hole notes, general tolerances line of the technical requirements. */
  coordinateTables: CoordinateTableInfo[];
  holeNotes: HoleNotesInfo[];
  /** Format v7: manual centre lines and the hatching of an area of a view. */
  centerItems: CenterItemInfo[];
  areaHatches: AreaHatchInfo[];
  /** Free geometry of the sheet (format v10). */
  sheetShapes: SheetShapeInfo[];
  /** Manual hatching of the figures of sections (format v9). */
  sectionHatches: SectionHatchInfo[];
  /** Free tables (format v11). */
  freeTables: FreeTableInfo[];
  generalTolerances: GeneralTolerancesInfo | null;
  underlays: UnderlayInfo[];
  name?: string;
  width?: number;
  height?: number;
  computedScale?: ScaleInfo;
  /** Title block as printed: fields from the model where the sheet leaves them empty. */
  titleShown?: { designation: string; name: string; material: string; mass: string; scale: string; sheet: number; sheets: number };
  /** ISO 7200 title block as printed (sheet style iso7200). */
  isoTitleShown?: {
    legalOwner: string; identification: string; title: string; documentType: string; documentStatus: string;
    revision: string; issueDate: string; sheet: number; sheets: number; language: string; creator: string;
    approver: string; department: string; scale: string; projectionSymbol: ProjectionMethod;
  };
}
export type TextFont = 'gost2304' | 'truetype';

/** Graphic symbols of materials in sections, ГОСТ 2.306-68, table 1. */
export type HatchMaterial = 'metal' | 'nonmetal' | 'wood' | 'glass' | 'concrete' | 'liquid' | 'stone' | 'ceramic' | 'soil';

/** Zone marking on the sheet margins (ГОСТ 2.104, ISO 5457): field length 25…75 mm. */
export interface ZoneSettings { enabled: boolean; fieldLength: number }

export interface DrawingSettingsChanges {
  textFont?: TextFont;
  /** Projected views move to the opposite side of their parent; each keeps its content. */
  projection?: ProjectionMethod;
  sheetStyle?: SheetStyle;
  /** Zones on the sheet margins and the zone column of the specification (ГОСТ 2.106). */
  zones?: Partial<ZoneSettings>;
  dissolvedAssemblies?: string[];
  /** Mass of the parts (part volume × density of its material) in the "Note" column of the
   * specification where no note is given (assembly only). */
  specificationMassInNote?: boolean;
  /** Group drawing of a part (GOST 2.113); headers: column key → text (empty or null — default). */
  group?: { enabled?: boolean; mass?: boolean; material?: boolean; headers?: Record<string, string | null> };
  /** Group specification of an assembly (GOST 2.113). */
  groupSpecification?: { enabled?: boolean; layout?: GroupSpecLayout; columnHeaders?: string[] };
}

export type GroupSpecLayout = 'columns' | 'variableData';

/** Column of the table of configurations: designation, dim:<sheet>/<id>, suppress:<feature>, mass, material. */
export interface GroupColumn { key: string; header: string; defaultHeader: string }

export interface GroupDrawingInfo {
  enabled: boolean;
  mass: boolean;
  material: boolean;
  headers: Record<string, string>;
  /** A group drawing is made of a part. */
  available: boolean;
  /** Rows of the part's configuration table. */
  configurations: number;
  table: {
    designations: string[];
    baseDesignation: string;
    columns: GroupColumn[];
    rows: string[][];
    dimensions: { sheet: string; id: string; letter: string; values: (number | null)[]; texts: string[] }[];
  } | null;
}

export interface ConfigurationTableInfo {
  columns: { kind: 'variable' | 'suppression' | 'material'; target: string; title: string }[];
  rows: { designation: string; fullDesignation: string; name: string; cells: string[] }[];
  active: string;
}

export type TablePlacement = 'corner' | 'at';
export type TableOverflow = 'none' | 'columns' | 'sheets';
export interface TableArea {
  row: number;
  col: number;
  rows?: number;
  cols?: number;
}
export interface FreeTableSpec {
  id?: string;
  caption?: string;
  cells?: string[][];
  csv?: string;
  delimiter?: string;
  headerRows?: number;
  columnWidths?: number[];
  rowHeights?: number[];
  rowHeight?: number;
  textHeight?: number;
  merges?: TableArea[];
  align?: ('left' | 'center' | 'right')[];
  placement?: TablePlacement;
  at?: Point;
  overflow?: TableOverflow;
  layer?: string;
}
export interface FreeTableChunk {
  sheet: string;
  /** Column from the right edge of the frame; -1: placed at a point. */
  column: number;
  firstRow: number;
  lastRow: number;
  /** x0, y0, x1, y1 on the sheet, mm (the caption included). */
  box: [number, number, number, number];
}
export interface FreeTableInfo {
  id: string;
  caption: string;
  cells: string[][];
  headerRows: number;
  columnWidths: number[];
  rowHeights: number[];
  rowHeight: number;
  textHeight: number;
  merges: Required<TableArea>[];
  align: ('left' | 'center' | 'right')[];
  placement: TablePlacement;
  at: Point;
  overflow: TableOverflow;
  layer: string;
  state: 'ok' | null;
  width?: number;
  columnSizes?: number[];
  rowSizes?: number[];
  chunks: FreeTableChunk[];
}

export interface DrawingDescription {
  /** Sheets to add for the rows of tables that are not drawn (0: none). */
  tableSheetsNeeded: number;
  model: { kind: 'part' | 'assembly'; path: string; resultHash: string; revision: number; properties: ModelProperties };
  projection: ProjectionMethod;
  sheetStyle: SheetStyle;
  zones: ZoneSettings;
  /** Text font of the sheets: single-stroke GOST 2.304 type B or the TrueType font of setFont. */
  textFont: TextFont;
  /** Sub-assemblies listed by their parts in the specification and positions (assembly only). */
  dissolvedAssemblies: string[];
  /** Mass of the parts in the "Note" column of the specification (assembly only). */
  specificationMassInNote: boolean;
  /** The exploded view of an assembly drawing kept in the file (view: index used, null when it is gone). */
  assemblyExplode: { name: string; view: number | null } | null;
  group: GroupDrawingInfo;
  groupSpecification: { enabled: boolean; layout: GroupSpecLayout; columnHeaders: string[] } | null;
  sheets: SheetInfo[];
  history: HistoryInfo;
  /** Saved measurements of the model (source of reference dimensions). */
  measurements: ModelMeasurementInfo[];
  /** Dimensions of the sketches, parameters of the operations and variables of the part (W2-5); empty for an assembly. */
  modelItems: ModelItemsList;
}

export interface DimensionReport {
  sheet: string;
  id: string;
  state: 'ok' | 'dangling';
  oldValue: number | null;
  newValue: number;
  changed: boolean;
  method: string;
  reason: string;
}
export interface UpdateReport {
  modelChanged: boolean;
  previousHash: string;
  currentHash: string;
  revision: number;
  viewsComputed: number;
  viewsFromCache: number;
  dimensions: DimensionReport[];
  /** "S1/D1: 60 → 80" */
  stale: string[];
  /** "S1/D2: reason" */
  dangling: string[];
  balloons: {
    sheet: string;
    view: string;
    placed: { position: number; definition: number }[];
    withoutBalloon: number[];
    /** Parts hidden on this view whose positions are on the nearest section of the sheet. */
    movedTo: { definition: number; view: string }[];
    line: 'auto' | 'right' | 'left' | 'above' | 'below';
    ordered: boolean;
    crossings: number;
    /** Shelves touching dimensions of the sheet (0 — the line of shelves went round them). */
    shelfHits: number;
  }[];
  warnings: string[];
}
export interface StalenessReport {
  modelChanged: boolean;
  storedHash: string;
  currentHash: string;
  staleViews: string[];
  dimensions: string[];
}
export type ModelItemKind = 'sketchDimension' | 'featureParameter' | 'variable';

/** A dimension of a sketch, a parameter of an operation or a variable of the part (W2-5). */
export interface ModelItemInfo {
  /** "sketch:<node>:<key>", "feature:<node>:<name>", "variable:<name>" */
  id: string;
  kind: ModelItemKind;
  nodeId: string | null;
  key: string;
  label: string;
  /** As drawn: mm or degrees (a radius of a circle is drawn as a diameter: 2 x the value of the expression). */
  value: number;
  scale: number;
  expression: string;
  /** The document variable the expression is exactly (the value is edited there). */
  variable: string | null;
  /** Variables the expression names. */
  variables: string[];
  /** The type of the drawing dimension; null: no geometry (a variable, a parameter that is not a dimension). */
  dimension: DimensionType | null;
  hasGeometry: boolean;
  note: string;
}

export type ModelSkipReason = 'no-geometry' | 'no-supports' | 'not-shown' | 'already-placed' | 'zero-value' | 'unknown-item';

export interface ModelSkipped {
  item: string;
  reason: ModelSkipReason;
  text: string;
}

export interface ModelItemsList {
  items: ModelItemInfo[];
  features: { id: string; type: string; label: string; sketch: string }[];
}

export interface CompletenessReport {
  missing: { feature: string; type: string; label: string; text: string }[];
  withoutModelItem: string[];
  ignored: string[];
  /** What the check does not look at: 'tolerances' | 'roughness' | 'assembly' | 'sufficiency'. */
  notChecked: string[];
}

export interface EditResult {
  warnings: string[];
  dangling: string[];
  /** Sheets to add for the rows of tables that are not drawn. */
  tableSheetsNeeded?: number;
}

export type PictureCurve =
  | { type: 'line'; points: [Point, Point] }
  | { type: 'polyline'; points: Point[]; closed: boolean }
  | { type: 'circle'; center: Point; radius: number }
  | { type: 'arc'; center: Point; radius: number; startDeg: number; endDeg: number };
export type PictureEdge = PictureCurve & {
  index: number;
  visible: boolean;
  class: 'sharp' | 'smooth' | 'silhouette' | 'sectionCut';
  edgeIndex: number | null;
  faceIndex: number | null;
};
export interface PictureView {
  /** The breaks of the view (format v12), for the mapping between sheet and view points. */
  breaks?: { axis: 'x' | 'y'; from: number; to: number; gap: number }[];
  id: string;
  kind: ViewKind;
  inGroup: boolean;
  /** The view has a figure of a section: section, half section, local section or cutaway (W2-4). */
  sectionFigure?: boolean;
  label: string;
  scale: string;
  bounds: Bounds;
  /** sheet point = anchor + factor · view point; view point of a model point P = (P·right, P·up) */
  anchor: Point;
  factor: number;
  frame: { toward: [number, number, number]; right: [number, number, number]; up: [number, number, number] };
  edges: PictureEdge[];
}
export interface SheetPicture {
  sheet: string;
  width: number;
  height: number;
  svg: string;
  views: PictureView[];
}

export interface ViewSpec {
  kind: ViewKind;
  id?: string;
  /** base: orientation by standard view (default front); projected: standard view placed by GOST 2.305 */
  standard?: StandardView;
  toward?: [number, number, number];
  right?: [number, number, number];
  parent?: string;
  side?: SheetSide;
  axonometry?: 'isometric' | 'dimetric';
  planePoint?: [number, number, number];
  sectionKind?: 'cut' | 'slice';
  markView?: string;
  detailCenter?: Point;
  detailRadius?: number;
  stepPoints?: [number, number, number][];
  /**
   * Section (format v9): the cutting line in the coordinates of markView (mm of the model). Two points - one plane at any angle to
   * the axes; three and more - a broken section. Excludes stepPoints and side; planePoint is not used.
   */
  sectionPath?: [number, number][];
  /** Section with sectionPath: walk the path from the last point to the first (the sight is the opposite one). */
  sectionFlip?: boolean;
  /** section with sectionKind 'slice': draw the figure on the marking view at the trace of the plane (an overlaid section); no own position or scale. */
  sectionOverlay?: boolean;
  /** section with sectionKind 'slice': turn the picture counter-clockwise by this angle, degrees, -360...360 (not with a path or a side). */
  sectionRotation?: number;
  /** base or projected view: half view and half section (format v9); null switches it off. */
  halfSection?: HalfSectionSpec | null;
  /** Format v12: breaks of a base, a projected or a plane section view; null or [] removes them. */
  breaks?: ViewBreakSpec[] | null;
  /** Format v12: crop contour in view coordinates (mm of the model); null removes it. */
  crop?: [number, number][] | null;
  /** setView only: the crop contour given by points of the sheet, mm. */
  cropSheet?: [number, number][] | null;
  /** base, projected or axonometric view: cutaway of a quarter (format v9); null switches it off. */
  cutaway?: CutawaySpec | null;
  /** auxiliary: arrow direction on the parent view, degrees from its x axis (or toward). */
  arrowAngle?: number;
  rotated?: boolean;
  /** flat (add/set): rotation in the view plane, multiple of 90. */
  flatRotation?: number;
  flatFlip?: boolean;
  bendLines?: boolean;
  welds?: boolean;
  scale?: ScaleRatio | null;
  position?: Point | null;
  hidden?: boolean;
  centerLines?: boolean;
  autoBalloons?: boolean;
  balloonLine?: 'auto' | 'right' | 'left' | 'above' | 'below';
  bearings?: boolean;
  bearingSymbol?: 'diagonals' | 'rollingElement';
  fasteners?: boolean;
  springs?: boolean;
  /** setView only: material symbol by hand; null — by the part material. */
  hatchMaterial?: HatchMaterial | null;
  /** setView only (format v9): width on the sheet (mm) below which a figure of a section is filled; null - off. */
  blackenBelow?: number | null;
  /** addView (section) and setView (format v9): the figures of ribs and thin walls are not hatched in a longitudinal section. */
  ribsUnhatched?: boolean;
}
export interface SheetOptions {
  id?: string;
  format?: GostFormat;
  multiplier?: number;
  orientation?: Orientation;
  scale?: ScaleRatio | null;
  title?: TitleFieldsInput;
}
export interface SheetChanges extends Omit<SheetOptions, 'id'> {
  technicalRequirements?: string[];
  /** General tolerances (ГОСТ 30893): the line is added to the technical requirements; null removes it. */
  generalTolerances?: { linear: 'f' | 'm' | 'c' | 'v'; geometric?: 'H' | 'K' | 'L' } | null;
  roughnessRemainder?: RoughnessSpec | null;
  partsList?: boolean;
}
export interface CreateOptions {
  path?: string;
  properties?: Partial<ModelProperties>;
  sheet?: SheetOptions;
}
export interface SpecificationTable {
  designation: string;
  name: string;
  sections: {
    section: string;
    title: string;
    /** mass — of one item, kg (part volume × density of its material); null without a density. */
    items: { format: string; zone: string; position: number; designation: string; name: string; quantity: number | null; amount: number | null; note: string; mass: number | null }[];
  }[];
  /** Group specification (GOST 2.113): quantities per configuration. */
  group: {
    designation: string;
    name: string;
    layout: GroupSpecLayout;
    configurations: string[];
    columnHeaders: string[];
    sections: {
      section: string;
      title: string;
      items: { format: string; position: number; designation: string; name: string; quantities: number[]; amounts: number[]; constant: boolean; note: string }[];
    }[];
  } | null;
}

export class DrawingHandle {
  readonly handle: number;
  readonly disposed: boolean;
  dispose(): void;
  describe(): DrawingDescription;
  save(): string;
  saveModel(): string;
  variables(): { name: string; expression: string; value: number | null; error: string | null }[];
  setVariable(name: string, expression: string | number): StalenessReport;
  /** Elements of the model the drawing can dimension (W2-5). */
  modelItems(): ModelItemsList;
  /**
   * Puts model items on the views of a sheet (each on the first view that shows it at its true size); options.views and
   * options.items select, options.arrange (default true) lays out the new dimensions.
   */
  transferModelItems(sheet: string, options?: { views?: string[]; items?: string[]; offset?: number; arrange?: boolean }): EditResult & {
    transferred: { item: string; dimension: string; view: string }[];
    skipped: ModelSkipped[];
  };
  /** Changes the value of a model item in the part and updates the drawing (one history step); a formula of variables is refused. */
  setModelItemValue(item: string, value: number | string): UpdateReport;
  /** Basic automatic dimensioning of a view: the overall dimensions, the diameters of the holes and their positions. */
  autoDimension(sheet: string, view: string, options?: { overall?: boolean; holes?: boolean; holeNotes?: boolean; positions?: 'none' | 'ordinate' | 'table'; offset?: number; arrange?: boolean }): EditResult & {
    dimensions: string[];
    items: string[];
    skipped: ModelSkipped[];
  };
  /** Operations with no dimension on the sheet, dimensions of the sheet behind no element of the model, what is not checked. */
  completenessReport(sheet: string): CompletenessReport;
  /** Operations that need no dimension on the sheet. */
  setCompletenessIgnored(sheet: string, features: string[]): EditResult & { ignored: string[] };
  configurations(): ConfigurationTableInfo;
  setConfigurationCell(row: number, column: number, value: string | number): StalenessReport & { configurations: ConfigurationTableInfo };
  setModelProperties(properties: Partial<ModelProperties>): UpdateReport;
  checkModel(): StalenessReport;
  /** Draws an assembly exploded (view index, null: assembled; progress omitted: the full course). */
  setAssemblyExplode(options: { view: number | null; progress?: number }): UpdateReport;
  updateFromModel(): UpdateReport;
  addSheet(options?: SheetOptions): string;
  removeSheet(sheet: string): EditResult;
  setSettings(changes: DrawingSettingsChanges): UpdateReport;
  setSheet(sheet: string, changes: SheetChanges): EditResult;
  addView(sheet: string, spec: ViewSpec): string;
  removeView(sheet: string, view: string): string[];
  moveView(sheet: string, view: string, x: number, y: number): EditResult & { moved: string; group: boolean };
  setView(sheet: string, view: string, changes: Partial<Pick<ViewSpec, 'scale' | 'position' | 'hidden' | 'centerLines' | 'autoBalloons' | 'detailRadius' | 'balloonLine' | 'bearings' | 'bearingSymbol' | 'fasteners' | 'springs' | 'rotated' | 'hatchMaterial' | 'blackenBelow' | 'ribsUnhatched' | 'sectionPath' | 'sectionFlip' | 'sectionOverlay' | 'sectionRotation' | 'halfSection' | 'cutaway' | 'flatRotation' | 'flatFlip' | 'bendLines' | 'welds' | 'breaks' | 'crop' | 'cropSheet'>>): EditResult;
  addDimension(
    sheet: string,
    view: string,
    picks: number[],
    options?: {
      id?: string;
      offset?: number;
      tolerance?: string;
      leaderAngle?: number;
      /** Level-2 dimension type; picks: arcLength and taper one edge, the others two. */
      kind?: DimensionKind;
      /** circleDistance */
      mode?: CircleDistanceMode;
      /** ordinate: the coordinate along y of the view */
      ordinateY?: boolean;
      half?: boolean;
      notation?: DimensionNotation;
      arrows?: ArrowPlacement;
      textPlacement?: TextPlacement;
    },
  ): string;
  /**
   * Reference dimension on a view from a saved measurement of the model (GOST 2.307 «*», ISO 129-1
   * parentheses). KernelError 'Unsupported' with the reason when the measured elements are not shown
   * on the view in true size (area, curve length, edge seen as a point, distance along the line of
   * sight); 'OperationFailed' — the view value differs from the measurement.
   */
  addReferenceDimension(sheet: string, view: string, measurement: string, options?: { id?: string; diameter?: boolean; offset?: number }): string;
  setDimension(sheet: string, id: string, changes: { offset?: number; textShift?: number; decimals?: number; tolerance?: string | null; toleranceDisplay?: DimensionInfo['toleranceDisplay']; textOverride?: string | null; prefix?: string; suffix?: string; groupLetter?: string; half?: boolean; circleMode?: CircleDistanceMode; arrows?: ArrowPlacement; textPlacement?: TextPlacement; notation?: DimensionNotation }): EditResult;
  addRoughness(sheet: string, view: string, pick: number, spec?: RoughnessSpec & { id?: string; at?: number }): string;
  addTolerance(sheet: string, view: string, pick: number, spec: { characteristic: GeometricCharacteristic; tolerance: string; datums?: string[]; diameterZone?: boolean; id?: string; at?: number }): string;
  addDatum(sheet: string, view: string, pick: number, letter: string, spec?: { id?: string; at?: number }): string;
  addBalloon(sheet: string, view: string, pick: number, spec?: { id?: string; at?: Point | null }): string;
  setBalloon(sheet: string, id: string, changes: { at: Point | null }): EditResult;
  setAutoBalloon(sheet: string, view: string, definition: number, changes: { at: Point | null }): EditResult;
  removeAnnotation(sheet: string, id: string): EditResult;
  /**
   * Local section on a base, projected or axonometric view or on a section by one plane (format v9): points in sheet mm; depth from the
   * nearest point of the model (on a section: from the cutting plane); breakStyle - the line of the boundary.
   */
  addLocalSection(sheet: string, view: string, spec: { points: Point[]; spline?: boolean; depth: number; breakStyle?: BreakStyle }): EditResult & { view: string; index: number };
  removeLocalSection(sheet: string, view: string, index: number): EditResult;
  addUnderlay(
    sheet: string,
    bytes: Uint8Array,
    options?: { id?: string; source?: string; unitMm?: number; layers?: string[]; tolerance?: number; position?: Point; scale?: number },
  ): EditResult & UnderlayImportResult;
  setUnderlay(sheet: string, id: string, changes: { position?: Point; scale?: number; source?: string }): EditResult & { underlay: UnderlayInfo };
  removeUnderlay(sheet: string, id: string): EditResult;
  moveDimension(sheet: string, id: string, x: number, y: number): EditResult & { offset: number; textShift: number; leaderAngle: number };
  /** Arranges the dimensions of a view (ГОСТ 2.307); counts of moved dimensions and of what is left to fix by hand. */
  arrangeDimensions(sheet: string, view: string): EditResult & { arranged: number; crossings: number; collisions: number };
  /** Arranges the positions of a sheet (or one view, ГОСТ 2.109); manual positions joined and the result per view. */
  arrangeBalloons(sheet: string, view?: string): EditResult & { arranged: number; views: { view: string; line: string; ordered: boolean; crossings: number; shelfHits: number }[] };
  addDimensionGroup(sheet: string, view: string, picks: number[], options?: { mode?: 'chain' | 'baseline' | 'ordinate'; direction?: 'horizontal' | 'vertical'; /** ordinate: the axis of the view */ axis?: 'x' | 'y'; offset?: number; spacing?: number }): string[];
  addThreadNote(sheet: string, view: string, spec: { at: Point; toleranceField?: string; offset?: number; leaderAngle?: number; textShift?: number; leader?: boolean; leaderLength?: number; id?: string }): EditResult & { id: string; thread: string };
  setThreadNote(sheet: string, id: string, changes: { toleranceField?: string; offset?: number; leaderAngle?: number; textShift?: number; leader?: boolean; leaderLength?: number }): EditResult;
  /** Bend table of a flat pattern view; an empty view id removes it. */
  setBendTable(sheet: string, view: string): EditResult;
  addHoleTable(sheet: string, view: string, spec?: HoleTableSpec): EditResult & { id: string };
  addCoordinateTable(sheet: string, view: string, picks: number[], options?: { id?: string; caption?: string; decimals?: number }): EditResult & { id: string };
  addHoleNotes(sheet: string, view: string, spec?: { id?: string; faceEdge?: number | null; decimals?: number; threadTolerance?: string }): EditResult & { id: string };
  addCenterItem(sheet: string, view: string, spec: { id?: string; kind: CenterKind; picks?: number[]; points?: Point[]; radius?: number | null; layer?: string }): EditResult & { id: string };
  setCenterItem(sheet: string, id: string, changes: { radius?: number | null; layer?: string; points?: Point[]; point?: { index: 0 | 1; at: Point } }): EditResult;
  hideCenter(sheet: string, view: string, spec: { at: Point }): EditResult & { hidden: 'mark' | 'axis' };
  showCenters(sheet: string, view?: string): EditResult & { restored: number };
  addSheetShape(sheet: string, spec: { id?: string; kind: SheetShapeKind; view?: string; points: SheetShapePoint[]; closed?: boolean; lineType?: SheetShapeLineType; layer?: string }): EditResult & { id: string };
  setSheetShape(sheet: string, id: string, changes: { lineType?: SheetShapeLineType; layer?: string; closed?: boolean; point?: { index: number; at: Point } }): EditResult;
  addAreaHatch(sheet: string, view: string, spec: { id?: string; at?: Point; loop?: Point[]; angle?: number; spacing?: number | null; shift?: number | null; material?: HatchMaterial | null; layer?: string }): EditResult & { id: string };
  setAreaHatch(sheet: string, id: string, changes: { angle?: number; spacing?: number | null; shift?: number | null; material?: HatchMaterial | null; layer?: string; point?: { index: number; at: Point } }): EditResult;
  /** Manual hatching of the figure of a section (format v9); removal - removeAnnotation. */
  addSectionHatch(sheet: string, view: string, spec: SectionHatchSpec): EditResult & { id: string };
  addFreeTable(sheet: string, spec: FreeTableSpec): EditResult & { id: string; csvPadded?: boolean };
  setFreeTable(sheet: string, id: string, changes: Omit<FreeTableSpec, 'id'>): EditResult & { csvPadded?: boolean };
  setFreeTableCell(sheet: string, id: string, row: number, col: number, value: string): EditResult;
  mergeFreeTableCells(sheet: string, id: string, area: TableArea): EditResult;
  unmergeFreeTableCells(sheet: string, id: string, row: number, col: number): EditResult;
  insertFreeTableRows(sheet: string, id: string, at: number, count?: number): EditResult;
  insertFreeTableColumns(sheet: string, id: string, at: number, count?: number): EditResult;
  removeFreeTableRows(sheet: string, id: string, at: number, count?: number): EditResult;
  removeFreeTableColumns(sheet: string, id: string, at: number, count?: number): EditResult;
  /**
   * Side faces of thin walls (format v9; an API only: faces are not picked with the mouse in this step): the figure of the wall is
   * not hatched in a longitudinal section. faces are indices of the faces of the model (TopologyIndex); an empty list clears them.
   */
  setRibFaces(sheet: string, view: string, faces: number[]): EditResult & { count: number };
  setSectionHatch(sheet: string, id: string, changes: Partial<Omit<SectionHatchSpec, 'id' | 'target' | 'at' | 'part'>>): EditResult;
  setHoleTable(sheet: string, id: string, changes: HoleTableSpec): EditResult;
  undo(): EditResult & { label: string; history: HistoryInfo };
  redo(): EditResult & { label: string; history: HistoryInfo };
  sheetPicture(sheet: string): SheetPicture;
  specification(): SpecificationTable;
  exportPdf(options?: { specification?: boolean }): Uint8Array;
  exportSheet(sheet: string, format: 'pdf' | 'dxf' | 'svg'): Uint8Array;
}

export class DrawingKernel {
  info(): { occtVersion: string; liveDrawings: number; formatVersion: number; threads: number; font: { postScriptName: string; source: string } | null };
  setFont(fontBytes: Uint8Array, source?: string): { postScriptName: string; glyphs: number };
  /** Built-in material library of the kernel (the list of the part page). */
  materials(): { id: string; name: string; category: string; density: number; color: [number, number, number]; source: string; verified: boolean }[];
  /** Materials of the user or project level ('bendcore-materials' text; '' clears the level). */
  loadMaterials(level: 'user' | 'project', text: string): number;
  createFromPart(partJson: string, options?: CreateOptions): DrawingHandle;
  createFromAssembly(assemblyJson: string, options?: CreateOptions): DrawingHandle;
  load(drawingJson: string, modelJson: string): { drawing: DrawingHandle; report: UpdateReport };
}

export type DrawingModuleFactory = (options?: Record<string, unknown>) => Promise<unknown>;

export function loadDrawingKernel(factory: DrawingModuleFactory, moduleOptions?: Record<string, unknown>): Promise<DrawingKernel>;
