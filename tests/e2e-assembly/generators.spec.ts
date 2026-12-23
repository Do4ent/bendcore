// Engineering generators in the page (stage D2a; docs/assembly/GENERATORS.md). A spring is calculated, created as a
// subassembly and changed; a shaft is calculated with its report and exported. Independent references: the spring
// force F = G d^4 s / (8 D^3 n) and the deflection F a^2 b^2 / (3 E I L) of a shaft on two supports.
import { expect, test } from '@playwright/test';
import type { Page } from '@playwright/test';
import fs from 'fs';

async function pageState(page: Page) {
  return page.evaluate(async () => {
    await window.bendcoreAssembly!.idle();
    const s = window.bendcoreAssembly!.getState();
    return {
      status: s.status,
      error: s.error,
      occurrences: s.state?.occurrences ?? [],
      generators: s.state?.generators ?? [],
    };
  });
}

const rowValue = async (page: Page, key: string) => Number(await page.getByTestId(`generator-row-${key}`).locator('td').nth(1).textContent());

test('spring and shaft generators: report, parts, rebuild and export', async ({ page }) => {
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('tab-generators').click();
  await expect(page.getByTestId('generators-panel')).toBeVisible();

  await page.getByTestId('generator-kind').selectOption('spring');
  await page.getByTestId('generator-field-wire').fill('4');
  await page.getByTestId('generator-field-mean').fill('32');
  await page.getByTestId('generator-field-coils').fill('8');
  await page.getByTestId('generator-field-working').fill('30');
  await page.getByTestId('generator-create').click();
  await expect.poll(async () => (await pageState(page)).generators.length).toBe(1);
  let s = await pageState(page);
  expect(s.error).toBeNull();
  expect(s.occurrences).toHaveLength(1);
  expect(s.occurrences[0].children).toHaveLength(3);
  // The report prints six significant digits.
  expect(await rowValue(page, 'f2')).toBeCloseTo((78500 * 4 ** 4 * 30) / (8 * 32 ** 3 * 8), 1);

  await page.getByTestId('generator-record').selectOption(String(s.generators[0].id));
  await expect(page.getByTestId('generator-field-wire')).toHaveValue('4');
  await page.getByTestId('generator-field-working').fill('20');
  await page.getByTestId('generator-apply').click();
  await expect.poll(async () => JSON.parse((await pageState(page)).generators[0].params).working).toBe(20);
  s = await pageState(page);
  expect(s.error).toBeNull();
  await expect(page.getByTestId('generator-field-working')).toHaveValue('20');

  // A refusal of the calculation is shown and changes nothing.
  await page.getByTestId('generator-field-mean').fill('8');
  await page.getByTestId('generator-apply').click();
  await expect(page.getByTestId('generator-error')).toContainText('D/d');
  expect(JSON.parse((await pageState(page)).generators[0].params).mean).toBe(32);

  await page.getByTestId('generator-record').selectOption('');
  await page.getByTestId('generator-kind').selectOption('shaft');
  await page.getByTestId('generator-field-steps').fill('40x400');
  await page.getByTestId('generator-field-supports').fill('0;400');
  await page.getByTestId('generator-field-forces').fill('150,-5000,0');
  await page.getByTestId('generator-field-keyways').fill('');
  await page.getByTestId('generator-field-torque').fill('0');
  await page.getByTestId('generator-field-chamfer').fill('0');
  await page.getByTestId('generator-calculate').click();
  const I = (Math.PI * 40 ** 4) / 64;
  expect(await rowValue(page, 'deflectionForce1')).toBeCloseTo((5000 * 150 ** 2 * 250 ** 2) / (3 * 210000 * I * 400), 5);
  await expect(page.getByTestId('generator-report').locator('svg')).toHaveCount(5);
  await expect(page.getByTestId('generator-note-review').first()).toBeVisible();

  const download = page.waitForEvent('download');
  await page.getByTestId('generator-export-csv').click();
  const file = await (await download).path();
  expect(fs.readFileSync(file, 'utf8')).toContain('deflectionForce1');
});
