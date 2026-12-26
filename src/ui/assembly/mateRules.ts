// Mate types allowed for two picked elements (docs/ui/ASSEMBLY_UI.md, "Панель сопряжений").
//
// The rules mirror prepareMate of the solver (docs/assembly/SOLVER.md, section 2): which entity
// pairs each mate type accepts. The panel enables only the allowed types; the kernel still
// validates the mate when it is added and its error is shown if the rules disagree.

import type { EntityInfo, GeometryRef, MateType } from '../../wasm/bendcore_assembly_api.mjs';

export type EntityType = EntityInfo['type'];

export interface PickedElement {
  ref: GeometryRef;
  /** Kernel geometry type of the element (Plane, Cylinder, Line, Circle, ...). */
  geometry: string;
  /** Mate entity in world coordinates, or null when the element has none. */
  entity: EntityInfo | null;
  /** Display name: component path name and element. */
  label: string;
}

const pointLike = (t: EntityType) => t === 'point' || t === 'sphere';
const lineLike = (t: EntityType) => t === 'axis' || t === 'cylinder';
const hasDirection = (t: EntityType) => lineLike(t) || t === 'plane';

/** True when the mate type accepts the two entity types (in either order). */
export function mateAccepts(type: MateType, a: EntityType, b: EntityType): boolean {
  const either = (p: (x: EntityType, y: EntityType) => boolean) => p(a, b) || p(b, a);
  switch (type) {
    case 'coincident':
      return either(
        (x, y) =>
          (pointLike(x) && (pointLike(y) || y === 'plane' || lineLike(y))) ||
          (x === 'plane' && y === 'plane') ||
          (lineLike(x) && lineLike(y)),
      );
    case 'concentric':
      return lineLike(a) && lineLike(b);
    case 'distance':
      return either((x, y) => (x === 'plane' && y === 'plane') || (pointLike(x) && (y === 'plane' || pointLike(y))));
    case 'angle':
    case 'parallel':
    case 'perpendicular':
      return hasDirection(a) && hasDirection(b);
    case 'tangent':
      return either(
        (x, y) => (x === 'plane' && (y === 'cylinder' || y === 'sphere')) || (x === 'cylinder' && y === 'cylinder'),
      );
    case 'limit-distance':
      return mateAccepts('distance', a, b);
    case 'limit-angle':
      return hasDirection(a) && hasDirection(b);
    case 'symmetric':
      // Two points (spheres), two directions (axes, cylinders) or two planes about a plane.
      return (pointLike(a) && pointLike(b)) || (lineLike(a) && lineLike(b)) || (a === 'plane' && b === 'plane');
    case 'width':
      return a === 'plane' && b === 'plane';
    case 'cam':
      // A is the follower (point, sphere or cylinder); B is the first face of the cam chain.
      return pointLike(a) || a === 'cylinder';
    case 'slot':
    case 'path':
      // A is the follower (point, axis or cylinder); B is the first edge of the guide chain.
      return pointLike(a) || lineLike(a);
    case 'screw':
    case 'rack-pinion':
    case 'hinge':
    case 'universal':
      return lineLike(a) && lineLike(b);
    case 'linear-coupling':
      return hasDirection(a) && hasDirection(b);
    case 'rigid':
      return true;
  }
  return false;
}

/** Guide mates: B is a face (cam) or an edge (slot, path) chain whose geometry the kernel reads itself. */
export function guideKind(type: MateType): 'face' | 'edge' | null {
  if (type === 'cam') return 'face';
  if (type === 'slot' || type === 'path') return 'edge';
  return null;
}

export const isGuideMate = (type: MateType | null): boolean => !!type && guideKind(type) !== null;

/** Mechanical mates of the ribbon group "Механические сопряжения". */
export const MECHANICAL_MATES: MateType[] = [
  'cam',
  'slot',
  'path',
  'screw',
  'rack-pinion',
  'hinge',
  'universal',
  'linear-coupling',
];

