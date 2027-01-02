// Harnesses in the page (stage E2; docs/assembly/HARNESS.md): connectors, a routed bundle, the connection table and the
// flat development. Independent references: wire length = straights + R alpha, diameter k d sqrt(3).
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
      connectors: s.state?.connectors ?? [],
      harnesses: s.state?.harnesses ?? [],
    };
  });
}

test('harnesses: connectors, route, connection table, flat development and export', async ({ page }) => {
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('tab-harness').click();
  await expect(page.getByTestId('harness-panel')).toBeVisible();
  await expect(page.getByTestId('harness-type').locator('option')).not.toHaveCount(0);

  await page.getByTestId('harness-insert').click();
  await expect.poll(async () => (await pageState(page)).connectors.length).toBe(1);
  await page.getByTestId('harness-position').fill('500 300 0');
  await page.getByTestId('harness-direction').fill('0 -1 0');
  await page.getByTestId('harness-insert').click();
  await expect.poll(async () => (await pageState(page)).connectors.length).toBe(2);
  await expect(page.getByTestId('harness-connectors')).toContainText('X2');

  await page.getByTestId('harness-wires').fill('1 1 red X1:1 X2:1\n2 1 black X1:2 X2:2\n3 1 blue X1:3 X2:3');
  await page.getByTestId('harness-branches').fill('X1 X2 500 0 0');
  await page.getByTestId('harness-bendRadius').fill('50');
  await page.getByTestId('harness-create').click();
  await expect.poll(async () => (await pageState(page)).harnesses.length).toBe(1);
  let s = await pageState(page);
  expect(s.error).toBeNull();
  expect(s.occurrences).toHaveLength(3);

  await page.getByTestId('harness-record').selectOption(String(s.harnesses[0].id));
  const length = 450 + 25 * Math.PI + 250;
  await expect(page.getByTestId('harness-table').locator('tbody tr')).toHaveCount(3);
  await expect(page.getByTestId('harness-table')).toContainText(length.toFixed(1));
  await expect(page.getByTestId('harness-branch-table')).toContainText((1.2 * 2.7 * Math.sqrt(3)).toFixed(1));
  await expect(page.getByTestId('harness-notes').locator('li')).toHaveCount(0);
  await expect
    .poll(() => page.getByTestId('harness-flat').evaluate((img: HTMLImageElement) => img.naturalWidth))
    .toBeGreaterThan(0);

  const download = page.waitForEvent('download');
  await page.getByTestId('harness-export-csv').click();
  expect(fs.readFileSync(await (await download).path(), 'utf8')).toContain('X1:3;X2:3');

  // A radius below the minimum is reported.
  await page.getByTestId('harness-bendRadius').fill('5');
  await page.getByTestId('harness-apply').click();
  await expect(page.getByTestId('harness-notes').locator('li')).toHaveCount(1);

  // A refusal is shown by the page and changes nothing.
  await page.getByTestId('harness-wires').fill('1 1 red X1:9 X2:1');
  await page.getByTestId('harness-apply').click();
  await expect.poll(async () => (await pageState(page)).error?.message ?? '').toContain('X1');
  expect(JSON.parse((await pageState(page)).harnesses[0].params).wires).toHaveLength(3);
});
