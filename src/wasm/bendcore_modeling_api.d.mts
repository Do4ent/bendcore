// Types of bendcore_modeling_api.mjs (docs/ui/PART_MODELING_UI.md).

import { KernelError, KernelMesh, TessellationParams, Vec3, faceOfTriangle } from './bendcore_kernel_api.mjs';
import type { ExportFormat, ExportOptions, MassProperties, LibraryMaterial, MeasureSpecWithMesh, Measurement, SectionPlane, SectionResult, MeshGeometry, MeshProperties, MeshReadReport, MeshSectionResult, MeshUnit, Vec3 } from './bendcore_kernel_api.mjs';

export type { ExportFormat, ExportOptions, MassProperties };

/** Result of PartDocument.meshStats (mm, mm^2, mm^3). */
export interface MeshExportStats {
  triangles: number;
  vertices: number;
  area: number;
  volume: number;
}

export { KernelError, faceOfTriangle };

export type ElementKind = 'face' | 'edge' | 'vertex';
export type FeatureState = 'ok' | 'warning' | 'error' | 'suppressed' | 'rolled-back';
/** "final" | "before:<id>" | "after:<id>" | "sketch:<id>" */
export type ShapeTarget = string;

export interface ParameterSpec {
  name: string;
  defaultExpression: string;
}
export interface ReferenceSlotSpec {
  name: string;
  kind: ElementKind;
  multiple: boolean;
  optional: boolean;
}
export interface OptionSpec {
  name: string;
  /** First value is the default. */
  allowed: string[];
  /** true: the value is free text (id of a source part, list of body names), `allowed[0]` is the default. */
  freeText?: boolean;
}
export interface DerivedSourceView {
  id: string;
  name: string;
  configuration: string;
  revision: number;
  error: string;
  warnings: string[];
  bodies: { name: string; volume: number; faces: number }[];
  usedBy: string[];
  mirrored: boolean;
}
export interface LinkSlotSpec {
  name: string;
  /** Accepted feature types; empty = any. */
  types: string[];
  optional: boolean;
}
export interface TableSpecInfo {
  name: string;
  /** Fixed columns; with freeColumns the table may carry any columns (names of source parameters). */
  columns: string[];
  freeColumns: boolean;
  maxRows: number;
}
/** Table of a node: cells are expressions (document variables allowed); an empty cell is "not set". */
export interface FeatureTable {
  columns: string[];
  rows: Array<Array<string | number | null>>;
}
export interface FeatureTypeSpec {
  type: string;
  parameters: ParameterSpec[];
  references: ReferenceSlotSpec[];
  options: OptionSpec[];
  links: LinkSlotSpec[];
  tables: TableSpecInfo[];
  hasSketch: boolean;
}

export interface SketchPointDef {
  x: string;
  y: string;
  fixed: boolean;
}
export interface SketchTangentDef {
  /** through point of the spline: position in its `poles` */
  index: number;
  /** direction, degrees to the sketch X axis (expression) */
  angle: string;
  /** derivative magnitude (expression); 1 = chord-length speed */
  weight: string;
}
export type SketchGeometryType =
  | 'line'
  | 'circle'
  | 'arc'
  | 'ellipse'
  | 'elliptical-arc'
  | 'bspline'
  // Sketch level 2 (docs/modeling/SKETCH.md)
  | 'interpolated-spline'
  | 'conic'
  | 'parabola'
  | 'block-instance'
  | 'derived'
  | 'text';
export interface SketchGeometryDef {
  type: SketchGeometryType;
  start: number;
  end: number;
  center: number;
  radius: string;
  counterClockwise: boolean;
  construction: boolean;
  projection: number;
  /** ellipse, elliptical-arc: focus point (major axis direction); radius is the minor radius */
  focus?: number;
  /** bspline: pole point indices, degree, distinct knots, multiplicities, weights, periodic */
  poles?: number[];
  degree?: number;
  knots?: number[];
  multiplicities?: number[];
  weights?: number[];
  periodic?: boolean;
  /** interpolated-spline: through points are `poles` */
  tangents?: SketchTangentDef[];
  /** conic, parabola: control point (apex of the end tangents) */
  control?: number;
  /** conic: weight parameter rho, 0 < rho < 1 (expression); < 0.5 ellipse, 0.5 parabola, > 0.5 hyperbola */
  rho?: string;
  /** block-instance: block number (index in SketchData.blocks), `center` is the origin point */
  block?: number;
  /** block-instance: rotation, degrees (expression) */
  angle?: string;
  /** block-instance: scale > 0 (expression) */
  scale?: string;
  /** derived: 'silhouette' | 'section' | 'offset' of the faces in the node's 'derived' references */
  derive?: string;
  sources?: number[];
  /** derived offset: distance (expression) */
  distance?: string;
  /**
   * text: the string, font name ('' = the default font), cap height, rotation (`angle`), slant, spacing, offset along the
   * base curve (expressions; degrees for angle and slant), alignments, `center` = anchor point or `base` = the number of
   * an earlier curve to run along (-1: none). Glyph curves have the numbers (entity + 1)·base + k + 1.
   */
  text?: string;
  font?: string;
  height?: string;
  slant?: string;
  spacing?: string;
  offset?: string;
  alignH?: 'left' | 'center' | 'right';
  alignV?: 'bottom' | 'middle' | 'top';
  base?: number;
}
export interface SketchConstraintDef {
  type: string;
  a: number;
  b: number;
  c: number;
  value: string;
  /** reference (driven) dimension: measured, does not drive the sketch */
  driven?: boolean;
}
/** Group of curves in its own frame (origin at local (0, 0)); instances place it. */
export interface SketchBlockDef {
  name: string;
  points: SketchPointDef[];
  geometry: SketchGeometryDef[];
}
export interface SketchData {
  blocks?: SketchBlockDef[];
  points: SketchPointDef[];
  geometry: SketchGeometryDef[];
  constraints: SketchConstraintDef[];
  regions: number[];
}

export type Expr = string | number;
export type SketchProfileTemplate =
  | { kind: 'rectangle'; x: Expr; y: Expr; width: Expr; height: Expr }
  | { kind: 'circle'; cx: Expr; cy: Expr; radius: Expr }
  | { kind: 'polygon'; points: [Expr, Expr][] }
  | { kind: 'polyline'; points: [Expr, Expr][] }
  | { kind: 'point'; x: Expr; y: Expr };

export interface GeometricSignature {
  valid: boolean;
  kind: ElementKind;
  geometry: string;
  center: Vec3;
  hasDirection: boolean;
  direction: Vec3;
  radius: number;
  size: number;
}
export interface TopoReference {
  name: string;
  kind: ElementKind;
  signature: GeometricSignature;
}

export interface ElementRecord {
  index: number;
  kind: ElementKind;
  name: string;
  origin: string;
  feature: string;
  aliases: string[];
  signature: GeometricSignature;
}

export interface ReferenceReport {
  slot: string;
  name: string;
  kind: ElementKind;
  method: 'exact' | 'history' | 'signature' | 'broken' | string;
  names: string[];
  detail: string;
}

export interface SketchResultInfo {
  dof: number;
  solverStatus: string;
  curves: number;
  regions: number;
  standalonePoints: number;
  hasFaces: boolean;
  /** 'fully-defined' | 'under-defined' | 'over-defined' */
  definition: string;
  /** redundant constraint numbers (1-based) */
  redundant: number[];
  /** per point index / per entity (id - 1): fully determined by the constraints */
  pointDefined: boolean[];
  entityDefined: boolean[];
  /** per constraint: dimension value (driven ones: measured) */
  constraintValues: number[];
  /** sketch frame in model space */
  placement: SketchPlacementInfo;
}

