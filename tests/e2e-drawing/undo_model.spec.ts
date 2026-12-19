// Undo of the drawing covers the model parameters (docs/ui/DRAWING_UI.md, «Отмена и модель»):
// the bracket's length A = 60 is typed as 80, the drawing is updated; the front view is 80 wide.
// Undo shows the 60 wide drawing with the model still at 80 (stale), the next undo puts the
// parameter back to 60; redo goes forward again. The same after the drawing was saved with its
// undo history and opened again. Widths are compared with the typed values 60 and 80.
//
//   DRAWING_EDITOR_PORT=3262 npx playwright test -c web/drawing/playwright.config.ts tests/e2e-drawing/undo_model.spec.ts
import { expect, test } from '@playwright/test';
import type { Page } from '@playwright/test';
import fs from 'fs';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const bracket = path.join(root, 'tests/wasm/fixtures/bracket.part.json');
const out = path.join(root, 'test-results/drawing-undo-model');

interface EditorState {
  error: { code: string; message: string } | null;
  description: { sheets: { views: { id: string; bounds?: { minX: number; maxX: number; minY: number; maxY: number } }[] }[]; history: { undoDepth: number; redoDepth: number; undoLabel: string } } | null;
}
const state = (page: Page) =>
  page.evaluate(async () => {
    const w = window as unknown as { bendcoreDrawingEditor: EditorState; bendcoreDrawingEditorIdle: () => Promise<void> };
    await w.bendcoreDrawingEditorIdle();
    return w.bendcoreDrawingEditor;
  });
/**
 * Width of the front view in model mm: the view is A wide and B = 50 high (the bracket), and the
 * sheet scale may change with the size, so the width is taken as its ratio to the height times B.
 */
const frontWidth = async (page: Page) => {
  const b = (await state(page)).description!.sheets[0].views[0].bounds!;
  return ((b.maxX - b.minX) / (b.maxY - b.minY)) * 50;
};

async function expectState(page: Page, width: number, variable: number, stale: boolean) {
  // The front view is A wide in the model.
  await expect.poll(() => frontWidth(page)).toBeCloseTo(width, 6);
  await expect(page.getByTestId('variable-A')).toHaveValue(String(variable));
  await expect(page.getByTestId('model-state')).toHaveText(stale ? /Модель изменилась/ : 'Чертёж соответствует модели');
}

test('undo and redo go through the parameter change and the update by the model', async ({ page }, testInfo) => {
  fs.mkdirSync(out, { recursive: true });
  await page.goto('/');
  await expect(page.getByTestId('status')).toContainText('Откройте документ', { timeout: 120_000 });
  await page.getByTestId('open-model').setInputFiles(bracket);
  await page.getByTestId('add-base').click();
  await expect.poll(async () => (await state(page)).description?.sheets[0].views.length).toBe(1);
  await expectState(page, 60, 60, false);

  await page.getByTestId('variable-A').fill('80');
  await page.getByTestId('variable-A').press('Enter');
  await expectState(page, 60, 80, true);
  await page.getByTestId('update-from-model').click();
  await expectState(page, 80, 80, false);
  expect((await state(page)).description!.history.undoLabel).toBe('updateFromModel');

  await page.getByTestId('drawing-undo').click();
  await expectState(page, 60, 80, true);
  await page.getByTestId('drawing-undo').click();
  await expectState(page, 60, 60, false);
  await page.getByTestId('drawing-redo').click();
  await expectState(page, 60, 80, true);
  await page.getByTestId('drawing-redo').click();
  await expectState(page, 80, 80, false);

  // Saved with the history and opened again: the same steps are available.
  const [download] = await Promise.all([page.waitForEvent('download'), page.getByTestId('drawing-save').click()]);
  const file = path.join(out, testInfo.title.replace(/\W+/g, '_') + '.bcdrw.json');
  await download.saveAs(file);
  await page.reload();
  await expect(page.getByTestId('status')).toContainText('Откройте документ', { timeout: 120_000 });
  await page.getByTestId('open-drawing').setInputFiles(file);
  await expectState(page, 80, 80, false);
  await page.getByTestId('drawing-undo').click();
  await expectState(page, 60, 80, true);
  await page.getByTestId('drawing-undo').click();
  await expectState(page, 60, 60, false);
  expect((await state(page)).error).toBeNull();
});
