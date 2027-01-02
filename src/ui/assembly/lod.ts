/**
 * Levels of detail, culling of small parts and the threshold of instancing for large assemblies
 * (docs/assembly/LARGE_ASSEMBLIES.md). Pure functions, no three.js.
 */

/** Repeated occurrences are drawn with THREE.InstancedMesh from this scene size. */
export const BATCH_MIN_PARTS = 200;
/** ... or when one definition is inserted at least this many times (fasteners). */
export const BATCH_MIN_REPEATS = 20;
/** A part whose screen radius is smaller (px) is not drawn. */
export const CULL_PIXELS = 1.5;
/** Smallest screen diameter (px) of level 0 and of level 1; below that level 2. */
export const LOD_PIXELS = [200, 40] as const;

export function shouldBatch(meshKeys: readonly (string | null | undefined)[]): boolean {
  if (meshKeys.length >= BATCH_MIN_PARTS) return true;
  const count = new Map<string, number>();
  for (const k of meshKeys) {
    if (!k) continue;
    const n = (count.get(k) ?? 0) + 1;
    if (n >= BATCH_MIN_REPEATS) return true;
    count.set(k, n);
  }
  return false;
}

/**
 * Screen radius (px) of a sphere of `radius` whose centre is `distance` ahead of a perspective
 * camera with vertical field of view `fovDegrees` over `height` px. Infinity when the camera is
 * inside the sphere.
 */
export function screenRadius(radius: number, distance: number, fovDegrees: number, height: number): number {
  if (distance <= radius) return Number.POSITIVE_INFINITY;
  return (radius / (distance * Math.tan((fovDegrees * Math.PI) / 360))) * (height / 2);
}

/** Level of detail (0 finest) for a screen radius among `levels`; -1: culled. */
export function chooseLevel(radiusPixels: number, levels: number): number {
  if (radiusPixels < CULL_PIXELS) return -1;
  const d = 2 * radiusPixels;
  const level = d >= LOD_PIXELS[0] ? 0 : d >= LOD_PIXELS[1] ? 1 : 2;
  return Math.min(level, Math.max(0, levels - 1));
}
