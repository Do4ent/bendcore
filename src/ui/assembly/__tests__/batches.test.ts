/**
 * @jest-environment node
 */
// Instanced batches of a large assembly: faces and edges (docs/assembly/LARGE_ASSEMBLIES.md, section 7).
import * as THREE from 'three';
import type { AssemblyMesh } from '../../../wasm/bendcore_assembly_api.mjs';
import { InstanceBatches, instancedLineMaterial, type BatchItem } from '../batches';

/** Brick 10 x 10 x 10 mm: 8 vertices, 12 triangles in 6 faces, 12 straight edges of one segment. */
function brick(): AssemblyMesh {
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
  return {
    positions,
    normals: new Float32Array(positions.length),
    indices,
    faceSpans,
    edges,
    missingFaces: new Uint32Array(0),
    missingEdges: new Uint32Array(0),
  };
}

/** Item i of a grid of 20 columns, 11 mm apart (x), rows above each other (z); `x` shifts the whole grid. */
function item(i: number, x: number, edges?: boolean): BatchItem {
  const matrix = new THREE.Matrix4().makeTranslation(x + (i % 20) * 11, 0, Math.floor(i / 20) * 11);
  return { key: `k${i}`, path: [i], meshKey: 'brick', matrix: matrix.toArray(), color: 0xb8c4d6, ...(edges === undefined ? {} : { edges }) };
}

function camera(): THREE.PerspectiveCamera {
  const c = new THREE.PerspectiveCamera(35, 1, 0.1, 100000);
  c.position.set(110, -800, 55);
  c.up.set(0, 0, 1);
  c.lookAt(110, 0, 55);
  c.updateProjectionMatrix();
  return c;
}

describe('edges of instanced parts', () => {
  it('draws 12 segments for each of 200 identical bricks in view', () => {
    const b = new InstanceBatches();
    b.set(Array.from({ length: 200 }, (_, i) => item(i, 0)), { brick: brick() });
    expect(b.update(camera(), 1000)).toBe(true);
    expect(b.stats.items).toBe(200);
    expect(b.stats.drawn).toBe(200);
    expect(b.stats.culled).toBe(0);
    expect(b.stats.edges).toBe(200 * 12);
    b.dispose();
  });

  it('does not count the instances that are outside the view', () => {
    const b = new InstanceBatches();
    const items = [
      ...Array.from({ length: 150 }, (_, i) => item(i, 0)),
      // 50 bricks far to the side of the frame.
      ...Array.from({ length: 50 }, (_, i) => item(150 + i, 500000)),
    ];
    b.set(items, { brick: brick() });
    b.update(camera(), 1000);
    expect(b.stats.drawn).toBe(150);
    expect(b.stats.culled).toBe(50);
    expect(b.stats.edges).toBe(150 * 12);
    b.dispose();
  });

  it('leaves out the edges of the items whose style is shaded and of a taken out item', () => {
    const b = new InstanceBatches();
    b.set([item(0, 0), item(1, 0, false), item(2, 0)], { brick: brick() });
    b.update(camera(), 1000);
    expect(b.stats.drawn).toBe(3);
    expect(b.stats.edges).toBe(2 * 12);
    b.remove('k0');
    b.update(camera(), 1000);
    expect(b.stats.drawn).toBe(2);
    expect(b.stats.edges).toBe(12);
    b.dispose();
  });

  it('moves the vertices by the instance matrix and keeps the clipping chunks of the shader', () => {
    const material = instancedLineMaterial(0x123456);
    const shader = { vertexShader: THREE.ShaderLib.basic.vertexShader, fragmentShader: '', uniforms: {} };
    material.onBeforeCompile(shader, undefined);
    expect(shader.vertexShader).toContain('attribute mat4 instanceMatrix;');
    expect(shader.vertexShader).toContain('instanceMatrix * vec4(position, 1.0)');
    expect(shader.vertexShader).not.toContain('#include <begin_vertex>');
    // The section plane of the renderer cuts the lines as it cuts the faces.
    expect(shader.vertexShader).toContain('#include <clipping_planes_pars_vertex>');
    expect(shader.vertexShader).toContain('#include <clipping_planes_vertex>');
    expect(material.customProgramCacheKey()).toBe('assembly-batch-edges');
    material.dispose();
  });

  it('writes the matrix of each instance to the line buffer and is not hit by a pick ray', () => {
    const b = new InstanceBatches();
    b.set([item(0, 0), item(1, 0)], { brick: brick() });
    b.update(camera(), 1000);
    const lines = b.group.children.filter((o) => o.userData.batchEdges === true) as THREE.LineSegments[];
    expect(lines).toHaveLength(1);
    const geometry = lines[0].geometry as THREE.InstancedBufferGeometry;
    expect(geometry.instanceCount).toBe(2);
    const matrices = geometry.getAttribute('instanceMatrix') as THREE.InstancedBufferAttribute;
    expect(matrices.itemSize).toBe(16);
    // Column-major translation: the x offset of the second instance is element 12.
    expect(matrices.array[16 + 12]).toBeCloseTo(11, 6);
    const ray = new THREE.Raycaster();
    ray.ray.origin.set(5, -50, 5);
    ray.ray.direction.set(0, 1, 0);
    const hit = b.raycast(ray, () => true);
    expect(hit?.item.key).toBe('k0');
    b.dispose();
  });
});
