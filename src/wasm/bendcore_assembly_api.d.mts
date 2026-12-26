// Types of bendcore_assembly_api.mjs (docs/ui/ASSEMBLY_UI.md).

import { KernelError, faceOfTriangle } from './bendcore_kernel_api.mjs';
import type { Measurement, MeshPointElement, MeshGeometry, MeshProperties, MeshReadReport, MeshSectionResult, MeshUnit, SectionPlane } from './bendcore_kernel_api.mjs';
import type { ExportFormat, ExportOptions, KernelMesh, LibraryMaterial, MassProperties, Vec3 } from './bendcore_kernel_api.mjs';

export { KernelError, faceOfTriangle };
export type { ExportFormat, ExportOptions, KernelMesh, LibraryMaterial, MassProperties, Vec3 };
export type { MeshPointElement, MeshGeometry, MeshProperties, MeshReadReport, MeshSectionResult, MeshUnit };

export interface AssemblyMassProperties {
  /** mm³ and mm² of all part occurrences. */
  volume: number;
  area: number;
  parts: number;
  /** Paths of occurrences whose part has neither a density nor a given mass (left out of the mass). */
  partsWithoutDensity: string[];
  /** The mass of every part is known. */
  complete: boolean;
  /** Over the parts with a mass; null when none has one. */
  mass: MassProperties | null;
  /** Every part occurrence: material and density of its definition, own mass properties (world
   * coordinates) or null without a mass. */
  components: ComponentMass[];
  /** Parts and subassemblies in traversal order (a subassembly before its components). */
  nodes: ComponentMass[];
}

export interface ComponentMass {
  path: number[];
  pathName: string;
  definition: number;
  kind: 'part' | 'assembly';
  /** 0 — top level occurrence. */
  level: number;
  /** Parts in the node (1 for a part). */
  parts: number;
  /** The mass of the part is given (purchased item). */
  overridden: boolean;
  material: string;
  density: number | null;
  volume: number;
  /** Null when some part of the node has no mass. */
  mass: MassProperties | null;
  /** Paths of the node's parts without a mass. */
  missing: string[];
}

/** Thresholds of the analysis panels (docs/assembly/ANALYSIS.md), saved in the file (format v8). */
export interface AnalysisSettings {
  /** mm: a gap below it is a violation */
  clearanceThreshold: number;
  /** mm */
  coaxialityTolerance: number;
  /** degrees */
  coaxialityAngle: number;
  /** mm */
  diameterTolerance: number;
  /** mm³ */
  interferenceVolumeTolerance: number;
  fastenerFilter: boolean;
  separateCoincidentFaces: boolean;
}

/** Sensor of the assembly (docs/assembly/ANALYSIS.md, section 9); format v10. */
export type SensorKind = 'mass' | 'clearance' | 'distance';
/** less: value < threshold; greater: value > threshold; outside: value outside [threshold, thresholdMax]. */
export type SensorCondition = 'less' | 'greater' | 'outside';
export type SensorStatus = 'ok' | 'alert' | 'disabled' | 'dangling' | 'error';

export interface AssemblySensor {
  id: string;
  name: string;
  kind: SensorKind;
  condition: SensorCondition;
  threshold: number;
  thresholdMax: number;
  /** Occurrence paths: mass — the components (empty — the whole assembly); clearance — group A. */
  a: number[][];
  /** Clearance: group B. */
  b: number[][];
  /** Distance: ID of a saved distance measurement. */
  measurement: string;
  enabled: boolean;
}

// ---- dimension chains (docs/assembly/TOLERANCE_CHAINS.md)
export interface ChainTolerance {
  kind: 'none' | 'class' | 'limits' | 'contact';
  class?: string;
  upper?: number;
  lower?: number;
}
export interface ChainLink {
  name: string;
  kind: 'mate' | 'part' | 'manual';
  mate?: number;
  dimension: string;
  from: GeometryRef;
  to: GeometryRef;
  tolerance: ChainTolerance;
  lambda: number;
  alpha: number;
  /** Planar chains: tolerance of the direction of the link, degrees (kind limits or contact). */
  angle?: ChainTolerance;
}
export type ChainType = 'linear' | 'planar' | 'angular';
export interface ToleranceChain {
  id?: string;
  name?: string;
  a: GeometryRef;
  b: GeometryRef;
  risk: number;
  /** Absent on write: linear. Planar and angular chains have manual links only. */
  type?: ChainType;
  required?: { upper: number; lower: number };
  links: ChainLink[];
}
export interface ChainMethodResult {
  upper: number;
  lower: number;
  tolerance: number;
  middle: number;
}
export interface ChainLinkResult {
  name: string;
  kind: ChainLink['kind'];
  dimension: string;
  nominal: number;
  direction: 1 | -1;
  upper: number;
  lower: number;
  tolerance: number;
  shareMaxMin: number;
  shareProbabilistic: number;
  /** Signed influence coefficient xi (linear: +-1). */
  coefficient: number;
}
/** Planar chains: the angular tolerance of a link as a term of its own (xi' in mm per radian, limits in degrees). */
export interface ChainAngleTerm {
  link: number;
  coefficient: number;
  upper: number;
  lower: number;
  tolerance: number;
  shareMaxMin: number;
  shareProbabilistic: number;
}
export interface ChainProblem {
  code:
    | 'noLinks'
    | 'dangling'
    | 'notParallel'
    | 'noTolerance'
    | 'badTolerance'
    | 'notClosed'
    | 'notCoplanar'
    | 'unsupportedElement';
  link: number;
  detail: string;
}
export interface ChainEvaluation {
  ok: boolean;
  nominal: number;
  sumNominal: number;
  closureError: number;
  type: ChainType;
  /** Unit of the nominals and deviations: mm or deg. */
  unit: 'mm' | 'deg';
  links: ChainLinkResult[];
  angleTerms: ChainAngleTerm[];
  problems: ChainProblem[];
  maxMin?: ChainMethodResult;
  probabilistic?: ChainMethodResult;
  sigma?: number;
  outPercent?: number;
}

export interface ChainDistributeSpec {
  id: string;
  method?: 'maxMin' | 'probabilistic';
  rule?: 'equal' | 'sameGrade';
  /** Tolerance of the closing link, mm; default - the required one of the chain. */
  requiredT?: number;
  /** Link numbers (from 1) whose tolerances are kept. Contact links are always kept. */
  fixed?: number[];
  /** Field letter per link number: 'H' | 'h' | 'js' (default js). */
  fields?: Record<string, 'H' | 'h' | 'js'>;
}
export interface ChainProposal {
  fixed: boolean;
  nominal: number;
  coefficient: number;
  tolerance: number;
  upper: number;
  lower: number;
  /** 'js10'; empty for fixed links and the rule equal. */
  class: string;
}
export interface ChainDistribution {
  grade: number;
  unitCount: number;
  achieved: number;
  reserve: number;
  requiredT: number;
  links: ChainProposal[];
}

export interface SensorSpec {
  name?: string;
  kind?: SensorKind;
  condition?: SensorCondition;
  threshold?: number;
  thresholdMax?: number;
  a?: number[][];
  b?: number[][];
  measurement?: string;
  enabled?: boolean;
}

export interface SensorState {
  id: string;
  name: string;
  kind: SensorKind;
  condition: SensorCondition;
  status: SensorStatus;
  /** kg for a mass, mm for a clearance and a distance; valid for 'ok' and 'alert'. */
  value: number;
  unit: string;
  threshold: number;
  thresholdMax: number;
  /** An alert that was not there at the previous evaluation. */
  newlyAlerted: boolean;
  /** 'dangling' and 'error': the cause. */
  reason: string;
  pointA: Vec3;
  pointB: Vec3;
}

export interface SensorReport {
  sensors: SensorState[];
  alerts: number;
  newAlerts: number;
}

// ---- Motion study (plan C2, docs/assembly/MOTION.md); format v19

export type MotionLawKind = 'constant' | 'table' | 'expression';

/** Value of the driven quantity of the mate (degrees for a rotary motor, mm for a linear one) as a function of $t (s). */
export interface MotionLaw {
  kind: MotionLawKind;
  /** constant: value = start + speed * t */
  start: number;
  speed: number;
  /** table: [time, value] rows with increasing time */
  table: [number, number][];
  smooth: boolean;
  /** expression: formula of $t (the expression engine; sin and cos take degrees) */
  expression: string;
}

export interface AssemblyMotor {
  id: string;
  name: string;
  mate: number;
  /** null when the mate is no longer drivable */
  kind: 'rotary' | 'linear' | null;
  law: MotionLaw;
  enabled: boolean;
}

export interface MotionProbe {
  id: string;
  name: string;
  path: number[];
  point: Vec3;
}

export interface MotionStudySettings {
  duration: number;
  steps: number;
  probes: MotionProbe[];
}

export interface AnimationCamera {
  position: Vec3;
  target: Vec3;
  up: Vec3;
  fov: number;
}

export interface AnimationExplode {
  view: number;
  progress: number;
}

export interface AnimationKeyframe {
  time: number;
  label: string;
  ease: 'linear' | 'smooth';
  placements: { occurrence: number; placement: Placement }[];
  visibility: { occurrence: number; visible: boolean }[];
  camera: AnimationCamera | null;
  explode: AnimationExplode | null;
}

export interface AssemblyAnimation {
  fps: number;
  keyframes: AnimationKeyframe[];
}

export interface AnimationFrame {
  time: number;
  placements: { occurrence: number; placement: Placement }[];
  visibility: { occurrence: number; visible: boolean }[];
  camera: AnimationCamera | null;
  explode: AnimationExplode | null;
}

export interface MotionOptions {
  duration?: number;
  steps?: number;
  derivatives?: boolean;
  derivativeStep?: number;
  derivativeTolerance?: number;
  maxAngleStep?: number;
  maxLinearStep?: number;
  collisions?: boolean;
  deflection?: number;
  clearance?: number;
  recordPoses?: boolean;
}

export interface MotionCollisionEvent {
  a: number[];
  b: number[];
  nameA: string;
  nameB: string;
  start: number;
  end: number;
  atStart: boolean;
  open: boolean;
}

/** n = number of samples, M = motors, P = probes, Q = parts. */
export interface MotionResult {
  duration: number;
  steps: number;
  completed: boolean;
  failedAt: number;
  failure: string;
  solves: number;
  parts: number[][];
  motors: string[];
  probes: string[];
  times: Float64Array;
  /** n*M, degrees or mm */
  motorValues: Float64Array;
  /** n*P*3, mm; mm/s; mm/s^2 */
  probePositions: Float64Array;
  probeVelocities: Float64Array;
  probeAccelerations: Float64Array;
  /** n*P: 1 when the differentiation reached its tolerance */
  derivativesOk: Float64Array;
  residual: Float64Array;
  dof: Float64Array;
  /** n*Q*7: x, y, z, qx, qy, qz, qw of the world pose of every part (empty with recordPoses false) */
  poses: Float64Array;
  collisions: MotionCollisionEvent[];
}

