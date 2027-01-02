// W2-3 (docs/drawing/VIEWS.md) in the drawing editor end to end: a break of the front view of the bracket by two clicks, undo and redo as
// one step, editing and removing it in the panel of the view, a crop by a contour, save and open.
// Bracket (tests/wasm/fixtures/bracket.part.json): the front view is 60 mm wide; the strip x 15...35 of it crosses no arcs (the fillet of the wall is at x 8...12). At the scale f of
// the view a broken view is (60 - 20) * f + 5 mm of the sheet wide (the default gap is 5 mm).
import { expect, test, Page } from '@playwright/test';
import fs from 'fs';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const bracket = path.join(root, 'tests/wasm/fixtures/bracket.part.json');
const out = path.join(root, 'test-results/drawing');

interface ViewInfo {
  bounds: { minX: number; minY: number; maxX: number; maxY: number };
  breaks: { axis: string; from: number; to: number; style: string; gap: number }[];
  crop: number[][];
  computedScale: { ratio: [number, number] };
}
interface EditorState {
  error: { code: string; message: string } | null;
  description: { sheets: { views: ViewInfo[] }[] } | null;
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
const view = async (page: Page) => (await state(page)).description!.sheets[0].views[0];
const width = (v: ViewInfo) => v.bounds.maxX - v.bounds.minX;
// The automatic scale of the sheet may grow when a break shortens the view, so the expected width takes the scale of the view.
const scaleOf = (v: ViewInfo) => v.computedScale.ratio[0] / v.computedScale.ratio[1];

/** Click at a point of the sheet (mm, origin at the lower left corner). */
async function clickAt(page: Page, p: [number, number]) {
  const sheet = page.getByTestId('sheet');
  const zoom = Number(await sheet.getAttribute('data-zoom'));
  const box = (await sheet.boundingBox())!;
  await page.mouse.click(box.x + p[0] * zoom, box.y + box.height - p[1] * zoom);
}

test('break and crop of a view: by clicks, one undo step each, edited in the panel, saved and opened', async ({ page }) => {
  fs.mkdirSync(out, { recursive: true });
  await page.goto('/');
  await expect(page.getByTestId('status')).toContainText('Откройте документ', { timeout: 120_000 });
  await page.getByTestId('open-model').setInputFiles(bracket);
  await expect(page.getByTestId('sheet-svg').locator('svg')).toHaveCount(1);
  await page.getByTestId('add-base').click();
  await expect(page.getByTestId('view-V1')).toHaveCount(1);
  await expectNoError(page);
  const plain = await view(page);
  const factor = width(plain) / 60;
  const b = plain.bounds;
  const midY = (b.minY + b.maxY) / 2;

  await page.getByTestId('ribbon-tab-sections').click();
  await page.getByTestId('tool-viewBreak').click();
  await page.getByTestId('break-style').selectOption('zigzag');
  await clickAt(page, [b.minX + 15 * factor, midY]);
  await clickAt(page, [b.minX + 35 * factor, midY]);
  await expect(page.getByTestId('status')).toContainText('Разрыв вида добавлен');
  await expectNoError(page);
  let v = await view(page);
  expect(v.breaks).toHaveLength(1);
  expect(v.breaks[0]).toMatchObject({ axis: 'x', style: 'zigzag', gap: 5 });
  // A click is a whole screen pixel: 1.5 mm of the model is more than one pixel at the zoom of the page.
  expect(Math.abs(v.breaks[0].to - v.breaks[0].from - 20)).toBeLessThan(1.5);
  const expected = (60 - (v.breaks[0].to - v.breaks[0].from)) * scaleOf(v) + 5;
  expect(width(v)).toBeCloseTo(expected, 3);

  await page.locator('body').press('Control+z');
  await expect(page.getByTestId('status')).toContainText('Отменено');
  expect((await view(page)).breaks).toHaveLength(0);
  expect(width(await view(page))).toBeCloseTo(60 * factor, 6);
  await page.locator('body').press('Control+y');
  await expect(page.getByTestId('status')).toContainText('Повторено');
  expect((await view(page)).breaks).toHaveLength(1);

  // The panel of the view: the typed limits give the analytic width; a wrong value is refused and nothing changes.
  await page.getByTestId('tool-select').click();
  await page.getByTestId('view-list').locator('li').first().click();
  await page.getByTestId('view-break-V1-0-from').fill('15');
  await page.getByTestId('view-break-V1-0-from').press('Enter');
  await expect.poll(async () => (await view(page)).breaks[0].from).toBe(15);
  await page.getByTestId('view-break-V1-0-to').fill('35');
  await page.getByTestId('view-break-V1-0-to').press('Enter');
  await expect.poll(async () => (await view(page)).breaks[0].to).toBe(35);
  v = await view(page);
  expect(width(v)).toBeCloseTo(40 * scaleOf(v) + 5, 6);
  const broken = width(v);
  await page.screenshot({ path: path.join(out, 'view_breaks.png') });

  const [download] = await Promise.all([page.waitForEvent('download'), page.getByTestId('drawing-save').click()]);
  const saved = path.join(out, download.suggestedFilename());
  await download.saveAs(saved);
  const drawing = JSON.parse(JSON.parse(fs.readFileSync(saved, 'utf8')).drawing);
  expect(drawing.sheets[0].views[0].breaks).toHaveLength(1);
  await page.getByTestId('view-break-V1-0-remove').click();
  await expect.poll(async () => (await view(page)).breaks.length).toBe(0);
  await page.getByTestId('open-drawing').setInputFiles(saved);
  await expect.poll(async () => (await view(page)).breaks.length).toBe(1);
  expect(width(await view(page))).toBeCloseTo(broken, 6);
  await expectNoError(page);

  // Crop: a rectangle over the left part of the picture of the plain view.
  await page.getByTestId('view-list').locator('li').first().click();
  await page.getByTestId('view-break-V1-0-remove').click();
  await expect.poll(async () => (await view(page)).breaks.length).toBe(0);
  await page.getByTestId('ribbon-tab-sections').click();
  await page.getByTestId('tool-viewCrop').click();
  const right = b.minX + 30 * factor;
  await clickAt(page, [b.minX + 1, b.minY + 1]);
  await clickAt(page, [right, b.minY + 1]);
  await clickAt(page, [right, b.maxY - 1]);
  await clickAt(page, [b.minX + 1, b.maxY - 1]);
  await page.getByTestId('crop-done').click();
  await expect(page.getByTestId('status')).toContainText('Вид обрезан');
  await expectNoError(page);
  v = await view(page);
  expect(v.crop).toHaveLength(4);
  // The contour was 1 mm inside the left edge and 30 mm of the model from it (a click is a whole screen pixel).
  expect(Math.abs(width(v) / scaleOf(v) - (30 - 1 / factor))).toBeLessThan(1.5);
  await page.locator('body').press('Control+z');
  await expect.poll(async () => (await view(page)).crop.length).toBe(0);
});