export interface SketchPlacementInfo {
  origin: Vec3;
  xDirection: Vec3;
  yDirection: Vec3;
  normal: Vec3;
}

/** Curve of a sketch entity at the solution (docs/ui/SKETCH_EDITOR.md). */
export interface SketchSolvedCurve {
  /** entity id (1-based) */
  entity: number;
  /** entity numbers of block instances and derived curves are (g + 1) * 1000000 + k + 1 */
  type: SketchGeometryDef['type'] | 'line' | 'circle' | 'arc' | 'ellipse' | 'elliptical-arc' | 'bspline';
  construction: boolean;
  projection: number;
  defined: boolean;
  /** x0, y0, x1, y1, ... in sketch coordinates, sampled from the OCCT curve */
  polyline: Float64Array;
  /** middle of an open curve (parameter midpoint), null for closed ones */
  midpoint: [number, number] | null;
  center?: [number, number];
  radius?: number;
}

export interface SketchProfileIssue {
  kind: string;
  entities: number[];
  location: [number, number];
  detail: string;
}

export interface SketchSolvedRegion {
  index: number;
  /** entities of the outer loop, in traversal order */
  entities: number[];
  holes: number[][];
  area: number;
  depth: number;
  material: boolean;
  selected: boolean;
  /** entity id that selects exactly this region in SketchData.regions, or null */
  selector: number | null;
  /** triangulated face in sketch coordinates (x, y, 0) */
  positions: Float32Array;
  indices: Uint32Array;
}

export interface SketchSolution {
  converged: boolean;
  status: string;
  dof: number;
  /** 'fully-defined' | 'under-defined' | 'over-defined' */
  definition: string;
  /** constraint numbers (1-based, sketch data order) */
  conflicting: number[];
  redundant: number[];
  partiallyRedundant: number[];
  placement: SketchPlacementInfo;
  points: { x: number; y: number; fixed: boolean; defined: boolean }[];
  /** points of block instances and derived curves: id (g + 1) * 1000000 + j */
  groupPoints: { id: number; x: number; y: number; defined: boolean }[];
  /** per constraint: dimension value (reference ones measured), other constraints their value */
  constraintValues: number[];
  /** per constraint: residual at the solution (0 for reference dimensions) */
  residuals: number[];
  /** a text of the sketch could not be laid out (missing font or character); the glyph curves are absent then */
  textError?: string;
  curves: SketchSolvedCurve[];
  intersections: { x: number; y: number; a: number; b: number }[];
  /** null when the sketch did not solve exactly (conflict, no convergence) or with options.lite */
  profile: {
    hasProfile: boolean;
    issues: SketchProfileIssue[];
    regions: SketchSolvedRegion[];
    error: string | null;
    /** only with options.paths: issues in the strict mode of a sweep path (crossings, branchings are errors; an open end is allowed) */
    pathIssues?: SketchProfileIssue[];
    /** only with options.paths: the error of the path builder (several chains, crossing, ...), null when the curves make a path */
    pathError?: string | null;
  } | null;
  /** the input data with free points and initial radii at the solution */
  sketch: SketchData;
}

export type SketchTool =
  | { name: 'trim' | 'extend'; entity: number; pick: [number, number] }
  | {
      name: 'offset';
      chain: number[];
      /** > 0: left of the chain direction, < 0: right */
      distance: number;
      /** also the offset on the other side (driven by the same dimension) */
      bothSides?: boolean;
      /** convex corners: extended to the intersection (default) or rounded around the corner */
      corners?: 'extend' | 'round';
      constrain?: boolean;
    }
  | { name: 'mirror'; entities: number[]; axis: number; constrain?: boolean }
  | { name: 'linear-pattern'; entities: number[]; step: [number, number]; count: number; constrain?: boolean }
  | { name: 'circular-pattern'; entities: number[]; center: number; count: number; angle: number; constrain?: boolean }
  /** Move, copy, rotate, scale entities (lines, circles, arcs, ellipses, elliptical arcs, B-splines; a spline through
   * points only moves). In place (`move`, or `copy: false`) the relations are kept by default: lengths scale with
   * `scale`, horizontal/vertical swap at 90 degrees, angle dimensions follow; with `keepRelations: false` every
   * constraint of the entities is dropped (`droppedConstraints`). Copies (`copy` tool or `copy: true`, `count` of them,
   * copy k at k times the vector / angle, factor^k) are free unless `keepRelations: true`. `points` (move, rotate, scale in
   * place): further sketch points, drawn on their own, that move with the entities. */
  | { name: 'move'; entities: number[]; vector: [number, number]; keepRelations?: boolean; points?: number[] }
  | { name: 'copy'; entities: number[]; vector: [number, number]; count?: number; keepRelations?: boolean }
  | { name: 'rotate'; entities: number[]; center: [number, number]; /** degrees, counter-clockwise */ angle: number; copy?: boolean; count?: number; keepRelations?: boolean; points?: number[] }
  | { name: 'scale'; entities: number[]; center: [number, number]; /** > 0, not 1 */ factor: number; copy?: boolean; count?: number; keepRelations?: boolean; points?: number[] }
  /** Splits a line, arc, elliptical arc or B-spline at one point (`picks` holds the point, projected onto the curve), a circle
   * or an ellipse at two points (two arcs). The pieces share the new point; a line's pieces are collinear. With `dimension`
   * the first piece gets a length dimension (the division point is then defined, otherwise it slides along the curve).
   * Errors: a point at an end or off the curve, a relation that cannot be carried over (equal length, midpoint, arc
   * length), a spline through points. */
  | { name: 'split'; entity: number; picks: [number, number][]; dimension?: boolean }
  /** Moves the sketch points `points` (indices of the sketch data) by `vector`: curves with all their points moved move as
   * a whole, the others stretch (lines, splines; an arc or ellipse needs all or none of its points). Dimensions between
   * the moved and the fixed part take the measured value; a relation that no longer holds (horizontal, coincident, ...)
   * rejects the tool unless `keepRelations` is false, which removes every constraint of the points (`droppedConstraints`). */
  | { name: 'stretch'; points: number[]; vector: [number, number]; keepRelations?: boolean }
  /** Merge two sketch points: the second moves onto the first (or onto a fixed second), then a coincident constraint joins them. */
  | { name: 'merge-points'; points: [number, number] }
  /** Repairs the defects that keep the curves from forming a profile (the sketch must be solved): curves of zero size are
   * removed, exact duplicates are reduced to one curve, free ends of different curves closer than `tolerance` are joined
   * (the end with fewer constraints moves, a coincident constraint is added). `repair` of the outcome counts them and lists
   * what is left. Texts, blocks, derived curves, projected edges, conics and splines through points are never touched.
   * `tolerance` (mm, 1e-6 ... 1): default 1e-3 of the sketch size, at most 0.1. Errors: tolerance out of range, remaining
   * constraints that disagree after the gaps are closed (the sketch is not changed). */
  | { name: 'repair-sketch'; tolerance?: number; dropDegenerate?: boolean; mergeDuplicates?: boolean; closeGaps?: boolean }
  /** Curve by an equation: y = f(x) over [t0, t1] ('cartesian', parameter `x`), x(t) and y(t) ('parametric') or r(t) with t the angle in
   * degrees ('polar'), written as fixed points and one spline through them. The expressions use the formula language (trigonometry in
   * degrees, `pi`, variables of the document); `t0`, `t1` are numbers or expressions whose values are taken once.
   * `link` (default true): when the equation uses document variables, the coordinates of the points and the end tangents are
   * written as expressions (the parameter replaced by its value in parentheses, the variables kept as names), so changing a
   * variable moves the curve at the rebuild; the number of segments stays and the deviation is not checked again.
   * `link: false`: numbers (the values of the variables are used once). `tolerance` (mm,
   * at least 1e-6, default 0.01) bounds the distance between the curve and the spline; the number of segments doubles from
   * `segments` (4...256, default 32) up to 256. `closed`: an open curve is closed by a line, a curve whose ends meet becomes one closed
   * spline. The equation is not stored: only the points (numbers or expressions) and the spline are. Errors: unparsable or unsafe expression (length, nesting,
   * characters, names), t1 <= t0, a value that is not finite, a curve that stands still, the tolerance that 256 segments cannot reach. */
  | {
      name: 'equation-curve';
      mode: 'cartesian' | 'parametric' | 'polar';
      x?: string;
      y?: string;
      r?: string;
      t0: number | string;
      t1: number | string;
      tolerance?: number;
      segments?: number;
      closed?: boolean;
      link?: boolean;
    }
  | { name: 'fillet'; a: number; b: number; radius: number }
  | { name: 'chamfer'; a: number; b: number; d1: number; d2: number }
  /** regular polygon about a construction circle; inscribed: radius = circumradius, rotation = angle of the first vertex;
   * circumscribed: radius = inradius, rotation = angle of the normal of the first side */
  | { name: 'polygon'; sides: number; center: [number, number]; radius: number; rotation?: number; kind?: 'inscribed' | 'circumscribed'; constrain?: boolean }
  /** adds the constraints that hold in the current geometry (coincident, horizontal, vertical, parallel,
   * perpendicular, collinear, equal, concentric, tangent, midpoint, point on a curve) */
  | { name: 'auto-constrain'; tolerance?: number; angle?: number }
  /** adds driving dimensions until the sketch is fully defined (creates a fixed origin point when needed) */
  | { name: 'auto-dimension'; max?: number }
  /** moves the entities into a new block and puts an instance at the origin (default: the first point) */
  | { name: 'make-block'; entities: number[]; blockName: string; origin?: [number, number] }
  | { name: 'insert-block'; block: number; at: [number, number]; angle?: number; scale?: number }
  /** replaces a block instance by plain entities at the solved positions */
  | { name: 'explode-block'; entity: number };

