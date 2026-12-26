// Mesh to BRep (PART_LEVEL2_PLAN D2, docs/modeling/MESH_TO_BREP.md): the "Mesh" ribbon group. An STL cube becomes a solid with
// volume a^3 (MeshToBody); an STL cylinder is segmented into a cylinder and two planes (MeshFitSurfaces), a region is
// highlighted on the mesh and shows the radius and axis; a plane clip at mid-height of the cube gives a mesh of volume a^3/2.
import { expect, test, Page } from '@playwright/test';

interface MeshInfo {
  id: string;
  properties: { triangles: number; volume: number | null };
}
interface ModelerState {
  error: { code: string; message: string } | null;
  features: { id: string; type: string; state: string; messages: string[] }[];
  properties: { volume: number | null } | null;
  meshes: MeshInfo[];
}
declare global {
  interface Window {
    bendcorePartModeler?: { getState(): ModelerState; idle(): Promise<void> };
  }
}

const state = (page: Page) =>
  page.evaluate(async () => {
    await window.bendcorePartModeler!.idle();
    return window.bendcorePartModeler!.getState();
  });
const viewport = (page: Page) => page.getByTestId('kernel-viewport');

type V = number[];
function stl(tris: V[][]): Buffer {
  const buf = Buffer.alloc(84 + 50 * tris.length);
  buf.writeUInt32LE(tris.length, 80);
  tris.forEach((t, i) => t.forEach((v, k) => v.forEach((c, j) => buf.writeFloatLE(c, 84 + 50 * i + 12 + 12 * k + 4 * j))));
  return buf;
}
function cubeStl(a: number): Buffer {
  const quads: V[][] = [
    [[0, 0, 0], [0, 1, 0], [1, 1, 0], [1, 0, 0]],
    [[0, 0, 1], [1, 0, 1], [1, 1, 1], [0, 1, 1]],
    [[0, 0, 0], [1, 0, 0], [1, 0, 1], [0, 0, 1]],
    [[0, 1, 0], [0, 1, 1], [1, 1, 1], [1, 1, 0]],
    [[0, 0, 0], [0, 0, 1], [0, 1, 1], [0, 1, 0]],
    [[1, 0, 0], [1, 1, 0], [1, 1, 1], [1, 0, 1]],
  ];
  const tris: V[][] = [];
  for (const q of quads) {
    const c = q.map((v) => v.map((x) => x * a));
    tris.push([c[0], c[1], c[2]], [c[0], c[2], c[3]]);
  }
  return stl(tris);
}
function cylinderStl(R: number, H: number, n: number): Buffer {
  const tris: V[][] = [];
  for (let i = 0; i < n; i++) {
    const a0 = (2 * Math.PI * i) / n;
    const a1 = (2 * Math.PI * ((i + 1) % n)) / n; // the seam reuses the first meridian exactly, as a real STL does
    const p0 = [R * Math.cos(a0), R * Math.sin(a0)];
    const p1 = [R * Math.cos(a1), R * Math.sin(a1)];
    tris.push([[p0[0], p0[1], 0], [p1[0], p1[1], 0], [p1[0], p1[1], H]]);
    tris.push([[p0[0], p0[1], 0], [p1[0], p1[1], H], [p0[0], p0[1], H]]);
    tris.push([[0, 0, 0], [p1[0], p1[1], 0], [p0[0], p0[1], 0]]);
    tris.push([[0, 0, H], [p0[0], p0[1], H], [p1[0], p1[1], H]]);
  }
  return stl(tris);
}

test.beforeEach(async ({ page }) => {
  await page.goto('/');
  await expect(page.getByTestId('modeling-status')).toHaveText('Ядро готово');
});

test('cube mesh to solid (volume a^3), cylinder fit with highlight, cube clip at mid-height', async ({ page }) => {
  const A = 10;
  await page.getByTestId('mesh-insert').setInputFiles({ name: 'cube.stl', mimeType: 'model/stl', buffer: cubeStl(A) });
  await expect.poll(async () => (await state(page)).meshes.length).toBe(1);
  const cubeId = (await state(page)).meshes[0].id;

  // MeshToBody: a closed solid with the volume of the cube.
  await page.getByTestId('add-MeshToBody').click();
  await page.getByTestId('option-mesh').selectOption(cubeId);
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  await expect.poll(async () => (await state(page)).features.find((f) => f.type === 'MeshToBody')?.state).toBe('ok');
  await expect.poll(async () => (await state(page)).properties?.volume ?? 0).toBeCloseTo(A ** 3, 3);

  // The mesh panel: a closed body, no regions for the plain conversion.
  await page.getByTestId('ribbon-mesh-panel').click();
  await expect(page.getByTestId('mesh-fit-panel')).toBeVisible();
  await expect(page.getByTestId('mesh-body-state')).toBeVisible();

  // Clip of the cube mesh at z = a/2 with a cap: a mesh of volume a^3/2.
  await page.getByTestId('mesh-clip-mesh').selectOption(cubeId);
  await page.getByTestId('mesh-clip-axis').selectOption('Z');
  await page.getByTestId('mesh-clip-offset').fill(String(A / 2));
  await page.getByTestId('mesh-clip-run').click();
  await expect.poll(async () => (await state(page)).meshes.length).toBe(2);
  const clipped = (await state(page)).meshes[1];
  expect(clipped.properties.volume).toBeCloseTo((A ** 3) / 2, 3);
  await page.getByTestId('mesh-close').click();

  // MeshFitSurfaces on a cylinder R = 5, H = 20.
  const R = 5;
  const H = 20;
  await page.getByTestId('mesh-insert').setInputFiles({ name: 'cyl.stl', mimeType: 'model/stl', buffer: cylinderStl(R, H, 48) });
  await expect.poll(async () => (await state(page)).meshes.length).toBe(3);
  const cylId = (await state(page)).meshes[2].id;
  await page.getByTestId('add-MeshFitSurfaces').click();
  await page.getByTestId('option-mesh').selectOption(cylId);
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  await expect.poll(async () => (await state(page)).features.find((f) => f.type === 'MeshFitSurfaces')?.state).toBe('ok');

  await page.getByTestId('ribbon-mesh-panel').click();
  await page.getByTestId('mesh-node').selectOption({ index: 1 });
  const rows = page.locator('[data-testid^="mesh-region-"][data-kind]');
  await expect(rows).toHaveCount(3);
  const cyl = page.locator('[data-testid^="mesh-region-"][data-kind="cylinder"]');
  await expect(cyl).toHaveCount(1);
  await expect(page.locator('[data-testid^="mesh-region-"][data-kind="plane"]')).toHaveCount(2);
  const params = await cyl.locator('[data-testid^="mesh-region-params-"]').innerText();
  expect(params).toMatch(/R 5 .*\(0; 0; 1\)/); // radius 5 and the Z axis

  // Highlight: the region triangles are drawn on the mesh (96 side triangles of 192).
  await expect(viewport(page)).toHaveAttribute('data-frames', /[1-9]/);
  await cyl.click();
  await expect(viewport(page)).toHaveAttribute('data-mesh-highlight', '96');
  await cyl.click();
  await expect(viewport(page)).toHaveAttribute('data-mesh-highlight', '0');
});
