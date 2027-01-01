// W2-4 (docs/drawing/SECTIONS_LEVEL2.md, section 13) in the drawing editor end to end: a half section, manual hatching of its figure,
// a half dimension with the diameter sign, undo and redo of every step, the hatching leaving with the figure, save and open.
// Bracket (tests/wasm/fixtures/bracket.part.json: base 60 x 8, wall 8 thick). There is no view with breaks (W2-3 is not merged), so
// the scenario does not contain one.
import { expect, test, Page } from '@playwright/test';
import fs from 'fs';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const bracket = path.join(root, 'tests/wasm/fixtures/bracket.part.json');
const out = path.join(root, 'test-results/drawing');

interface Sheet {
  views: { id: string; halfSection?: unknown; sectionAreaMm2?: number; hatchedAreaMm2?: number; bounds?: { minX: number; minY: number; maxX: number; maxY: number } }[];
  sectionHatches: { id: string; view: string; angle: number | null; state: string | null; hatched: boolean }[];
  dimensions: { id: string; type: string; value?: number; text?: string; half?: boolean; prefix?: string }[];
}
interface EditorState {
  error: { code: string; message: string } | null;
  description: { sheets: Sheet[] } | null;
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
const sheet = async (page: Page) => (await state(page)).description!.sheets[0];

async function screenOf(page: Page, p: [number, number]) {
  const el = page.getByTestId('sheet');
  const box = (await el.boundingBox())!;
  const zoom = Number(await el.getAttribute('data-zoom'));
  const H = box.height / zoom;
  return { x: box.x + zoom * p[0], y: box.y + zoom * (H - p[1]) };
}

/** Screen point in the middle of the longest visible vertical edge of the view at sheet x. */
async function verticalEdgeAt(page: Page, view: string, x: number) {
  const edges = page.locator(`[data-view="${view}"][data-kind="line"][data-visible="1"]`);
  let best: { id: string; len: number } | null = null;
  for (let i = 0; i < (await edges.count()); ++i) {
    const pts = JSON.parse((await edges.nth(i).getAttribute('data-points'))!) as [number, number][];
    if (Math.abs(pts[0][0] - pts[1][0]) > 1e-6 || Math.abs(pts[0][0] - x) > 1e-6) continue;
    const len = Math.abs(pts[1][1] - pts[0][1]);
    if (!best || len > best.len) best = { id: (await edges.nth(i).getAttribute('data-testid'))!, len };
  }
  expect(best, `vertical edge of ${view} at x = ${x}`).not.toBeNull();
  const b = (await page.getByTestId(best!.id).boundingBox())!;
  return { x: b.x + b.width / 2, y: b.y + b.height / 2 };
}

test('half section, its hatching and the diameter with one arrow: built, undone, saved and opened', async ({ page }) => {
  fs.mkdirSync(out, { recursive: true });
  await page.goto('/');
  await expect(page.getByTestId('status')).toContainText('Откройте документ', { timeout: 120_000 });
  await page.getByTestId('open-model').setInputFiles(bracket);
  await expect(page.getByTestId('sheet-svg').locator('svg')).toHaveCount(1);
  await page.getByTestId('add-base').click();
  await expect(page.getByTestId('view-V1')).toHaveCount(1);
  const b = (await sheet(page)).views[0].bounds!;
  const k = (b.maxX - b.minX) / 60;

  await page.getByTestId('tool-select').click();
  await page.getByTestId('view-list').locator('li').nth(0).click();
  await page.getByTestId('view-half-section').click();
  await expect.poll(async () => (await sheet(page)).views[0].halfSection ?? null).not.toBeNull();
  await expectNoError(page);
  const figure = (await sheet(page)).views[0].sectionAreaMm2!;
  expect(figure).toBeGreaterThan(0);

  // Manual hatching of all figures of the view.
  await page.getByTestId('ribbon-tab-annotations').click();
  await page.getByTestId('tool-sectionHatch').click();
  await page.getByTestId('section-hatch-target').selectOption('view');
  await page.getByTestId('section-hatch-angle').fill('30');
  await page.mouse.click(...(await screenOf(page, [(b.minX + b.maxX) / 2, (b.minY + b.maxY) / 2]).then((p) => [p.x, p.y] as const)));
  await expect.poll(async () => (await sheet(page)).sectionHatches.length).toBe(1);
  await expectNoError(page);
  expect((await sheet(page)).sectionHatches[0]).toMatchObject({ view: 'V1', angle: 30, state: 'ok' });

  // The wall 8 mm thick as a half dimension (16) with the diameter sign.
  await page.getByTestId('ribbon-tab-dimensions').click();
  await page.getByTestId('tool-dimension').click();
  for (const x of [0, 8]) {
    const p = await verticalEdgeAt(page, 'V1', b.minX + k * x);
    await page.mouse.click(p.x, p.y);
  }
  await expect.poll(async () => (await sheet(page)).dimensions.length).toBe(1);
  await expectNoError(page);
  const id = (await sheet(page)).dimensions[0].id;
  await page.getByTestId(`dimension-half-${id}`).click();
  await expect.poll(async () => (await sheet(page)).dimensions[0].half ?? false).toBe(true);
  await page.getByTestId(`dimension-diameter-sign-${id}`).click();
  await expect.poll(async () => (await sheet(page)).dimensions[0].text).toBe('⌀16');
  await expectNoError(page);

  // Every step is one undo step.
  await page.getByTestId('tool-select').click();
  await page.locator('body').press('Control+z');
  await expect.poll(async () => (await sheet(page)).dimensions[0].text).toBe('16');
  await page.locator('body').press('Control+z');
  await expect.poll(async () => (await sheet(page)).dimensions[0].half ?? false).toBe(false);
  await page.locator('body').press('Control+z');
  await expect.poll(async () => (await sheet(page)).dimensions.length).toBe(0);
  await page.locator('body').press('Control+z');
  await expect.poll(async () => (await sheet(page)).sectionHatches.length).toBe(0);
  for (let i = 0; i < 4; ++i) await page.locator('body').press('Control+y');
  await expect.poll(async () => (await sheet(page)).dimensions[0]?.text).toBe('⌀16');
  expect((await sheet(page)).sectionHatches).toHaveLength(1);

  // The half section off takes its hatching along; one undo brings both back.
  await page.getByTestId('view-list').locator('li').nth(0).click();
  await page.getByTestId('view-half-section').click();
  await expect.poll(async () => (await sheet(page)).views[0].halfSection ?? null).toBeNull();
  await expectNoError(page);
  expect((await sheet(page)).sectionHatches).toHaveLength(0);
  await page.getByTestId('tool-select').click();
  await page.locator('body').press('Control+z');
  await expect.poll(async () => (await sheet(page)).sectionHatches.length).toBe(1);
  expect((await sheet(page)).views[0].halfSection).not.toBeNull();

  // Saved with the model and opened again.
  const [download] = await Promise.all([page.waitForEvent('download'), page.getByTestId('drawing-save').click()]);
  const saved = path.join(out, download.suggestedFilename());
  await download.saveAs(saved);
  // The drawing is changed (the half section off, the hatching goes), then the saved file is opened again.
  await page.getByTestId('view-list').locator('li').nth(0).click();
  await page.getByTestId('view-half-section').click();
  await expect.poll(async () => (await sheet(page)).sectionHatches.length).toBe(0);
  await page.getByTestId('open-drawing').setInputFiles(saved);
  await expect.poll(async () => (await sheet(page)).sectionHatches.length).toBe(1);
  await expectNoError(page);
  const again = await sheet(page);
  expect(again.dimensions[0]).toMatchObject({ text: '⌀16', half: true, prefix: '⌀' });
  expect(again.views[0].sectionAreaMm2!).toBeCloseTo(figure, 6);

  const [dxf] = await Promise.all([page.waitForEvent('download'), page.getByTestId('export-dxf').click()]);
  const dxfPath = path.join(out, 'sections_w24.dxf');
  await dxf.saveAs(dxfPath);
  expect(fs.readFileSync(dxfPath, 'utf8')).toMatch(/\\U\+230016|⌀16/);
});
