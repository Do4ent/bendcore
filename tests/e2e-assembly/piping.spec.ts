// Pipelines in the page (stage E1; docs/assembly/PIPING.md): a welded route by points and a bent tube with its LRA
// table. Independent references: axis length = straights + R alpha (elbow of GOST 17375 for 57 mm: R = 75), LRA
// straights of a route with two right bends of radius 150.
import { expect, test } from '@playwright/test';
import type { Page } from '@playwright/test';
import fs from 'fs';

async function pageState(page: Page) {
  return page.evaluate(async () => {
    await window.bendcoreAssembly!.idle();
    const s = window.bendcoreAssembly!.getState();
    return { status: s.status, error: s.error, occurrences: s.state?.occurrences ?? [], routes: s.state?.pipeRoutes ?? [] };
  });
}

test('pipelines: welded route, bent tube, LRA table and export', async ({ page }) => {
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('tab-routing').click();
  await expect(page.getByTestId('routing-panel')).toBeVisible();
  await expect(page.getByTestId('routing-size').locator('option')).not.toHaveCount(0);

  await page.getByTestId('routing-points').fill('0 0 0\n1000 0 0\n1000 500 0\n1000 500 800');
  await page.getByTestId('routing-create').click();
  await expect.poll(async () => (await pageState(page)).routes.length).toBe(1);
  let s = await pageState(page);
  expect(s.error).toBeNull();
  expect(s.occurrences).toHaveLength(1);
  expect(s.occurrences[0].children).toHaveLength(5);

  await page.getByTestId('routing-record').selectOption(String(s.routes[0].id));
  const axis = 925 + 350 + 725 + 75 * Math.PI;
  await expect(page.getByTestId('routing-totals')).toContainText(axis.toFixed(1));
  await expect(page.getByTestId('routing-spec')).toContainText('ГОСТ 17375-2001');

  await page.getByTestId('routing-mode').selectOption('bent');
  await page.getByTestId('routing-bendRadius').fill('150');
  await page.getByTestId('routing-apply').click();
  await expect.poll(async () => JSON.parse((await pageState(page)).routes[0].params).mode).toBe('bent');
  s = await pageState(page);
  expect(s.error).toBeNull();
  const rows = page.getByTestId('routing-lra').locator('tbody tr');
  await expect(rows).toHaveCount(3);
  await expect(rows.nth(0).locator('td').nth(1)).toHaveText('850.0');
  await expect(rows.nth(1).locator('td').nth(1)).toHaveText('200.0');
  await expect(rows.nth(2).locator('td').nth(1)).toHaveText('650.0');
  await expect(page.getByTestId('routing-totals')).toContainText((1700 + 150 * Math.PI).toFixed(1));

  const download = page.waitForEvent('download');
  await page.getByTestId('routing-export-lra').click();
  const file = await (await download).path();
  expect(fs.readFileSync(file, 'utf8')).toContain('850');

  // A refusal is shown by the page and changes nothing.
  await page.getByTestId('routing-bendRadius').fill('600');
  await page.getByTestId('routing-apply').click();
  await expect.poll(async () => (await pageState(page)).error?.message ?? '').toContain('does not fit');
  expect(JSON.parse((await pageState(page)).routes[0].params).bendRadius).toBe(150);
});

test('pipelines: turn over 90 degrees, set-on branch, supports and slope', async ({ page }) => {
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('tab-routing').click();
  await expect(page.getByTestId('routing-size').locator('option')).not.toHaveCount(0);

  await page.getByTestId('routing-points').fill('0 0 0\n2000 0 0\n1576 424 0');
  await page.getByTestId('routing-branches').fill('1 800 0,5 0 0,866025403784 500 38x2');
  await page.getByTestId('routing-supportSpacing').fill('1000');
  await page.getByTestId('routing-create').click();
  await expect.poll(async () => (await pageState(page)).routes.length).toBe(1);
  let s = await pageState(page);
  expect(s.error).toBeNull();
  await page.getByTestId('routing-record').selectOption(String(s.routes[0].id));
  const spec = page.getByTestId('routing-spec');
  await expect(spec).toContainText('Отвод 90°');
  await expect(spec).toContainText('Врезка 38×2 в 57×3,5 под 60°');
  await expect(spec).toContainText('Опора трубы 57');
  await expect(page.getByTestId('routing-supportSpacing')).toHaveValue('1000');

  await page.getByTestId('routing-slope').fill('10');
  await page.getByTestId('routing-apply').click();
  await expect.poll(async () => JSON.parse((await pageState(page)).routes[0].params).slope).toBe(10);
  s = await pageState(page);
  expect(s.error).toBeNull();
});