export const MATE_TYPES: MateType[] = [
  'coincident',
  'concentric',
  'distance',
  'angle',
  'parallel',
  'perpendicular',
  'tangent',
  'limit-distance',
  'limit-angle',
  'symmetric',
  'width',
  'rigid',
  ...MECHANICAL_MATES,
];

/** Number of picked elements a mate needs: A and B plus the extra ones (symmetry plane, width faces). */
export function mateSlotCount(type: MateType | null, oriented = false): number {
  if (type === 'symmetric') return 3;
  if (type === 'width' || type === 'hinge') return 4;
  if (type === 'angle' && oriented) return 3;
  return 2;
}

/** Number of slots the panel keeps (A, B and up to two extra elements). */
export const MATE_SLOT_TOTAL = 6;

/** Slots the page routes picks to: guide mates take further chain elements after A and B. */
export function mateRouteCount(type: MateType | null, oriented = false): number {
  return isGuideMate(type) ? MATE_SLOT_TOTAL : mateSlotCount(type, oriented);
}

export const emptySlots = (): (PickedElement | null)[] => Array.from({ length: MATE_SLOT_TOTAL }, () => null);

/** Types that need a value field, and its unit. */
export function mateValueUnit(type: MateType): 'mm' | 'deg' | null {
  if (type === 'distance' || type === 'limit-distance') return 'mm';
  if (type === 'angle' || type === 'limit-angle') return 'deg';
  return null;
}

/** Numeric field of a mechanical mate: what `value` means and its unit (null: no field). */
export function mechanicalValueUnit(type: MateType): 'mm' | 'deg' | 'ratio' | null {
  switch (type) {
    case 'cam':
    case 'screw':
    case 'rack-pinion':
      return 'mm';
    case 'universal':
      return 'deg';
    case 'linear-coupling':
      return 'ratio';
    default:
      return null;
  }
}

/** Allowed types for the picks; rigid needs two different top-level components. */
export function allowedMateTypes(a: PickedElement | null, b: PickedElement | null): MateType[] {
  if (!a || !b) return [];
  const differentComponents = a.ref.path[0] !== b.ref.path[0];
  if (!differentComponents) return [];
  return MATE_TYPES.filter((t) => {
    if (t === 'rigid') return true;
    const kind = guideKind(t);
    if (kind) {
      // The guide element needs no mate entity (any face or edge is a guide); the follower does.
      return !!a.entity && b.ref.kind === kind && mateAccepts(t, a.entity.type, a.entity.type);
    }
    if (!a.entity || !b.entity) return false;
    return mateAccepts(t, a.entity.type, b.entity.type);
  });
}

/**
 * Type preselected for the picks: concentric for two axes/cylinders, tangent for a plane and a
 * cylinder or sphere, coincident otherwise (when allowed).
 */
export function suggestMateType(a: PickedElement | null, b: PickedElement | null): MateType | null {
  const allowed = allowedMateTypes(a, b);
  if (allowed.length === 0) return null;
  for (const t of ['concentric', 'coincident', 'tangent', 'parallel'] as MateType[]) {
    if (allowed.includes(t)) return t;
  }
  return allowed[0];
}

export function sameRef(x: GeometryRef, y: GeometryRef): boolean {
  return (
    x.kind === y.kind &&
    x.index === y.index &&
    x.path.length === y.path.length &&
    x.path.every((id, i) => id === y.path[i])
  );
}

/**
 * Next selection of the mate slots after a pick. A pick equal to a slot clears it (the rest shift
 * left); otherwise it fills the first empty slot among the first `need`, or replaces the last
 * needed slot when all of them are full.
 */
export function nextMateSlots(
  slots: (PickedElement | null)[],
  pick: PickedElement,
  need = 2,
): (PickedElement | null)[] {
  const at = slots.findIndex((s) => s && sameRef(s.ref, pick.ref));
  if (at >= 0) {
    const rest = slots.filter((_, i) => i !== at);
    return [...rest, null];
  }
  const out = slots.slice();
  const free = out.findIndex((s, i) => i < need && !s);
  out[free >= 0 ? free : need - 1] = pick;
  return out;
}
