/**
 * Model of the mesh panel (docs/modeling/MESH_TO_BREP.md, stage D2): the text of the parameters of a region and the
 * parsing of a point typed by the user. Pure functions, covered by Jest.
 */

import type { MeshRegionView } from '../../wasm/bendcore_modeling_api.mjs';

type Vec3 = [number, number, number];

const trim = (v: number, digits = 3) => Number(v.toFixed(digits)).toString();

export const vecText = (v: readonly number[]) => `(${v.map((c) => trim(c)).join('; ')})`;

/** Message key and values of the parameters of a region: radius and axis of a cylinder, radius of a sphere, ... */
export function regionParams(r: MeshRegionView): { key: 'mesh.param.plane' | 'mesh.param.cylinder' | 'mesh.param.sphere' | 'mesh.param.cone'; values: Record<string, string> } {
  switch (r.kind) {
    case 'plane':
      return { key: 'mesh.param.plane', values: { axis: vecText(r.axis) } };
    case 'cylinder':
      return { key: 'mesh.param.cylinder', values: { radius: trim(r.radius), axis: vecText(r.axis) } };
    case 'sphere':
      return { key: 'mesh.param.sphere', values: { radius: trim(r.radius), center: vecText(r.origin) } };
    default:
      return { key: 'mesh.param.cone', values: { angle: trim((r.halfAngle * 180) / Math.PI, 2), axis: vecText(r.axis), center: vecText(r.origin) } };
  }
}

/** "x; y; z" (also with commas between the numbers when the decimal separator is a dot) -> three numbers, else null. */
export function parsePoint(text: string): Vec3 | null {
  const parts = text.includes(';') ? text.split(';') : text.trim().split(/\s+/);
  if (parts.length !== 3) return null;
  const nums = parts.map((p) => Number(p.trim().replace(',', '.')));
  return nums.every((n) => Number.isFinite(n) && n === n) && parts.every((p) => p.trim() !== '') ? (nums as Vec3) : null;
}

/** Normal of the clipping plane for the axis letter. */
export const AXIS_NORMALS: Record<'X' | 'Y' | 'Z', Vec3> = { X: [1, 0, 0], Y: [0, 1, 0], Z: [0, 0, 1] };

/** The plane {origin, normal} at `offset` along the axis. */
export function clipPlane(axis: 'X' | 'Y' | 'Z', offset: number): { origin: Vec3; normal: Vec3 } {
  const normal = AXIS_NORMALS[axis];
  return { origin: [normal[0] * offset, normal[1] * offset, normal[2] * offset], normal };
}