export interface TraceSketchSpec {
  /** [[x, y, z], ...] or a flat array of triples */
  points: Vec3[] | number[] | Float64Array;
  times?: number[] | Float64Array;
  origin?: Vec3;
  xAxis?: Vec3;
  normal?: Vec3;
  /** the points that keep the curve within this distance (mm) are kept; 0 - all */
  tolerance?: number;
}

export interface TraceSketchResult {
  origin: Vec3;
  xAxis: Vec3;
  yAxis: Vec3;
  normal: Vec3;
  /** through points of the sketch spline in the frame (origin, xAxis, yAxis) */
  points: [number, number][];
  times: number[];
  closed: boolean;
  length: number;
  planeDeviation: number;
  /** the `sketch` of a Sketch feature of a part document (interpolated splines through fixed points) */
  sketch: {
    points: { x: string; y: string; fixed: boolean }[];
    geometry: { type: string; poles: number[]; tangents: { index: number; angle: string; weight: string }[] }[];
    constraints: unknown[];
    regions: number[];
  };
}

export type VisualizationMode = 'none' | 'mass' | 'material' | 'count' | 'property';

/** Colouring and sorting of the components (section 10); format v10. */
export type CollisionMode = 'off' | 'highlight' | 'stop';

export interface CollisionSettings {
  mode: CollisionMode;
  physical: boolean;
  sound: boolean;
}

export interface CollisionContact {
  a: number[];
  b: number[];
  nameA: string;
  nameB: string;
  containment: boolean;
  /** Volume of the common part, mm^3 (0 when not computed: clearance mode or a failed boolean). */
  volume: number;
  /** Why the pair is reported without a volume, empty otherwise. */
  note: string;
  point: Vec3;
}

export interface CollisionMoveInfo {
  mode: CollisionMode;
  physical: boolean;
  sound: boolean;
  blocked: boolean;
  fraction: number;
  contacts: CollisionContact[];
  baseline: CollisionContact[];
  pushed: number[];
}

export interface VisualizationSettings {
  mode: VisualizationMode;
  /** designation | name | material | note | sectionCut | density | volume | mass | count */
  property: string;
  descending: boolean;
}

export interface VisualizedComponent {
  path: number[];
  pathName: string;
  definition: number;
  /** Text value of a text mode; '' — none. */
  label: string;
  hasValue: boolean;
  /** Number of a numeric mode; null — unknown. */
  value: number | null;
  /** Text modes: index into legend.categories. */
  category: number;
  /** 0..1 */
  color: [number, number, number];
  /** Position in the sorted list. */
  rank: number;
}

export interface VisualizationLegend {
  numeric: boolean;
  unit: string;
  minimum: number;
  maximum: number;
  missingColor: [number, number, number];
  stops: { t: number; color: [number, number, number] }[];
  categories: { label: string; color: [number, number, number]; count: number }[];
}

export interface VisualizationReport {
  settings: VisualizationSettings;
  components: VisualizedComponent[];
  /** Indices into components, sorted by value. */
  order: number[];
  /** null for the mode 'none'. */
  legend: VisualizationLegend | null;
}

export interface ComponentChange {
  kind: 'added' | 'removed' | 'changed';
  pathName: string;
  pathA: number[];
  pathB: number[];
  definitionKind: 'part' | 'assembly';
  definitionA: string;
  definitionB: string;
  configurationA: string;
  configurationB: string;
  replaced: boolean;
  configurationChanged: boolean;
  suppressionChanged: boolean;
  suppressedA: boolean;
  suppressedB: boolean;
  geometryChanged: boolean;
  moved: boolean;
  /** Placement shift B - A (mm) and its length; relative to the parent assembly. */
  shift: Vec3;
  shiftDistance: number;
  /** Rotation qB * qA^-1: axis and angle (degrees, 0..180). */
  axis: Vec3;
  angle: number;
  /** Added and removed: parts in the occurrence. */
  parts: number;
}

export interface AssemblyComparison {
  changes: ComponentChange[];
  added: number;
  removed: number;
  changed: number;
  unchanged: number;
  configurationA: string;
  configurationB: string;
  identical: boolean;
}

export interface ClearanceGroup {
  name?: string;
  /** Occurrence paths; a subassembly means all its parts. */
  members: number[][];
}

export interface ClearanceOptions {
  /** mm; default — the document's clearanceThreshold. */
  threshold?: number;
  /** Empty: every part is a body. */
  groups?: ClearanceGroup[];
  includeSameTopLevel?: boolean;
  /** List touching and overlapping pairs too (kind 'contact'). */
  includeContacts?: boolean;
  contactTolerance?: number;
  parallelPairs?: boolean;
}

export interface ClearanceReport {
  threshold: number;
  bodies: { name: string; paths: number[][] }[];
  /** Ascending distance. */
  pairs: { a: number; b: number; kind: 'violation' | 'contact'; distance: number; pointA: Vec3; pointB: Vec3 }[];
  totalPairs: number;
  candidatePairs: number;
  violations: number;
  contacts: number;
  /** Smallest distance among the checked pairs; null when nothing was checked. */
  minimum: number | null;
}

export interface CoaxialityOptions {
  tolerance?: number;
  angleTolerance?: number;
  diameterTolerance?: number;
  matchAngle?: number;
  searchDistance?: number;
  minCoverage?: number;
  includeSameTopLevel?: boolean;
  reportAligned?: boolean;
}

export interface CoaxialityReport {
  holes: { path: number[]; pathName: string; faces: number[]; point: Vec3; direction: Vec3; radius: number; length: number }[];
  /** Pairs with a deviation first, by offset descending. */
  pairs: {
    a: number;
    b: number;
    offset: number;
    angle: number;
    diameterA: number;
    diameterB: number;
    offsetExceeded: boolean;
    angleExceeded: boolean;
    diameterDiffers: boolean;
    ok: boolean;
  }[];
  deviations: number;
}

export type ElementKind = 'face' | 'edge' | 'vertex';
export type EntityUse = 'auto' | 'axis' | 'point';
export type MateType =
  | 'coincident'
  | 'concentric'
  | 'distance'
  | 'angle'
  | 'parallel'
  | 'perpendicular'
  | 'tangent'
  | 'rigid'
  | 'limit-distance'
  | 'limit-angle'
  | 'symmetric'
  | 'width'
  | 'cam'
  | 'slot'
  | 'path'
  | 'screw'
  | 'rack-pinion'
  | 'hinge'
  | 'universal'
  | 'linear-coupling';
/** Limit mate in the current solution: inactive (inside the range), at the minimum or the maximum. */
export type LimitState = 'inactive' | 'min' | 'max';
export type Alignment = 'closest' | 'aligned' | 'anti-aligned';
export type MateStatus = 'solved' | 'redundant' | 'conflicting' | 'unsolved' | 'broken' | 'suppressed';

/** Rigid placement; rotation is a unit quaternion [x, y, z, w]. matrix: column-major 4×4. */
export interface Placement {
  position: Vec3;
  rotation: [number, number, number, number];
  matrix: number[];
}

/** Input placement: { position, rotation } or { position, axis, angle (degrees) }. */
export interface PlacementInput {
  position?: Vec3;
  rotation?: [number, number, number, number];
  axis?: Vec3;
  angle?: number;
}

export interface GeometryRef {
  /** Occurrence ids from the top level down to the part. */
  path: number[];
  kind?: ElementKind;
  /** TopologyIndex index of the part shape (= faceIndex / edgeIndex of its mesh). */
  index?: number;
  name?: string;
  use?: EntityUse;
  /** A side through a pattern instance by its stable key; the path follows the instance. */
  instance?: { pattern: number; key: string };
  /** In a mate to add or edit: the mate reference of the part by name (instead of kind and index). */
  reference?: string;
}

/** Mate reference of a part (a named element, docs/assembly/ASSEMBLY_DOCUMENT.md, section 18). */
export interface PartMateReferenceInfo {
  name: string;
  kind: ElementKind;
  index: number;
  use: EntityUse;
}

export interface MateFolderInfo {
  id: number;
  name: string;
  mates: number[];
}

export type ElementClassName = 'plane' | 'cylinder' | 'cone' | 'sphere' | 'circle-edge' | 'line-edge' | 'vertex' | 'other';

export interface MateSuggestion {
  /** 'concentric' | 'concentric+coincident' | 'coincident' | 'tangent'. */
  kind: string;
  classA: ElementClassName;
  classB: ElementClassName;
  /** Radius of a cylinder, sphere or circular edge, mm (0 otherwise). */
  radiusA: number;
  radiusB: number;
  mates: MateSpec[];
}

export interface MatePreview {
  placement: Placement;
  success: boolean;
  residual: number;
  dof: number;
}

export interface ReferenceMateReport {
  mates: number[];
  skipped: { name: string; reason: string }[];
  totalDof: number;
}

export interface MateSpec {
  type: MateType;
  a: GeometryRef;
  b: GeometryRef;
  /** Distance in mm; angle in degrees. limit-*: the lower bound (mm / degrees). width: the share
   *  of the slot in (0, 1), 0.5 is the centre. */
  value?: number;
  /** limit-distance (mm) and limit-angle (degrees): the upper bound. hinge: the upper angle limit
   *  (degrees), a limit is active when max > value; path: the pitch angle (degrees), value is the yaw. */
  max?: number;
  alignment?: Alignment;
  internal?: boolean;
  /** concentric: lock the rotation about the common axis (the angle at the time of adding). */
  lockRotation?: boolean;
  /** symmetric: [plane of symmetry]; width: [second face of A, second face of B] (the faces of a
   *  pair belong to the occurrence of a / b); angle: [reference direction] — an oriented angle,
   *  aligned gives +angle, anti-aligned −angle (flip). hinge: [plane of A, plane of B] — planes that
   *  coincide along the axis; cam / slot / path: b is the first element of the guide chain, extra the
   *  rest of it (faces for cam, edges for slot / path, all of occurrence b).
   *  Mechanical mates' value: cam roller radius (mm, 0 — the entity radius), screw pitch (mm),
   *  rack-pinion pitch radius (mm), universal input fork angle (degrees), linear-coupling ratio
   *  Δs_b / Δs_a, hinge lower angle limit (degrees). */
  extra?: GeometryRef[];
  /** screw: left-handed thread (right-handed by default). */
  leftHanded?: boolean;
  /** path: orient the follower along the curve tangent (yaw/pitch from value/max). */
  followTangent?: boolean;
  name?: string;
  /** Subassembly definition the mate is written into (paths relative to it). */
  definition?: number;
}

