// Free table of a sheet (W2-6, format v11) in the drawing editor end to end (docs/ui/DRAWING_UI.md, "Таблицы листа").
// A3 landscape with a front view of the bracket: a column of tables holds 142 mm (docs/drawing/SHEET_TABLES.md), rows of
// 7 mm under one header row. CSV of one header row and 40 data rows with transfer into columns: 19 rows in the first
// column, 18 in the second (its caption "Продолжение таблицы" takes one row), 3 in the third. The values read back from
// the saved file and reopened are those of the CSV; one Ctrl+Z takes the whole table away.
import { expect, test, Page } from '@playwright/test';
import fs from 'fs';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const bracket = path.join(root, 'tests/wasm/fixtures/bracket.part.json');

interface Chunk {
  sheet: string;
  column: number;
  firstRow: number;
  lastRow: number;
  box: [number, number, number, number];
}
interface FreeTable {
  id: string;
  cells: string[][];
  merges: { row: number; col: number; rows: number; cols: number }[];
  chunks: Chunk[];
}
interface EditorState {
  error: { code: string; message: string } | null;
  description: { sheets: { freeTables: FreeTable[] }[]; tableSheetsNeeded?: number } | null;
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
const tables = async (page: Page) => (await state(page)).description!.sheets[0].freeTables;

const csv = ['Поз.;Наименование', ...Array.from({ length: 40 }, (_, i) => `${i + 1};Винт М${i + 1}`)].join('\n');

test('free table: CSV in three columns, edit and merge, save and reopen, undo', async ({ page }) => {
  await page.goto('/');
  await expect(page.getByTestId('status')).toContainText('Откройте документ', { timeout: 120_000 });
  await page.getByTestId('open-model').setInputFiles(bracket);
  await expect(page.getByTestId('sheet-svg').locator('svg')).toHaveCount(1);
  await page.getByTestId('add-base').click();
  await expect(page.getByTestId('view-V1')).toHaveCount(1);

  await page.getByTestId('ribbon-tab-annotations').click();
  await page.getByTestId('tool-freeTable').click();
  await page.getByTestId('table-new-csv').fill(csv);
  await page.getByTestId('table-create').click();
  await expect(page.getByTestId('status')).toContainText('Таблица добавлена');
  await expectNoError(page);
  let list = await tables(page);
  expect(list).toHaveLength(1);
  expect(list[0].cells).toHaveLength(41);
  expect(list[0].cells[40]).toEqual(['40', 'Винт М40']);
  expect(list[0].chunks.map((c) => [c.column, c.lastRow - c.firstRow + 1])).toEqual([[0, 19], [1, 18], [2, 3]]);
  const id = list[0].id;
  await expect(page.getByTestId('sheet-svg').locator('svg')).toContainText('Винт М40');

  // One step of the history.
  await page.getByTestId('tool-select').click();
  await page.locator('body').press('Control+z');
  await expect(page.getByTestId('status')).toContainText('Отменено');
  expect(await tables(page)).toHaveLength(0);
  await page.locator('body').press('Control+y');
  await expect(page.getByTestId('status')).toContainText('Повторено');
  expect(await tables(page)).toHaveLength(1);

  // The panel: a cell, then two cells of one row merged.
  await page.getByTestId(`free-table-edit-${id}`).click();
  await page.getByTestId('free-table-cell-1-1').fill('Гайка М1');
  await page.getByTestId('free-table-cell-1-1').press('Enter');
  await expect(page.getByTestId('status')).toContainText('Таблица изменена');
  await expectNoError(page);
  expect((await tables(page))[0].cells[1]).toEqual(['1', 'Гайка М1']);
  await page.getByTestId('free-table-cell-2-0').click();
  await page.getByTestId('free-table-cell-2-1').click({ modifiers: ['Shift'] });
  await page.getByTestId('free-table-merge').click();
  await expectNoError(page);
  list = await tables(page);
  expect(list[0].merges).toEqual([{ row: 2, col: 0, rows: 1, cols: 2 }]);
  expect(list[0].cells[2][1]).toBe('');

  // Save and reopen: the same cells and parts.
  const saved = path.join(root, 'test-results/drawing', 'free_tables.bcdrw.json');
  const [download] = await Promise.all([page.waitForEvent('download'), page.getByTestId('drawing-save').click()]);
  await download.saveAs(saved);
  expect(fs.readFileSync(saved, 'utf8')).toContain('freeTables');
  await page.getByTestId(`free-table-${id}`).getByRole('button', { name: '×' }).click();
  await expectNoError(page);
  expect(await tables(page)).toHaveLength(0);
  await page.getByTestId('open-drawing').setInputFiles(saved);
  await expect.poll(async () => (await tables(page)).length).toBe(1);
  const again = (await tables(page))[0];
  expect(again.cells).toEqual(list[0].cells);
  expect(again.chunks).toEqual(list[0].chunks);
  await expectNoError(page);
});
