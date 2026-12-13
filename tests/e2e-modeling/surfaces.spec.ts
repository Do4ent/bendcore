// Surface modelling in the part modeling page (PART_LEVEL2_PLAN B4a, docs/modeling/SURFACES.md): the result
// option of the extrusion (surface instead of solid, caps and mode follow it), the surface body in the folder
// "Поверхности" with its area, hiding and showing it (the mesh loses the faces), thickening into a solid of
// volume S*t, a knit of an open surface that fails and highlights its free edges.
import { expect, test, Page } from '@playwright/test';

interface ModelerState {
  features: { id: string; type: string; state: string; messages: string[] }[];
  properties: { volume: number | null; area: number | null; counts: { solids: number; faces: number; surfaces: number } } | null;
  surfaces: { name: string; area: number; faces: number; freeEdges: number; closed: boolean; visible: boolean }[];
  shownTriangles: number;
  panel: { activeSlot: string | null; featureId?: string } | null;
}
declare global {
  interface Window {
    bendcorePartModeler?: {
      getState(): ModelerState;
      idle(): Promise<void>;
      worldToClient(x: number, y: number, z: number): { x: number; y: number };
    };
  }
}

const state = (page: Page) =>
  page.evaluate(async () => {
    await window.bendcorePartModeler!.idle();
    return window.bendcorePartModeler!.getState();
  });

async function openPanel(page: Page, type: string) {
  await page.getByTestId(`add-${type}`).click();
  await expect(page.getByTestId('feature-panel')).toHaveAttribute('data-type', type);
}

async function previewAndOk(page: Page): Promise<string> {
  await page.getByTestId('panel-preview').click();
  await expect(page.getByTestId('panel-state')).toHaveAttribute('data-state', 'ok');
  const id = (await state(page)).panel!.featureId!;
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  return id;
}

async function pathSketch(page: Page, points: string): Promise<string> {
  await openPanel(page, 'Sketch');
  await page.getByTestId('sketch-kind').selectOption('path');
  await page.getByTestId('sketch-path').fill(points);
  return previewAndOk(page);
}

async function clickModelPoint(page: Page, x: number, y: number, z: number) {
  const p = await page.evaluate(([a, b, c]) => window.bendcorePartModeler!.worldToClient(a, b, c), [x, y, z]);
  await page.mouse.click(p.x, p.y);
}

// A wall: the segment (0, 0) - (30, 0) extruded by 10 as a surface (area 300).
async function wall(page: Page): Promise<string> {
  const sketch = await pathSketch(page, '0; 0\n30; 0');
  await openPanel(page, 'Extrude');
  await page.getByTestId('link-sketch').selectOption(sketch);
  await page.getByTestId('param-distance').fill('10');
  await page.getByTestId('option-result').selectOption('surface');
  return previewAndOk(page);
}

test.beforeEach(async ({ page }) => {
  await page.goto('/');
  await expect(page.getByTestId('modeling-status')).toHaveText('Ядро готово');
});

test('extrusion as a surface: the fields follow the result; the body is in the folder; hide and show', async ({ page }) => {
  const sketch = await pathSketch(page, '0; 0\n30; 0');
  await openPanel(page, 'Extrude');
  await page.getByTestId('link-sketch').selectOption(sketch);
  // A solid asks for the mode, a surface for the caps of a closed contour.
  await expect(page.getByTestId('option-mode')).toBeVisible();
  await expect(page.getByTestId('option-caps')).toHaveCount(0);
  await page.getByTestId('option-result').selectOption('surface');
  await expect(page.getByTestId('option-mode')).toHaveCount(0);
  await expect(page.getByTestId('option-caps')).toBeVisible();
  await page.getByTestId('param-distance').fill('10');
  await previewAndOk(page);
  const s = await state(page);
  expect(s.properties!.counts.solids).toBe(0);
  expect(s.properties!.counts.surfaces).toBe(1);
  expect(s.properties!.volume).toBeNull();
  expect(s.surfaces).toHaveLength(1);
  expect(Math.abs(s.surfaces[0].area - 300)).toBeLessThan(1e-6);
  await expect(page.getByTestId('surfaces-folder')).toBeVisible();
  const name = s.surfaces[0].name;
  await expect(page.getByTestId(`surface-area-${name}`)).toHaveText('300.0');
  expect((await state(page)).shownTriangles).toBeGreaterThan(0);
  // Hide: the body stays in the model, the mesh loses its faces.
  await page.getByTestId(`surface-eye-${name}`).click();
  await expect(page.getByTestId(`surface-${name}`)).toHaveAttribute('data-visible', 'false');
  await expect.poll(async () => (await state(page)).shownTriangles).toBe(0);
  expect((await state(page)).properties!.counts.surfaces).toBe(1);
  await page.getByTestId(`surface-eye-${name}`).click();
  await expect(page.getByTestId(`surface-${name}`)).toHaveAttribute('data-visible', 'true');
  await expect.poll(async () => (await state(page)).shownTriangles).toBeGreaterThan(0);
});

test('thicken: a picked surface becomes a solid of volume S * t', async ({ page }) => {
  await wall(page);
  await openPanel(page, 'ThickenSurface');
  await expect(page.getByTestId('panel-missing')).toBeVisible();
  await page.getByTestId('param-thickness').fill('2');
  await clickModelPoint(page, 15, 0, 5);
  await expect(page.getByTestId('panel-missing')).toHaveCount(0);
  await previewAndOk(page);
  await expect
    .poll(async () => {
      const v = (await state(page)).properties?.volume;
      return v === null || v === undefined ? Infinity : Math.abs(v - 600) / 600;
    })
    .toBeLessThan(1e-4);
  const s = await state(page);
  expect(s.properties!.counts.solids).toBe(1);
  expect(s.properties!.counts.surfaces).toBe(0);
  await expect(page.getByTestId('surfaces-folder')).toHaveCount(0);
});

test('knit of an open surface into a solid fails and highlights the free edges', async ({ page }) => {
  await wall(page);
  await openPanel(page, 'KnitSurface');
  await page.getByTestId('option-solid').selectOption('true');
  await clickModelPoint(page, 15, 0, 5);
  await expect(page.getByTestId('panel-missing')).toHaveCount(0);
  await page.getByTestId('panel-preview').click();
  await expect(page.getByTestId('panel-state')).toHaveAttribute('data-state', 'error');
  const id = (await state(page)).panel!.featureId!;
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  // Selecting the failed node in the tree shows the shape before it with its four free edges highlighted.
  await page.getByTestId(`tree-${id}`).click();
  await expect(page.getByTestId('free-edges-note')).toContainText('4');
});
