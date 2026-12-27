// Manual centre lines and area hatching (format v7) in the drawing editor end to end (docs/ui/DRAWING_UI.md,
// "Осевые линии и штриховка области"). Bracket (tests/wasm/fixtures/bracket.part.json: base 60 x 8, width 30,
// hole d = 8 at x = hx = 40), top view V2:
//  - «Скрыть осевую» takes the automatic mark of the hole away, «Вернуть осевые вида» brings it back;
//  - «Центровая метка» on the hole circle makes an item (following hx and the dragging of free axes are checked in
//    tests/wasm/drawing_centers.test.mjs and the native tests);
//  - «Штриховка области» by a click in the base: the area is 52 * 30 - pi * 4^2 within (4 pi / 3) r s = 0.168 mm2;
//    both items are removed from the sheet panel.
import { expect, test, Page } from '@playwright/test';
import fs from 'fs';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const bracket = path.join(root, 'tests/wasm/fixtures/bracket.part.json');
const out = path.join(root, 'test-results/drawing');
const AREA = 52 * 30 - Math.PI * 16;
const AREA_BOUND = ((4 * Math.PI) / 3) * 4 * 0.01;

interface EditorState {
  error: { code: string; message: string } | null;
  description: {
    sheets: {
      views: { id: string; centerSuppressed?: number }[];
      centerItems: { id: string; kind: string; state: string | null; points?: number[][] }[];
      areaHatches: { id: string; state: string | null; area?: number; usedSpacing?: number }[];
    }[];
  } | null;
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

/** Screen centre and radius (px) of the visible hole circle of the view. */
async function hole(page: Page, view: string) {
  const c = await page.locator(`[data-view="${view}"][data-kind="circle"][data-visible="1"]`).first().evaluate((el) => {
    const r = (el as unknown as SVGPathElement).getBoundingClientRect();
    return { x: r.x + r.width / 2, y: r.y + r.height / 2, r: r.width / 2 };
  });
  return c;
}

test('manual centre lines and area hatching: hide and restore, mark, hatching by a seed, removal', async ({ page }) => {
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

  // Hide the automatic mark of the hole, then bring it back.
  let h = await hole(page, 'V2');
  await page.getByTestId('tool-centerHide').click();
  await page.mouse.click(h.x, h.y);
  await expect(page.getByTestId('status')).toContainText('Автоматическая осевая скрыта');
  await expectNoError(page);
  expect((await sheet(page)).views.find((v) => v.id === 'V2')!.centerSuppressed).toBe(1);
  await page.getByTestId('center-restore').click();
  await expect(page.getByTestId('status')).toContainText('Осевые линии вида возвращены');
  expect((await sheet(page)).views.find((v) => v.id === 'V2')!.centerSuppressed ?? 0).toBe(0);

  // Mark on the hole circle: an item, not dangling; hx 40 -> 30 keeps it.
  await page.getByTestId('tool-centerMark').click();
  h = await hole(page, 'V2');
  await page.mouse.click(h.x + h.r, h.y);
  await expect(page.getByTestId('status')).toContainText('Центровая метка добавлена');
  await expectNoError(page);
  let s = await sheet(page);
  expect(s.centerItems).toHaveLength(1);
  expect(s.centerItems[0]).toMatchObject({ kind: 'mark', state: 'ok' });
  await expect(page.getByTestId(`center-item-${s.centerItems[0].id}`)).toHaveAttribute('data-state', 'ok');

  // Hatching of the base by a click 10 mm left and 10 mm above the hole centre (model (30, 10)).
  await page.getByTestId('tool-areaHatch').click();
  const k = h.r / 4; // px per model mm: the hole radius is 4
  await page.mouse.click(h.x - 10 * k, h.y - 10 * k);
  await expect(page.getByTestId('status')).toContainText('Область заштрихована');
  await expectNoError(page);
  s = await sheet(page);
  expect(s.areaHatches).toHaveLength(1);
  expect(s.areaHatches[0].state).toBe('ok');
  expect(Math.abs(s.areaHatches[0].area! - AREA)).toBeLessThanOrEqual(AREA_BOUND + 1e-6);
  expect(s.areaHatches[0].usedSpacing!).toBeGreaterThanOrEqual(1);
  expect(s.areaHatches[0].usedSpacing!).toBeLessThanOrEqual(10);
  await expect(page.getByTestId(`area-hatch-${s.areaHatches[0].id}`)).toHaveAttribute('data-state', 'ok');
  await page.screenshot({ path: path.join(out, 'centers_hatch.png') });

  // Remove both items from the sheet panel.
  await page.getByTestId(`area-hatch-${s.areaHatches[0].id}`).getByRole('button').click();
  await page.getByTestId(`center-item-${s.centerItems[0].id}`).getByRole('button').click();
  await expect.poll(async () => (await sheet(page)).areaHatches.length + (await sheet(page)).centerItems.length).toBe(0);
  await expectNoError(page);
});
