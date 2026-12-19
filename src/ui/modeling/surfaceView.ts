// Display of the surface bodies (PART_LEVEL2_PLAN B4a; docs/modeling/SURFACES.md): hiding a surface body in
// the mesh, and the free edges that a failed knit names in its message.

import type { PartMesh, SurfaceBodyInfo } from '../../wasm/bendcore_modeling_api.mjs';

const NO_SURFACE = 0xffffffff;

/** Indices (in the order of PartDocument.surfaceBodies()) of the hidden surface bodies. */
export function hiddenSurfaceIndices(surfaces: readonly SurfaceBodyInfo[]): Set<number> {
  const out = new Set<number>();
  surfaces.forEach((s, i) => {
    if (!s.visible) out.add(i);
  });
  return out;
}

/**
 * The mesh without the faces and edges of the hidden surface bodies. The indices of the faces and edges
 * stay those of the model (the selection keeps working); the spans are made contiguous again.
 */
export function hideSurfaceBodies(mesh: PartMesh, hidden: ReadonlySet<number>): PartMesh {
  const faceSurfaces = mesh.faceSurfaces;
  if (hidden.size === 0 || !faceSurfaces) return mesh;
  const isHidden = (surface: number | undefined): boolean => surface !== undefined && surface !== NO_SURFACE && hidden.has(surface);
  const kept: number[] = [];
  const spans: number[] = [];
  for (let s = 0; s < mesh.faceSpans.length; s += 3) {
    const face = mesh.faceSpans[s];
    const first = mesh.faceSpans[s + 1];
    const count = mesh.faceSpans[s + 2];
    if (isHidden(faceSurfaces[face])) continue;
    spans.push(face, kept.length, count);
    for (let k = 0; k < count; ++k) kept.push(mesh.indices[first + k]);
  }
  const edgeSurfaces = mesh.edgeSurfaces;
  return {
    ...mesh,
    indices: Uint32Array.from(kept),
    faceSpans: Uint32Array.from(spans),
    edges: edgeSurfaces ? mesh.edges.filter((e) => !isHidden(edgeSurfaces[e.edgeIndex])) : mesh.edges,
  };
}

/** Names of the free edges in a message of a failed knit ("...; free edges: E3, E7"), or an empty list. */
export function freeEdgeNames(messages: readonly string[]): string[] {
  for (const m of messages) {
    const at = m.lastIndexOf('free edges: ');
    if (at < 0) continue;
    return m
      .slice(at + 'free edges: '.length)
      .split(',')
      .map((n) => n.trim())
      .filter((n) => n.length > 0);
  }
  return [];
}

/** Names of the faces in a message of a failed replace face or mid surface ("...; faces: F3, F7"), or an empty list. */
export function problemFaceNames(messages: readonly string[]): string[] {
  for (const m of messages) {
    const at = m.lastIndexOf('; faces: ');
    if (at < 0) continue;
    return m
      .slice(at + '; faces: '.length)
      .split(',')
      .map((n) => n.trim())
      .filter((n) => n.length > 0);
  }
  return [];
}
