// Free geometry of the sheet (format v10, W2-2) in the drawing editor end to end (docs/drawing/SHEET_GEOMETRY.md,
// docs/ui/DRAWING_UI.md): a line, a circle, an arc and a contour are drawn by clicks on the sheet (snapping off, so the
// points are exactly where the test clicks), every construction is one undo step, the drawing is saved and opened again,
// a free point is dragged, and a click on the centre of the hole of the bracket snaps to it and makes a point that follows
// the model (tests/wasm/drawing_sheet_shapes.test.mjs checks the following itself).
import { expect, test, Page } from '@playwright/test';
import fs from 'fs';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const bracket = path.join(root, 'tests/wasm/fixtures/bracket.part.json');
const out = path.join(root, 'test-results/drawing');

interface ShapeInfo {
  id: string;
  view: string;
  kind: string;
  lineType: string;
  layer: string;
  closed: boolean;
  state: string | null;
  points: number[][];
  anchored: boolean[];
}
interface EditorState {
  error: { code: string; message: string } | null;
  description: { sheets: { id: string; sheetShapes: ShapeInfo[] }[] } | null;
}

const state = (page: Page) =>
  page.evaluate(async () => {
    const w = window as unknown as { bendcoreDrawingEditor: EditorState; bendcoreDrawingEditorIdle: () => Promise<void> };
    await w.bendcoreDrawingEditorIdle();
    return w.bendcoreDrawingEditor;
  });

async function expectNoError(page: Page) {
  const s = await state(page);
  expect(s.error, s.error ? `${s.error.code}: ${s.error.message}` : '').toBeNull();
}
const shapes = async (page: Page) => (await state(page)).description!.sheets[0].sheetShapes;

/** Screen point of a point of the sheet (mm, origin at the lower left corner). */
async function toScreen(page: Page, p: [number, number]) {
  const sheet = page.getByTestId('sheet');
  const zoom = Number(await sheet.getAttribute('data-zoom'));
  const box = (await sheet.boundingBox())!;
  return { x: box.x + p[0] * zoom, y: box.y + box.height - p[1] * zoom, zoom };
}

async function clickAt(page: Page, p: [number, number]) {
  const s = await toScreen(page, p);
  await page.mouse.click(s.x, s.y);
}

