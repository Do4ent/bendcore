// Pure helpers of the assisted mates UI (docs/ui/ASSEMBLY_UI.md, "Auto mates"): searching and
// grouping the mate list, and moving the placed parts of a component to a previewed placement.

import type { AssemblyState, GeometryRef, MateInfo, MateFolderInfo, Placement } from '../../wasm/bendcore_assembly_api.mjs';

/** Whether a mate side belongs to the top-level component (its path starts with the id). */
export function sideOfComponent(ref: GeometryRef, component: number): boolean {
  return ref.path.length > 0 && ref.path[0] === component;
}

/** Whether the mate touches the component with the id (either side or an extra reference). */
export function mateTouches(mate: MateInfo, component: number): boolean {
  return sideOfComponent(mate.a, component) || sideOfComponent(mate.b, component) || mate.extra.some((r) => sideOfComponent(r, component));
}

function topName(state: AssemblyState, id: number): string {
  return state.occurrences.find((o) => o.id === id)?.name ?? '';
}

/**
 * Mates matching the search text (case-insensitive substring of the mate name, of its type
 * caption and of the names of the components it joins) and, when component is not null, touching
 * that component. An empty query keeps every mate.
 */
export function filterMates(
  state: AssemblyState,
  query: string,
  component: number | null,
  typeLabel: (type: string) => string,
): MateInfo[] {
  const q = query.trim().toLowerCase();
  return state.mates.filter((m) => {
    if (component !== null && !mateTouches(m, component)) return false;
    if (q === '') return true;
    const hay = [m.name, typeLabel(m.type), topName(state, m.a.path[0]), topName(state, m.b.path[0])].join('\n').toLowerCase();
    return hay.includes(q);
  });
}

export interface MateGroups {
  /** Folders in document order with their visible mates. */
  folders: { folder: MateFolderInfo; mates: MateInfo[] }[];
  /** Mates outside every folder. */
  loose: MateInfo[];
}

/** Splits the visible mates into folders and the rest; a folder with no visible mate stays when no filter is active. */
export function groupMates(state: AssemblyState, visible: MateInfo[], filtered: boolean): MateGroups {
  const byId = new Map(visible.map((m) => [m.id, m]));
  const inFolder = new Set<number>();
  const folders: MateGroups['folders'] = [];
  for (const f of state.mateFolders ?? []) {
    const mates = f.mates.map((id) => byId.get(id)).filter((m): m is MateInfo => m !== undefined);
    for (const id of f.mates) inFolder.add(id);
    if (mates.length > 0 || !filtered) folders.push({ folder: f, mates });
  }
  return { folders, loose: visible.filter((m) => !inFolder.has(m.id)) };
}

type Mat = number[];

/** Inverse of a rigid column-major 4×4 matrix (rotation + translation). */
export function invertRigid(m: Mat): Mat {
  const out = new Array<number>(16).fill(0);
  for (let c = 0; c < 3; c++) {
    for (let r = 0; r < 3; r++) out[c * 4 + r] = m[r * 4 + c]; // transposed rotation block
  }
  for (let r = 0; r < 3; r++) out[12 + r] = -(m[r * 4] * m[12] + m[r * 4 + 1] * m[13] + m[r * 4 + 2] * m[14]);
  out[15] = 1;
  return out;
}

/** a · b of column-major 4×4 matrices. */
export function multiply(a: Mat, b: Mat): Mat {
  const out = new Array<number>(16).fill(0);
  for (let c = 0; c < 4; c++) {
    for (let r = 0; r < 4; r++) {
      let s = 0;
      for (let k = 0; k < 4; k++) s += a[k * 4 + r] * b[c * 4 + k];
      out[c * 4 + r] = s;
    }
  }
  return out;
}

/** World matrix of a part under a component after the component moves from `from` to `to`. */
export function movedWorld(world: Mat, from: Placement, to: Placement): Mat {
  return multiply(to.matrix, multiply(invertRigid(from.matrix), world));
}