export interface PartProperties {
  designation: string;
  name: string;
  material: string;
  /** kg/m^3; null — no mass in the BOM. */
  density: number | null;
  /** Purchased item: mass in kg instead of density × volume; null — by density. */
  massOverride?: number | null;
  /** Centre of mass of a purchased item in the part's own coordinates, mm; null — centre of the volume. */
  centerOfMass?: [number, number, number] | null;
  /** Drawing sections (GOST 2.305 §9): true — always cut, false — kept whole in a longitudinal
   *  section, null — default rule (fasteners, shafts, axles, balls are not cut). */
  sectionCut?: boolean | null;
}

export type Color = [number, number, number, number];

export interface PartConfigurationInfo {
  designation: string;
  fullDesignation: string;
  name: string;
}

export interface PublicationSummaryInfo {
  id: string;
  name: string;
  kind: 'face' | 'edge' | 'plane' | 'axis' | 'sketch';
}

export interface PublicationsInfo {
  definition: number;
  publications: (PublicationSummaryInfo & { dangling: boolean; reason: string })[];
  features: { id: string; type: string; label: string }[];
}

export interface PartFromSkeletonSpec {
  name: string;
  skeleton: number;
  sketch: string;
  upTo?: string;
  distance?: number;
  linked?: boolean;
}

export interface LayoutPoseInfo {
  instance: number;
  block: number;
  x: number;
  y: number;
  angle: number;
}

export interface LayoutSolutionInfo {
  converged: boolean;
  dof: number;
  redundant: number;
  residual: number;
  poses: LayoutPoseInfo[];
}

export interface LayoutInfo {
  blocks: string[];
  dimensions: { constraint: number; type: 'distance' | 'distanceX' | 'distanceY' | 'angle'; value: string; driven: boolean }[];
  thickness: number;
  bindings: { instance: number; occurrence: number; level: number; outside: boolean; path: number[] }[];
  solution?: LayoutSolutionInfo;
  error?: string;
}

/** A direct link to a source that publishes geometry ('direct') or nothing ('noPublications'). */
export interface PublicationViolationInfo {
  definition: number;
  definitionName: string;
  reference: string;
  referenceName: string;
  source: number[];
  sourceName: string;
  category: 'direct' | 'noPublications';
  /** The publication that covers the elements of the link; '' when there is none. */
  suggested: string;
  suggestedName: string;
}

export interface LayoutSweepResult {
  complete: boolean;
  failedAt: number | null;
  steps: { value: number; solution: LayoutSolutionInfo }[];
}

export interface ImportedDimensionInfo {
  type: 'distance' | 'angle' | 'diameter' | 'radius' | 'length';
  value: number;
  /** Deviations of the file, when it has them (mm, degrees for an angle). */
  upper?: number;
  lower?: number;
}

export interface DefinitionInfo {
  id: number;
  /** A subassembly made of the members of a frame part. */
  frame: boolean;
  kind: 'part' | 'assembly';
  name: string;
  skeleton: boolean;
  /** Full side of the planes and axes of a skeleton, mm (100 by default); null for a part that is not a skeleton. */
  skeletonSize: number | null;
  publications: PublicationSummaryInfo[];
  /** Mate references of the part document (not dangling ones). */
  mateReferences: PartMateReferenceInfo[];
  properties: PartProperties;
  source: string;
  /** Configuration of the part document ("<source>#<configuration>"); '' — as saved. */
  configuration: string;
  /** Pattern features of the part document (for patterns with kind 'feature' and partPattern). */
  partPatterns: { feature: string; label: string; type: string; copies: number }[];
  /** Name of the registered part document of the definition (registerPartSource; its text: partSourceText), or null. */
  partSource: string | null;
  /** Dimensions of the PMI of a part imported from a STEP set (nominal values, mm or degrees); not saved with the assembly. */
  importedDimensions?: ImportedDimensionInfo[];
  /** Mirrored part (GOST 2.113 execution) and the derived part linking it to the source definition. */
  mirror?: { source: number; plane: string; derived: boolean };
  hasPartDocument?: boolean;
  /** Adaptive parameters of the part document (empty: the part is not adaptive). */
  adaptive?: AdaptiveParameterInfo[];
  /** Registered subassembly document of an assembly definition (registerSource), if any. */
  assemblySource?: string;
  /** Configurations of that part or subassembly document (empty without one). */
  configurations: PartConfigurationInfo[];
  external: boolean;
  readOnly: boolean;
  /** The subassembly can be opened for editing in place (editSubassembly). */
  editable: boolean;
  /** The file of the external subassembly has edits made in place that are not saved. */
  pending: boolean;
  /** Execution of an embedded subassembly: its base definition; null otherwise. */
  variantOf: number | null;
  loadError: string;
  color: Color | null;
  faces?: number;
  edges?: number;
}

export interface OccurrenceInfo {
  id: number;
  name: string;
  definition: number;
  kind: 'part' | 'assembly';
  placement: Placement;
  fixed: boolean;
  suppressed: boolean;
  designation: string;
  color: Color | null;
  pattern: number | null;
  /** Top level only: degrees of freedom of the subsystem holding the occurrence (0 when fixed). */
  dof?: number;
  /** The DOF belong to a subsystem of several occurrences. */
  dofShared?: boolean;
  children?: OccurrenceInfo[];
  /** Subassembly inserted as flexible (top level only): its parts are solver variables. */
  flexible?: boolean;
  /** Parts of a flexible subassembly: path, placement in the occurrence frame, fixed. */
  components?: { path: number[]; placement: Placement; fixed: boolean }[];
}

export interface MateInfo {
  id: number;
  type: MateType;
  name: string;
  a: GeometryRef;
  b: GeometryRef;
  value: number;
  /** limit mates: the upper bound. */
  max: number;
  alignment: Alignment;
  internal: boolean;
  lockRotation: boolean;
  extra: GeometryRef[];
  /** limit mates: state in the current solution and the measured value (mm / degrees); else null. */
  limit: { state: LimitState; measure: number } | null;
  suppressed: boolean;
  broken: string;
  status: MateStatus;
  /** Assembly the mate is written into: 0 — the top level, otherwise a subassembly definition. */
  definition?: number;
}

export interface SubsystemInfo {
  occurrences: number[];
  /** [occurrence] of a rigid body or [occurrence, ...part] of a part of a flexible subassembly. */
  components: number[][];
  mates: number[];
  status: 'Solved' | 'Conflicting' | 'NotConverged';
  dof: number;
  rank: number;
  redundantMates: number[];
  conflictingMates: number[];
  /** Limit mates of the subsystem (active set); measure in mm or radians. */
  limits: { mate: number; state: LimitState; measure: number }[];
}

export interface SolveReport {
  success: boolean;
  totalDof: number;
  residualNorm: number;
  subsystems: SubsystemInfo[];
  brokenMates: number[];
  suppressedMates: number[];
}

export interface PatternInfo {
  id: number;
  kind: 'Linear' | 'Circular' | 'Feature' | 'Curve' | 'Chain' | 'Points' | 'Table';
  seed: number;
  instances: number[];
  /** Keys of all members, skipped ones included. */
  memberKeys: string[];
  /** Keys of skipped members. */
  skip: string[];
  reference: number | null;
  /** The parameters in the shape addPattern accepts. */
  spec: Record<string, unknown>;
}

export interface MirrorReport {
  occurrence: number;
  definition: number;
  mode: 'rotated' | 'new';
  autoSelected: boolean;
  fastener: boolean;
  newDefinition: boolean;
  derived: boolean;
  /** Determinant of the linear part of the mirroring. */
  orientation: number;
  symmetry: string;
}

export interface FormSubassemblyReport {
  occurrence: number;
  definition: number;
  flexible: boolean;
  internalMates: number[];
  externalMates: number[];
  /** See MoveToParentReport.lostConfigurations. */
  lostConfigurations: string[];
}

export interface DissolveReport {
  occurrences: number[];
  mates: number[];
  /** The components are copies (the definition stays for other occurrences or comes from a file). */
  copied: boolean;
  lostConfigurations: string[];
}

export interface MoveToParentReport {
  path: number[];
  placement: Placement;
  rewritten: number[];
  dropped: number[];
  /** Inactive configurations ('' - base values) whose positions the rigid new parent cannot keep. */
  lostConfigurations: string[];
}

/** A mate of a copy that still needs new references on its free sides. */
export interface PendingMate {
  source: number;
  /** Copy number, from 1. */
  copy: number;
  spec: MateInfo;
  freeSides: number[];
  /** Subassembly the mate is written into; absent — the top level. */
  definition?: number;
}

export interface CopyComponentsReport {
  copies: number[][];
  mates: number[];
  pending: PendingMate[];
}

export type MoveSpec =
  | { kind: 'translate'; delta: Vec3; solve?: boolean }
  | { kind: 'translate'; axis: 'x' | 'y' | 'z' | Vec3; distance: number; snap?: number; solve?: boolean }
  | {
      kind: 'rotate';
      axis?: 'x' | 'y' | 'z' | Vec3;
      /** Three points: the axis passes through the second perpendicular to their plane. */
      points?: [Vec3, Vec3, Vec3];
      point?: Vec3;
      /** Degrees. */
      angle: number;
      snap?: number;
      solve?: boolean;
    }
  | { kind: 'triples'; from: [Vec3, Vec3, Vec3]; to: [Vec3, Vec3, Vec3]; solve?: boolean };

export type ExplodeKind = 'linear' | 'rotate' | 'radial';

export interface ExplodeStep {
  occurrences: number[];
  /** Paths [top-level occurrence, ..., nested occurrence] moved together with their parts. */
  nested?: number[][];
  /** Default 'linear'. */
  kind?: ExplodeKind;
  /** linear: the direction of the move. */
  direction?: Vec3;
  /** mm: linear — the move, rotate — the travel along the axis (screw), radial — the move away from the axis. */
  distance?: number;
  /** rotate, radial: a point of the axis and its direction (world, assembled state). */
  pivot?: Vec3;
  axis?: Vec3;
  /** rotate: degrees. */
  angle?: number;
  /** Coordinate system of direction, pivot and axis for nested occurrences. Default of a new step: 'parent'. */
  frame?: 'world' | 'parent';
  /** radial: the reference point. Default of a new step: 'massCenter'. */
  reference?: 'boxCenter' | 'massCenter';
}

export interface ExplodeAnimation {
  /** s */
  duration: number;
  easing: 'linear' | 'easeInOut';
}

export interface ExplodedView {
  name: string;
  steps: ExplodeStep[];
  /** true (default): the steps run one after another, progress 0..steps.length; false: together, 0..1. */
  sequential?: boolean;
  showLines?: boolean;
  animation?: ExplodeAnimation;
  /** Read-only: the progress of the fully exploded view. */
  fullProgress?: number;
}

export interface ExplodeLine {
  path: number[];
  pathName: string;
  points: Vec3[];
  /** ГОСТ 2.303 thin dash-dot line. */
  lineType: 'dashDotThin';
}

export type DisplayStyle = 'shaded' | 'shadedWithEdges' | 'wireframe' | 'hiddenLinesRemoved' | 'hiddenLinesVisible';