export interface SketchEditOutcome {
  sketch: SketchData;
  /** entity ids in the new data */
  created: number[];
  modified: number[];
  /** entity ids of the input data */
  removed: number[];
  /** new point indices and constraint numbers in the new data */
  points: number[];
  constraints: number[];
  /** offset: number of the offset dimension ('offset-distance' constraint) */
  dimension?: number;
  /** auto-constrain, auto-dimension: degrees of freedom and definition after the tool; added constraints by kind */
  dof?: number;
  definition?: string;
  kinds?: { kind: string; count: number }[];
  /** make-block, insert-block, explode-block */
  block?: number;
  /** make-block, move, copy, rotate, scale, stretch, repair-sketch: constraints removed from the sketch */
  droppedConstraints?: number;
  /** repair-sketch: what was repaired and what is left */
  repair?: SketchRepairReport;
  /** equation-curve: the sampling that was written */
  equation?: SketchEquationReport;
}

export interface SketchEquationReport {
  mode: 'cartesian' | 'parametric' | 'polar';
  /** segments of the final sampling (the spline passes through segments + 1 points, one less when it closes on itself) */
  segments: number;
  /** largest checked distance between the analytic curve and the spline, mm */
  deviation: number;
  /** length of the spline, mm */
  length: number;
  /** 'curve': the ends met and the spline is closed on itself; 'line': a line closes the open curve; 'none': left open */
  closed: 'curve' | 'line' | 'none';
  /** the points and the end tangents are expressions of the document variables `variables` (E5b) */
  linked: boolean;
  /** document variables the equation uses, sorted (the parameter is not one); filled also when `link` is false */
  variables: string[];
}

export interface SketchRepairReport {
  /** curves of zero size removed */
  degenerate: number;
  /** duplicate curves removed */
  merged: number;
  /** gaps closed */
  closed: number;
  /** the tolerance that was used, mm */
  tolerance: number;
  /** profile problems of the repaired sketch (kind as in the profile issues, entity ids of the new data, place) */
  remaining: { kind: string; entities: number[]; x: number; y: number }[];
  /** gaps that were found but not closed, with the reason (kernel text) */
  notes: string[];
}

export interface SketchDeriveOutcome {
  sketch: SketchData;
  /** entity id of the new derived group */
  created: number[];
  /** number of references in the node's 'derived' slot */
  references: number;
}

export interface SketchProjectOutcome {
  sketch: SketchData;
  /** entity ids of the projected curves */
  created: number[];
  /** edge indices that project to a point (skipped) */
  skipped: number[];
  /** number of references in the node's 'projected' slot */
  references: number;
}

/** Point of a 3D sketch: expressions in mm; attach 'vertex' | 'edge' | 'face' refers to the slot vertices | edges | faces. */
export interface Sketch3DPoint {
  x: string;
  y: string;
  z: string;
  attach?: '' | 'vertex' | 'edge' | 'face';
  ref?: number;
  /** edge, not sliding: fraction of the edge length (0..1) */
  param?: string;
  slide?: boolean;
}

export interface Sketch3DGeometry {
  type: 'line' | 'arc3' | 'arcCenter' | 'spline';
  points: number[];
  construction?: boolean;
  large?: boolean;
}

export type Sketch3DConstraintType =
  | 'coincident' | 'fix' | 'parallelAxis' | 'parallel' | 'perpendicular' | 'pointOnCurve' | 'tangent'
  | 'equalLength' | 'distance' | 'length' | 'angle' | 'radius';

export interface Sketch3DConstraint {
  type: Sketch3DConstraintType;
  a: number;
  b: number;
  value: string;
  driven?: boolean;
  name?: string;
}

export interface Sketch3DData {
  points: Sketch3DPoint[];
  geometry: Sketch3DGeometry[];
  constraints: Sketch3DConstraint[];
}

export interface Sketch3DSolution {
  status: 'solved' | 'conflicting' | 'notConverged' | 'invalid';
  definition: 'fully-defined' | 'under-defined' | 'over-defined';
  dof: number;
  message: string;
  points: Vec3[];
  pointDefined: boolean[];
  geometryDefined: boolean[];
  constraintNames: string[];
  conflicting: number[];
  redundant: number[];
  constraintValues: number[];
  constraintResiduals: number[];
  /** solveSketch3D only: one polyline per curve (null: the curve cannot be built) */
  polylines?: (Vec3[] | null)[];
}

/** A row of the cut list of a frame (docs/modeling/FRAMES.md). Lengths in mm, angles in degrees, masses in kg. */
export interface CutListRow {
  position: number;
  standard: string;
  designation: string;
  length: number;
  angle1: number;
  angle2: number;
  endKind1: 'square' | 'miter' | 'butt' | 'overlap' | 'trim';
  endKind2: 'square' | 'miter' | 'butt' | 'overlap' | 'trim';
  quantity: number;
  massEach: number;
  massTotal: number;
  segments: number[];
  bodies: string[];
  /** 'member' for profiles; 'EndCap', 'Gusset', 'Plate' for the weldment parts (stage C2b; `standard` holds the kind). */
  kind: 'member' | 'EndCap' | 'Gusset' | 'Plate';
}

