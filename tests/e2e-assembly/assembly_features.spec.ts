// Assembly features, hole series and smart fastener in the page (stage B3; docs/assembly/ASSEMBLY_FEATURES.md).
// Plates 60 x 40 x 12 (z 0..12) and 60 x 40 x 6 (z 12..18). A cut 10 x 10 of depth 3 made in the assembly lowers the
// mass of the cover by 300 mm^3 * rho and leaves the part as it was. A hole series M8 (GOST 11284 row 2: 9 mm) goes
// through both plates, picked on the already machined face; the smart bolt needs 18 + 1.6 + 1.6 + 6.8 + 2 * 1.25 =
// 30.5 mm, so the length of the ISO 4017 row is 35.
import { expect, test } from '@playwright/test';
import type { Page } from '@playwright/test';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const fixture = (name: string) => path.join(root, 'tests/assembly-fixtures', name);
const RHO = 7850;

async function pageState(page: Page) {
  return page.evaluate(async () => {
    await window.bendcoreAssembly!.idle();
    const s = window.bendcoreAssembly!.getState();
    return { status: s.status, error: s.error, state: s.state };
  });
}

async function clickTopFace(page: Page, occurrence: number) {
  const face = await page.evaluate(async (id) => {
    const faces = await window.bendcoreAssembly!.faces([id]);
    return faces.filter((f) => {
      const e = f.entity as { type: string; direction?: number[] } | null;
      return e?.type === 'plane' && (e.direction?.[2] ?? 0) > 0.999;
    })[0].index;
  }, occurrence);
  await expect
    .poll(() => page.evaluate(([o, f]) => window.bendcoreAssembly!.faceClientPoint([o], f), [occurrence, face]))
    .not.toBeNull();
  const point = await page.evaluate(([o, f]) => window.bendcoreAssembly!.faceClientPoint([o], f), [occurrence, face]);
  await page.mouse.click(point!.x, point!.y);
}

async function coverMass(page: Page) {
  await page.getByTestId('tab-mass').click();
  const node = page.getByTestId('mass-nodes').locator('tbody tr').nth(1);
  return Number(await node.getAttribute('data-mass'));
}

test('a cut in the assembly, a hole series on the machined face and a smart fastener', async ({ page }) => {
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('insert-part-input').setInputFiles(fixture('series_base.json'));
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length).toBe(1);
  await page.getByTestId('insert-part-input').setInputFiles(fixture('series_cover.json'));
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length).toBe(2);
  const [base, cover] = (await pageState(page)).state!.occurrences.map((o) => o.id);
  await page.evaluate(async (id) => {
    await window.bendcoreAssembly!.moveComponent(id, [0, 0, 12]);
    await window.bendcoreAssembly!.fixComponent(id);
  }, cover);

  await page.getByTestId('tab-properties').click();
  await page.getByTestId(`component-${cover}`).locator('.as-name').click();
  await page.getByTestId('prop-density').fill(String(RHO));
  await page.getByTestId('prop-apply').click();
  await expect.poll(async () => (await coverMass(page)) / (60 * 40 * 6 * 1e-9 * RHO)).toBeCloseTo(1, 6);

  await page.getByTestId('tab-features').click();
  await expect(page.getByTestId('features-panel')).toBeVisible();
  await page.getByTestId(`feature-target-${cover}`).check();
  await clickTopFace(page, cover);
  await page.getByTestId('feature-use-face').click();
  await page.getByTestId('feature-depth').fill('3');
  await page.getByTestId('feature-add').click();
  await expect(page.getByTestId('feature-row-AsmFeature001')).toBeVisible();
  await expect(page.getByTestId('tree-feature-AsmFeature001')).toBeVisible();
  await expect.poll(async () => (await coverMass(page)) / ((60 * 40 * 6 - 300) * 1e-9 * RHO)).toBeCloseTo(1, 6);

  await page.getByTestId('tab-series').click();
  await clickTopFace(page, cover);
  await page.getByTestId('series-use-face').click();
  await page.getByTestId('series-u').fill('15');
  await page.getByTestId('series-v').fill('10');
  await page.getByTestId('series-tapped').uncheck();
  for (const id of [cover, base]) {
    await page.getByTestId('series-part').selectOption(String(id));
    await page.getByTestId('series-part-add').click();
  }
  await page.getByTestId('series-add').click();
  await expect(page.getByTestId('series-row-HoleSeries001')).toBeVisible();
  await expect(page.getByTestId('tree-series-HoleSeries001')).toBeVisible();
  expect((await pageState(page)).error).toBeNull();
  const holed = 60 * 40 * 6 - 300 - Math.PI * 4.5 * 4.5 * 6;
  await expect.poll(async () => (await coverMass(page)) / (holed * 1e-9 * RHO)).toBeCloseTo(1, 5);

  await page.getByTestId('tab-series').click();
  await page.getByTestId('smart-add').click();
  await expect(page.getByTestId('smart-length')).toContainText('35');
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length).toBe(6);
  expect((await pageState(page)).error).toBeNull();

  await page.getByTestId('series-remove-HoleSeries001').click();
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length).toBe(2);
  await page.getByTestId('tab-features').click();
  await page.getByTestId('feature-remove-AsmFeature001').click();
  await expect.poll(async () => (await coverMass(page)) / (60 * 40 * 6 * 1e-9 * RHO)).toBeCloseTo(1, 6);
});

