/**
 * InstancedMesh batches of a large assembly (docs/assembly/LARGE_ASSEMBLIES.md): one batch per
 * mesh and level of detail. Each frame the items are distributed by their size on screen; items
 * outside the view or smaller than a pixel or two are not drawn.
 */

import * as THREE from 'three';
import { faceOfTriangle } from '../../wasm/bendcore_assembly_api.mjs';
import type { AssemblyMesh, KernelMesh } from '../../wasm/bendcore_assembly_api.mjs';
import { chooseLevel, screenRadius } from './lod';
import { packEdgePolylines } from '../kernel/edgeBuffers';

/** Colour of the instanced edges (the same as the edges of the parts that have their own objects). */
export const BATCH_EDGE_COLOR = 0x1d2733;

export interface BatchItem {
  key: string;
  path: number[];
  meshKey: string;
  /** Column-major world matrix. */
  matrix: number[];
  color: number;
  /** Draw the edges of the item (default true; false for the parts of the display state "shaded"). */
  edges?: boolean;
}

export interface BatchStats {
  items: number;
  drawn: number;
  culled: number;
  /** Items drawn per level of detail. */
  levels: number[];
  /** Edge segments drawn this frame (instanced lines of the drawn items; the culled ones are not counted). */
  edges: number;
}

export interface BatchHit {
  item: BatchItem;
  face: number;
  point: THREE.Vector3;
  distance: number;
}

interface Level {
  mesh: KernelMesh;
  geometry: THREE.BufferGeometry;
  instanced: THREE.InstancedMesh;
  /** Items of the instance slots of this frame. */
  slots: BatchItem[];
  /** Instanced edge lines of the level; null if the mesh has no edges. */
  lines: THREE.LineSegments | null;
  /** Segments of one instance of the lines. */
  segments: number;
  /** Items of the instance slots of the lines of this frame. */
  lineSlots: BatchItem[];
}

interface Family {
  levels: Level[];
  items: { item: BatchItem; matrix: THREE.Matrix4; center: THREE.Vector3; radius: number }[];
}

function geometryOf(mesh: KernelMesh): THREE.BufferGeometry {
  const g = new THREE.BufferGeometry();
  g.setAttribute('position', new THREE.BufferAttribute(mesh.positions, 3));
  g.setAttribute('normal', new THREE.BufferAttribute(mesh.normals, 3));
  g.setIndex(new THREE.BufferAttribute(mesh.indices, 1));
  g.computeBoundingSphere();
  g.computeBoundingBox();
  return g;
}

/**
 * LineBasicMaterial whose vertices are moved by the `instanceMatrix` attribute of an instanced geometry. The
 * clipping chunks of the standard shader stay, so the section plane of the renderer cuts the lines as it cuts the
 * faces.
 */
export function instancedLineMaterial(color: number): THREE.LineBasicMaterial {
  const material = new THREE.LineBasicMaterial({ color });
  material.onBeforeCompile = (shader) => {
    shader.vertexShader = `attribute mat4 instanceMatrix;\n${shader.vertexShader}`.replace(
      '#include <begin_vertex>',
      'vec3 transformed = (instanceMatrix * vec4(position, 1.0)).xyz;',
    );
  };
  material.customProgramCacheKey = () => 'assembly-batch-edges';
  return material;
}

function edgeLinesOf(mesh: KernelMesh, matrices: THREE.InstancedBufferAttribute): { lines: THREE.LineSegments; segments: number } | null {
  const buffers = packEdgePolylines(mesh.edges ?? []);
  if (buffers.indices.length === 0) return null;
  const g = new THREE.InstancedBufferGeometry();
  g.setAttribute('position', new THREE.BufferAttribute(buffers.positions, 3));
  g.setIndex(new THREE.BufferAttribute(buffers.indices, 1));
  g.setAttribute('instanceMatrix', matrices);
  g.instanceCount = 0;
  const lines = new THREE.LineSegments(g, instancedLineMaterial(BATCH_EDGE_COLOR));
  lines.frustumCulled = false;
  // The lines are not picked: the faces of the instanced meshes are.
  lines.raycast = () => undefined;
  return { lines, segments: buffers.indices.length / 2 };
}