test('shapes of the sheet: drawn by clicks, undone, saved, opened, a free point dragged, a snap to the hole follows the model', async ({ page }) => {
  fs.mkdirSync(out, { recursive: true });
  await page.goto('/');
  await expect(page.getByTestId('status')).toContainText('Откройте документ', { timeout: 120_000 });
  await page.getByTestId('open-model').setInputFiles(bracket);
  await expect(page.getByTestId('sheet-svg').locator('svg')).toHaveCount(1);
  await page.getByTestId('add-base').click();
  await expect(page.getByTestId('view-V1')).toHaveCount(1);
  await page.getByTestId('add-top').click();
  await expect(page.getByTestId('view-list').locator('li')).toHaveCount(2);
  await expectNoError(page);
  await page.getByTestId('ribbon-tab-annotations').click();

  // Line: two clicks, snapping off; the length is the distance of the clicked points.
  await page.getByTestId('tool-shapeLine').click();
  await page.getByTestId('shape-snap').click();
  await expect(page.getByTestId('shape-snap')).not.toBeChecked();
  const zoom = (await toScreen(page, [0, 0])).zoom;
  await clickAt(page, [20, 30]);
  await clickAt(page, [80, 70]);
  await expect(page.getByTestId('status')).toContainText('Отрезок построен');
  await expectNoError(page);
  let list = await shapes(page);
  expect(list).toHaveLength(1);
  expect(list[0]).toMatchObject({ kind: 'line', state: 'ok', lineType: 'solidThin' });
  const len = Math.hypot(list[0].points[1][0] - list[0].points[0][0], list[0].points[1][1] - list[0].points[0][1]);
  expect(Math.abs(len - 72.111026)).toBeLessThanOrEqual(2 / zoom + 0.05);
  await expect(page.getByTestId(`sheet-shape-${list[0].id}`)).toHaveAttribute('data-kind', 'line');

  // One undo step per construction.
  await page.locator('body').press('Control+z');
  await expect(page.getByTestId('status')).toContainText('Отменено');
  expect(await shapes(page)).toHaveLength(0);
  await page.locator('body').press('Control+y');
  await expect(page.getByTestId('status')).toContainText('Повторено');
  expect(await shapes(page)).toHaveLength(1);

  // Circle by the centre and the typed radius; arc by three clicks; contour by vertices and Enter.
  await page.getByTestId('tool-shapeCircle').click();
  await page.getByTestId('shape-radius').fill('12');
  await clickAt(page, [200, 150]);
  await expect(page.getByTestId('status')).toContainText('Окружность построена');
  await page.getByTestId('tool-shapeArc').click();
  await clickAt(page, [150, 40]);
  await clickAt(page, [170, 40]);
  await clickAt(page, [150, 60]);
  await expect(page.getByTestId('status')).toContainText('Дуга построена');
  await page.getByTestId('tool-shapePolyline').click();
  await page.getByTestId('shape-layer').fill('SKETCH');
  await clickAt(page, [230, 30]);
  await clickAt(page, [250, 30]);
  await clickAt(page, [250, 50]);
  await page.getByTestId('shape-create').click();
  await expect(page.getByTestId('status')).toContainText('Контур построен');
  await expectNoError(page);
  list = await shapes(page);
  expect(list.map((s) => s.kind)).toEqual(['line', 'circle', 'arc', 'polyline']);
  expect(new Set(list.map((s) => s.id)).size).toBe(4);
  const circle = list[1];
  expect(Math.abs(Math.hypot(circle.points[1][0] - circle.points[0][0], circle.points[1][1] - circle.points[0][1]) - 12)).toBeLessThanOrEqual(1 / zoom + 0.05);
  expect(list[3]).toMatchObject({ layer: 'SKETCH', closed: false });
  for (let i = 0; i < 3; i++) await page.locator('body').press('Control+z');
  await expect.poll(async () => (await shapes(page)).length).toBe(1);
  for (let i = 0; i < 3; i++) await page.locator('body').press('Control+y');
  await expect.poll(async () => (await shapes(page)).length).toBe(4);

  // A click on the centre of the hole snaps to it: the marker is shown and the point follows the model.
  await page.getByTestId('tool-shapeLine').click();
  await page.getByTestId('shape-snap').click();
  await expect(page.getByTestId('shape-snap')).toBeChecked();
  const hole = await page.locator('[data-view="V2"][data-kind="circle"][data-visible="1"]').first().evaluate((el) => {
    const r = (el as unknown as SVGPathElement).getBoundingClientRect();
    return { x: r.x + r.width / 2, y: r.y + r.height / 2 };
  });
  await page.mouse.move(hole.x + 1, hole.y + 1);
  await expect(page.getByTestId('snap-marker')).toHaveAttribute('data-associative', '1');
  await page.mouse.click(hole.x + 1, hole.y + 1);
  await clickAt(page, [250, 120]);
  await expect(page.getByTestId('status')).toContainText('Отрезок построен');
  await expectNoError(page);
  list = await shapes(page);
  expect(list).toHaveLength(5);
  expect(list[4].view).toBe('V2');
  expect(list[4].anchored).toEqual([true, false]);
  await page.screenshot({ path: path.join(out, 'sheet_shapes.png') });

  // Save and open again: the shapes stay.
  const [download] = await Promise.all([page.waitForEvent('download'), page.getByTestId('drawing-save').click()]);
  const saved = path.join(out, download.suggestedFilename());
  await download.saveAs(saved);
  const fileJson = JSON.parse(fs.readFileSync(saved, 'utf8'));
  expect(JSON.parse(fileJson.drawing).sheets[0].sheetShapes).toHaveLength(5);
  await page.getByTestId(`sheet-shape-${list[0].id}`).getByRole('button').click();
  await expect.poll(async () => (await shapes(page)).length).toBe(4);
  await page.getByTestId('open-drawing').setInputFiles(saved);
  await expect.poll(async () => (await shapes(page)).length).toBe(5);
  await expectNoError(page);

  // A free point is dragged in the select tool; the bound one has no handle.
  await page.getByTestId('tool-select').click();
  const first = (await shapes(page))[0];
  const before = first.points[1];
  await expect(page.getByTestId(`handle-shapePoint-${first.id}-1`)).toHaveCount(1);
  await expect(page.getByTestId(`handle-shapePoint-${list[4].id}-0`)).toHaveCount(0);
  const from = await toScreen(page, [before[0], before[1]]);
  await page.mouse.move(from.x, from.y);
  await page.mouse.down();
  await page.mouse.move(from.x + 40, from.y, { steps: 4 });
  await page.mouse.up();
  await expect(page.getByTestId('status')).toContainText('Точка фигуры перенесена');
  await expectNoError(page);
  const after = (await shapes(page))[0].points[1];
  expect(Math.abs(after[0] - before[0] - 40 / from.zoom)).toBeLessThanOrEqual(0.5 / from.zoom + 0.01);

  // Removal from the sheet panel.
  await page.getByTestId(`sheet-shape-${first.id}`).getByRole('button').click();
  await expect.poll(async () => (await shapes(page)).length).toBe(4);
});