export interface DisplayEntry {
  /** Occurrence path; empty — the whole assembly. */
  path: number[];
  visible?: boolean | null;
  color?: number[] | null;
  opacity?: number | null;
  style?: DisplayStyle | null;
}

export interface DisplayState {
  name: string;
  entries: DisplayEntry[];
}

export interface ResolvedDisplay {
  path: number[];
  pathName: string;
  visible: boolean;
  color: number[] | null;
  opacity: number;
  style: DisplayStyle;
}

export type ExternalSourceState = 'Unchanged' | 'Changed' | 'LocalEdits' | 'Conflict' | 'Missing';

export interface ExternalSourceChange {
  definition: number;
  name: string;
  source: string;
  /** A part (its file) or an external subassembly. */
  kind: 'part' | 'assembly';
  state: ExternalSourceState;
  message: string;
}

/** State of a shell made by the shrinkwrap command (format v36): the composition of what it wraps changed since, or is gone. */
export interface ShrinkwrapShell {
  definition: number;
  name: string;
  /** Path of the wrapped occurrence. */
  source: number[];
  state: 'current' | 'stale' | 'sourceMissing';
  stale: boolean;
  message: string;
}

export interface ShrinkwrapUpdateInfo {
  definition: number;
  volume: number;
  bodies: number;
  solids: number;
  facesBefore: number;
  facesAfter: number;
  featuresRemoved: number;
  replace: { kept: number[]; remapped: number[]; broken: { mate: number; reason: string }[] };
}

/** State of an external link of a part (docs/assembly/IN_CONTEXT.md). */
export type ExternalLinkState = 'current' | 'stale' | 'frozen' | 'broken' | 'lost';

/** An adaptive parameter of a part: the assembly drives the value (docs/assembly/IN_CONTEXT.md, section 9). */
export interface AdaptiveParameterInfo {
  variable: string;
  value: number | null;
  min: number | null;
  max: number | null;
}

/** A variable of the part being edited in context with its adaptive mark. */
export interface ContextVariableInfo extends AdaptiveParameterInfo {
  name: string;
  expression: string;
  adaptive: boolean;
}

/** The value of an adaptive parameter found by the solver. */
export interface AdaptiveResultInfo {
  definition: number;
  definitionName: string;
  variable: string;
  before: number;
  value: number;
  changed: boolean;
  atBound: boolean;
}

/** One edge of a dependency cycle: `dependent` is built from `provider`. */
export interface DependencyEdgeInfo {
  provider: number;
  providerName: string;
  dependent: number;
  dependentName: string;
  kind: 'externalReference' | 'adaptive';
  reference: string;
  description: string;
}

/** A cycle of the dependency graph "assembly -> part -> assembly" with its chain (null: no cycle). */
export interface DependencyCycleInfo {
  message: string;
  chain: DependencyEdgeInfo[];
}

export interface ExternalLinkInfo {
  definition: number;
  definitionName: string;
  reference: string;
  name: string;
  kind: 'face' | 'edges';
  state: ExternalLinkState;
  message: string;
  frozen: boolean;
  locked: boolean;
  broken: boolean;
  lost: boolean;
  sourceName: string;
  sourcePath: number[];
  hostPath: number[];
}

/** A link in the part being edited in context. */
export interface ContextLinkInfo {
  reference: string;
  name: string;
  kind: 'face' | 'edges';
  state: ExternalLinkState;
  frozen: boolean;
  locked: boolean;
  broken: boolean;
  lost: boolean;
  message: string;
  sourceName: string;
  sourcePath: number[];
  hostPath: number[];
  edges: number;
  usedBy: string[];
}

export interface ContextFeatureInfo {
  id: string;
  type: string;
  label: string;
  state: string;
  parameters: Record<string, string>;
  options: Record<string, string>;
  messages: string[];
}

/** The part being edited in the context of the assembly (null when no part is active). */
export interface ContextState {
  definition: number;
  occurrence: number;
  name: string;
  dirty: boolean;
  canUndo: boolean;
  canRedo: boolean;
  features: ContextFeatureInfo[];
  links: ContextLinkInfo[];
  /** Variables of the part with the adaptive mark. */
  variables: ContextVariableInfo[];
  volume: number;
}

export interface NewPartInContextSpec {
  name?: string;
  face: GeometryRef;
  profile?: 'rectangle' | 'circle';
  width?: number;
  height?: number;
  distance?: number;
  outward?: boolean;
  upTo?: GeometryRef;
  fixed?: boolean;
}

export interface ContextRefreshEntry {
  definition?: number;
  reference: string;
  before: ExternalLinkState;
  after: ExternalLinkState;
  applied: boolean;
  message: string;
}

// Assembly features and hole series (B3, docs/assembly/ASSEMBLY_FEATURES.md).
export type AssemblyFeatureKind = 'cut' | 'hole' | 'fillet' | 'chamfer';

export interface FeaturePlacement {
  face?: GeometryRef | null;
  u?: number;
  v?: number;
  origin?: [number, number, number];
  normal?: [number, number, number];
  x?: [number, number, number];
}

export interface AssemblyFeatureSpec {
  kind: AssemblyFeatureKind;
  name?: string;
  targets?: number[][];
  placement?: FeaturePlacement;
  /** 'sketch' (format v32): the closed contours of `sketch`. */
  profile?: 'rectangle' | 'circle' | 'sketch';
  /**
   * JSON of the sketch data of the part module (modeling::SketchData, the text a sketch editor saves),
   * coordinates of the placement frame: X = frame x, Y = normal x X.
   */
  sketch?: string | null;
  /** Edit: absent — keeps the value of the edited feature. */
  suppressed?: boolean;
  width?: number;
  height?: number;
  diameter?: number;
  depth?: number;
  holeType?: 'simple' | 'counterbore' | 'countersink';
  headDiameter?: number;
  headDepth?: number;
  headAngle?: number;
  radius?: number;
  distance?: number;
  edges?: GeometryRef[];
}

export interface AssemblyFeatureInfo extends Required<Omit<AssemblyFeatureSpec, 'placement'>> {
  id: string;
  placement: FeaturePlacement;
  suppressed: boolean;
  messages: string[];
  machined: number;
}

export interface HoleSeriesSpec {
  name?: string;
  thread: number;
  pitch?: number;
  standard?: string;
  row?: number;
  tappedLast?: boolean;
  threadDepth?: number;
  start: FeaturePlacement;
  parts: number[][];
}

export interface SeriesFastenerSpec {
  screw: string;
  nut?: string;
  headWasher?: string;
  nutWasher?: string;
  protrusionPitches?: number;
  engagement?: number;
  strengthClass?: string;
}

export interface HoleSeriesInfo extends Required<HoleSeriesSpec> {
  id: string;
  members: { path: number[]; role: 'clearance' | 'tapped'; feature: string }[];
  stale: boolean;
  autoUpdate: boolean;
  /** Message of the last automatic update that failed, '' — none. */
  updateError: string;
  fastener: (Required<SeriesFastenerSpec> & { length: number; occurrences: number[] }) | null;
}

/** Pipelines (docs/assembly/PIPING.md, format v28). */
export interface PipeSizeInfo {
  key: string;
  outer: number;
  wall: number;
  dn: number;
  massPerMetre: number;
  /** Bend radius of the GOST 17375 elbow, null: no elbow of this diameter. */
  elbowRadius: number | null;
}
export interface PipeStandardInfo {
  id: 'gost3262' | 'gost8732' | 'gost10704';
  name: string;
  verified: boolean;
  sizes: PipeSizeInfo[];
}
export interface PipeRouteInfo {
  id: number;
  name: string;
  occurrence: number;
  /** JSON text of the route. */
  params: string;
  /** The ports or the 3D sketch moved since the route was built. */
  stale: boolean;
  /** Why the last automatic rebuild failed or the ends cannot be resolved, '' — none. */
  updateError: string;
}
export interface PipeReport {
  mode: 'fittings' | 'bent';
  axisLength: number;
  pipeLength: number;
  mass: number;
  trace: [number, number, number][];
  rows: { name: string; quantity: number; length: number; mass: number }[];
  lra: { bend: number; L: number; R: number; A: number; radius: number; end: boolean }[];
  notes: LocalizedText[];
  /** Number of pipe supports. */
  supports: number;
  csvExport: LocalizedText;
  lraExport: LocalizedText;
}

/** Cables and harnesses (docs/assembly/HARNESS.md, format v29). */
export interface HarnessCatalog {
  connectors: { id: string; nameRu: string; nameEn: string; contacts: number }[];
  wires: { section: number; diameter: number }[];
  colors: string[];
  packing: number;
  minBendFactor: number;
  verified: boolean;
}
export interface ConnectorInfo {
  id: number;
  name: string;
  type: string;
  occurrence: number;
  contacts: string[];
}
export interface HarnessInfo {
  id: number;
  name: string;
  occurrence: number;
  /** JSON text of the harness. */
  params: string;
}
export interface HarnessReport {
  branches: { from: string; to: string; length: number; diameter: number; radius: number; minRadius: number }[];
  wires: { name: string; cable: string; section: number; color: string; from: string; to: string; length: number; cut: number }[];
  notes: LocalizedText[];
  csvExport: LocalizedText;
  flat: { dxf: string; svg: string; format: string; scale: number };
}

export type GeneratorKind = 'shaft' | 'vbelt' | 'chain' | 'spring' | 'boltedJoint' | 'spurGear' | 'bevelGear' | 'wormGear';

export interface LocalizedText {
  ru: string;
  en: string;
}

export interface GeneratorField {
  key: string;
  type: 'number' | 'text' | 'choice';
  label: LocalizedText;
  unit: string;
  default: number | string;
  options: string[];
}

export interface GeneratorInfo {
  kind: GeneratorKind;
  title: LocalizedText;
  fields: GeneratorField[];
}

export interface GeneratorRecordInfo {
  id: number;
  kind: GeneratorKind;
  name: string;
  occurrence: number;
  /** JSON object with every field of the kind. */
  params: string;
}

export interface GeneratorReportRow {
  key: string;
  label: LocalizedText;
  unit: string;
  /** null: a text row (see text) or a value that is not finite. */
  value: number | null;
  text: string;
}

export interface GeneratorReport {
  title: LocalizedText;
  sections: { key: string; title: LocalizedText; rows: GeneratorReportRow[] }[];
  notes: { severity: 'warning' | 'review'; text: LocalizedText }[];
  diagrams: { key: string; title: LocalizedText; unit: string; x: number[]; y: number[] }[];
  textExport: LocalizedText;
  csvExport: LocalizedText;
}