export class InstanceBatches {
  readonly group = new THREE.Group();
  private families = new Map<string, Family>();
  private dirty = true;
  private view = '';
  stats: BatchStats = { items: 0, drawn: 0, culled: 0, levels: [], edges: 0 };

  /** Replaces the items; geometry of unchanged meshes is kept. */
  set(items: readonly BatchItem[], meshes: Record<string, AssemblyMesh>): void {
    const byMesh = new Map<string, BatchItem[]>();
    for (const item of items) {
      if (!meshes[item.meshKey]) continue;
      const list = byMesh.get(item.meshKey);
      if (list) list.push(item);
      else byMesh.set(item.meshKey, [item]);
    }
    for (const [key, family] of [...this.families]) {
      const list = byMesh.get(key);
      if (list && list.length <= family.levels[0].instanced.instanceMatrix.count) continue;
      this.drop(family);
      this.families.delete(key);
    }
    for (const [key, list] of byMesh) {
      let family = this.families.get(key);
      if (!family) {
        const mesh = meshes[key];
        const levels = [mesh, ...(mesh.lods ?? [])].map((m) => {
          const geometry = geometryOf(m);
          const instanced = new THREE.InstancedMesh(
            geometry,
            new THREE.MeshPhongMaterial({ shininess: 40, polygonOffset: true, polygonOffsetFactor: 1, polygonOffsetUnits: 1 }),
            list.length,
          );
          // Culling is done per instance in update().
          instanced.frustumCulled = false;
          instanced.count = 0;
          instanced.userData.family = key;
          this.group.add(instanced);
          const matrices = new THREE.InstancedBufferAttribute(new Float32Array(list.length * 16), 16);
          matrices.setUsage(THREE.DynamicDrawUsage);
          const edges = edgeLinesOf(m, matrices);
          if (edges) {
            edges.lines.userData.family = key;
            edges.lines.userData.batchEdges = true;
            this.group.add(edges.lines);
          }
          return {
            mesh: m,
            geometry,
            instanced,
            slots: [] as BatchItem[],
            lines: edges?.lines ?? null,
            segments: edges?.segments ?? 0,
            lineSlots: [] as BatchItem[],
          };
        });
        family = { levels, items: [] };
        this.families.set(key, family);
      }
      const sphere = family.levels[0].geometry.boundingSphere!;
      family.items = list.map((item) => {
        const matrix = new THREE.Matrix4().fromArray(item.matrix);
        return { item, matrix, center: sphere.center.clone().applyMatrix4(matrix), radius: sphere.radius };
      });
    }
    this.stats = { ...this.stats, items: [...this.families.values()].reduce((n, f) => n + f.items.length, 0) };
    this.dirty = true;
  }

  /** Takes one item out (it gets its own objects in the view). */
  remove(key: string): void {
    for (const family of this.families.values()) {
      const i = family.items.findIndex((x) => x.item.key === key);
      if (i < 0) continue;
      family.items.splice(i, 1);
      this.dirty = true;
      this.view = '';
      for (const level of family.levels) {
        const slot = level.slots.findIndex((x) => x.key === key);
        if (slot < 0) continue;
        // Hide the slot at once: the next frame redistributes.
        level.instanced.setMatrixAt(slot, new THREE.Matrix4().makeScale(0, 0, 0));
        level.instanced.instanceMatrix.needsUpdate = true;
      }
      for (const level of family.levels) {
        const slot = level.lineSlots.findIndex((x) => x.key === key);
        if (slot < 0 || !level.lines) continue;
        const attribute = level.lines.geometry.getAttribute('instanceMatrix') as THREE.InstancedBufferAttribute;
        (attribute.array as Float32Array).fill(0, slot * 16, slot * 16 + 16);
        attribute.needsUpdate = true;
      }
      return;
    }
  }