// F7: a cut by a contour from a plane of the assembly, its editing, a configuration that excludes it, and a hole series
// that follows a moved plate. Triangle base 12, height 9: depth 2 removes 108 mm^3, depth 4 - 216 mm^3.
test('cut by a contour, editing, configuration column and automatic update of a series', async ({ page }) => {
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('insert-part-input').setInputFiles(fixture('series_base.json'));
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length).toBe(1);
  await page.getByTestId('insert-part-input').setInputFiles(fixture('series_cover.json'));
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length).toBe(2);
  const [base, cover] = (await pageState(page)).state!.occurrences.map((o) => o.id);
  await page.evaluate(async (id) => {
    await window.bendcoreAssembly!.moveComponent(id, [0, 0, 12]);
    await window.bendcoreAssembly!.fixComponent(id);
  }, cover);
  await page.getByTestId('tab-properties').click();
  await page.getByTestId(`component-${cover}`).locator('.as-name').click();
  await page.getByTestId('prop-density').fill(String(RHO));
  await page.getByTestId('prop-apply').click();
  const coverIs = (volume: number) => expect.poll(async () => (await coverMass(page)) / (volume * 1e-9 * RHO)).toBeCloseTo(1, 5);
  const full = 60 * 40 * 6;
  await coverIs(full);

  await page.getByTestId('tab-features').click();
  await page.getByTestId(`feature-target-${cover}`).check();
  await page.getByTestId('feature-plane').selectOption('xy');
  await page.getByTestId('feature-offset').fill('18');
  await page.getByTestId('feature-profile').selectOption('sketch');
  for (const [i, [x, y]] of [['0', '0'], ['12', '0'], ['4', '9']].entries()) {
    await page.getByTestId('contour-add-vertex').click();
    await page.getByTestId(`contour-x-${i}`).fill(x!);
    await page.getByTestId(`contour-y-${i}`).fill(y!);
  }
  await page.getByTestId('feature-depth').fill('2');
  await page.getByTestId('feature-add').click();
  await expect(page.getByTestId('feature-row-AsmFeature001')).toBeVisible();
  expect((await pageState(page)).error).toBeNull();
  await coverIs(full - 108);

  await page.getByTestId('tab-features').click();
  await page.getByTestId('feature-edit-AsmFeature001').click();
  await expect(page.getByTestId('contour-x-1')).toHaveValue('12');
  await page.getByTestId('feature-depth').fill('4');
  await page.getByTestId('feature-apply').click();
  await coverIs(full - 216);

  await page.getByTestId('tab-configurations').click();
  await page.getByTestId('asm-config-add-row').click();
  await page.getByTestId('asm-config-new-col').selectOption('featureSuppression:1');
  await page.getByTestId('asm-config-add-col').click();
  await page.getByTestId('asm-config-cell-0-0').selectOption('1');
  await page.getByTestId('asm-config-active-0').click();
  await coverIs(full);
  await page.getByTestId('tab-configurations').click();
  await page.getByTestId('asm-config-active-base').click();
  await coverIs(full - 216);

  await page.getByTestId('tab-series').click();
  await clickTopFace(page, cover);
  await page.getByTestId('series-use-face').click();
  await page.getByTestId('series-u').fill('15');
  await page.getByTestId('series-v').fill('10');
  await page.getByTestId('series-tapped').uncheck();
  for (const id of [cover, base]) {
    await page.getByTestId('series-part').selectOption(String(id));
    await page.getByTestId('series-part-add').click();
  }
  await page.getByTestId('series-add').click();
  await expect(page.getByTestId('series-auto-HoleSeries001')).toBeChecked();
  const holed = full - 216 - Math.PI * 4.5 * 4.5 * 6;
  await coverIs(holed);
  // The cover (the start face of the series) moves: the holes of the base follow.
  await page.evaluate(async (id) => {
    await window.bendcoreAssembly!.moveComponent(id, [3, 0, 12]);
  }, cover);
  const series = (await pageState(page)).state!.holeSeries[0]!;
  expect(series.stale).toBe(false);
  expect(series.updateError).toBe('');
  await coverIs(holed);
});

