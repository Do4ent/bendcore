// Skeleton and layout in the page (stage B2; docs/assembly/SKELETON.md, docs/ui/ASSEMBLY_UI.md). The skeleton
// 40 x 20 x 15 is inserted through the panel, a box is built from its published outline up to its published top
// plane (volume 40 * 20 * 15) and a feature is published on the box. A slider-crank layout r = 20, l = 50 is loaded,
// checked over a full turn, turned into three parts and driven to 120 degrees, where the slider stands at
// x = r cos t + sqrt(l^2 - r^2 sin^2 t).
import { expect, test } from '@playwright/test';
import type { Page } from '@playwright/test';
import fs from 'fs';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const fixture = (name: string) => path.join(root, 'tests/assembly-fixtures', name);

async function pageState(page: Page) {
  return page.evaluate(async () => {
    await window.bendcoreAssembly!.idle();
    const s = window.bendcoreAssembly!.getState();
    return {
      status: s.status,
      error: s.error,
      occurrences: s.state?.occurrences ?? [],
      definitions: s.state?.definitions ?? [],
      layout: s.state?.layout ?? null,
      strictPublications: s.state?.strictPublications ?? false,
    };
  });
}

declare global {
  interface Window {
    bendcoreSketchEditor?: { getState(): unknown; sketchToClient(x: number, y: number): { x: number; y: number } };
    bendcoreLayoutCanvas?: { sketchToClient(x: number, y: number): { x: number; y: number }; poses(): { instance: number; x: number; y: number; angle: number }[] };
  }
}

const sketchAt = (page: Page, x: number, y: number) => page.evaluate(([a, b]) => window.bendcoreSketchEditor!.sketchToClient(a, b), [x, y]);

async function sketchClick(page: Page, x: number, y: number, shift = false) {
  const p = await sketchAt(page, x, y);
  await page.mouse.move(p.x, p.y);
  if (shift) await page.keyboard.down('Shift');
  await page.mouse.down();
  await page.mouse.up();
  if (shift) await page.keyboard.up('Shift');
}

test('skeleton, published geometry, a part from the skeleton and a layout mechanism', async ({ page }) => {
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('tab-skeleton').click();
  await expect(page.getByTestId('skeleton-panel')).toBeVisible();

  await page.getByTestId('skeleton-input').setInputFiles(fixture('skeleton.json'));
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(1);
  let s = await pageState(page);
  const skeleton = s.occurrences[0];
  const def = s.definitions.find((d) => d.id === skeleton.definition)!;
  expect(def.skeleton).toBe(true);
  const id = (name: string) => def.publications.find((p) => p.name === name)!.id;

  await page.getByTestId('skeleton-source').selectOption(String(skeleton.id));
  await page.getByTestId('skeleton-sketch').selectOption(id('Outline'));
  await page.getByTestId('skeleton-upto').selectOption(id('Top'));
  await page.getByTestId('skeleton-part-name').fill('Box');
  await page.getByTestId('skeleton-create').click();
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(2);
  s = await pageState(page);
  expect(s.error).toBeNull();
  const box = s.occurrences.find((o) => o.id !== skeleton.id)!;
  await page.getByTestId(`component-${box.id}`).hover();
  await page.getByTestId(`edit-in-context-${box.id}`).click();
  await expect(page.getByTestId('context-bar')).toBeVisible();
  await page.getByTestId('tab-context').click();
  expect(Number(await page.getByTestId('context-volume').getAttribute('data-volume'))).toBeCloseTo(40 * 20 * 15, 3);
  await page.getByTestId('context-finish').click();
  await expect(page.getByTestId('context-bar')).toHaveCount(0);
  await page.getByTestId('tab-skeleton').click();

  await page.getByTestId(`component-${box.id}`).click();
  await page.getByTestId('publication-name').fill('Sketch of the box');
  await page.getByTestId('publication-feature').selectOption({ index: 1 });
  await page.getByTestId('publish-feature').click();
  await expect(page.getByTestId('publication-list')).toContainText('Sketch of the box');

  await page.getByTestId('layout-input').setInputFiles(fixture('slider_crank_layout.json'));
  await expect(page.getByTestId('layout-info')).toHaveAttribute('data-dof', '0');
  await page.getByTestId('layout-steps').fill('12');
  await page.getByTestId('layout-sweep').click();
  await expect(page.getByTestId('layout-sweep-result')).toHaveAttribute('data-complete', 'true');
  await page.getByTestId('layout-thickness').fill('4');
  await page.getByTestId('layout-parts').click();
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(5);
  s = await pageState(page);
  const driver = s.layout!.dimensions.find((d) => d.type === 'angle')!.constraint;
  await page.getByTestId('layout-dimension').selectOption(String(driver));
  await page.getByTestId('layout-value').fill('120');
  await page.getByTestId('layout-drive').click();
  const t = (120 * Math.PI) / 180;
  const x = 20 * Math.cos(t) + Math.sqrt(2500 - 400 * Math.sin(t) ** 2);
  await expect
    .poll(async () => {
      const state = await pageState(page);
      const slider = state.layout!.bindings[2].occurrence;
      return state.occurrences.find((o) => o.id === slider)!.placement.position[0];
    })
    .toBeCloseTo(x, 5);
  expect((await pageState(page)).error).toBeNull();
});

