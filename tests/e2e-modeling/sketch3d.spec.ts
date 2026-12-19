// 3D sketch in the part modeling page (PART_LEVEL2_PLAN B2b, docs/modeling/SKETCH3D.md): the drawing planes switch
// with Tab, points are placed by clicks in the viewport and by typed coordinates, attach to a vertex and to a face
// of the model, constraints and dimensions fix the sketch (the status shows the degrees of freedom), conflicting
// constraints are named, the curve the node builds has the length of the formula.
import { expect, test, Page } from '@playwright/test';

interface ModelerState {
  features: { id: string; type: string; state: string; messages: string[] }[];
  curves: { id: string; kind: string; length: number; closed: boolean; components: number; points: number }[];
  properties: { volume: number | null } | null;
  sketch3d: { featureId: string | null; isNew: boolean } | null;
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

const editor = (page: Page) => page.getByTestId('sketch3d-editor');
const viewport = (page: Page) => page.getByTestId('kernel-viewport');
/** Times the viewport framed the view by itself (data-frames). */
const framesOf = async (page: Page) => Number((await viewport(page).getAttribute('data-frames')) ?? 0);

async function clickModelPoint(page: Page, x: number, y: number, z: number) {
  const p = await page.evaluate(([a, b, c]) => window.bendcorePartModeler!.worldToClient(a, b, c), [x, y, z]);
  await page.mouse.click(p.x, p.y);
}

async function typePoint(page: Page, text: string) {
  await page.getByTestId('sketch3d-coords').fill(text);
  await page.getByTestId('sketch3d-coords').press('Enter');
}

async function openEditor(page: Page) {
  await page.getByTestId('add-Sketch3D').click();
  await expect(editor(page)).toBeVisible();
}

async function done(page: Page): Promise<string> {
  await page.getByTestId('sketch3d-ok').click();
  await expect(editor(page)).toHaveCount(0);
  const features = (await state(page)).features.filter((f) => f.type === 'Sketch3D');
  return features[features.length - 1].id;
}

const coordOf = async (page: Page, i: number, axis: 'x' | 'y' | 'z') => Number(await page.getByTestId(`sketch3d-point-${i}-${axis}`).inputValue());

test.beforeEach(async ({ page }) => {
  await page.goto('/');
  await expect(page.getByTestId('modeling-status')).toHaveText('Ядро готово');
});

test('Tab switches the drawing plane XY, YZ, XZ; Shift+Tab goes back; the plane is drawn in the viewport', async ({ page }) => {
  await openEditor(page);
  const planeState = page.getByTestId('sketch3d-plane-state');
  await expect(planeState).toHaveAttribute('data-plane', 'XY');
  await expect(viewport(page)).toHaveAttribute('data-sketch3d-plane', 'XY@0');
  await page.keyboard.press('Tab');
  await expect(planeState).toHaveAttribute('data-plane', 'YZ');
  await expect(viewport(page)).toHaveAttribute('data-sketch3d-plane', 'YZ@0');
  await page.keyboard.press('Tab');
  await expect(planeState).toHaveAttribute('data-plane', 'XZ');
  await page.keyboard.press('Tab');
  await expect(planeState).toHaveAttribute('data-plane', 'XY');
  await page.keyboard.press('Shift+Tab');
  await expect(planeState).toHaveAttribute('data-plane', 'XZ');
  // Typed coordinates with two numbers are plane coordinates; the offset moves the plane along its normal.
  await page.getByTestId('sketch3d-offset').fill('7');
  await expect(viewport(page)).toHaveAttribute('data-sketch3d-plane', 'XZ@7');
  await typePoint(page, '4 5');
  await expect(viewport(page)).toHaveAttribute('data-sketch3d-points', '1');
  expect(await coordOf(page, 0, 'x')).toBe(4);
  expect(await coordOf(page, 0, 'y')).toBe(7);
  expect(await coordOf(page, 0, 'z')).toBe(5);
  await page.getByTestId('sketch3d-cancel').click();
  await expect(editor(page)).toHaveCount(0);
  expect((await state(page)).features.filter((f) => f.type === 'Sketch3D')).toHaveLength(0);
});

test('clicks in the viewport put points on the drawing plane and the segment tool chains them', async ({ page }) => {
  await openEditor(page);
  await page.getByTestId('sketch3d-snap-free').click();
  const points: [number, number, number][] = [[0, 0, 0], [20, 0, 0], [20, 15, 0]];
  // Without a model the view is not framed yet: place the first point by typing, the view frames on the sketch later.
  await typePoint(page, '0 0 0');
  await typePoint(page, '20 0 0');
  await typePoint(page, '20 15 0');
  await expect(viewport(page)).toHaveAttribute('data-sketch3d-curves', '2');
  // A click on an existing point reuses it: closing the polyline adds the third segment without a new point.
  const p0 = await page.evaluate(([a, b, c]) => window.bendcorePartModeler!.worldToClient(a, b, c), points[0]);
  await page.mouse.click(p0.x, p0.y);
  await expect(viewport(page)).toHaveAttribute('data-sketch3d-curves', '3');
  await expect(viewport(page)).toHaveAttribute('data-sketch3d-points', '3');
  // An empty place of the plane gets a new point (the plane under the cursor).
  const q = await page.evaluate(([a, b, c]) => window.bendcorePartModeler!.worldToClient(a, b, c), [10, -10, 0] as [number, number, number]);
  await page.getByTestId('sketch3d-tool-select').click();
  await page.getByTestId('sketch3d-tool-line').click();
  await page.mouse.click(q.x, q.y);
  await expect(viewport(page)).toHaveAttribute('data-sketch3d-points', '4');
  expect(Math.abs((await coordOf(page, 3, 'x')) - 10)).toBeLessThan(0.1);
  expect(Math.abs((await coordOf(page, 3, 'y')) + 10)).toBeLessThan(0.1);
  expect(Math.abs(await coordOf(page, 3, 'z'))).toBeLessThan(1e-9);
});

test('polyline with axis-parallel segments and two lengths is fully defined; the node builds the curve of that length', async ({ page }) => {
  await openEditor(page);
  await page.getByTestId('sketch3d-snap-free').click();
  await typePoint(page, '0 0 0');
  await typePoint(page, '28 3 1');
  await typePoint(page, '31 22 -2');
  await expect(editor(page)).toHaveAttribute('data-definition', 'under-defined');
  await expect(editor(page)).toHaveAttribute('data-dof', '9');
  await page.getByTestId('sketch3d-tool-select').click();
  // The origin is fixed, the first segment runs along X, the second along Y: 9 - 3 - 2 - 2 = 2 degrees of freedom.
  await page.getByTestId('sketch3d-point-0').click();
  await page.getByTestId('sketch3d-add-fix').click();
  await page.getByTestId('sketch3d-curve-0').click();
  await page.getByTestId('sketch3d-add-parallelAxis-X').click();
  await page.getByTestId('sketch3d-curve-1').click();
  await page.getByTestId('sketch3d-add-parallelAxis-Y').click();
  await expect(editor(page)).toHaveAttribute('data-dof', '2');
  // Two lengths take the rest: the end point is (30, 20, 0).
  await page.getByTestId('sketch3d-curve-0').click();
  await page.getByTestId('sketch3d-dimension-value').fill('30');
  await page.getByTestId('sketch3d-add-length').click();
  await page.getByTestId('sketch3d-curve-1').click();
  await page.getByTestId('sketch3d-dimension-value').fill('20');
  await page.getByTestId('sketch3d-add-length').click();
  await expect(editor(page)).toHaveAttribute('data-definition', 'fully-defined');
  await expect(editor(page)).toHaveAttribute('data-dof', '0');
  await expect(viewport(page)).toHaveAttribute('data-sketch3d-states', 'ddd');
  const id = await done(page);
  const f = (await state(page)).features.find((x) => x.id === id)!;
  expect(f.type).toBe('Sketch3D');
  expect(f.state).toBe('ok');
  const c = (await state(page)).curves.find((x) => x.id === id)!;
  expect(c.kind).toBe('sketch3d');
  expect(Math.abs(c.length - 50)).toBeLessThan(1e-6);
});

test('a vertex of the model: the point attaches to it, the curve between two vertices has the length of the edge', async ({ page }) => {
  await page.getByTestId('add-Sketch').click();
  await page.getByTestId('sketch-kind').selectOption('circle');
  await page.getByTestId('sketch-cx').fill('0');
  await page.getByTestId('sketch-cy').fill('0');
  await page.getByTestId('sketch-radius').fill('3');
  await page.getByTestId('panel-ok').click();
  await page.getByTestId('add-Extrude').click();
  await page.getByTestId('param-distance').fill('4');
  const framesBefore = await framesOf(page);
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  // The body's mesh is in the viewport and the view is framed on it before the clicks on the model.
  await expect.poll(() => framesOf(page)).toBeGreaterThan(framesBefore);

  await openEditor(page);
  await expect(page.getByTestId('sketch3d-snap-vertex')).toHaveAttribute('aria-pressed', 'true');
  await expect(viewport(page)).toHaveAttribute('data-pick-mode', 'vertex');
  await clickModelPoint(page, 3, 0, 4);
  await expect(page.getByTestId('sketch3d-points').locator('em')).toHaveCount(1);
  await clickModelPoint(page, 3, 0, 0);
  await expect(page.getByTestId('sketch3d-points').locator('em')).toHaveCount(2);
  await expect(viewport(page)).toHaveAttribute('data-sketch3d-curves', '1');
  const id = await done(page);
  const c = (await state(page)).curves.find((x) => x.id === id)!;
  expect(Math.abs(c.length - 4)).toBeLessThan(1e-6);
});

test('a point on the cylindrical face: the segment parallel to X from the axis has the length of the radius', async ({ page }) => {
  await page.getByTestId('add-Sketch').click();
  await page.getByTestId('sketch-kind').selectOption('circle');
  await page.getByTestId('sketch-cx').fill('0');
  await page.getByTestId('sketch-cy').fill('0');
  await page.getByTestId('sketch-radius').fill('3');
  await page.getByTestId('panel-ok').click();
  await page.getByTestId('add-Extrude').click();
  await page.getByTestId('param-distance').fill('4');
  const framesBefore = await framesOf(page);
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  // The body's mesh is in the viewport and the view is framed on it before the clicks on the model.
  await expect.poll(() => framesOf(page)).toBeGreaterThan(framesBefore);

  await openEditor(page);
  await page.getByTestId('sketch3d-snap-face').click();
  await expect(viewport(page)).toHaveAttribute('data-pick-mode', 'face');
  // A point of the side face turned to the camera.
  const a = (-50 * Math.PI) / 180;
  await clickModelPoint(page, 3 * Math.cos(a), 3 * Math.sin(a), 2);
  await expect(page.getByTestId('sketch3d-points').locator('em')).toHaveText('грань');
  await page.getByTestId('sketch3d-snap-free').click();
  await typePoint(page, '0 0 2');
  await expect(viewport(page)).toHaveAttribute('data-sketch3d-curves', '1');
  await page.getByTestId('sketch3d-tool-select').click();
  await page.getByTestId('sketch3d-point-1').click();
  await page.getByTestId('sketch3d-add-fix').click();
  await page.getByTestId('sketch3d-curve-0').click();
  await page.getByTestId('sketch3d-add-parallelAxis-X').click();
  await expect(editor(page)).toHaveAttribute('data-definition', 'fully-defined');
  await expect(editor(page)).toHaveAttribute('data-dof', '0');
  const id = await done(page);
  const c = (await state(page)).curves.find((x) => x.id === id)!;
  expect(Math.abs(c.length - 3)).toBeLessThan(1e-6);
});

test('over-defined constraints are named in the panel and marked red in the viewport', async ({ page }) => {
  await openEditor(page);
  await page.getByTestId('sketch3d-snap-free').click();
  await typePoint(page, '0 0 0');
  await typePoint(page, '10 0 0');
  await page.getByTestId('sketch3d-tool-select').click();
  await page.getByTestId('sketch3d-point-0').click();
  await page.getByTestId('sketch3d-add-fix').click();
  await page.getByTestId('sketch3d-curve-0').click();
  await page.getByTestId('sketch3d-dimension-value').fill('10');
  await page.getByTestId('sketch3d-add-length').click();
  await expect(page.getByTestId('sketch3d-constraint-list').locator('li')).toHaveCount(2);
  await page.getByTestId('sketch3d-point-0').click();
  await page.getByTestId('sketch3d-point-1').click({ modifiers: ['Shift'] });
  await page.getByTestId('sketch3d-dimension-value').fill('15');
  await page.getByTestId('sketch3d-add-distance').click();
  await expect(editor(page)).toHaveAttribute('data-definition', 'over-defined');
  const conflicting = page.getByTestId('sketch3d-constraint-list').locator('li[data-conflict="true"]');
  await expect(conflicting).toHaveCount(2);
  await expect(page.getByTestId('sketch3d-message')).toContainText('Длина 2');
  await expect(page.getByTestId('sketch3d-message')).toContainText('Расстояние 3');
  await expect(page.getByTestId('sketch3d-message')).not.toContainText('Зафиксировать точку');
  await expect(viewport(page)).toHaveAttribute('data-sketch3d-states', /c/);
  // Removing the distance resolves the conflict.
  await page.getByTestId('sketch3d-constraint-remove-2').click();
  // The origin and the length are left: the direction of the segment stays free (2 degrees of freedom).
  await expect(editor(page)).toHaveAttribute('data-definition', 'under-defined');
  await expect(editor(page)).toHaveAttribute('data-dof', '2');
  await page.getByTestId('sketch3d-cancel').click();
});

test('an existing 3D sketch opens from the tree for editing and the changed dimension rebuilds the curve', async ({ page }) => {
  await openEditor(page);
  await page.getByTestId('sketch3d-snap-free').click();
  await typePoint(page, '0 0 0');
  await typePoint(page, '10 0 0');
  await page.getByTestId('sketch3d-tool-select').click();
  await page.getByTestId('sketch3d-point-0').click();
  await page.getByTestId('sketch3d-add-fix').click();
  await page.getByTestId('sketch3d-curve-0').click();
  await page.getByTestId('sketch3d-add-parallelAxis-X').click();
  await page.getByTestId('sketch3d-dimension-value').fill('12');
  await page.getByTestId('sketch3d-add-length').click();
  const id = await done(page);
  expect(Math.abs((await state(page)).curves.find((x) => x.id === id)!.length - 12)).toBeLessThan(1e-6);
  await page.getByTestId(`tree-menu-${id}`).click();
  await page.getByTestId('action-editSketch').click();
  await expect(editor(page)).toBeVisible();
  const lengthRow = page.getByTestId('sketch3d-constraint-list').locator('li').nth(2);
  await lengthRow.locator('input.s3d-coord').fill('18');
  await expect(editor(page)).toHaveAttribute('data-definition', 'fully-defined');
  await page.getByTestId('sketch3d-ok').click();
  await expect(editor(page)).toHaveCount(0);
  await expect.poll(async () => (await state(page)).curves.find((x) => x.id === id)!.length).toBeCloseTo(18, 6);
});