/** A weldment part: end cap, gusset or plate (docs/modeling/FRAMES.md section 8). */
export interface WeldPartView {
  kind: 'EndCap' | 'Gusset' | 'Plate';
  bodyName: string;
  host: string;
  host2: string;
  size: string;
  thickness: number;
  area: number;
  volume: number;
  mass: number;
}

/** A weld seam (docs/modeling/FRAMES.md section 9). standardText and sizeText are the text of the mark by GOST 2.312. */
export interface WeldSeamView {
  name: string;
  kind: 'cosmetic' | 'fillet';
  standard: string;
  designation: string;
  bodyA: string;
  bodyB: string;
  leg: number;
  length: number;
  dashLength: number;
  pitch: number;
  pattern: 'chain' | 'staggered';
  contour: boolean;
  field: boolean;
  visible: boolean;
  volume: number;
  mass: number;
  edgeCount: number;
  anchor: Vec3;
  standardText: string;
  sizeText: string;
  segments: [Vec3, Vec3][];
  bodies: string[];
}

export interface FrameMemberView {
  segment: number;
  position: number;
  index: number;
  bodyName: string;
  standard: string;
  designation: string;
  length: number;
  axisLength: number;
  angle1: number;
  angle2: number;
  endKind1: string;
  endKind2: string;
  area: number;
  massPerMeter: number;
  tableMassPerMeter: number;
  mass: number;
  origin: Vec3;
  direction: Vec3;
}

export type MeshSurfaceKind = 'plane' | 'cylinder' | 'sphere' | 'cone';

/** A region of facets recognised as an analytic surface. Lengths in mm, angles in radians. */
export interface MeshRegionView {
  index: number;
  kind: MeshSurfaceKind;
  triangles: number;
  area: number;
  /** plane: a point; cylinder: a point of the axis; sphere: the centre; cone: the apex */
  origin: Vec3;
  /** plane: the normal; cylinder and cone: the axis */
  axis: Vec3;
  radius: number;
  halfAngle: number;
  maxError: number;
  rmsError: number;
  /** an analytic face was made of the region (else it stays facets) */
  built: boolean;
}

export interface MeshNodeResultView {
  mesh: string;
  fitted: boolean;
  closed: boolean;
  triangles: number;
  skipped: number;
  faces: number;
  shells: number;
  nonManifoldEdges: number;
  freeEdges: { a: Vec3; b: Vec3 }[];
  regions: MeshRegionView[];
  tolerance: number;
  facets: number;
  warnings: string[];
}

export interface FrameView {
  members: FrameMemberView[];
  rows: CutListRow[];
  parts: WeldPartView[];
  welds: WeldSeamView[];
  warnings: string[];
}

export interface FrameProfileSize {
  designation: string;
  /** Theoretical mass of a metre from the table, kg/m (0: the table gives none). */
  tableMass: number;
  /** Section area computed from the dimensions, mm^2. */
  area: number;
  /** Mass of a metre computed from the section at 7850 kg/m^3. */
  massPerMeter: number;
}

export interface FrameProfileStandard {
  id: string;
  title: string;
  source: string;
  kind: 'equalAngle' | 'unequalAngle' | 'channel' | 'ibeam' | 'rectHollow' | 'pipe' | 'flatBar' | 'roundBar';
  verified: boolean;
  sizes: FrameProfileSize[];
}

export interface FrameProfileLibrary {
  standards: FrameProfileStandard[];
  anchors: string[];
}

export interface FeatureView {
  index: number;
  id: string;
  type: string;
  label: string;
  suppressed: boolean;
  state: FeatureState;
  /** -1 for a feature that makes an opposite-hand (mirror) part, otherwise 1. */
  orientation: number;
  messages: string[];
  parameters: Record<string, string>;
  values: Record<string, number>;
  options: Record<string, string>;
  links: Record<string, string>;
  references: Record<string, TopoReference[]>;
  tables: Record<string, { columns: string[]; rows: string[][] }>;
  referenceReports: ReferenceReport[];
  hasBody: boolean;
  sketch?: SketchData;
  sketchResult?: SketchResultInfo;
  datum?: DatumView;
  curve?: CurveView;
  /** Frame and TrimExtendMember nodes: the members and the cut list. */
  frame?: FrameView;
  /** MeshToBody, MeshFitSurfaces and MeshBoolean nodes: the check of the body, the recognised regions (docs/modeling/MESH_TO_BREP.md). */
  meshResult?: MeshNodeResultView;
  /** Sketch3D node: the data and the solution of the last rebuild. */
  sketch3d?: Sketch3DData;
  sketch3dResult?: Sketch3DSolution;
}

/**
 * Result of a curve node (Helix, CurveThroughPoints, ProjectedCurve, IntersectionCurve, CompositeCurve,
 * EquationCurve; docs/modeling/CURVES_LEVEL2.md): the curve as polylines (one per connected part)
 * with the chord deviation 2e-4 of the length.
 */
export interface CurveView {
  kind: 'helix' | 'spiral' | 'points' | 'projection' | 'intersection' | 'composite' | 'equation' | 'sketch3d' | 'wrap';
  /** wrap: kind of the mapping ('plane', 'cylinder', 'cone', 'extrusion', 'projected'), number of wrapped regions, their area, mm^2 */
  surface?: string;
  regions?: number;
  area?: number;
  /** Sketch3D: degrees of freedom of the sketch */
  dof?: number;
  /** mm */
  length: number;
  closed: boolean;
  components: number;
  /** equation curve: the largest checked deviation from the equation, mm */
  deviation: number;
  /** helix and spiral: the axis */
  axisOrigin?: Vec3;
  axisDirection?: Vec3;
  polylines: Vec3[][];
}

/** Result of a datum node; a coordinate system also reports its XY plane, Z axis and origin. */
export interface DatumView {
  planeOrigin?: Vec3;
  planeNormal?: Vec3;
  axisOrigin?: Vec3;
  axisDirection?: Vec3;
  point?: Vec3;
  csys?: { origin: Vec3; x: Vec3; y: Vec3; z: Vec3 };
}

/** Mesh of a part target: the kernel mesh plus vertex positions (xyz triples, index = element index). */
export interface RecognizedElement {
  id: string;
  kind: 'hole' | 'fillet' | 'chamfer' | 'boss';
  faces: string[];
  diameter: number;
  depth: number;
  through: boolean;
  bottom: 'none' | 'flat' | 'cone' | '';
  radius: number;
  length: number;
  distance1: number;
  distance2: number;
  convex: boolean;
  editType: string;
}

export interface PartMesh extends KernelMesh {
  vertices: Float32Array;
  /** Surface body of every face / edge (0xFFFFFFFF: none), in the order of PartDocument.surfaceBodies(). */
  faceSurfaces?: Uint32Array;
  edgeSurfaces?: Uint32Array;
}

/** Surface body of a part: a free shell or face (docs/modeling/SURFACES.md). */
export interface SurfaceBodyInfo {
  name: string;
  /** mm^2 */
  area: number;
  faces: number;
  /** edges that one face bounds; 0: a closed shell */
  freeEdges: number;
  closed: boolean;
  visible: boolean;
}