// F3: the size of the planes of a skeleton, "fit to the parts", strict publications.
test('size of a skeleton, fit to the parts and the strict publication mode', async ({ page }) => {
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('tab-skeleton').click();
  await page.getByTestId('skeleton-input').setInputFiles(fixture('skeleton.json'));
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(1);
  const sizeOf = async () => (await pageState(page)).definitions.find((d) => d.skeleton)!.skeletonSize;
  expect(await sizeOf()).toBe(100);
  await page.getByTestId('skeleton-size').fill('500');
  await page.getByTestId('skeleton-size-apply').click();
  await expect.poll(sizeOf).toBe(500);
  await page.getByTestId('skeleton-size-fit').click();
  await expect(page.getByTestId('error')).toHaveCount(1); // no parts yet: the refusal is shown, the size stays
  expect(await sizeOf()).toBe(500);

  await page.getByTestId('strict-publications').click();
  await expect.poll(async () => (await pageState(page)).strictPublications).toBe(true);
  await page.getByTestId('violations-check').click();
  await expect(page.getByTestId('violations-none')).toBeVisible();
});

// F3: a layout drawn in the browser, reopened, then dragged by a block: the bound components follow.
test('layout drawn in the sketch editor and a block dragged on the canvas', async ({ page }) => {
  // The modeling module is the second WASM module of the page: nothing of it is requested before the first editor opens.
  const modelingRequests: string[] = [];
  page.on('request', (r) => {
    if (/\/modeling(-mt)?\//.test(new URL(r.url()).pathname)) modelingRequests.push(r.url());
  });
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('tab-skeleton').click();
  await page.getByTestId('layout-draw').waitFor();
  expect(modelingRequests).toEqual([]);

  // Draw: the editor opens in the page, a segment is put, "Done" gives it to the document.
  await page.getByTestId('layout-draw').click();
  await expect(page.getByTestId('sketch-ribbon')).toBeVisible({ timeout: 60_000 });
  expect(modelingRequests.length).toBeGreaterThan(0);
  await expect(page.getByTestId('sketch-layout-note')).toBeVisible();
  // A rectangle becomes a block (the way of the part modeler), and an instance of it is put at (60, -40).
  await page.getByTestId('tool-rectangle').click();
  await sketchClick(page, 10.2, 10.1);
  await sketchClick(page, 30.2, 25.1);
  await page.getByTestId('tool-select').click();
  await sketchClick(page, 20.2, 10.1);
  for (const [x, y] of [[30.2, 17.6], [20.2, 25.1], [10.2, 17.6]]) await sketchClick(page, x, y, true);
  await page.getByTestId('sketch-make-block').click();
  await page.getByTestId('tool-insert-block').click();
  await sketchClick(page, 60, -40);
  await page.getByTestId('sketch-exit').click();
  await expect(page.getByTestId('sketch-ribbon')).toHaveCount(0);
  await expect.poll(async () => (await pageState(page)).layout !== null).toBe(true);
  const stored = JSON.parse((await page.evaluate(() => window.bendcoreAssembly!.layoutSketch()))!);
  expect(stored.blocks).toHaveLength(1);
  expect(stored.geometry.filter((g: { type: string }) => g.type === 'block-instance').length).toBeGreaterThanOrEqual(1);
  await page.getByTestId('layout-remove').click();
  await expect.poll(async () => (await pageState(page)).layout).toBeNull();

  // The slider-crank with the angle released: one degree of freedom, three parts, a drag of the crank pin.
  const data = JSON.parse(fs.readFileSync(fixture('slider_crank_layout.json'), 'utf8'));
  data.constraints.find((c: { type: string }) => c.type === 'angle').driven = true;
  await page.getByTestId('layout-input').setInputFiles({ name: 'crank.json', mimeType: 'application/json', buffer: Buffer.from(JSON.stringify(data)) });
  await expect(page.getByTestId('layout-info')).toHaveAttribute('data-dof', '1');
  await page.getByTestId('layout-thickness').fill('4');
  await page.getByTestId('layout-parts').click();
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(3);
  const before = await pageState(page);
  const crank = before.layout!.bindings[0].instance;
  const slider = before.layout!.bindings[2].occurrence;

  await expect(page.getByTestId('layout-canvas')).toBeVisible();
  // The pin of the crank, 20 mm from its origin, at the pose the canvas shows (the released angle is not the drawn 30 degrees).
  const pose = (await page.evaluate(() => window.bendcoreLayoutCanvas!.poses())).find((p) => p.instance === crank)!;
  const turn = (pose.angle * Math.PI) / 180;
  const pin = { x: pose.x + 20 * Math.cos(turn), y: pose.y + 20 * Math.sin(turn) };
  const from = await page.evaluate(([x, y]) => window.bendcoreLayoutCanvas!.sketchToClient(x, y), [pin.x, pin.y]);
  const to = await page.evaluate(() => window.bendcoreLayoutCanvas!.sketchToClient(0, 20));
  await page.mouse.move(from.x, from.y);
  await page.mouse.down();
  await page.mouse.move((from.x + to.x) / 2, (from.y + to.y) / 2, { steps: 5 });
  await page.mouse.move(to.x, to.y, { steps: 5 });
  await page.mouse.up();
  await expect
    .poll(async () => (await pageState(page)).occurrences.find((o) => o.id === slider)!.placement.position[0])
    .toBeCloseTo(Math.sqrt(2500 - 400), 4);
  const after = await pageState(page);
  expect(after.error).toBeNull();
  expect(after.layout!.bindings[0].instance).toBe(crank);
  expect(await page.getByTestId(`layout-block-${crank}`).getAttribute('data-angle')).not.toBeNull();
});