export interface AssemblyState {
  /** Engineering generators of the document (format v25). */
  generators: GeneratorRecordInfo[];
  /** Pipeline routes (format v28). */
  pipeRoutes: PipeRouteInfo[];
  /** Connectors and harnesses (format v29). */
  connectors: ConnectorInfo[];
  harnesses: HarnessInfo[];
  /** Lightweight mode: parts whose B-rep is not parsed yet. */
  pendingGeometry: number;
  representations: AssemblyRepresentation[];
  /** Shells of the shrinkwrap command and whether they are stale (format v36). */
  shrinkwraps: ShrinkwrapShell[];
  name: string;
  definitions: DefinitionInfo[];
  occurrences: OccurrenceInfo[];
  mates: MateInfo[];
  /** Folders of the top-level mates. */
  mateFolders: MateFolderInfo[];
  /** Mates of subassembly definitions (solved at flexible occurrences); external ones are read-only. */
  definitionMates: MateInfo[];
  patterns: PatternInfo[];
  explodedViews: ExplodedView[];
  displayStates: DisplayState[];
  activeDisplayState: string;
  solve: SolveReport;
  history: { canUndo: boolean; canRedo: boolean; undoLabel: string; redoLabel: string; depth: number };
  /** Subassemblies being edited in place, outermost first (section 18 of docs/assembly/ASSEMBLY_DOCUMENT.md). */
  edit: { levels: { definition: number; name: string }[]; depth: number; root: string };
  /** The part being edited in the context of the assembly. */
  context: ContextState | null;
  /** External links of all parts with their state (the stale icon of the tree). */
  externalLinks: ExternalLinkInfo[];
  layout: LayoutInfo | null;
  /** Strict publication mode (new links to sources that publish nothing are refused). */
  strictPublications: boolean;
  /** Number of direct links that bypass publications; null unless the strict mode is on. */
  publicationViolations: number | null;
  assemblyFeatures: AssemblyFeatureInfo[];
  holeSeries: HoleSeriesInfo[];
  /** A cycle of the dependency graph with its chain, null without one. */
  dependencyCycle: DependencyCycleInfo | null;
  /** External subassemblies whose registered file changed or that have edits not saved to their file. */
  externalChanges: ExternalSourceChange[];
  /** Occurrence being dragged, or null. */
  dragging: number | null;
  /** Assembly configuration: active designation ('' — base values), its full designation, rows. */
  configuration: { active: string; designation: string; count: number };
  /** Reference meshes (docs/assembly/ASSEMBLY_DOCUMENT.md, section 14): not parts, not in BOM. */
  referenceMeshes: ReferenceMeshInfo[];
  /** Saved sections and measurements (docs/ui/ASSEMBLY_UI.md): in the file, recomputed per state. */
  sections: SavedAssemblySection[];
  measurements: SavedAssemblyMeasurement[];
  /** Thresholds of the analysis panels (format v8). */
  analysis: AnalysisSettings;
  /** Sensors and visualization settings (format v10). */
  sensors: AssemblySensor[];
  visualization: VisualizationSettings;
  collision: CollisionSettings;
  motors: AssemblyMotor[];
  motionStudy: MotionStudySettings;
  animation: AssemblyAnimation;
}

export interface SavedAssemblySection {
  id: string;
  name: string;
  plane: 'X' | 'Y' | 'Z';
  /** world mm along the axis */
  offset: number;
  /** keep the other side */
  flip: boolean;
  /** the model is cut at the plane */
  visible: boolean;
  /** cutting plane in world mm (flip applied) */
  origin: [number, number, number];
  normal: [number, number, number];
}

export interface SavedAssemblySectionSpec {
  name?: string;
  plane?: 'X' | 'Y' | 'Z';
  offset?: number;
  flip?: boolean;
  visible?: boolean;
}

export interface SavedAssemblyMeasurement {
  id: string;
  label: string;
  type: 'distance' | 'angle' | 'radius' | 'area' | 'length';
  unit: 'mm' | 'mm2' | 'deg';
  /** current value; the last one found when dangling */
  value: number;
  /** radius only */
  diameter: number;
  dangling: boolean;
  /** which element is gone and why */
  reason: string;
  /** what to draw, world mm (empty when dangling) */
  points: Array<[number, number, number]>;
  a: GeometryRef;
  b: GeometryRef | null;
}

export interface SavedAssemblyMeasurementSpec {
  type: 'distance' | 'angle' | 'radius' | 'area' | 'length';
  a: GeometryRef;
  b?: GeometryRef;
  label?: string;
}

export interface ReferenceMeshInfo {
  id: number;
  name: string;
  fileName: string;
  format: 'stl' | '3mf';
  bytes: number;
  unit: MeshUnit;
  /** world placement of the mesh (file units scaled to mm first) */
  placement: Placement;
  visible: boolean;
  opacity: number;
  report: MeshReadReport;
  /** of the world mesh */
  properties: MeshProperties | null;
}

export interface ReferenceMeshSpec {
  fileName: string;
  data: Uint8Array;
  format?: 'stl' | '3mf';
  name?: string;
  unit?: MeshUnit;
  placement?: PlacementInput;
}

export interface ReferenceMeshChanges {
  name?: string;
  unit?: MeshUnit;
  placement?: PlacementInput;
  visible?: boolean;
  opacity?: number;
}

export type AssemblyColumnKind =
  | 'suppression'
  | 'configuration'
  | 'mateValue'
  | 'fixed'
  | 'placement'
  | 'color'
  | 'patternCount'
  | 'featureSuppression'
  | 'featureParameter';

export interface AssemblyConfigurationColumn {
  kind: AssemblyColumnKind;
  /** Occurrence id (suppression, configuration, fixed, placement, color), mate id (mateValue) or pattern id (patternCount). */
  target: number;
  /** featureParameter: depth, width, height, diameter, radius, distance, headDiameter, headDepth, headAngle, u, v. */
  parameter?: string;
}

/** Column of configurationTable(): with its CSV title, component/mate label, unit and choices. */
export interface AssemblyConfigurationColumnInfo extends AssemblyConfigurationColumn {
  title: string;
  label: string;
  /** mateValue: 'mm' | 'deg' | 'ratio'. */
  unit: string;
  /** configuration: configurations of the component's document. */
  options: PartConfigurationInfo[];
}

export interface AssemblyConfigurationRow {
  designation: string;
  name: string;
  /** One per column: suppression '1'/'0', configuration designation or '#' (as saved),
   *  mate value (mm, degrees, ratio); '' — base value. */
  cells: string[];
}

export interface AssemblyConfigurationTable {
  columns: AssemblyConfigurationColumn[];
  rows: AssemblyConfigurationRow[];
  /** '' — base values. */
  active?: string;
}

export interface AssemblyConfigurationTableInfo {
  columns: AssemblyConfigurationColumnInfo[];
  rows: (AssemblyConfigurationRow & { fullDesignation: string })[];
  active: string;
  /** Base values of the columns. */
  base: string[];
  /** Designation of the assembly in the active configuration. */
  designation: string;
}

export interface ConfigurationActivation {
  designation: string;
  fullDesignation: string;
  excluded: number[];
  /** Mates switched off because a component is excluded (not an error). */
  disabledMates: { mate: number; occurrence: number }[];
  /** Mates that lost a reference when a component changed configuration. */
  brokenMates: { mate: number; occurrence: number; reason: string }[];
  solve: SolveReport | null;
}

export interface ConfigurationBomRow {
  definition: number;
  kind: 'part' | 'assembly';
  designation: string;
  name: string;
  material: string;
  /** Per configuration (index of ConfigurationBom.configurations); 0 — absent. */
  quantities: number[];
  unitVolume: number;
  unitMass: number | null;
}

export interface ConfigurationBom {
  configurations: {
    designation: string;
    fullDesignation: string;
    name: string;
    totalMass: number | null;
    totalVolume: number;
    totalParts: number;
  }[];
  /** First level of the composition (specification lines). */
  rows: ConfigurationBomRow[];
  /** All parts of the product. */
  parts: ConfigurationBomRow[];
}

export interface PlacedPart {
  path: number[];
  pathName: string;
  definition: number;
  /** Key of the definition mesh (part coordinates); null for a part without geometry. */
  mesh: string | null;
  world: Placement;
  color: Color | null;
  /** Reference geometry of a skeleton: drawn see-through. */
  skeleton?: boolean;
}

export interface AssemblySectionResult {
  area: number;
  polylines: Float32Array[];
  parts: number;
}

export interface AssemblyMesh extends KernelMesh {
  /** Coarser levels of detail (lod: true or a lightweight part), finest first. */
  lods?: KernelMesh[];
  /** Box of the part: min x, y, z, max x, y, z. */
  box?: number[];
}

export interface AssemblyTessellation {
  meshes: Record<string, AssemblyMesh>;
  occurrences: PlacedPart[];
}

export interface ExplodeOptions {
  /** Index of the exploded view. */
  view?: number;
  /** Step s runs on clamp(progress − s, 0, 1). */
  progress?: number;
}

export interface TessellateOptions extends ExplodeOptions {
  /** Cached meshes with every level of detail (mesh.lods, coarser) and the box of the part. */
  lod?: boolean;
  params?: { linearDeflection?: number; angularDeflection?: number; relative?: boolean };
  /** Mesh keys the caller already holds: not sent again. */
  skip?: string[];
}

export type AssemblyMeasureElement = { path: number[]; kind: ElementKind; index: number };
export type AssemblyMeasureSpec =
  | { type: 'distance'; a: AssemblyMeasureElement | MeshPointElement; b: AssemblyMeasureElement | MeshPointElement }
  | { type: 'distance' | 'angle'; a: AssemblyMeasureElement; b: AssemblyMeasureElement }
  | { type: 'length' | 'area' | 'radius'; a: AssemblyMeasureElement };

export interface EntityInfo {
  type: 'point' | 'axis' | 'plane' | 'cylinder' | 'sphere';
  point: Vec3;
  direction?: Vec3;
  radius?: number;
}

export interface ElementInfo {
  path: number[];
  kind: ElementKind;
  index: number;
  geometry: string;
  name: string | null;
  /** World coordinates; null when the element has no mate entity (entityError says why). */
  entity: EntityInfo | null;
  entityError?: string;
}

export interface InterferenceReport {
  parts: { path: number[]; pathName: string; definition: number; fastener: boolean }[];
  pairs: {
    a: number;
    b: number;
    kind: 'interference' | 'touching' | 'fastenerThread' | 'coincidentFaces';
    volume: number;
    distance: number;
    /** mm², coincident faces only */
    coincidentArea: number;
  }[];
  totalPairs: number;
  candidatePairs: number;
  /** Of the interferences only. */
  totalVolume: number;
  /** Of the threaded fastener overlaps. */
  fastenerVolume: number;
}

export interface BomRow {
  position: number;
  positionPath: string;
  level: number;
  definition: number;
  kind: 'part' | 'assembly';
  designation: string;
  name: string;
  material: string;
  quantity: number;
  /** mm^3 */
  unitVolume: number;
  /** kg */
  unitMass: number | null;
  totalMass: number | null;
  children: BomRow[];
  /** Lengthwise stock of one unit of a part row (frame members, pipes). */
  stock: { profile: string; length: number; quantity: number; mass: number }[];
  /** A subassembly made of the members of a frame. */
  frame: boolean;
}

