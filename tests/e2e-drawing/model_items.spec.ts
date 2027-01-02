// Drawing editor end to end: dimensions and parameters of the model on the drawing (W2-5, docs/ui/DRAWING_UI.md,
// "Элементы модели"; docs/drawing/ANNOTATIONS.md). The part is the bracket of tests/wasm/fixtures/bracket.part.json
// (A = 60, B = 50, T = 8, Wd = 30, r = 4, d = 8, hx = 40). The command "Размеры модели" lists the items of the model;
// "Поставить все" puts them on the view as dimensions that are Ok; a new value of the variable A typed in the panel
// changes the part and the dimension (one step of the history, Ctrl+Z restores both); automatic dimensioning puts
// the overall sizes; the completeness check names the operations without a dimension.
import { expect, test, Page } from '@playwright/test';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const bracket = path.join(root, 'tests/wasm/fixtures/bracket.part.json');

interface Dim {
  id: string;
  view: string;
  type: string;
  value?: number;
  state?: string;
  source?: { kind: string; nodeId: string; key: string };
}
interface EditorState {
  error: { code: string; message: string } | null;
  description: { sheets: { id: string; dimensions: Dim[] }[] } | null;
}

const state = (page: Page) =>
  page.evaluate(async () => {
    const w = window as unknown as { bendcoreDrawingEditor: EditorState; bendcoreDrawingEditorIdle: () => Promise<void> };
    await w.bendcoreDrawingEditorIdle();
    return w.bendcoreDrawingEditor;
  });

test('model items: list, place all, edit a variable, undo, automatic dimensions, completeness', async ({ page }) => {
  await page.goto('/');
  await expect(page.getByTestId('status')).toContainText('Откройте документ', { timeout: 120_000 });
  await page.getByTestId('open-model').setInputFiles(bracket);
  await expect(page.getByTestId('sheet-svg').locator('svg')).toHaveCount(1);
  await page.getByTestId('add-base').click();
  await expect(page.getByTestId('view-V1')).toHaveCount(1);

  await page.getByTestId('ribbon-tab-dimensions').click();
  await page.getByTestId('tool-modelItems').click();
  const panel = page.getByTestId('model-items-panel');
  await expect(panel).toBeVisible();
  await expect(panel.getByTestId('model-item-value-variable:A')).toHaveValue('60');
  await expect(panel.getByTestId('model-items-list')).toBeVisible();

  // Place everything that the view shows at the true size.
  await panel.getByTestId('model-items-view').selectOption('V1');
  await panel.getByTestId('model-items-place-all').click();
  let s = await state(page);
  expect(s.error).toBeNull();
  const dims = s.description!.sheets[0].dimensions;
  expect(dims.length).toBeGreaterThan(0);
  for (const d of dims) {
    expect(d.state).toBe('ok');
    expect(d.source).toBeTruthy();
  }
  const widthBefore = dims.map((d) => d.value!);
  expect(widthBefore.some((v) => Math.abs(Math.abs(v) - 60) < 1e-6)).toBe(true);

  // A new value of the variable A is typed and applied: the part, the view and the dimension follow.
  await panel.getByTestId('model-item-value-variable:A').fill('70');
  await panel.getByTestId('model-item-apply-variable:A').click();
  await expect.poll(async () => (await state(page)).description!.sheets[0].dimensions.some((d) => Math.abs(Math.abs(d.value!) - 70) < 1e-6)).toBe(true);
  s = await state(page);
  expect(s.error).toBeNull();

  // One undo step restores the part and the drawing together.
  await page.keyboard.press('Control+z');
  await expect.poll(async () => (await state(page)).description!.sheets[0].dimensions.some((d) => Math.abs(Math.abs(d.value!) - 70) < 1e-6)).toBe(false);
  s = await state(page);
  expect(s.description!.sheets[0].dimensions.map((d) => d.value!)).toEqual(widthBefore);

  // Automatic dimensioning: overall sizes of the view.
  await panel.getByTestId('auto-overall').check();
  await panel.getByTestId('auto-dimension').click();
  await expect.poll(async () => (await state(page)).description!.sheets[0].dimensions.length).toBeGreaterThanOrEqual(dims.length);

  // Completeness: the report is shown with what is not checked.
  await panel.getByTestId('completeness-check').click();
  await expect(panel.getByTestId('completeness-report')).toBeVisible();
  await expect(panel.getByTestId('completeness-not-checked')).toBeVisible();
});
