// Flat pattern, bend table and hole table in the drawing editor (docs/drawing/SHEET_METAL_VIEWS.md):
//  - sheet metal channel (tests/wasm/fixtures/sheet_channel.part.json: 40 x 60 x 40, depth 30,
//    variables s = 2, R = 3, K = 0.44): the ribbon command "Развёртка" makes the view, "Таблица
//    гибов" the table (two rows, 90 degrees, R 3, K 0,44, allowance 6,09); the flat length follows
//    the formula; the variables are changed in the model and the table follows; rotation and flip
//    in the panel;
//  - plate with holes (tests/wasm/fixtures/hole_plate.part.json): "Таблица отверстий" on the
//    selected view gives the rows A1, B1, B2, C1 with the coordinates of the construction; the
//    marking is switched to by-type, the first counterbore is moved by the variable hx.
import { expect, test, Page } from '@playwright/test';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const channel = path.join(root, 'tests/wasm/fixtures/sheet_channel.part.json');
const plate = path.join(root, 'tests/wasm/fixtures/hole_plate.part.json');

type Bounds = { minX: number; minY: number; maxX: number; maxY: number };
interface EditorState {
  error: { code: string; message: string } | null;
  description: {
    sheets: {
      views: { id: string; kind: string; bounds?: Bounds; computedScale?: { ratio: [number, number] }; flatRotation?: number; flatFlip?: boolean }[];
      bendTable: { state: string | null; table?: { header: string[]; rows: string[][] } } | null;
      holeTables: { id: string; state: string | null; count?: number; marking: string; marks: boolean; table?: { rows: string[][] } }[];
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

const baFormula = (R: number, K: number, s: number) => (Math.PI * (R + K * s) * 90) / 180;
const fmt = (x: number) => x.toFixed(2).replace('.', ',');

async function open(page: Page, file: string) {
  await page.goto('/');
  await expect(page.getByTestId('status')).toContainText('Откройте документ', { timeout: 120_000 });
  await page.getByTestId('open-model').setInputFiles(file);
  await expect(page.getByTestId('sheet-svg').locator('svg')).toHaveCount(1);
}

test('flat pattern with the bend table follows the model variables', async ({ page }) => {
  await open(page, channel);
  await page.getByTestId('add-flat').click();
  await expect(page.getByTestId('view-list').locator('li')).toHaveCount(1);
  await expectNoError(page);
  await page.getByTestId('add-bend-table').click();
  await expect(page.getByTestId('bend-table')).toHaveAttribute('data-rows', '2');
  await expectNoError(page);

  let s = await state(page);
  let table = s.description!.sheets[0].bendTable!;
  expect(table.state).toBe('ok');
  expect(table.table!.header.slice(0, 3)).toEqual(['№', 'Направление', 'Угол']);
  expect(table.table!.rows[0][2]).toBe('90°');
  expect(table.table!.rows[0][3]).toBe('3');
  expect(table.table!.rows[0][5]).toBe('0,44');
  expect(table.table!.rows[0][6]).toBe(fmt(baFormula(3, 0.44, 2)));
  // Flat length from the view bounds: L = 2 (40 - (R + s)) + (60 - 2 (R + s)) + 2 BA.
  const flatLength = (sv: number, R: number, K: number) => 2 * (40 - (R + sv)) + (60 - 2 * (R + sv)) + 2 * baFormula(R, K, sv);
  const lengthOf = (st: EditorState) => {
    const v = st.description!.sheets[0].views[0];
    const b = v.bounds!;
    const k = v.computedScale!.ratio[0] / v.computedScale!.ratio[1];
    return Math.max(b.maxX - b.minX, b.maxY - b.minY) / k;
  };
  expect(lengthOf(s)).toBeCloseTo(flatLength(2, 3, 0.44), 4);
  await expect(page.getByTestId('sheet-svg').locator('text', { hasText: 'Развёртка' })).not.toHaveCount(0);

  // Orientation from the panel.
  await page.getByTestId('view-list').locator('li').first().click();
  await page.getByTestId('flat-rotation').selectOption('90');
  await expect(page.getByTestId('status')).toContainText('Развёртка изменена');
  await page.getByTestId('flat-flip').click();
  await expect.poll(async () => (await state(page)).description!.sheets[0].views[0].flatFlip).toBe(true);
  await expectNoError(page);
  s = await state(page);
  expect(s.description!.sheets[0].views[0].flatRotation).toBe(90);
  expect(lengthOf(s)).toBeCloseTo(flatLength(2, 3, 0.44), 4);
  // The bend table follows the direction swap of the flip.
  const dirs = (await state(page)).description!.sheets[0].bendTable!.table!.rows.map((r) => r[1]);
  expect(dirs).toEqual(['Вверх', 'Вверх']);
});

test('hole table of the selected view: coordinates, marking, associativity', async ({ page }) => {
  await open(page, plate);
  await page.getByTestId('add-base').click();
  await expect(page.getByTestId('view-V1')).toHaveCount(1);
  // Top view of the plate: the base view is the front; the holes are seen from above.
  await page.getByTestId('add-top').click();
  await expect(page.getByTestId('view-list').locator('li')).toHaveCount(2);
  await page.getByTestId('view-list').locator('li').nth(1).click();
  await page.getByTestId('add-hole-table').click();
  await expect(page.getByTestId('hole-table-HT1')).toHaveAttribute('data-count', '4');
  await expectNoError(page);

  let s = await state(page);
  let t = s.description!.sheets[0].holeTables[0];
  expect(t.state).toBe('ok');
  const row = (mark: string) => t.table!.rows.find((r) => r[0] === mark)!;
  expect(row('A1').slice(1, 3)).toEqual(['10', '40']);
  expect(row('B1').slice(1, 3)).toEqual(['15', '15']);
  expect(row('B2').slice(1, 3)).toEqual(['45', '15']);
  expect(row('C1').slice(1, 3)).toEqual(['30', '35']);
  expect(row('C1')[3]).toContain('M10×1,25');
  await expect(page.getByTestId('sheet-svg').locator('text', { hasText: 'Таблица отверстий' }).first()).toBeAttached();

  await page.getByTestId('hole-marking-HT1').selectOption('byType');
  await expect(page.getByTestId('status')).toContainText('Таблица отверстий изменена');
  await expect.poll(async () => (await state(page)).description!.sheets[0].holeTables[0].marking).toBe('byType');
  s = await state(page);
  t = s.description!.sheets[0].holeTables[0];
  expect(t.table!.rows).toHaveLength(3);
  await page.getByTestId('hole-marking-HT1').selectOption('perHole');
  await expectNoError(page);
  // The "associativity" through the file is covered by tests/wasm/drawing_sheet_metal.test.mjs
  // (variable hx moves the counterbore); here the marks switch off in the panel.
  await page.getByTestId('hole-marks-HT1').click();
  await expect.poll(async () => (await state(page)).description!.sheets[0].holeTables[0].marks).toBe(false);
  await expectNoError(page);
});

test('thread dimension by leader', async ({ page }) => {
  await open(page, path.join(root, 'tests/wasm/fixtures/threaded_block.part.json'));
  await page.getByTestId('add-base').click();
  await expect(page.getByTestId('view-V1')).toHaveCount(1);
  const s = await state(page);
  const b = s.description!.sheets[0].views[0].bounds!;
  const k = (b.maxX - b.minX) / 60;
  await page.getByTestId('tool-thread').click();
  await page.getByTestId('thread-leader').check();
  const sheet = page.getByTestId('sheet');
  const box = (await sheet.boundingBox())!;
  const zoom = Number(await sheet.getAttribute('data-zoom'));
  const H = box.height / zoom;
  const at = [b.minX + k * 25, b.minY + k * 15];
  await page.mouse.click(box.x + zoom * at[0], box.y + zoom * (H - at[1]));
  await expect(page.getByTestId('status')).toContainText('Размер резьбы добавлен');
  await expectNoError(page);
  await expect(page.getByTestId('thread-TH1')).toHaveAttribute('data-text', 'M10×1,25LH-6H');
});