/** Total consumption of a profile or pipe; length in mm. */
export interface StockTotalInfo {
  profile: string;
  material: string;
  length: number;
  pieces: number;
  mass: number;
}

export interface Bom {
  rows: BomRow[];
  totalMass: number | null;
  totalVolume: number;
  totalParts: number;
  materials: StockTotalInfo[];
}

export interface StandardPartSpec {
  family: string;
  designation: string;
  /** Length (mm) from StandardFamilyInfo.lengths; absent — the default length. */
  length?: number;
}

export interface StandardPartInsertSpec extends StandardPartSpec {
  placement?: { position?: [number, number, number]; rotation?: [number, number, number, number] };
  fixed?: boolean;
  beside?: boolean;
  matchReferences?: boolean;
}

export type DataLevel = 'user' | 'project';

export interface StandardTableLoadReport {
  ok: boolean;
  errors: string[];
  tableId: string;
  replaced: number;
  added: number;
}

export interface StandardUpdateResult {
  state: AssemblyState;
  updated: number[];
  failed: string[];
  brokenMates: number[];
}

export interface StandardFamilyInfo {
  /** Data level and check status of the rows of the loaded table. */
  level?: 'builtin' | 'user' | 'project';
  rows?: Record<string, { verified: boolean; level: 'builtin' | 'user' | 'project' }>;
  id: string;
  standard: string;
  source: string;
  verification: string;
  verified: boolean;
  designations: string[];
  /** Length series by designation (families with a length parameter; else empty). */
  lengths: Record<string, number[]>;
  defaultLengths: Record<string, number>;
}

/** A part document usable as a user library part (describeLibraryPart). */
export interface LibraryPartDescription {
  name: string;
  designation: string;
  configurations: PartConfigurationInfo[];
  mateReferences: string[];
}

export interface StandardPartDescription {
  designation: string;
  equivalentDesignation: string;
  material: string;
  density: number;
  volume: number;
  mass: number;
  dimensions: Record<string, number>;
  mateReferences: string[];
}

export interface FastenerSpec {
  /** Standard id from fastenerCatalog(), e.g. 'iso-4017'. */
  standard: string;
  size: number;
  /** Bolt, screw: shank length; pin: length. */
  length?: number;
  /** Bolt, screw, nut: thread pitch, mm; 0 or absent - coarse; else one of finePitches[size]. */
  pitch?: number;
  /** Bolt, screw: '8.8' (GOST 1759.4 / ISO 898-1); nut: '8' (GOST 1759.5 / ISO 898-2). */
  strengthClass?: string;
}

export interface HoleSite {
  hole: GeometryRef;
  entryFace: GeometryRef;
  exitFace: GeometryRef | null;
  radius: number;
  depth: number;
}

export interface FastenerInsertSpec {
  part: number[];
  /** World direction from the head to the tip. */
  insertion: Vec3;
  radius: number;
  tolerance?: number;
  /** Hole face indices to use (default: every hole of this radius along the direction). */
  holes?: number[];
  screw: FastenerSpec;
  headWashers?: FastenerSpec[];
  nutWashers?: FastenerSpec[];
  nut?: FastenerSpec | null;
}

export interface StackPlacement {
  site: HoleSite;
  screw: number;
  headWashers: number[];
  nutWashers: number[];
  nut: number | null;
  mates: number[];
  grip: number;
  protrusion: number;
}

export interface FastenerStandardInfo {
  id: string;
  designation: string;
  kind: 'hex-bolt' | 'socket-head-screw' | 'hex-nut' | 'plain-washer' | 'spring-washer' | 'parallel-pin';
  gost: boolean;
  counterpart: string | null;
  sizes: number[];
  /** Fine pitches by size ('10' -> [1.25, 1]); empty arrays - none. */
  finePitches: Record<string, number[]>;
  /** Strength classes by size; empty arrays for washers and pins. */
  strengthClasses: Record<string, string[]>;
  verified: boolean;
  source: string;
  verification: string;
}

export interface FastenerDescription {
  kind: FastenerStandardInfo['kind'];
  name: string;
  designation: string;
  equivalentDesignation: string;
  material: string;
  strengthClass: string;
  density: number;
  volume: number;
  mass: number;
  thread: { present: boolean; designation: string; pitch: number; fine: boolean; length: number };
  dimensions: Record<string, number>;
}

export interface LoadReport {
  fileVersion: number;
  migrated: boolean;
  sources: { definition: number; name: string; source: string; status: string; message: string }[];
  mates: { mate: number; name: string; outcome: string; message: string }[];
  warnings: string[];
}

export interface InsertPartSpec {
  name?: string;
  format?: 'part-json' | 'step' | 'iges';
  /** Part JSON text; STEP/IGES as text or file bytes (a Uint8Array is read without a copy in module memory). */
  data: string | Uint8Array;
  placement?: PlacementInput;
  properties?: Partial<PartProperties>;
  fixed?: boolean;
  parent?: number;
  /** Top level: move the new component next to the assembly along +X (20 mm gap). */
  beside?: boolean;
  /** Part source name of a part document (default "<name>.part.json" when it has a configuration table). */
  source?: string;
  /** Configuration of the part document to insert ('' — as saved). */
  configuration?: string;
  /** Mate the new component to the same-named mate references of the assembly (result.referenceMates). */
  matchReferences?: boolean;
}

export interface SimplifyRules {
  /** Parts whose bounding box diagonal is smaller (mm) are excluded; 0: off. */
  minSize?: number;
  fasteners?: boolean;
  internal?: boolean;
  exclude?: number[][];
  keep?: number[][];
}

export interface Exclusion {
  path: number[];
  reason: 'small' | 'fastener' | 'internal' | 'listed';
}

export interface ShrinkwrapInfo {
  occurrence: number;
  volume: number;
  bodies: number;
  solids: number;
  facesBefore: number;
  facesAfter: number;
  featuresRemoved: number;
  excluded: Exclusion[];
}

export interface SupplierExportInfo {
  step: string;
  parts: number;
  definitions: number;
  featuresRemoved: number;
  excluded: Exclusion[];
}

export interface AssemblyRepresentation {
  id: number;
  name: string;
  rules: Required<SimplifyRules>;
}