export interface FeatureSpecInput {
  type: string;
  id?: string;
  label?: string;
  parameters?: Record<string, Expr>;
  options?: Record<string, string>;
  links?: Record<string, string>;
  references?: Record<string, TopoReference[]>;
  tables?: Record<string, FeatureTable>;
  sketch?: SketchData;
  sketch3d?: Sketch3DData;
  suppressed?: boolean;
}

export interface FeatureEdits {
  label?: string;
  parameters?: Record<string, Expr>;
  options?: Record<string, string>;
  links?: Record<string, string>;
  references?: Record<string, TopoReference[]>;
  tables?: Record<string, FeatureTable>;
  sketch?: SketchData;
  sketch3d?: Sketch3DData;
  suppressed?: boolean;
}

export interface RuleViolation {
  id: string;
  severity: 'error' | 'warning';
  /** Russian text of the rule (the English one when there is none). */
  message: string;
  /** English text of the rule (the Russian one when there is none). */
  messageEn: string;
  condition: string;
  /** Values of the variables of the condition, or why it could not be evaluated. */
  detail: string;
  /** English line for a log: "rule 'R' violated: ... (condition; detail)". */
  text: string;
}

export interface RebuildReport {
  recomputed: string[];
  reused: string[];
  fromCache: string[];
  failed: string[];
  /** false: a rule of severity 'error' is violated, the rebuild is not accepted. */
  rulesOk: boolean;
  violations: RuleViolation[];
}

export type MeasureQuantity = 'mass' | 'volume' | 'area' | 'distance';

export interface MeasureVariableSpec {
  name: string;
  quantity: MeasureQuantity;
  /** Feature the result of which is measured; '' or absent: the final shape. */
  after?: string;
  /** distance: references to elements of that shape */
  a?: TopoReference;
  b?: TopoReference;
}

export interface MeasureVariableView {
  name: string;
  quantity: MeasureQuantity;
  after: string;
  a: TopoReference | null;
  b: TopoReference | null;
  /** kg, mm3, mm2, mm */
  unit: string;
  value: number | null;
  error: string;
  /** Feature whose result was measured at the last rebuild. */
  measuredAfter: string;
}

export interface RuleSpec {
  id: string;
  condition: Expr;
  /** Russian message */
  message?: string;
  /** English message */
  messageEn?: string;
  severity?: 'error' | 'warning';
}

export interface RuleView {
  id: string;
  condition: string;
  message: string;
  messageEn: string;
  severity: 'error' | 'warning';
  satisfied: boolean;
  value: number | null;
  error: string;
}

export interface ProjectVariableSpec {
  name: string;
  expression: Expr;
  comment?: string;
}

export interface ProjectVariableSetSpec {
  name: string;
  revision?: number;
  variables: ProjectVariableSpec[];
}

export interface ProjectVariableView {
  name: string;
  expression: string;
  comment: string;
  value: number | null;
  error: string;
  /** a local variable of the same name wins (part view only) */
  overridden?: boolean;
}

export interface ProjectVariableSetView {
  name: string;
  revision: number;
  variables: ProjectVariableView[];
}

export interface PartProjectVariables extends ProjectVariableSetView {
  /** published set name or file path */
  source: string;
}

export interface ProjectVariablesUpdate {
  revision: number;
  /** handles of the parts that were updated and rebuilt */
  updated: number[];
  failed: { handle: number; message: string }[];
}

export interface TransactionInfo {
  name: string;
  edits: number;
}

export interface DocumentState {
  size: number;
  rollback: number | null;
  canUndo: boolean;
  canRedo: boolean;
  /** -1 for a mirror part (opposite-hand execution, GOST 2.113), otherwise 1. */
  orientation: number;
  inTransaction: boolean;
  undoHistory: TransactionInfo[];
  redoHistory: TransactionInfo[];
}

export interface VariableView {
  name: string;
  expression: string;
  value: number | null;
  error: string | null;
}

export interface PartProperties {
  counts: { solids: number; faces: number; edges: number; vertices: number };
  /** Number of surface bodies (free shells and faces; docs/modeling/SURFACES.md). */
  surfaceBodies: number;
  volume: number | null;
  centerOfMass: Vec3 | null;
  /** kg, when a density was given and the target has solids. */
  mass: number | null;
  area: number | null;
  boundingBox: { min: Vec3; max: Vec3 } | null;
}

export type ConfigurationColumnKind = 'variable' | 'suppression' | 'material';

export interface ConfigurationColumn {
  kind: ConfigurationColumnKind;
  /** Variable name or feature id; '' for the material column. */
  target: string;
  /** CSV header: "W", "suppress:Hole", "material". */
  title?: string;
}

export interface ConfigurationRow {
  designation: string;
  /** Designation with the first row's designation for a suffix "-01". */
  fullDesignation?: string;
  name: string;
  /** One per column; '' — base value of the document. */
  cells: string[];
}

export interface ConfigurationTable {
  columns: ConfigurationColumn[];
  rows: ConfigurationRow[];
  /** Designation of the active configuration; '' — base values. */
  active: string;
  /** Material id of the active configuration ('' — none). */
  material?: string;
}

export interface ConfigurationCheck {
  designation: string;
  fullDesignation: string;
  ok: boolean;
  problems: string[];
  volume: number | null;
}

export interface PartMaterial {
  /** Id of a kernel library material (ModelingKernel.materials()) or any id for a custom density. */
  id: string;
  /** kg/m^3 */
  density: number;
}

export type { LibraryMaterial, MeasureSpec, MeasureSpecWithMesh, MeshPointElement, Measurement, SectionPlane, SectionResult, MeshGeometry, MeshProperties, MeshReadReport, MeshSectionResult, MeshUnit } from './bendcore_kernel_api.mjs';

/** Reference mesh of a part (docs/modeling/PART_DOCUMENT.md, "Справочная сетка"). */
export interface PartMeshInfo {
  id: string;
  label: string;
  fileName: string;
  format: 'stl' | '3mf' | 'obj';
  /** size of the embedded file */
  bytes: number;
  unit: MeshUnit;
  /** degrees about X, then Y, then Z */
  rotation: Vec3;
  /** mm */
  translation: Vec3;
  visible: boolean;
  opacity: number;
  report: MeshReadReport;
  /** of the placed mesh, part mm */
  properties: MeshProperties;
}
export interface PartMeshSpec {
  fileName: string;
  data: Uint8Array;
  format?: 'stl' | '3mf';
  label?: string;
  unit?: MeshUnit;
  rotation?: Vec3;
  translation?: Vec3;
  visible?: boolean;
  opacity?: number;
}
export interface PartMeshEdits {
  label?: string;
  unit?: MeshUnit;
  rotation?: Vec3;
  translation?: Vec3;
  visible?: boolean;
  opacity?: number;
}

