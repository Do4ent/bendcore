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

// Toothed gear pairs (stage D2b). References: d = m z, aw = m (z1 + z2) / 2, aw = 0.5 m (q + z2).
test('gear pair and worm generators: report and subassembly with a gear mate', async ({ page }) => {
  // Gear models take minutes in single-threaded WebAssembly on a loaded machine (docs/assembly/GENERATORS.md).
  test.setTimeout(900_000);
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('tab-generators').click();

  await page.getByTestId('generator-kind').selectOption('spurGear');
  await page.getByTestId('generator-field-module').fill('2');
  await page.getByTestId('generator-field-z1').fill('20');
  await page.getByTestId('generator-field-z2').fill('40');
  await page.getByTestId('generator-field-bore1').fill('12');
  await page.getByTestId('generator-field-bore2').fill('20');
  await page.getByTestId('generator-create').click();
  await expect.poll(async () => (await pageState(page)).generators.length, { timeout: 300_000 }).toBe(1);
  let s = await pageState(page);
  expect(s.error).toBeNull();
  expect(s.occurrences[0].children).toHaveLength(4);
  expect(await rowValue(page, 'd1')).toBeCloseTo(40, 3);
  expect(await rowValue(page, 'aw')).toBeCloseTo(60, 3);
  await expect(page.getByTestId('generator-note-review').first()).toBeVisible();

  await page.getByTestId('generator-record').selectOption('');
  await page.getByTestId('generator-kind').selectOption('wormGear');
  await page.getByTestId('generator-field-z1').selectOption('2');
  await page.getByTestId('generator-create').click();
  // toPass retries when the page is still busy after the 120 s of idle().
  await expect(async () => expect((await pageState(page)).generators).toHaveLength(2)).toPass({ timeout: 600_000 });
  s = await pageState(page);
  expect(s.error).toBeNull();
  expect(await rowValue(page, 'aw')).toBeCloseTo(0.5 * 4 * (10 + 30), 3);
});

// Bevel pair with the shaft angle and a tangential tooth (stage F6b); the report only (the model takes minutes in WebAssembly).
// References: tan(delta1) = sin(sigma) / (u + cos(sigma)); at sigma = 60 and z1 = z2 both cones are 30 degrees and Re = m z1;
// the tangent circle of the tooth line has the radius Rm sin(beta_m), Rm = Re - b / 2.
test('bevel generator: shaft angle and spiral angle in the calculation', async ({ page }) => {
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('tab-generators').click();
  await page.getByTestId('generator-kind').selectOption('bevelGear');
  await page.getByTestId('generator-field-module').fill('4');
  await page.getByTestId('generator-field-z1').fill('18');
  await page.getByTestId('generator-field-z2').fill('18');
  await page.getByTestId('generator-field-shaftAngle').fill('60');
  await page.getByTestId('generator-field-helix').fill('30');
  await page.getByTestId('generator-calculate').click();
  expect(await rowValue(page, 'delta1')).toBeCloseTo(30, 3);
  expect(await rowValue(page, 'delta2')).toBeCloseTo(30, 3);
  expect(await rowValue(page, 're')).toBeCloseTo(72, 3);
  expect(await rowValue(page, 'rho')).toBeCloseTo((72 - 12) * Math.sin(Math.PI / 6), 3);
});