export class AssemblyDocumentHandle {
  readonly handle: number;
  readonly disposed: boolean;
  dispose(): void;
  state(): AssemblyState;
  save(options?: { embedGeometry?: boolean; indent?: number; geometryCache?: boolean }): string;
  /** Lightweight mode: parts whose B-rep is not parsed yet. */
  pendingGeometry(): number;
  /** Lightweight mode: parses every deferred B-rep. */
  loadGeometry(): boolean;
  setRepresentation(spec: { id?: number; name?: string; rules: SimplifyRules }): number;
  removeRepresentation(id: number): boolean;
  evaluateRules(rules: SimplifyRules): Exclusion[];
  shrinkwrap(occurrence: number, options?: { rules?: SimplifyRules; minFeature?: number; removeInvisible?: boolean }): ShrinkwrapInfo;
  /** Wraps the source of a shell again with the recorded options (an undo step); `state().shrinkwraps` lists the stale ones. */
  updateShrinkwrap(definition: number): ShrinkwrapUpdateInfo;
  exportSupplierStep(options?: { rules?: SimplifyRules; minFeature?: number }): SupplierExportInfo;
  exportStep(options?: { schema?: 'AP214' | 'AP242'; displayState?: string; stateLayers?: boolean; omitHidden?: boolean }): string;
  /** STEP as a set of files with external references (AP242 by default), the main file first. */
  exportStepSet(options?: { stem?: string; schema?: 'AP214' | 'AP242'; pmi?: boolean }): StepSetFile[];
  /** The same with the notes: `warnings` names the parts whose dimensions (`pmi`) could not be written. */
  exportStepSetReport(options?: { stem?: string; schema?: 'AP214' | 'AP242'; pmi?: boolean }): { files: StepSetFile[]; warnings: string[] };
  exportFile(format: ExportFormat, options?: ExportOptions): Uint8Array;
  massProperties(): AssemblyMassProperties;
  insertPart(spec: InsertPartSpec): { definition: number; occurrence: number; referenceMates?: ReferenceMateReport };
  insertOccurrence(spec: {
    definition: number;
    placement?: PlacementInput;
    name?: string;
    parent?: number;
    fixed?: boolean;
    beside?: boolean;
    /** Mate to the same-named mate references; the result is then { occurrence, referenceMates }. */
    matchReferences?: boolean;
  }): number | { occurrence: number; referenceMates: ReferenceMateReport };
  /** Opens a subassembly for editing in place: this handle edits its document until finishSubassembly. */
  editSubassembly(definition: number): AssemblyState;
  /** commit = true writes the subassembly into its definition (one history step), false discards the edit. */
  finishSubassembly(commit?: boolean): AssemblyState;
  /** Files of external subassemblies edited in place and not saved yet. */
  pendingSources(): { source: string; text: string }[];
  /** The file `source` is saved with `text`. */
  sourceSaved(source: string, text: string): void;
  externalChanges(): ExternalSourceChange[];
  /** Reads the registered file again; the edit made in place is discarded. */
  reloadSubassembly(definition: number): { removed: number[]; broken: { mate: number; reason: string }[] };
  /** Reads the registered file of a part again (an undo step); an unchanged geometry renews only the hash of the file. */
  reloadPart(definition: number): { kept: number[]; remapped: number[]; broken: { mate: number; reason: string }[] };
  insertSubassembly(spec: { source: string; name?: string; placement?: PlacementInput; fixed?: boolean; beside?: boolean }): {
    definition: number;
    occurrence: number;
  };
  removeOccurrence(id: number): void;
  setOccurrence(
    id: number,
    changes: {
      fixed?: boolean;
      suppressed?: boolean;
      name?: string;
      designation?: string;
      placement?: PlacementInput;
      color?: number[] | null;
      /** Configuration of the component's part document ('' — as saved). */
      configuration?: string;
      /** Subassembly flexible (parts are solver variables) or rigid (one body). */
      flexible?: boolean;
    },
  ): void;
  /** A part of a flexible subassembly by path [occurrence, ...part]. */
  setComponent(path: number[], changes: { placement?: PlacementInput; fixed?: boolean }): void;
  setProperties(definition: number, properties: Partial<PartProperties>): void;
  addMate(spec: MateSpec): number;
  editMate(id: number, spec: MateSpec): void;
  removeMate(id: number): void;
  setMateSuppressed(id: number, suppressed: boolean): void;
  suggestMates(spec: { a: GeometryRef; b: GeometryRef }): MateSuggestion;
  previewMates(spec: { occurrence: number; mates: MateSpec[] }): MatePreview;
  applyMates(spec: { occurrence: number; mates: MateSpec[]; label?: string }): number[];
  mateByReferences(occurrence: number): ReferenceMateReport;
  createPartInContext(spec: NewPartInContextSpec): {
    definition: number;
    occurrence: number;
    sketch: string;
    extrude: string;
    reference: string;
    upToReference: string;
    state: AssemblyState;
  };
  contextOpen(occurrence: number): AssemblyState;
  contextClose(commit: boolean): AssemblyState;
  contextAddLink(spec: {
    source: number[];
    kind?: 'face' | 'edges';
    elements: { index?: number; name?: string }[];
    name?: string;
  }): { reference: string; state: AssemblyState };
  contextLink(
    reference: string,
    op: 'freeze' | 'unfreeze' | 'lock' | 'unlock' | 'break' | 'remove' | 'rename',
    arg?: string,
  ): AssemblyState;
  contextRefresh(apply: boolean): { entries: ContextRefreshEntry[]; changed: boolean; state: AssemblyState };
  contextAddFeature(spec: {
    type: string;
    id?: string;
    label?: string;
    parameters?: Record<string, string>;
    options?: Record<string, string>;
    links?: Record<string, string>;
  }): { id: string; state: AssemblyState };
  contextEditFeature(
    id: string,
    patch: { parameters?: Record<string, string>; options?: Record<string, string> },
  ): AssemblyState;
  contextRemoveFeature(id: string): AssemblyState;
  contextProjectEdges(sketch: string, link: string, construction?: boolean): { created: number[]; state: AssemblyState };
  contextUndo(): AssemblyState;
  contextRedo(): AssemblyState;
  contextVariable(name: string, expression: string): AssemblyState;
  contextAdaptive(variable: string, adaptive: boolean, bounds?: { min?: number; max?: number }): AssemblyState;
  solveAdaptive(): {
    parameters: AdaptiveResultInfo[];
    converged: boolean;
    residualNorm: number;
    iterations: number;
    evaluations: number;
    /** Kernel messages: adaptive parts left underdetermined across. */
    warnings: string[];
    state: AssemblyState;
  };
  createGenerator(spec: { kind: GeneratorKind; params: string; name?: string }): { generator: number; state: AssemblyState };
  updateGenerator(spec: { generator: number; params: string }): { notes: string[]; state: AssemblyState };
  createPipeRoute(spec: { params: string; name?: string }): { route: number; state: AssemblyState };
  updatePipeRoute(spec: { route: number; params?: string }): { state: AssemblyState };
  pipeReport(id: number): PipeReport;
  insertConnector(spec: { params: string }): { connector: number; state: AssemblyState };
  createHarness(spec: { params: string; name?: string }): { harness: number; state: AssemblyState };
  updateHarness(spec: { harness: number; params?: string }): { state: AssemblyState };
  harnessReport(id: number): HarnessReport;
  generatorReport(id: number): GeneratorReport;
  addSkeleton(spec: { name: string; document: string }): { definition: number; occurrence: number; state: AssemblyState };
  publications(occurrence: number): PublicationsInfo;
  publish(spec: { occurrence: number; name: string; feature?: string; element?: { kind: 'face' | 'edge'; index: number } }): {
    publication: string;
    state: AssemblyState;
  };
  editPublication(definition: number, publication: string, op: 'rename' | 'remove', arg?: string): AssemblyState;
  partFromSkeleton(spec: PartFromSkeletonSpec): { definition: number; occurrence: number; state: AssemblyState };
  contextCopyGeometry(source: number, publications: string[], linked?: boolean): { features: string[]; state: AssemblyState };
  setLayout(text: string): AssemblyState;
  addAssemblyFeature(spec: AssemblyFeatureSpec): { id: string; state: AssemblyState };
  editAssemblyFeature(id: string, spec: AssemblyFeatureSpec): AssemblyState;
  removeAssemblyFeature(id: string): AssemblyState;
  suppressAssemblyFeature(id: string, suppressed: boolean): AssemblyState;
  addHoleSeries(spec: HoleSeriesSpec): { id: string; state: AssemblyState };
  updateHoleSeries(id: string, spec: HoleSeriesSpec): AssemblyState;
  setHoleSeriesAutoUpdate(id: string, autoUpdate: boolean): AssemblyState;
  removeHoleSeries(id: string): AssemblyState;
  smartFastener(id: string, spec: SeriesFastenerSpec): {
    length: number;
    required: number;
    grip: number;
    screw: string;
    designation: string;
    state: AssemblyState;
  };
  removeLayout(): AssemblyState;
  driveLayout(constraint: number, value: number): AssemblyState;
  sweepLayout(constraint: number, from: number, to: number, steps: number): LayoutSweepResult;
  /** The layout sketch as the JSON text of a sketch (null: no layout). */
  layoutSketch(): string | null;
  /** Poses of the layout when the point `local` of the block instance is pulled to `target`; the document and the
   * history do not change. Rejects when the mechanism has no freedom or does not assemble there. */
  layoutDragPreview(instance: number, local: [number, number], target: [number, number]): LayoutSolutionInfo;
  /** The same drag, stored: one history step, the bound components follow. */
  layoutDrag(instance: number, local: [number, number], target: [number, number]): AssemblyState;
  /** Full side of a skeleton in mm, or { fit: margin } to cover the parts (margin 0.2 = 20 %, rounded up to 10 mm). */
  skeletonSize(definition: number, size: number | { fit: number }): { size: number; state: AssemblyState };
  publicationViolations(): PublicationViolationInfo[];
  /** Rebinds the direct link to a publication (omitted: the one that covers the elements of the link). */
  rebindLink(definition: number, reference: string, publication?: string): { violations: PublicationViolationInfo[]; state: AssemblyState };
  strictPublications(on: boolean): AssemblyState;
  /** levels: { [instance]: level }; block: work on one block only (the parts and components of the others stay). */
  layoutParts(thickness?: number, levels?: Record<number, number>, block?: string): {
    created: number[];
    rebuilt: number[];
    added: number[];
    moved: number[];
    removed: number[];
    state: AssemblyState;
  };

