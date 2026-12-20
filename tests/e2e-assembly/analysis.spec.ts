// Analysis panels of the assembly page (docs/assembly/ANALYSIS.md, docs/ui/ASSEMBLY_UI.md): mass of
// the assembly with a purchased item, clearance with a threshold, hole coaxiality, undo/redo of the
// thresholds. Two copies of tests/assembly-fixtures/block.json (80 x 60 x 20 with a bore D20 and two
// holes D11, steel 7850) are inserted one beside the other (gap 20 mm along X).
import { expect, test } from '@playwright/test';
import type { Page } from '@playwright/test';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const fixture = path.join(root, 'tests/assembly-fixtures/block.json');
const { PI } = Math;
const blockVolume = 80 * 60 * 20 - PI * 100 * 20 - 2 * PI * 5.5 * 5.5 * 20;

async function pageState(page: Page) {
  return page.evaluate(async () => {
    await window.bendcoreAssembly!.idle();
    const s = window.bendcoreAssembly!.getState();
    return { status: s.status, error: s.error, state: s.state };
  });
}

async function twoBlocks(page: Page) {
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('insert-part-input').setInputFiles(fixture);
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length).toBe(1);
  await page.getByTestId('insert-part-input').setInputFiles(fixture);
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length).toBe(2);
  return (await pageState(page)).state!;
}

test('mass: V*rho of the two components, then a purchased item with the given mass', async ({ page }) => {
  const s = await twoBlocks(page);
  const defOf = async () => {
    const st = (await pageState(page)).state!;
    return st.definitions.find((d) => d.id === st.occurrences[0].definition)!.properties;
  };
  expect((await defOf()).density).toBeNull();
  await page.getByTestId('tab-mass').click();
  await expect(page.getByTestId('mass-panel')).toBeVisible();
  await expect(page.getByTestId('mass-incomplete')).toBeVisible();

  // Each insert makes its own definition. The density gives the mass (V * rho); the notice lists the
  // parts without one until both have it.
  for (const [k, occ] of s.occurrences.entries()) {
    await page.getByTestId('tab-properties').click();
    await page.getByTestId(`component-${occ.id}`).locator('.as-name').click();
    await expect(page.getByTestId('properties-panel')).toHaveAttribute('data-occurrence', String(occ.id));
    await page.getByTestId('prop-density').fill('7850');
    await page.getByTestId('prop-apply').click();
    await expect
      .poll(async () => {
        const st = (await pageState(page)).state!;
        return st.definitions.find((d) => d.id === occ.definition)!.properties.density;
      })
      .toBe(7850);
    await page.getByTestId('tab-mass').click();
    if (k === 0) await expect(page.getByTestId('mass-incomplete')).toBeVisible();
  }
  await expect(page.getByTestId('mass-incomplete')).toHaveCount(0);
  const nodes = page.getByTestId('mass-nodes').locator('tbody tr');
  await expect(nodes).toHaveCount(2);
  const m = blockVolume * 1e-9 * 7850;
  for (let i = 0; i < 2; ++i) {
    await expect.poll(async () => Number(await nodes.nth(i).getAttribute('data-mass')) / m).toBeCloseTo(1, 6);
  }

  // Purchased item: the given mass replaces density x volume (one undo step).
  await page.getByTestId(`component-${s.occurrences[0].id}`).locator('.as-name').click();
  await page.getByTestId('tab-properties').click();
  await page.getByTestId('prop-mass-override').fill('3.5');
  await page.getByTestId('prop-apply').click();
  await expect.poll(async () => (await defOf()).massOverride).toBe(3.5);
  await page.getByTestId('tab-mass').click();
  await expect.poll(async () => Number(await page.getByTestId('mass-node-0').getAttribute('data-mass'))).toBeCloseTo(3.5, 9);
  await page.getByTestId('undo').click();
  await expect.poll(async () => (await defOf()).massOverride).toBeNull();
  expect((await pageState(page)).error).toBeNull();
});

test('clearance: threshold from the panel, violation with the distance, undo and redo of the threshold', async ({ page }) => {
  await twoBlocks(page);
  await page.getByTestId('tab-clearance').click();
  await expect(page.getByTestId('clearance-panel')).toBeVisible();
  await page.getByTestId('clearance-check').click();
  await expect(page.getByTestId('clearance-summary')).toBeVisible();
  await expect(page.getByTestId('clearance-pair-0')).toHaveCount(0); // gap 20 mm > the default 1 mm

  await page.getByTestId('clearance-threshold').fill('25');
  await page.getByTestId('clearance-threshold').press('Enter');
  await expect.poll(async () => (await pageState(page)).state!.analysis.clearanceThreshold).toBe(25);
  await page.getByTestId('clearance-check').click();
  const pair = page.getByTestId('clearance-pair-0');
  await expect(pair).toBeVisible();
  expect(Math.abs(Number(await pair.getAttribute('data-distance')) - 20)).toBeLessThan(1e-6);

  await page.getByTestId('undo').click();
  await expect.poll(async () => (await pageState(page)).state!.analysis.clearanceThreshold).toBe(1);
  await page.getByTestId('redo').click();
  await expect.poll(async () => (await pageState(page)).state!.analysis.clearanceThreshold).toBe(25);
  expect((await pageState(page)).error).toBeNull();
});

test('coaxiality: panel tolerance is a document setting; holes 100 mm apart are not paired', async ({ page }) => {
  await twoBlocks(page);
  await page.getByTestId('tab-coaxiality').click();
  await expect(page.getByTestId('coaxiality-panel')).toBeVisible();
  await page.getByTestId('coaxiality-tolerance').fill('0.25');
  await page.getByTestId('coaxiality-tolerance').press('Enter');
  await expect.poll(async () => (await pageState(page)).state!.analysis.coaxialityTolerance).toBe(0.25);
  await page.getByTestId('coaxiality-check').click();
  await expect(page.getByTestId('coaxiality-summary')).toBeVisible();
  await expect(page.getByTestId('coaxiality-pair-0')).toHaveCount(0);
  await page.getByTestId('undo').click();
  await expect.poll(async () => (await pageState(page)).state!.analysis.coaxialityTolerance).toBe(0.1);
  expect((await pageState(page)).error).toBeNull();
});

test('interference options are part of the document settings', async ({ page }) => {
  await twoBlocks(page);
  await page.getByTestId('tab-interference').click();
  const filter = page.getByTestId('interference-fastener-filter');
  await expect(filter).toBeVisible();
  const before = (await pageState(page)).state!.analysis.fastenerFilter;
  await filter.click();
  await expect.poll(async () => (await pageState(page)).state!.analysis.fastenerFilter).toBe(!before);
  await page.getByTestId('undo').click();
  await expect.poll(async () => (await pageState(page)).state!.analysis.fastenerFilter).toBe(before);
});
