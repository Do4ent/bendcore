// Standard parts panel of the assembly page (docs/ui/ASSEMBLY_UI.md, «Стандартные изделия»):
// a needle bearing is inserted twice (one definition, two components), a retaining ring of
// DIN 471 once; the BOM shows the quantities.
import { expect, test } from '@playwright/test';
import type { Page } from '@playwright/test';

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