  /** Distributes the items among the levels for this camera. Returns false if nothing changed. */
  update(camera: THREE.PerspectiveCamera, height: number): boolean {
    camera.updateMatrixWorld();
    const view = `${camera.matrixWorld.elements.join(',')}|${camera.fov}|${camera.aspect}|${height}`;
    if (!this.dirty && view === this.view) return false;
    this.view = view;
    this.dirty = false;
    const frustum = new THREE.Frustum().setFromProjectionMatrix(
      new THREE.Matrix4().multiplyMatrices(camera.projectionMatrix, camera.matrixWorldInverse),
    );
    const eye = new THREE.Vector3().setFromMatrixPosition(camera.matrixWorld);
    const sphere = new THREE.Sphere();
    const color = new THREE.Color();
    const stats: BatchStats = { items: 0, drawn: 0, culled: 0, levels: [], edges: 0 };
    for (const family of this.families.values()) {
      for (const level of family.levels) {
        level.slots = [];
        level.lineSlots = [];
      }
      for (const { item, matrix, center, radius } of family.items) {
        stats.items += 1;
        sphere.set(center, radius);
        const level = frustum.intersectsSphere(sphere)
          ? chooseLevel(screenRadius(radius, eye.distanceTo(center), camera.fov, height), family.levels.length)
          : -1;
        if (level < 0) {
          stats.culled += 1;
          continue;
        }
        const target = family.levels[level];
        const slot = target.slots.length;
        target.slots.push(item);
        target.instanced.setMatrixAt(slot, matrix);
        target.instanced.setColorAt(slot, color.setHex(item.color));
        if (target.lines && item.edges !== false) {
          const attribute = target.lines.geometry.getAttribute('instanceMatrix') as THREE.InstancedBufferAttribute;
          matrix.toArray(attribute.array as Float32Array, target.lineSlots.length * 16);
          target.lineSlots.push(item);
          stats.edges += target.segments;
        }
        stats.drawn += 1;
        stats.levels[level] = (stats.levels[level] ?? 0) + 1;
      }
      for (const level of family.levels) {
        level.instanced.count = level.slots.length;
        level.instanced.visible = level.slots.length > 0;
        level.instanced.instanceMatrix.needsUpdate = true;
        if (level.instanced.instanceColor) level.instanced.instanceColor.needsUpdate = true;
        level.instanced.boundingSphere = null;
        if (level.lines) {
          const geometry = level.lines.geometry as THREE.InstancedBufferGeometry;
          geometry.instanceCount = level.lineSlots.length;
          level.lines.visible = level.lineSlots.length > 0;
          (geometry.getAttribute('instanceMatrix') as THREE.InstancedBufferAttribute).needsUpdate = true;
        }
      }
    }
    stats.levels = Array.from({ length: stats.levels.length }, (_, i) => stats.levels[i] ?? 0);
    this.stats = stats;
    return true;
  }

  /** The nearest drawn face hit by the ray; `accept` filters hit points (section plane). */
  raycast(raycaster: THREE.Raycaster, accept: (point: THREE.Vector3) => boolean): BatchHit | null {
    this.group.updateMatrixWorld(true);
    const objects = this.group.children.filter((o) => o.visible && o.userData.batchEdges !== true);
    for (const hit of raycaster.intersectObjects(objects, false)) {
      if (hit.instanceId === undefined || hit.faceIndex === undefined || hit.faceIndex === null || !accept(hit.point)) continue;
      const family = this.families.get(hit.object.userData.family as string);
      const level = family?.levels.find((l) => l.instanced === hit.object);
      const item = level?.slots[hit.instanceId];
      if (!level || !item) continue;
      const face = faceOfTriangle(level.mesh.faceSpans, hit.faceIndex);
      if (face < 0) continue;
      return { item, face, point: hit.point, distance: hit.distance };
    }
    return null;
  }

  /** World box of every item, drawn or not. */
  bounds(): THREE.Box3 {
    const box = new THREE.Box3();
    const one = new THREE.Box3();
    for (const family of this.families.values()) {
      const local = family.levels[0].geometry.boundingBox!;
      for (const { matrix } of family.items) box.union(one.copy(local).applyMatrix4(matrix));
    }
    return box;
  }

  private drop(family: Family): void {
    for (const level of family.levels) {
      this.group.remove(level.instanced);
      if (level.lines) {
        this.group.remove(level.lines);
        level.lines.geometry.dispose();
        (level.lines.material as THREE.Material).dispose();
      }
      level.geometry.dispose();
      (level.instanced.material as THREE.Material).dispose();
      level.instanced.dispose();
    }
  }

  dispose(): void {
    for (const family of this.families.values()) this.drop(family);
    this.families.clear();
  }
}
