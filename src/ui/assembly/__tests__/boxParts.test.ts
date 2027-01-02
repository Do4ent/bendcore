/**
 * @jest-environment node
 */
// Box selection of the parts of a lattice without leaving the instancing (docs/ui/ASSEMBLY_UI.md).
import * as THREE from 'three';
import type { KernelMesh } from '../../../wasm/bendcore_assembly_api.mjs';
import { boxMeetsRect, boxSelectPart } from '../boxParts';
import type { BoxPartsResult, WorldProjector } from '../boxParts';

/** Cube 10 x 10 x 10 mm: 6 faces of two triangles, 12 edges. */
function cube(): KernelMesh {
  const positions = new Float32Array([0, 0, 0, 10, 0, 0, 10, 10, 0, 0, 10, 0, 0, 0, 10, 10, 0, 10, 10, 10, 10, 0, 10, 10]);
  const indices = new Uint32Array([0, 2, 1, 0, 3, 2, 4, 5, 6, 4, 6, 7, 0, 1, 5, 0, 5, 4, 2, 3, 7, 2, 7, 6, 1, 2, 6, 1, 6, 5, 3, 0, 4, 3, 4, 7]);
  const faceSpans = new Uint32Array([0, 0, 6, 1, 6, 6, 2, 12, 6, 3, 18, 6, 4, 24, 6, 5, 30, 6]);
  const pairs = [0, 1, 1, 2, 2, 3, 3, 0, 4, 5, 5, 6, 6, 7, 7, 4, 0, 4, 1, 5, 2, 6, 3, 7];
  const edges = [];
  for (let e = 0; e < 12; ++e) {
    const a = pairs[e * 2];
    const b = pairs[e * 2 + 1];
    edges.push({ edgeIndex: e, points: new Float32Array([...positions.slice(a * 3, a * 3 + 3), ...positions.slice(b * 3, b * 3 + 3)]) });
  }
  return { positions, normals: new Float32Array(positions.length), indices, faceSpans, edges, missingFaces: new Uint32Array(0), missingEdges: new Uint32Array(0) };
}

/** Orthographic view along -y: the screen x is the world x, the screen y is the negated world z (1 mm = 1 px). */
const project: WorldProjector = (w) => ({ x: w.x, y: -w.z, visible: true });

// Lattice 30 columns (x) by 10 rows (z), pitch 20 mm: 300 cubes.
const COLUMNS = 30;
const ROWS = 10;
const PITCH = 20;
const lattice = Array.from({ length: COLUMNS * ROWS }, (_, i) => ({
  path: [i + 1],
  matrix: new THREE.Matrix4().makeTranslation((i % COLUMNS) * PITCH, 0, Math.floor(i / COLUMNS) * PITCH),
}));

function run(mode: 'face' | 'edge' | 'component', rect: { x0: number; y0: number; x1: number; y1: number }, kind: 'inside' | 'cross', prefilter = true) {
  const result: BoxPartsResult = { faces: [], edges: [], components: [] };
  const mesh = cube();
  for (const part of lattice) boxSelectPart(result, mode, part.path, mesh, part.matrix, project, rect, kind, undefined, prefilter);
  return result;
}

// A frame around the first three columns: x from -5 to 3 * 20 - 5 = 55 covers columns 0..2 (cubes at x 0..10, 20..30,
// 40..50) completely and leaves column 3 (x from 60) out; z from -5 to 30 * 20 - 5 covers every row.
const THREE_COLUMNS = { x0: -5, x1: 55, y0: -(ROWS * PITCH), y1: 5 };

describe('box selection of instanced parts', () => {
  it('takes exactly the 30 components of the first three of 30 columns inside the frame', () => {
    const r = run('component', THREE_COLUMNS, 'inside');
    expect(r.components).toHaveLength(30);
    expect(new Set(r.components.map((p) => p[0])).size).toBe(30);
    for (const p of r.components) expect((p[0] - 1) % COLUMNS).toBeLessThan(3);
  });

  it('takes the 10 components of one column and no more', () => {
    const r = run('component', { x0: -5, x1: 15, y0: -(ROWS * PITCH), y1: 5 }, 'inside');
    expect(r.components).toHaveLength(ROWS);
    for (const p of r.components) expect((p[0] - 1) % COLUMNS).toBe(0);
  });

  it('distinguishes the directions: a frame through the middle of a column takes it only when it crosses', () => {
    // x from -5 to 5 cuts the cubes of column 0 in half.
    const half = { x0: -5, x1: 5, y0: -(ROWS * PITCH), y1: 5 };
    expect(run('component', half, 'inside').components).toHaveLength(0);
    const crossed = run('component', half, 'cross');
    expect(crossed.components).toHaveLength(ROWS);
    expect(crossed.components.every((p) => (p[0] - 1) % COLUMNS === 0)).toBe(true);
  });

  it('takes faces and edges of the parts without a filter by the box', () => {
    const r = run('face', { x0: -5, x1: 15, y0: -(ROWS * PITCH), y1: 5 }, 'inside');
    // Seen along y, the four side faces and the back and front faces of a cube project to the cube square or to a
    // segment of it; every one of the six faces of each of the 10 cubes of the column lies inside.
    expect(r.faces).toHaveLength(6 * ROWS);
    const e = run('edge', { x0: -5, x1: 15, y0: -(ROWS * PITCH), y1: 5 }, 'inside');
    expect(e.edges).toHaveLength(12 * ROWS);
  });

  it('gives the same answer with and without the box prefilter and rejects a far part by its box', () => {
    for (const kind of ['inside', 'cross'] as const) {
      const a = run('component', THREE_COLUMNS, kind, true).components;
      const b = run('component', THREE_COLUMNS, kind, false).components;
      expect(a).toEqual(b);
    }
    const mesh = cube();
    expect(boxMeetsRect(mesh, lattice[0].matrix, project, THREE_COLUMNS)).toBe(true);
    expect(boxMeetsRect(mesh, new THREE.Matrix4().makeTranslation(1000, 0, 0), project, THREE_COLUMNS)).toBe(false);
    // A corner behind the camera: the box is no bound.
    expect(boxMeetsRect(mesh, new THREE.Matrix4().makeTranslation(1000, 0, 0), () => ({ x: 5000, y: 0, visible: false }), THREE_COLUMNS)).toBe(true);
  });
});
