// Surface operations of the second part in the part modeling page (PART_LEVEL2_PLAN B4b,
// docs/modeling/SURFACES.md): the six commands of the group "Поверхности", a ruled surface from the edge of a wall
// (area L * w), trimming by a plane, the mid surface of a plate (automatic and manual pairs, area a * b), a failed
// replace face that names and highlights its faces.
import { expect, test, Page } from '@playwright/test';

interface ModelerState {
  features: { id: string; type: string; state: string; messages: string[] }[];
  properties: { volume: number | null; area: number | null; counts: { solids: number; faces: number }; surfaceBodies: number } | null;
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

const surfaceArea = async (page: Page) => (await state(page)).surfaces.reduce((a, b) => a + b.area, 0);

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

async function rectSketch(page: Page, w: number, h: number): Promise<string> {
  await openPanel(page, 'Sketch');
  await page.getByTestId('sketch-width').fill(String(w));
  await page.getByTestId('sketch-height').fill(String(h));
  return previewAndOk(page);
}

// The viewport frames the model by itself on the first body; a click before that misses.
async function settled(page: Page) {
  const viewport = page.getByTestId('kernel-viewport');
  await expect(viewport).toHaveAttribute('data-frames', /[1-9]/);
  await expect(viewport).toHaveAttribute('data-pick-mode', /.+/);
}

async function clickModelPoint(page: Page, x: number, y: number, z: number) {
  await settled(page);
  const p = await page.evaluate(([a, b, c]) => window.bendcorePartModeler!.worldToClient(a, b, c), [x, y, z]);
  await page.mouse.click(p.x, p.y);
}

// A wall: the segment (0, 0) - (30, 0) extruded by 10 as a surface (area 300).
async function wall(page: Page, from = '0; 0', to = '30; 0'): Promise<string> {
  const sketch = await pathSketch(page, `${from}\n${to}`);
  await openPanel(page, 'Extrude');
  await page.getByTestId('link-sketch').selectOption(sketch);
  await page.getByTestId('param-distance').fill('10');
  await page.getByTestId('option-result').selectOption('surface');
  return previewAndOk(page);
}

async function plate(page: Page, a: number, b: number, t: number): Promise<string> {
  const sketch = await rectSketch(page, a, b);
  await openPanel(page, 'Extrude');
  await page.getByTestId('link-sketch').selectOption(sketch);
  await page.getByTestId('param-distance').fill(String(t));
  return previewAndOk(page);
}

test.beforeEach(async ({ page }) => {
  await page.goto('/');
  await expect(page.getByTestId('modeling-status')).toHaveText('Ядро готово');
});

test('the ribbon has the six new commands of the surfaces group', async ({ page }) => {
  for (const type of ['TrimSurface', 'CutWithSurface', 'ReplaceFace', 'RuledSurface', 'DeleteFace', 'MidSurface'])
    await expect(page.getByTestId(`add-${type}`)).toBeVisible();
});

test('ruled surface by the normal from the top edge of a wall adds length * width', async ({ page }) => {
  await wall(page);
  await openPanel(page, 'RuledSurface');
  await expect(page.getByTestId('panel-missing')).toBeVisible();
  // The angle belongs to the direction "at an angle" only.
  await expect(page.getByTestId('param-angle')).toHaveCount(0);
  await page.getByTestId('param-length').fill('7');
  await clickModelPoint(page, 15, 0, 10);
  await expect(page.getByTestId('panel-missing')).toHaveCount(0);
  await previewAndOk(page);
  await expect.poll(async () => Math.abs((await surfaceArea(page)) - (300 + 30 * 7))).toBeLessThan(1e-6);
});

test('trim by a plane keeps the part on the chosen side', async ({ page }) => {
  await wall(page);
  await openPanel(page, 'TrimSurface');
  await page.getByTestId('option-tool').selectOption('YZ');
  await page.getByTestId('param-offset').fill('10');
  await page.getByTestId('option-keep').selectOption('negative');
  await clickModelPoint(page, 15, 0, 5);
  await expect(page.getByTestId('panel-missing')).toHaveCount(0);
  await previewAndOk(page);
  await expect.poll(async () => Math.abs((await surfaceArea(page)) - 10 * 10)).toBeLessThan(1e-6);
});

test('mid surface of a plate: automatic pairs, then the manual pairs found by the button', async ({ page }) => {
  await plate(page, 40, 30, 2);
  await openPanel(page, 'MidSurface');
  await page.getByTestId('param-threshold').fill('5');
  await expect(page.getByTestId('panel-missing')).toHaveCount(0);
  await page.getByTestId('option-pairs').selectOption('manual');
  await expect(page.getByTestId('panel-missing')).toBeVisible();
  await page.getByTestId('slot-mid-pairs').click();
  await expect(page.getByTestId('panel-missing')).toHaveCount(0);
  await expect(page.getByTestId('picks-faces').locator('li')).toHaveCount(1);
  await expect(page.getByTestId('picks-faces2').locator('li')).toHaveCount(1);
  await previewAndOk(page);
  await expect.poll(async () => Math.abs((await surfaceArea(page)) - 40 * 30)).toBeLessThan(1e-6);
  expect((await state(page)).features.some((f) => f.type === 'MidSurface' && f.state === 'ok')).toBe(true);
});

test('replace face with a surface that does not overlap it fails and names the faces', async ({ page }) => {
  await plate(page, 20, 20, 10);
  await wall(page, '0; -5', '20; -5');
  await openPanel(page, 'ReplaceFace');
  await clickModelPoint(page, 10, 10, 10);
  await expect(page.getByTestId('picks-faces').locator('li')).toHaveCount(1);
  await page.getByTestId('slot-pick-tools').click();
  await expect(page.getByTestId('slot-tools')).toHaveClass(/pm-slot-active/);
  await clickModelPoint(page, 10, -5, 5);
  await expect(page.getByTestId('picks-tools').locator('li')).toHaveCount(1);
  await expect(page.getByTestId('panel-missing')).toHaveCount(0);
  await page.getByTestId('panel-preview').click();
  await expect(page.getByTestId('panel-state')).toHaveAttribute('data-state', 'error');
  const id = (await state(page)).panel!.featureId!;
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  const node = (await state(page)).features.find((f) => f.id === id)!;
  expect(node.messages.join('\n')).toContain('faces:');
  await page.getByTestId(`tree-${id}`).click();
  await expect(page.getByTestId('problem-faces-note')).toBeVisible();
});