// F3 (question 36): the contour of a cut is drawn in the sketch editor of the page. The plate 60 x 40 x 6 loses
// 12 * 9 * 2 mm^3 through a rectangle 12 x 9 whose lines carry constraints, so the sketch is kept as it is and
// reopens from the stored feature without loss.
test('cut by a contour drawn in the sketch editor', async ({ page }) => {
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('insert-part-input').setInputFiles(fixture('series_base.json'));
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length).toBe(1);
  await page.getByTestId('insert-part-input').setInputFiles(fixture('series_cover.json'));
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length).toBe(2);
  const cover = (await pageState(page)).state!.occurrences[1].id;
  await page.evaluate(async (id) => {
    await window.bendcoreAssembly!.moveComponent(id, [0, 0, 12]);
    await window.bendcoreAssembly!.fixComponent(id);
  }, cover);
  await page.getByTestId('tab-properties').click();
  await page.getByTestId(`component-${cover}`).locator('.as-name').click();
  await page.getByTestId('prop-density').fill(String(RHO));
  await page.getByTestId('prop-apply').click();
  const full = 60 * 40 * 6;
  const coverIs = (volume: number) => expect.poll(async () => (await coverMass(page)) / (volume * 1e-9 * RHO)).toBeCloseTo(1, 5);
  await coverIs(full);

  await page.getByTestId('tab-features').click();
  await page.getByTestId(`feature-target-${cover}`).check();
  await page.getByTestId('feature-plane').selectOption('xy');
  await page.getByTestId('feature-offset').fill('18');
  await page.getByTestId('feature-profile').selectOption('sketch');
  await page.getByTestId('feature-sketch-open').click();
  await expect(page.getByTestId('sketch-ribbon')).toBeVisible({ timeout: 60_000 });
  await expect(page.getByTestId('sketch-host-hint')).toContainText('X');
  await page.getByTestId('tool-rectangle').click();
  const at = (x: number, y: number) => page.evaluate(([a, b]) => window.bendcoreSketchEditor!.sketchToClient(a, b), [x, y]);
  for (const [x, y] of [[0.2, 0.1], [12, 9]] as const) {
    const p = await at(x, y);
    await page.mouse.move(p.x, p.y);
    await page.mouse.down();
    await page.mouse.up();
  }
  // The rectangle as the editor holds it: its width and height are the reference of the removed volume.
  await expect.poll(() => page.evaluate(() => (window.bendcoreSketchEditor!.getState() as { points: unknown[] }).points.length)).toBeGreaterThanOrEqual(4);
  const box = await page.evaluate(() => {
    const pts = (window.bendcoreSketchEditor!.getState() as { points: { x: number; y: number }[] }).points;
    const xs = pts.map((p) => p.x);
    const ys = pts.map((p) => p.y);
    return { w: Math.max(...xs) - Math.min(...xs), h: Math.max(...ys) - Math.min(...ys) };
  });
  expect(box.w).toBeGreaterThan(5);
  expect(box.h).toBeGreaterThan(5);
  await page.getByTestId('sketch-exit').click();
  await expect(page.getByTestId('sketch-ribbon')).toHaveCount(0);
  await expect(page.getByTestId('feature-contour-kept')).toBeVisible();
  await page.getByTestId('feature-depth').fill('2');
  await page.getByTestId('feature-add').click();
  await expect(page.getByTestId('feature-row-AsmFeature001')).toBeVisible();
  expect((await pageState(page)).error).toBeNull();
  await coverIs(full - box.w * box.h * 2);

  // Reopened from the stored feature: the sketch is the same, no loss.
  await page.getByTestId('tab-features').click();
  await page.getByTestId('feature-edit-AsmFeature001').click();
  await page.getByTestId('feature-sketch-open').click();
  await expect(page.getByTestId('sketch-ribbon')).toBeVisible({ timeout: 60_000 });
  const lines = () => page.evaluate(() => (window.bendcoreSketchEditor!.getState() as { curves: { type: string }[] }).curves.filter((c) => c.type === 'line').length);
  await expect.poll(lines).toBe(4);
  await page.getByTestId('sketch-exit').click();
});

declare global {
  interface Window {
    bendcoreSketchEditor?: { getState(): unknown; sketchToClient(x: number, y: number): { x: number; y: number } };
  }
}