/** Saved section of a part (docs/ui/KERNEL_VIEWPORT.md, "Сохранённые сечения и измерения"). */
export type SavedSectionPlane = 'X' | 'Y' | 'Z' | 'datum';
export interface SavedSectionInfo {
  id: string;
  name: string;
  plane: SavedSectionPlane;
  /** datum plane feature (plane === 'datum') */
  datum: string;
  /** mm: the plane X/Y/Z = offset, or the datum plane moved along its normal */
  offset: number;
  /** keep the other side */
  flip: boolean;
  /** the model is cut at the plane */
  visible: boolean;
  /** the datum plane is gone; reason says why */
  dangling: boolean;
  reason: string;
  /** cutting plane in part mm (flip applied); zero vectors when dangling */
  origin: Vec3;
  normal: Vec3;
}
export interface SavedSectionSpec {
  name?: string;
  plane?: SavedSectionPlane;
  datum?: string;
  offset?: number;
  flip?: boolean;
  visible?: boolean;
}
export type SavedMeasurementType = 'distance' | 'angle' | 'radius' | 'area' | 'length';
export interface SavedMeasurementElement {
  kind: 'face' | 'edge';
  /** current name of the element, or the stored one when dangling */
  name: string;
  /** index in the final shape; null when dangling */
  index: number | null;
}
/** Mate reference of the part (A1b): a name on an element of the final shape. */
export interface MateReferenceInfo {
  id: string;
  name: string;
  use: 'auto' | 'axis' | 'point';
  kind: 'face' | 'edge' | 'vertex';
  dangling: boolean;
  reason: string;
  elementName: string;
  /** Index in the final shape; null when dangling. */
  index: number | null;
}

export interface MateReferenceSpec {
  name: string;
  kind: 'face' | 'edge' | 'vertex';
  index: number;
  use?: 'auto' | 'axis' | 'point';
}

export interface SavedMeasurementInfo {
  id: string;
  label: string;
  type: SavedMeasurementType;
  unit: 'mm' | 'mm2' | 'deg';
  /** current value; the last one found when dangling */
  value: number;
  /** radius only */
  diameter: number;
  dangling: boolean;
  reason: string;
  /** what to draw, part mm (empty when dangling) */
  points: Vec3[];
  a: SavedMeasurementElement;
  b: SavedMeasurementElement | null;
}
export interface SavedMeasurementSpec {
  type: SavedMeasurementType;
  a: { kind: 'face' | 'edge'; index: number };
  b?: { kind: 'face' | 'edge'; index: number };
  label?: string;
}

/** Geometry analysis (docs/modeling/ANALYSIS_LEVEL2.md, B6). */
export type AnalysisKind = 'draft' | 'thickness' | 'curvature' | 'comb' | 'zebra' | 'check' | 'compare' | 'undercut';
export interface AnalysisSpec {
  kind: AnalysisKind;
  name?: string;
  /** names per kind: see the document; an unknown name is refused */
  numbers?: Record<string, number>;
  /** target (final | before:<id> | after:<id>), direction (axis | vector | face | edge | datum), axis ("+Z"), datum, against, quantity, mode */
  texts?: Record<string, string>;
  /** faces or edges (indices of the target shape): direction, faces to analyse, edges of the comb */
  elements?: { kind: 'face' | 'edge'; index: number }[];
}
export interface SavedAnalysisInfo {
  id: string;
  name: string;
  kind: AnalysisKind;
  numbers: Record<string, number>;
  texts: Record<string, string>;
  elements: { kind: 'face' | 'edge'; name: string; index: number | null }[];
  dangling: boolean;
  reason: string;
}
/** Mesh of an analysis result: the values are per vertex of this mesh. */
export interface AnalysisMesh {
  positions: Float32Array;
  normals: Float32Array;
  indices: Uint32Array;
  /** triples face, first index, index count */
  faceSpans: Uint32Array;
  vertexFace: Uint32Array;
}
export type DraftClassName = 'positive' | 'insufficient' | 'negative' | 'vertical' | 'straddle';
export interface DraftAnalysis {
  kind: 'draft';
  mesh: AnalysisMesh;
  /** degrees per vertex */
  angle: Float32Array;
  /** 0 positive, 1 insufficient, 2 negative, 3 vertical, 4 straddle */
  vertexClass: Uint8Array;
  faces: { face: number; minAngle: number; maxAngle: number; area: number; class: DraftClassName }[];
  faceCount: Record<DraftClassName, number>;
  area: Record<DraftClassName, number>;
}
export interface ThicknessAnalysis {
  kind: 'thickness';
  mesh: AnalysisMesh;
  /** mm per vertex, NaN: no hit or not analysed */
  thickness: Float32Array;
  min: number | null;
  max: number | null;
  mean: number | null;
  minPoint: Vec3;
  maxPoint: Vec3;
  analysed: number;
  thin: number;
  thick: number;
  thinFaces: Uint32Array;
  thickFaces: Uint32Array;
}
export interface CurvatureAnalysis {
  kind: 'curvature';
  mesh: AnalysisMesh;
  /** 1/mm^2 and 1/mm per vertex, NaN where not defined */
  gaussian: Float32Array;
  mean: Float32Array;
  minGaussian: number | null;
  maxGaussian: number | null;
  minMean: number | null;
  maxMean: number | null;
}
export interface CombAnalysis {
  kind: 'comb';
  /** hairs: base xyz, tip xyz per hair */
  edges: { edge: number; hairs: Float32Array; curvature: Float32Array; minRadius: number | null; maxCurvature: number }[];
  maxCurvature: number;
}
export type CheckCategoryName = 'invalid' | 'smallEdge' | 'smallFace' | 'freeEdge' | 'gap' | 'selfIntersection';
export interface CheckFinding {
  category: CheckCategoryName;
  kind: string;
  faces: Uint32Array;
  edges: Uint32Array;
  vertices: Uint32Array;
  /** length, area or gap width; null when not measured */
  value: number | null;
  status: string;
  point: Vec3;
}
export interface CheckAnalysis {
  kind: 'check';
  valid: boolean;
  freeBoundWires: number;
  items: CheckFinding[];
  counts: Record<CheckCategoryName, number>;
}
export interface CompareAnalysis {
  kind: 'compare';
  mesh: AnalysisMesh;
  /** mm per vertex, signed when the reference is a solid (positive outside it) */
  deviation: Float32Array;
  max: number;
  mean: number;
  rms: number;
  minSigned: number;
  maxSigned: number;
  maxPoint: Vec3;
  signed: boolean;
  reverseMax: number | null;
  histogram: Uint32Array;
}
export interface UndercutAnalysis {
  kind: 'undercut';
  mesh: AnalysisMesh;
  /** 0..1 per vertex */
  blocked: Float32Array;
  faces: { face: number; blockedRatio: number; blockDistance: number; boxMin: Vec3; boxMax: Vec3 }[];
  blockedArea: number;
  boxMin: Vec3;
  boxMax: Vec3;
}
export type AnalysisResult =
  | DraftAnalysis
  | ThicknessAnalysis
  | CurvatureAnalysis
  | CombAnalysis
  | CheckAnalysis
  | CompareAnalysis
  | UndercutAnalysis
  | { kind: 'zebra' };

/** Result of the check before the mould split: face indices of the checked target. */
export interface MoldCheck {
  lowDraft: { face: number; area: number; minAngle: number; maxAngle: number }[];
  undercuts: { face: number; area: number; blockedRatio: number; blockDistance: number }[];
  lowDraftArea: number;
  undercutArea: number;
}