  rebuildInContext(only?: number[]): {
    rebuilt: number[];
    adaptive: AdaptiveResultInfo[];
    entries: ContextRefreshEntry[];
    passes: number;
    state: AssemblyState;
  };
  externalLinks(): ExternalLinkInfo[];
  retargetMate(id: number, side: number, ref: GeometryRef): void;
  matesOf(occurrence: number): number[];
  addMateFolder(spec: { name: string; mates?: number[] }): number;
  renameMateFolder(id: number, name: string): void;
  removeMateFolder(id: number): void;
  moveMateToFolder(mate: number, folder: number | null): void;
  setMateFolderSuppressed(id: number, suppressed: boolean): void;
  solve(): SolveReport;
  undo(): void;
  redo(): void;
  dragBegin(occurrence: number, point: Vec3): { localPoint: Vec3 };
  dragBeginComponent(path: number[], point: Vec3): { localPoint: Vec3 };
  dragMove(target: Vec3, options?: { changedOnly?: boolean }): {
    solve: SolveReport;
    placement: Placement;
    grabbed: Vec3;
    placements: PlacedPart[];
    collision: CollisionMoveInfo | null;
  };
  dragEnd(): void;
  dragCancel(): void;
  addPattern(
    spec: Record<string, unknown> & {
      kind: 'linear' | 'circular' | 'feature' | 'curve' | 'chain' | 'points' | 'table';
      seed: number;
    },
  ): number;
  removePattern(id: number): void;
  editPattern(id: number, spec: Record<string, unknown>): void;
  setPatternSkip(id: number, keys: string[]): void;
  explodePattern(id: number): void;
  mirrorComponent(spec: {
    occurrence: number;
    plane: { point: Vec3; normal: Vec3 };
    mode?: 'auto' | 'rotated' | 'new';
    localPlane?: 'YZ' | 'XZ' | 'XY';
    name?: string;
  }): MirrorReport;
  formSubassembly(spec: { components: number[][]; name?: string; flexible?: boolean }): FormSubassemblyReport;
  dissolveSubassembly(path: number[]): DissolveReport;
  moveToParent(spec: { source: number[]; parent: number[] }): MoveToParentReport;
  copyComponents(spec: {
    components: number[][];
    step?: PlacementInput;
    count?: number;
    withMates?: boolean;
    keepExternalReferences?: boolean;
  }): CopyComponentsReport;
  moveComponents(spec: MoveSpec & { components: number[][] }): { delta: Placement };
  alignComponent(spec: { occurrence: number; mates: MateSpec[] }): { placement: Placement };
  addExplodedView(view: ExplodedView): number;
  setExplodedView(index: number, view: ExplodedView): void;
  autoExplodedView(options?: {
    mode?: 'mates' | 'radial';
    gap?: number;
    minDistance?: number;
    pivot?: Vec3;
    axis?: Vec3;
    distance?: number;
    name?: string;
    /** Increase the distances until the exploded parts do not intersect. */
    avoidCollisions?: boolean;
  }): ExplodedView & {
    pathCollisions: { a: number[]; b: number[]; progress: number; final: boolean }[];
  };
  explodeLines(options: { view: number; progress?: number; extension?: number; arcSegments?: number }): ExplodeLine[];
  explodeAnimation(options: { view: number; fps?: number; assemble?: boolean }): {
    frames: number[];
    duration: number;
    easing: string;
    fullProgress: number;
  };
  addDisplayState(state: DisplayState): void;
  setDisplayState(name: string, state: DisplayState): void;
  removeDisplayState(name: string): void;
  activateDisplayState(name: string): void;
  resolveDisplay(name?: string): ResolvedDisplay[];
  configurationsToXlsx(): Uint8Array;
  configurationsFromXlsx(bytes: Uint8Array): AssemblyConfigurationTableInfo;
  removeExplodedView(index: number): void;
  tessellate(options?: TessellateOptions): AssemblyTessellation;
  placements(options?: ExplodeOptions): PlacedPart[];
  element(ref: GeometryRef): ElementInfo;
  /** Measurement between elements of placed parts, world coordinates; mm and degrees. */
  measure(spec: AssemblyMeasureSpec): Measurement;
  addSection(spec: SavedAssemblySectionSpec): string;
  editSection(id: string, edits: SavedAssemblySectionSpec): void;
  removeSection(id: string): void;
  addMeasurement(spec: SavedAssemblyMeasurementSpec): string;
  removeMeasurement(id: string): void;
  setMeasurementLabel(id: string, label: string): void;
  /** Section of all placed parts by a plane: summed area (mm^2), contour polylines, cut parts. */
  section(plane: SectionPlane, deflection?: number, options?: ExplodeOptions): AssemblySectionResult;
  insertMesh(spec: ReferenceMeshSpec): number;
  setMesh(id: number, changes: ReferenceMeshChanges): void;
  removeMesh(id: number): void;
  meshGeometry(id: number): MeshGeometry;
  meshSection(id: number, plane: SectionPlane): MeshSectionResult;
  interference(options?: {
    reportTouching?: boolean;
    includeSameTopLevel?: boolean;
    volumeTolerance?: number;
    contactTolerance?: number;
    /** Pairs on the module's threads (default true; the report is the same with false). */
    parallelPairs?: boolean;
    /** Level 2 (docs/assembly/ANALYSIS.md, section 4): a fastener in a threaded hole is 'fastenerThread'. */
    fastenerFilter?: boolean;
    threadDepthRatio?: number;
    fastenerDefinitions?: number[];
    /** Contact over coincident faces is 'coincidentFaces' with its area. */
    separateCoincidentFaces?: boolean;
    coincidentAreaTolerance?: number;
    /** Interferences by volume descending, then the other classes. */
    sortByVolume?: boolean;
  }): InterferenceReport;
  clearance(options?: ClearanceOptions): ClearanceReport;
  minimumDistance(a: ClearanceGroup, b: ClearanceGroup): { distance: number; pointA: Vec3; pointB: Vec3 };
  coaxiality(options?: CoaxialityOptions): CoaxialityReport;
  /** One history step. */
  setAnalysisSettings(changes: Partial<AnalysisSettings>): void;
  /**
   * Comparison with a base assembly: an open document or the text of a saved one (this document is the
   * current one). Tolerances: positionTolerance (mm), angleTolerance (degrees), geometryTolerance.
   */
  compare(
    base: AssemblyDocumentHandle | string,
    options?: { positionTolerance?: number; angleTolerance?: number; geometryTolerance?: number },
  ): AssemblyComparison;
  /** options override the saved settings without changing the document. */
  visualization(options?: Partial<VisualizationSettings>): VisualizationReport;
  /** One history step. */
  setVisualization(changes: Partial<VisualizationSettings>): void;
  /** Collision settings (format v16); one history step. */
  setCollision(changes: Partial<CollisionSettings>): void;
  /** Pairs of parts that collide now. */
  collisions(options?: { deflection?: number; clearance?: number; contactTolerance?: number; volumeTolerance?: number }): { contacts: CollisionContact[]; parts: number };
  /** Motors (docs/assembly/MOTION.md); one history step each. */
  addMotor(spec: { mate: number; law?: Partial<MotionLaw>; name?: string; enabled?: boolean }): string;
  editMotor(id: string, changes: { mate?: number; law?: Partial<MotionLaw>; name?: string; enabled?: boolean }): void;
  removeMotor(id: string): void;
  /** Current value of the driven quantity of a drivable mate (oriented angle, degrees; distance, mm). */
  measureMate(mate: number): { value: number; kind: 'rotary' | 'linear' };
  setMotionStudy(changes: { duration?: number; steps?: number; probes?: { id?: string; name?: string; path: number[]; point: Vec3 }[] }): void;
  setAnimation(spec: {
    fps?: number;
    keyframes?: {
      time: number;
      label?: string;
      ease?: 'linear' | 'smooth';
      placements?: { occurrence: number; placement: PlacementInput }[];
      visibility?: { occurrence: number; visible: boolean }[];
      camera?: AnimationCamera | null;
      explode?: AnimationExplode | null;
    }[];
  }): void;
  sampleAnimation(times: number[]): AnimationFrame[];
  /** A trajectory as a sketch curve (see AssemblyKernel.traceSketch). */
  traceSketch(spec: TraceSketchSpec): TraceSketchResult;
  chains(): { chains: { chain: ToleranceChain; evaluation: ChainEvaluation }[] };
  buildChain(spec: { a: GeometryRef; b: GeometryRef }): { chain: ToleranceChain; evaluation: ChainEvaluation };
  manualChainLink(spec: { from: GeometryRef; to: GeometryRef }): { link: ChainLink };
  addChain(chain: ToleranceChain): { id: string };
  editChain(id: string, chain: ToleranceChain): void;
  removeChain(id: string): void;
  /** Inverse problem: proposal of tolerances of the links, nothing is written (apply with editChain). */
  chainDistribute(spec: ChainDistributeSpec): ChainDistribution;
  chainReport(spec: { id: string; format: 'csv' | 'svg' | 'dxf'; russian?: boolean }): { text: string };
  /** Runs the motion study on a copy of the document; the document is not changed. */
  runMotion(options?: MotionOptions): MotionResult;
  sensors(): SensorReport;
  /** One history step; returns the ID of the sensor. */
  addSensor(spec: SensorSpec): string;
  editSensor(id: string, changes: SensorSpec): void;
  removeSensor(id: string): void;
  insertFrame(spec: { data: string; name?: string; components?: boolean; source?: string; placement?: unknown }): {
    occurrence: number;
    members: number;
    definitions: number;
    state: AssemblyState;
  };
  updateFrame(spec: { occurrence: number; data: string }): { state: AssemblyState };
  bom(mode?: 'flat' | 'structured'): Bom;
  /** Assembly configuration table with current values (docs/assembly/ASSEMBLY_DOCUMENT.md, 8.2). */
  configurationTable(): AssemblyConfigurationTableInfo;
  /** Whole table, one undo step; table.active is applied and solved. */
  setConfigurationTable(table: AssemblyConfigurationTable): void;
  /** One undo step: composition of the configuration, then solve ('' — base values). */
  activateConfiguration(designation: string): ConfigurationActivation;
  configurationsToCsv(options?: { decimal?: '.' | ','; bom?: boolean }): string;
  /** Parses CSV against the document; apply the result with setConfigurationTable. */
  configurationsFromCsv(csv: string): AssemblyConfigurationTableInfo;
  /** Composition of every configuration (GOST 2.113 group specification). */
  configurationBom(): ConfigurationBom;
  findHoles(spec: { part: number[]; insertion: Vec3; radius: number; tolerance?: number }): HoleSite[];
  insertFasteners(spec: FastenerInsertSpec): StackPlacement[];
  insertStandardPart(spec: StandardPartInsertSpec): { definition: number; occurrence: number };
  /** Definitions of standard parts whose table rows have changed since they were inserted. */
  outdatedStandardParts(): number[];
  updateStandardParts(): StandardUpdateResult;
}

export interface AssemblyInfo {
  occtVersion: string;
  liveDocuments: number;
  cachedMeshes: number;
  sources: string[];
  formatVersion: number;
  /** Threads the module computes with: 1 in the single-threaded build; with pthreads the factory
   * option bendcoreThreads (default min(4, hardwareConcurrency)). docs/ui/APP_SHELL.md. */
  threads: number;
}

export class AssemblyKernel {
  info(): AssemblyInfo;
  fastenerCatalog(): FastenerStandardInfo[];
  standardPartCatalog(): StandardFamilyInfo[];
  describeStandardPart(spec: StandardPartSpec): StandardPartDescription;
  pipeCatalog(): { standards: PipeStandardInfo[] };
  harnessCatalog(): HarnessCatalog;
  generatorCatalog(): GeneratorInfo[];
  calculateGenerator(spec: { kind: GeneratorKind; params: string }): GeneratorReport;
  /** Built-in material library of the kernel (the list of the part page). */
  materials(): LibraryMaterial[];
  /** Materials of the user or project level ('bendcore-materials' text; '' clears the level). */
  loadMaterials(level: DataLevel, text: string): number;
  /** A standard table of the user or project level over the built-in one. */
  loadStandardTable(level: DataLevel, text: string): StandardTableLoadReport;
  clearStandardTables(level: DataLevel): boolean;
  describeFastener(spec: FastenerSpec): FastenerDescription;
  /** A trajectory as a sketch curve (docs/assembly/MOTION.md): interpolated splines through fixed points of the plane. */
  traceSketch(spec: TraceSketchSpec): TraceSketchResult;
  registerSource(name: string, text: string): void;
  /** Time spent in the module by call since the last reset (the opening profile of the page). */
  callTimings(): { name: string; calls: number; totalMs: number; maxMs: number }[];
  resetCallTimings(): void;
  importStepSet(files: ProjectFile[], mainName: string, options?: { pmi?: boolean }): AssemblyDocumentHandle;
  projectInspect(files: ProjectFile[]): ProjectInspection;
  projectRename(files: ProjectFile[], from: string, to: string): ProjectChange;
  projectRetarget(files: ProjectFile[], oldTarget: string, newTarget: string): ProjectChange;
  projectBind(files: ProjectFile[], bindings: NonNullable<ProjectPackOptions['bindings']>): ProjectChange;
  projectPack(files: ProjectFile[], root: string, options?: ProjectPackOptions): Uint8Array;
  projectUnpack(bytes: Uint8Array): { root: string; files: ProjectFile[] };
  /** Part document whose configurations components may use. */
  registerPartSource(name: string, text: string): { configurations: PartConfigurationInfo[] };
  /** The text of a part document registered by registerPartSource, or null. */
  partSourceText(name: string): string | null;
  /** Checks that a part document is a library part: sizes (configurations) and mate references. */
  describeLibraryPart(text: string): LibraryPartDescription;
  /**
   * The part document with the configuration table made of the rows of a library table
   * ("bendcore-library-table"; keys of `values` are variables of the part). `source` is the source name of the part
   * and the tableId of the table. Errors: an unknown variable (named), another tableId, a size that does not rebuild.
   */
  applyLibraryTable(text: string, table: string, source: string): string;
  createDocument(name?: string): AssemblyDocumentHandle;
  loadDocument(json: string, options?: { lightweight?: boolean }): { document: AssemblyDocumentHandle; report: LoadReport };
  /** STEP text or file bytes; bytes are read without a copy of the file in module memory. */
  importStep(input: string | Uint8Array): AssemblyDocumentHandle;
  /** IGES text or file bytes; bytes are read without a copy of the file in module memory. */
  importIges(input: string | Uint8Array): AssemblyDocumentHandle;
}

export type AssemblyModuleFactory = (options?: Record<string, unknown>) => Promise<unknown>;

export function loadAssembly(factory: AssemblyModuleFactory, moduleOptions?: Record<string, unknown>): Promise<AssemblyKernel>;

/** A file of a project; path relative to the project folder. */
export interface ProjectFile {
  path: string;
  data: string | Uint8Array;
}

export interface StepSetFile {
  name: string;
  data: string;
}

export type ProjectFileKind = 'assembly' | 'part' | 'drawing' | 'variables' | 'geometry' | 'data' | 'other';

export interface ProjectReference {
  from: string;
  kind: 'part' | 'subassembly' | 'drawing-model' | 'variables' | 'external-geometry';
  reference: string;
  target: string;
  name: string;
  definition: number;
  missing: boolean;
}

export interface ProjectInspection {
  files: { path: string; kind: ProjectFileKind }[];
  references: ProjectReference[];
}

export interface ProjectChange {
  files: ProjectFile[];
  changed: string[];
}

export interface ProjectPackOptions {
  prefix?: string;
  suffix?: string;
  drawings?: boolean;
  allowMissing?: boolean;
  bindings?: { assembly: string; definition: number; file: string }[];
}
