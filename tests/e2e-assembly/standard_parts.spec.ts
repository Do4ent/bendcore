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

test('a double-row spherical roller bearing of GOST 5721 is inserted and counted in the BOM', async ({ page }) => {
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('tab-standard').click();
  await page.getByTestId('standard-family').selectOption('spherical-roller');
  await page.getByTestId('standard-size').selectOption('3505');
  await expect(page.getByTestId('standard-description')).toContainText('ГОСТ 5721-75');
  await page.getByTestId('standard-insert').click();
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length).toBe(1);
  expect((await pageState(page)).error).toBeFalsy();
  await page.getByTestId('tab-bom').click();
  await expect(page.getByTestId('bom-table')).toContainText('Подшипник 3505 ГОСТ 5721-75');
});

test('the library is exported to a file, cleared and imported back; a table of sizes is applied', async ({ page }) => {
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('tab-standard').click();
  const fixtures = path.resolve(__dirname, '../assembly-fixtures');
  // A library file with a washer (variables D, d, s) and a table of three sizes.
  await page.getByTestId('library-import').setInputFiles(path.join(fixtures, 'library_washer.bclib.json'));
  await expect(page.getByTestId('library-import-report')).toContainText('Добавлено: 1');
  await expect(page.getByTestId('library-item')).toContainText('Шайба');
  await expect(page.getByTestId('library-size').locator('option')).toHaveCount(3);
  // The same file again: nothing changes, no conflict.
  await page.getByTestId('library-import').setInputFiles(path.join(fixtures, 'library_washer.bclib.json'));
  await expect(page.getByTestId('library-import-report')).toContainText('Добавлено: 0, заменено: 0, конфликтов имён: 0');
  await page.getByTestId('library-size').selectOption('Ш8');
  await page.getByTestId('library-insert').click();
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length).toBe(1);
  expect((await pageState(page)).error).toBeFalsy();
  // The library goes into the project set as a data file and the packaging takes it.
  await page.getByTestId('tab-project').click();
  await page.getByTestId('project-gather').click();
  await expect(page.locator('[data-testid="project-files"] tr[data-path="library.bclib.json"]')).toBeVisible();
  const [zip] = await Promise.all([page.waitForEvent('download'), page.getByTestId('project-pack').click()]);
  const archive = test.info().outputPath('project.zip');
  await zip.saveAs(archive);
  expect(fs.readFileSync(archive).includes(Buffer.from('library.bclib.json'))).toBe(true);
  // The packed project opens again without missing sources: the washer of size Ш8 is there.
  await page.getByTestId('assembly-new').click();
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length).toBe(0);
  await page.getByTestId('project-unpack-input').setInputFiles(archive);
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length).toBe(1);
  expect((await pageState(page)).error).toBeNull();
  await page.getByTestId('tab-standard').click();
  // Export, clear the storage, import the exported file: the same item.
  const [download] = await Promise.all([page.waitForEvent('download'), page.getByTestId('library-export').click()]);
  const exported = path.join(test.info().outputDir, 'library.bclib.json');
  await download.saveAs(exported);
  await page.evaluate(() => window.localStorage.removeItem('bendcore.userLibrary.v1'));
  await page.reload();
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('tab-standard').click();
  await expect(page.getByTestId('library-item')).toHaveCount(0);
  await page.getByTestId('library-import').setInputFiles(exported);
  await expect(page.getByTestId('library-import-report')).toContainText('Добавлено: 1');
  await expect(page.getByTestId('library-item')).toContainText('Шайба');
  await expect(page.getByTestId('library-size').locator('option')).toHaveCount(3);
  // A part without a table of sizes is refused with the reason, the rest of the file is imported.
  const bad = path.join(test.info().outputDir, 'bad.bclib.json');
  const washer = JSON.parse(fs.readFileSync(path.join(fixtures, 'library_washer.bclib.json'), 'utf8'));
  washer.items[0].table.rows[0].values.width = 3;
  fs.writeFileSync(bad, JSON.stringify(washer));
  await page.getByTestId('library-replace').check();
  await page.getByTestId('library-import').setInputFiles(bad);
  await expect(page.getByTestId('library-import-report')).toContainText('отклонено: 1');
  await expect(page.getByTestId('library-import-report')).toContainText('width');
});
