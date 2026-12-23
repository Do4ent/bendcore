// Skeleton and layout in the page (stage B2; docs/assembly/SKELETON.md, docs/ui/ASSEMBLY_UI.md). The skeleton
// 40 x 20 x 15 is inserted through the panel, a box is built from its published outline up to its published top
// plane (volume 40 * 20 * 15) and a feature is published on the box. A slider-crank layout r = 20, l = 50 is loaded,
// checked over a full turn, turned into three parts and driven to 120 degrees, where the slider stands at
// x = r cos t + sqrt(l^2 - r^2 sin^2 t).
import { expect, test } from '@playwright/test';
import type { Page } from '@playwright/test';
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
    };
  });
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
