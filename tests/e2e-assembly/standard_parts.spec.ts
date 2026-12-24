// Standard parts panel of the assembly page (docs/ui/ASSEMBLY_UI.md, «Стандартные изделия»):
// a needle bearing is inserted twice (one definition, two components), a retaining ring of
// DIN 471 once; the BOM shows the quantities.
import { expect, test } from '@playwright/test';
import type { Page } from '@playwright/test';
import fs from 'fs';
import path from 'path';

async function pageState(page: Page) {
  return page.evaluate(async () => {
    await window.bendcoreAssembly!.idle();
    const s = window.bendcoreAssembly!.getState();
    return { status: s.status, error: s.error, state: s.state };
  });
}

test('standard parts are inserted from the library panel and counted in the BOM', async ({ page }) => {
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('tab-standard').click();
  await expect(page.getByTestId('standard-panel')).toBeVisible();
  await page.getByTestId('standard-family').selectOption('needle');
  await page.getByTestId('standard-size').selectOption('NA4905');
  await expect(page.getByTestId('standard-description')).toContainText('NA4905');
  await page.getByTestId('standard-insert').click();
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length).toBe(1);
  await page.getByTestId('standard-insert').click();
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length).toBe(2);
  await page.getByTestId('standard-family').selectOption('circlip-shaft-din');
  await page.getByTestId('standard-size').selectOption('20');
  await expect(page.getByTestId('standard-description')).toContainText('DIN 471');
  await page.getByTestId('standard-insert').click();
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length).toBe(3);
  const s = await pageState(page);
  expect(s.error).toBeFalsy();
  expect(s.state!.definitions.filter((d) => d.kind === 'part')).toHaveLength(2);
  await page.getByTestId('tab-bom').click();
  await expect(page.getByTestId('bom-table')).toContainText('Подшипник NA4905 ISO 1206');
});

test('a rivet of a chosen length, a spring and a library part with a chosen size', async ({ page }) => {
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('tab-standard').click();
  await page.getByTestId('standard-family').selectOption('rivet-round');
  await page.getByTestId('standard-size').selectOption('5');
  await page.getByTestId('standard-length').selectOption('16');
  await expect(page.getByTestId('standard-description')).toContainText('5×16 ГОСТ 10299-80');
  await page.getByTestId('standard-insert').click();
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length).toBe(1);
  await page.getByTestId('standard-family').selectOption('spring-compression');
  await page.getByTestId('standard-size').selectOption('2x20x6');
  await expect(page.getByTestId('standard-description')).toContainText('Пружина сжатия');
  await page.getByTestId('standard-insert').click();
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length).toBe(2);

  const fixtures = path.resolve(__dirname, '../assembly-fixtures');
  await page.getByTestId('library-file').setInputFiles(path.join(fixtures, 'configured_block.json'));
  await expect(page.getByTestId('library-error')).toContainText('ссылка сопряжения');
  await page.getByTestId('library-file').setInputFiles(path.join(fixtures, 'library_block.json'));
  await expect(page.getByTestId('library-item')).toContainText('Брусок');
  await page.getByTestId('library-size').selectOption('-01');
  await page.getByTestId('library-insert').click();
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length).toBe(3);
  expect((await pageState(page)).error).toBeFalsy();
  await page.getByTestId('tab-bom').click();
  await expect(page.getByTestId('bom-table')).toContainText('РЦ.080.00.010-01');

  // The library stays in the browser after a reload of the page.
  await page.reload();
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('tab-standard').click();
  await expect(page.getByTestId('library-item')).toContainText('Брусок');
});

test('a table of one’s own is checked and loaded, and the inserted part is updated', async ({ page }) => {
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('tab-standard').click();
  await page.getByTestId('standard-family').selectOption('o-ring');
  await page.getByTestId('standard-size').selectOption('10x1.8');
  await expect(page.getByTestId('standard-status')).toContainText('не сверена');
  await page.getByTestId('standard-insert').click();
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length).toBe(1);
  await expect(page.getByTestId('standard-update')).toBeDisabled();

  const table = JSON.parse(fs.readFileSync(path.resolve(__dirname, '../../data/standards/o-ring.json'), 'utf8'));
  table.rows = table.rows.slice(0, 1);
  const upload = (d2: number) => {
    table.rows[0].values.d2 = d2;
    return page
      .getByTestId('standard-table-file')
      .setInputFiles({ name: 'o-ring.json', mimeType: 'application/json', buffer: Buffer.from(JSON.stringify(table)) });
  };
  await upload(-1);
  await expect(page.getByTestId('standard-table-report')).toContainText('не загружена');
  await upload(2);
  await expect(page.getByTestId('standard-table-report')).toContainText('заменено строк 1');
  await expect(page.getByTestId('standard-status')).toContainText('таблица пользователя');
  await expect(page.getByTestId('standard-update')).toBeEnabled();
  await page.getByTestId('standard-update').click();
  await expect(page.getByTestId('standard-update')).toBeDisabled();
  expect((await pageState(page)).error).toBeFalsy();
});