export class PartDocumentHandle {
  readonly handle: number;
  readonly disposed: boolean;
  dispose(): void;
  /** material: written as the top-level field "material" of the file (kg/m^3). */
  save(options?: { includeCache?: boolean; material?: PartMaterial }): string;
  configurations(): ConfigurationTable;
  /** Document properties (designation, name, material, developer, organization, note). */
  sheetMetal(): SheetMetalSettings | null;
  setSheetMetal(settings: Partial<SheetMetalSettings> | null): void;
  flatPattern(options?: { fixedFace?: TopoReference }): FlatPatternView;
  documentProperties(): PartDocumentProperties;
  setDocumentProperties(properties: Partial<Omit<PartDocumentProperties, 'effective'>>): void;
  setConfigurations(table: { columns: ConfigurationColumn[]; rows: ConfigurationRow[]; active?: string }): void;
  setConfigurationCell(row: number, column: number, value: Expr): void;
  addConfigurationColumn(column: ConfigurationColumn): void;
  activateConfiguration(designation: string): void;
  checkConfigurations(): ConfigurationCheck[];
  exportConfigurationsCsv(options?: { decimal?: '.' | ','; bom?: boolean }): string;
  /** Cut list of a frame node (empty id: the last one). */
  cutList(id?: string): CutListRow[];
  /** Weld seams of a frame node (empty id: the last one). */
  weldList(id?: string): WeldSeamView[];
  /** The cut list as CSV; with the byte order mark by default. */
  exportCutListCsv(id?: string, options?: { bom?: boolean }): string;
  importConfigurationsCsv(text: string): void;
  exportConfigurationsXlsx(): Uint8Array;
  importConfigurationsXlsx(bytes: Uint8Array): void;
  measureVariables(): MeasureVariableView[];
  setMeasureVariable(spec: MeasureVariableSpec): void;
  removeMeasureVariable(name: string): void;
  rules(): RuleView[];
  setRule(rule: RuleSpec): void;
  removeRule(id: string): void;
  violations(): RuleViolation[];
  /** A published set by name, or a set given as an object (then `source` names it). */
  attachProjectVariables(setOrName: string | ProjectVariableSetSpec, source?: string): void;
  detachProjectVariables(): void;
  projectVariables(): PartProjectVariables | null;
  syncProjectVariables(): boolean;
  variables(): VariableView[];
  setVariable(name: string, expression: Expr): void;
  removeVariable(name: string): void;
  features(): FeatureView[];
  feature(id: string): FeatureView;
  state(): DocumentState;
  addFeature(spec: FeatureSpecInput, position?: number | null): string;
  editFeature(id: string, edits: FeatureEdits): void;
  removeFeature(id: string): void;
  moveFeature(id: string, index: number): void;
  setSuppressed(id: string, suppressed: boolean): void;
  setRollback(position: number | null): void;
  beginTransaction(name: string): void;
  commitTransaction(): void;
  abortTransaction(): void;
  undo(): RebuildReport;
  redo(): RebuildReport;
  rebuild(): RebuildReport;
  makeReference(target: ShapeTarget, kind: ElementKind, index: number): TopoReference;
  element(target: ShapeTarget, kind: ElementKind, index: number): ElementRecord;
  /** 'tangentChain': edge indices → with the edges continuing them smoothly; 'faceEdges': face indices → their edges. */
  expandEdges(target: ShapeTarget, mode: 'tangentChain' | 'faceEdges', indices: number[]): number[];
  tessellate(target?: ShapeTarget, params?: TessellationParams): PartMesh;
  properties(target?: ShapeTarget, density?: number | null): PartProperties;
  surfaceBodies(): SurfaceBodyInfo[];
  /** Holes, fillets, chamfers and bosses recognised in the shape before node `beforeId` (default: the final shape). */
  recognizedElements(beforeId?: string): RecognizedElement[];
  /** Adds the editable node of a recognised element; returns its id. */
  convertRecognized(elementId: string): string;
  /** Adds an ImportBody node from the bytes of a STEP / IGES / BRep file; returns its id. */
  importBody(bytes: Uint8Array, format?: 'step' | 'iges' | 'brep', id?: string): string;
  setSurfaceVisible(name: string, visible: boolean): void;
  /** Pairs of parallel faces of thin walls for the mid surface (face indices in the target, distance in mm). */
  findMidPairs(target: ShapeTarget, threshold: number, bodyFaces?: number[]): { first: number; second: number; thickness: number }[];
  /** Check before the mould split: low draft faces and undercuts for the pull direction [x, y, z] (docs/modeling/MOLDS.md). */
  moldCheck(target: ShapeTarget, pull: [number, number, number], thresholdDeg: number, bothSides?: boolean): MoldCheck;
  /** Indices of the elements with these names (-1: none). */
  findElements(target: ShapeTarget, kind: ElementKind, names: string[]): number[];
  exportFile(format: ExportFormat, options?: ExportOptions, target?: ShapeTarget): Uint8Array;
  /** Size of the mesh export with these deflections: triangles, vertices, mesh area and volume. */
  meshStats(options?: ExportOptions, target?: ShapeTarget): MeshExportStats;
  massProperties(density: number, target?: ShapeTarget): MassProperties;
  /** Measurement between elements of the target (kernel indices); mm and degrees. */
  measure(spec: MeasureSpecWithMesh, target?: ShapeTarget): Measurement;
  /** Section of the target by a plane: area (mm^2) and contour polylines (xyz triples). */
  section(plane: SectionPlane, target?: ShapeTarget, deflection?: number): SectionResult;
  meshes(): PartMeshInfo[];
  addMesh(spec: PartMeshSpec): string;
  removeMesh(id: string): void;
  derivedSources(): DerivedSourceView[];
  addDerivedSource(spec: { name: string; json: string; configuration?: string }): string;
  updateDerivedSource(id: string, json: string): boolean;
  setDerivedSourceConfiguration(id: string, configuration: string): void;
  removeDerivedSource(id: string): void;
  saveBodiesAsPart(bodyNames: string[], name: string): PartDocumentHandle;
  saveBodiesAsPartText(bodyNames: string[], name: string, options?: { includeCache?: boolean }): string;
  editMesh(id: string, edits: PartMeshEdits): void;
  meshGeometry(id: string): MeshGeometry;
  meshSection(id: string, plane: SectionPlane): MeshSectionResult;
  meshSectionSketch(id: string, plane: 'XY' | 'XZ' | 'YZ', offset: number): string;
  /** Facets of a region of a built mesh node (triangle indices of the placed mesh). */
  meshRegionTriangles(nodeId: string, region: number): Uint32Array;
  meshRegionArea(nodeId: string, region: number): number;
  /** The cut of a placed mesh by a plane as a new reference mesh; returns its id. */
  clipMesh(id: string, plane: SectionPlane, cap?: boolean, newId?: string): string;
  meshPointDistance(id: string, point: Vec3): number;
  meshDistance(a: string, b: string): number;
  sections(): SavedSectionInfo[];
  addSection(spec: SavedSectionSpec): string;
  editSection(id: string, edits: SavedSectionSpec): void;
  removeSection(id: string): void;
  measurements(): SavedMeasurementInfo[];
  addMeasurement(spec: SavedMeasurementSpec): string;
  mateReferences(): MateReferenceInfo[];
  addMateReference(spec: MateReferenceSpec): string;
  editMateReference(id: string, edits: { name?: string; use?: 'auto' | 'axis' | 'point' }): void;
  removeMateReference(id: string): void;
  analyses(): SavedAnalysisInfo[];
  addAnalysis(spec: AnalysisSpec): string;
  editAnalysis(id: string, edits: Partial<AnalysisSpec>): void;
  removeAnalysis(id: string): void;
  /** Runs an analysis without changing the model; `spec` is a spec or the id of a saved analysis. */
  runAnalysis(spec: AnalysisSpec | string, options?: { referenceBrep?: string; referenceStep?: string }): AnalysisResult;
  removeMeasurement(id: string): void;
  setMeasurementLabel(id: string, label: string): void;
  /** 3D sketch for the editor: references { vertices, edges, faces } resolved before node `beforeId` (null: final body). */
  solveSketch3D(sketch3d: Sketch3DData, references?: { vertices?: TopoReference[]; edges?: TopoReference[]; faces?: TopoReference[] }, beforeId?: string | null): Sketch3DSolution;
  solveSketch(featureId: string, sketch: SketchData, options?: { drag?: { point: number; x: number; y: number }; lite?: boolean; paths?: boolean }): SketchSolution;
  editSketch(featureId: string, sketch: SketchData, tool: SketchTool): SketchEditOutcome;
  /** Adds curves derived from faces of the body the sketch is drawn on: silhouette (seen along the sketch normal),
   * section by the sketch plane, offset of the outer boundary of one face (distance expression). The curves appear
   * when the node is rebuilt. */
  deriveSketch(
    featureId: string,
    sketch: SketchData,
    spec: { mode: 'silhouette' | 'section' | 'offset'; faces: number[]; distance?: string; /** default true */ construction?: boolean },
  ): SketchDeriveOutcome;
  projectToSketch(
    featureId: string,
    sketch: SketchData,
    elements: { kind: 'edge' | 'face'; index: number }[],
    options?: { construction?: boolean },
  ): SketchProjectOutcome;
}

