/**
 * Box selection of the parts of an assembly view (docs/ui/ASSEMBLY_UI.md, "Выбор рамкой"). It reads the mesh and the
 * world matrix of a part only, so a part drawn by an instanced batch is tested without getting objects of its own.
 */

import * as THREE from 'three';
import type { KernelMesh } from '../../wasm/bendcore_assembly_api.mjs';
import { boxEdges, boxFaces } from '../kernel/selection';
import type { BoxKind, Rect, SelectionFilter } from '../kernel/selection';

export type BoxPickMode = 'face' | 'edge' | 'component' | 'drag' | 'none';

export interface BoxPartsResult {
  faces: { path: number[]; index: number }[];
  edges: { path: number[]; index: number }[];
  components: number[][];
}

export type WorldProjector = (world: THREE.Vector3) => { x: number; y: number; visible: boolean };

const localBoxes = new WeakMap<KernelMesh, number[]>();

/** Box of the mesh in its own frame: min x, y, z, max x, y, z (cached per mesh). */
export function localBox(mesh: KernelMesh): number[] {
  let box = localBoxes.get(mesh);
  if (!box) {
    box = [Infinity, Infinity, Infinity, -Infinity, -Infinity, -Infinity];
    const p = mesh.positions;
    for (let i = 0; i + 2 < p.length; i += 3) {
      for (let k = 0; k < 3; ++k) {
        if (p[i + k] < box[k]) box[k] = p[i + k];
        if (p[i + k] > box[3 + k]) box[3 + k] = p[i + k];
      }
    }
    localBoxes.set(mesh, box);
  }
  return box;
}

/**
 * False when the screen rectangle of the box of the part (its 8 corners moved by `matrix`) does not meet `rect`: no
 * face or edge of the part can be in the selection rectangle. A corner behind the camera or cut off by the section
 * plane gives true: the projection of the box is not a bound then.
 */
export function boxMeetsRect(mesh: KernelMesh, matrix: THREE.Matrix4, project: WorldProjector, rect: Rect): boolean {
  const b = localBox(mesh);
  if (!(b[0] <= b[3])) return false;
  let x0 = Infinity;
  let y0 = Infinity;
  let x1 = -Infinity;
  let y1 = -Infinity;
  const corner = new THREE.Vector3();
  for (let i = 0; i < 8; ++i) {
    corner.set(i & 1 ? b[3] : b[0], i & 2 ? b[4] : b[1], i & 4 ? b[5] : b[2]).applyMatrix4(matrix);
    const p = project(corner);
    if (!p.visible) return true;
    x0 = Math.min(x0, p.x);
    y0 = Math.min(y0, p.y);
    x1 = Math.max(x1, p.x);
    y1 = Math.max(y1, p.y);
  }
  return x1 >= rect.x0 && x0 <= rect.x1 && y1 >= rect.y0 && y0 <= rect.y1;
}

/**
 * Tests one part against the rectangle and adds what it takes to `result`: faces (mode 'face'), edges ('edge') or the
 * whole part ('component': every face inside for 'inside', any face touched for 'cross').
 * `prefilter`: skip at once a part whose box does not meet the rectangle (instanced parts).
 */
export function boxSelectPart(
  result: BoxPartsResult,
  mode: BoxPickMode,
  path: number[],
  mesh: KernelMesh,
  matrix: THREE.Matrix4,
  project: WorldProjector,
  rect: Rect,
  kind: BoxKind,
  filter: SelectionFilter | undefined,
  prefilter: boolean,
): void {
  if (prefilter && !boxMeetsRect(mesh, matrix, project, rect)) return;
  const point = new THREE.Vector3();
  const proj = (x: number, y: number, z: number) => project(point.set(x, y, z).applyMatrix4(matrix));
  if (mode === 'face') {
    for (const index of boxFaces(mesh, proj, rect, kind, filter)) result.faces.push({ path, index });
  } else if (mode === 'edge') {
    for (const index of boxEdges(mesh, proj, rect, kind, filter)) result.edges.push({ path, index });
  } else if (mode === 'component') {
    const total = mesh.faceSpans.length / 3;
    const found = boxFaces(mesh, proj, rect, kind).length;
    if (total > 0 && (kind === 'inside' ? found === total : found > 0)) result.components.push(path);
  }
}