export interface DxfSketchOptions {
  /** layer names to import (case-insensitive); default: every layer that is neither frozen nor off */
  layers?: string[];
  /** $INSUNITS code to use instead of the file's (required when the file has none) */
  units?: number;
  /** $INSUNITS code used only when the file has none */
  defaultUnits?: number;
  /** mm; end points closer than this become one sketch point (default 0.001) */
  tolerance?: number;
  /** imported points are fixed */
  fixed?: boolean;
  /** also import paper-space entities */
  paperSpace?: boolean;
  /** sketch data the imported geometry is appended to */
  into?: SketchData;
}

export interface DxfLayerInfo {
  name: string;
  color: number;
  frozen: boolean;
  off: boolean;
  /** supported curves of the layer (model space unless paperSpace) */
  curves: number;
  selected: boolean;
}

export interface DxfSketchImport {
  sketch: SketchData;
  layers: DxfLayerInfo[];
  version: string;
  /** $INSUNITS of the file (0: none) */
  fileUnits: number;
  /** units used */
  units: number;
  mmPerUnit: number;
  tolerance: number;
  /** splines: SPLINE entities imported as clamped B-splines of the same degree, knots and weights */
  imported: { lines: number; arcs: number; circles: number; polylines: number; polylineSegments: number; splines: number; degenerate: number };
  /** ids of the imported entities in sketch */
  entities: Int32Array;
  /** new points, and end points merged into an existing point */
  points: number;
  merged: number;
  /** points that end exactly one imported line or arc */
  openEnds: Int32Array;
  ignored: { texts: number; paperSpace: number; otherLayers: number };
  /** entity types the DXF reader does not read (ELLIPSE, INSERT, "SPLINE (invalid)", ...) -> count */
  skipped: Record<string, number>;
  warnings: string[];
  bounds: { min: [number, number]; max: [number, number] } | null;
}

export interface ModelingInfo {
  occtVersion: string;
  liveDocuments: number;
  formatVersion: number;
  /** Threads the module computes with: 1 in the single-threaded build; with pthreads the factory
   * option bendcoreThreads (default min(4, hardwareConcurrency)). docs/ui/APP_SHELL.md. */
  threads: number;
}

export interface HoleStandardTable {
  id: string;
  title: string;
  source: string;
  verified: boolean;
}

export interface ThreadSizeRow {
  label: string;
  designation: string;
  nominal: number;
  pitch: number;
  minor: number;
  drill: number;
  taper: number;
  standard: string;
}

export interface HoleStandards {
  tables: HoleStandardTable[];
  clearance: Record<string, { thread: number; diameters: [number, number, number] }[]>;
  counterbore: { thread: number; diameter: number; depth: number }[];
  countersink: { thread: number; diameter: number; angle: number }[];
  pins: Record<string, number[]>;
  threads: Record<string, ThreadSizeRow[]>;
}

export class ModelingKernel {
  info(): ModelingInfo;
  /** Registers a TrueType font for sketch texts; the first one is the default (docs/modeling/TEXT_WRAP.md). */
  registerTextFont(fontBytes: Uint8Array, source?: string): { name: string; fonts: number };
  catalog(): FeatureTypeSpec[];
  /** CSV text to a table; `columns`: fixed columns of the pattern table, null: the header names them. */
  tableFromCsv(text: string, columns?: string[] | null, maxRows?: number | null): { columns: string[]; rows: string[][] };
  holeStandards(): HoleStandards;
  /** Library of frame profiles with the sizes of every standard. */
  frameProfiles(): FrameProfileLibrary;
  sketchTemplate(spec: { profiles: SketchProfileTemplate[] }): SketchData;
  dxfSketch(bytes: Uint8Array | string, options?: DxfSketchOptions): DxfSketchImport;
  createDocument(): PartDocumentHandle;
  publishProjectVariables(set: ProjectVariableSetSpec): ProjectVariablesUpdate;
  projectVariables(name: string): ProjectVariableSetView | null;
  projectVariableSets(): string[];
  removeProjectVariables(name: string): void;
  projectVariablesToFile(set: ProjectVariableSetSpec): string;
  projectVariablesFromFile(text: string): ProjectVariableSetView;
  materials(): LibraryMaterial[];
  /** Materials of the user or project level ('bendcore-materials' text; '' clears the level). */
  loadMaterials(level: 'user' | 'project', text: string): number;
  loadDocument(json: string): { document: PartDocumentHandle; report: RebuildReport; material: PartMaterial | null };
}

export type ModelingModuleFactory = (options?: Record<string, unknown>) => Promise<unknown>;

export function loadModeling(factory: ModelingModuleFactory, moduleOptions?: Record<string, unknown>): Promise<ModelingKernel>;

/** Properties of a part document (docs/modeling/PART_DOCUMENT.md, "Свойства документа"). */
export interface PartDocumentProperties {
  designation: string;
  name: string;
  /** Kernel library material id, 'custom' or empty. */
  material: string;
  /** kg/m^3; null - not set. */
  density: number | null;
  developer: string;
  organization: string;
  note: string;
  /** As the active configuration shows them (its full designation, name and material). */
  effective: { designation: string; name: string; material: string; density: number | null };
}

/** Sheet metal settings of a part document: expressions of the variables SheetThickness, BendRadius, ... */
export interface SheetMetalSettings {
  thickness: string;
  radius: string;
  kFactor: string;
  kSource: 'value' | 'din6935';
  relief: 'rectangular' | 'obround' | 'tear';
  reliefWidth: string;
  reliefDepth: string;
  material: string;
  flatFixedFace: TopoReference | null;
}

export interface FlatBendView {
  id: string;
  up: boolean;
  /** Degrees. */
  angle: number;
  radius: number;
  kFactor: number;
  allowance: number;
  deduction: number;
  length: number;
  /** Bend line in the flat pattern: [x1, y1, x2, y2]. */
  line: number[];
}

/** Flat pattern of the sheet body (mm). */
export interface FlatPatternView {
  width: number;
  height: number;
  area: number;
  thickness: number;
  fixedFace: string;
  /** Outline polylines: lists of [x, y] points. */
  outline: [number, number][][];
  bends: FlatBendView[];
  formMarks: number;
  warnings: string[];
  dxf: string;
  bendTableCsv: string;
}
