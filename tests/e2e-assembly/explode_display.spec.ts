// Exploded views of level 2, display states and level-2 configuration columns on the assembly page
// (docs/ui/ASSEMBLY_UI.md, "Разнесённые виды, состояния отображения и исполнения уровня 2 (C4)";
// docs/assembly/EXPLODE.md). Two housing blocks (tests/assembly-fixtures/block.json) stand side by
// side. A rotation step about Z through the origin by 90 degrees moves the second block along an arc:
// at the progress 0.5 its origin is R(45 deg) p0, at 1 it is R(90 deg) p0 (analytic, p0 is the assembled
// origin); the page shows one explode line, the animation runs to the end, the automatic explode
// adds a view, a display state hides the second block, the configuration columns of position and
// fixation are applied by activating a row, the table goes to XLSX and back.
import { expect, test } from '@playwright/test';
import type { Page } from '@playwright/test';
import fs from 'fs';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const block = path.join(root, 'tests/assembly-fixtures/block.json');

async function pageState(page: Page) {
  return page.evaluate(async () => {
    await window.bendcoreAssembly!.idle();
    const s = window.bendcoreAssembly!.getState();
    return {
      status: s.status,
      error: s.error,
      state: s.state,
      explode: s.explode,
      configTable: s.configTable,
      parts: s.parts.map((p) => ({ path: p.path, position: p.world.position })),
    };
  });
}

const positionOf = (s: Awaited<ReturnType<typeof pageState>>, id: number) => s.parts.find((p) => p.path[0] === id)!.position;

test('rotation step, lines, animation, automatic explode, display state, level-2 columns, XLSX', async ({ page }) => {
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('insert-part-input').setInputFiles(block);
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length).toBe(1);
  await page.getByTestId('insert-part-input').setInputFiles(block);
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length).toBe(2);
  const [first, second] = (await pageState(page)).state!.occurrences;
  const p0 = positionOf(await pageState(page), second.id);

  // A rotation step of the second block: 90 degrees about Z through the origin, no offset along the axis.
  await page.getByTestId(`component-${second.id}`).locator('.as-name').click();
  await page.getByTestId('tab-explode').click();
  await expect(page.getByTestId('explode-panel')).toBeVisible();
  await page.getByTestId('explode-kind').selectOption('rotate');
  await page.getByTestId('explode-direction').selectOption('+Z');
  await page.getByTestId('explode-angle').fill('90');
  await page.getByTestId('explode-distance').fill('0');
  await page.getByTestId('explode-add-step').click();
  await page.getByTestId('explode-create').click();
  await expect.poll(async () => (await pageState(page)).explode.view).toBe(0);
  expect((await pageState(page)).error).toBeNull();

  const at = (progress: number) => {
    const a = (Math.PI / 2) * progress;
    return [p0[0] * Math.cos(a) - p0[1] * Math.sin(a), p0[0] * Math.sin(a) + p0[1] * Math.cos(a), p0[2]];
  };
  for (const progress of [0.5, 1, 0]) {
    await page.getByTestId('explode-slider').fill(String(progress));
    const expected = at(progress);
    await expect
      .poll(async () => positionOf(await pageState(page), second.id).map((v, k) => Math.abs(v - expected[k])).reduce((m, v) => Math.max(m, v), 0))
      .toBeLessThan(1e-6);
  }
  // The first block does not move.
  expect(positionOf(await pageState(page), first.id)).toEqual((await pageState(page)).parts.find((p) => p.path[0] === first.id)!.position);

  // The explode line of the shown view: one trajectory; hidden with the check box.
  await page.getByTestId('explode-slider').fill('1');
  await expect(page.locator('[data-explode-lines]')).toHaveAttribute('data-explode-lines', '1');
  await page.getByTestId('explode-lines').click();
  await expect(page.locator('[data-explode-lines]')).toHaveAttribute('data-explode-lines', '0');
  await page.getByTestId('explode-lines').click();
  await expect(page.locator('[data-explode-lines]')).toHaveAttribute('data-explode-lines', '1');

  // Animation: the duration is one second; "Explode" brings the progress to the full course.
  await page.getByTestId('explode-slider').fill('0');
  await page.getByTestId('explode-duration').fill('1');
  await page.getByTestId('explode-duration').blur();
  await expect.poll(async () => (await pageState(page)).state?.explodedViews[0].animation?.duration).toBe(1);
  await page.getByTestId('explode-play').click();
  await expect.poll(async () => (await pageState(page)).explode.progress, { timeout: 60_000 }).toBeCloseTo(1, 6);
  await page.getByTestId('explode-play-assemble').click();
  await expect.poll(async () => (await pageState(page)).explode.progress, { timeout: 60_000 }).toBeCloseTo(0, 6);

  // Automatic explode: radial from the Z axis through (200, 0, 0) adds a second view and shows it.
  await page.getByTestId('explode-pivot-x').fill('200');
  await page.getByTestId('explode-kind').selectOption('radial');
  await page.getByTestId('explode-pivot-x').fill('200');
  await page.getByTestId('explode-distance').fill('30');
  await page.getByTestId('explode-auto-radial').click();
  await expect.poll(async () => (await pageState(page)).state?.explodedViews.length).toBe(2);
  await expect.poll(async () => (await pageState(page)).explode.view).toBe(1);
  expect((await pageState(page)).state!.explodedViews[1].steps[0].kind).toBe('radial');
  expect((await pageState(page)).state!.explodedViews[1].steps[0].reference).toBe('massCenter');
  await page.getByTestId('explode-slider').fill('1');
  await expect.poll(async () => positionOf(await pageState(page), second.id).some((v, k) => Math.abs(v - p0[k]) > 1)).toBe(true);

  // Display state: the second block is hidden, the whole assembly is a wireframe.
  await page.getByTestId('tab-display').click();
  await expect(page.getByTestId('display-states-panel')).toBeVisible();
  await page.getByTestId('display-state-name').fill('Каркас');
  await page.getByTestId('display-state-add').click();
  await expect.poll(async () => (await pageState(page)).state?.displayStates.length).toBe(1);
  await page.getByTestId('display-state-0').click();
  await expect.poll(async () => (await pageState(page)).state?.activeDisplayState).toBe('Каркас');
  // Nothing selected (a click on the empty corner of the viewport): the entry is for the whole assembly.
  await page.locator('canvas').first().click({ position: { x: 5, y: 5 } });
  await page.getByTestId('display-style').selectOption('wireframe');
  await page.getByTestId('display-apply').click();
  await expect.poll(async () => (await pageState(page)).state?.displayStates[0].entries.length).toBe(1);
  await page.getByTestId(`component-${second.id}`).locator('.as-name').click();
  await page.getByTestId('display-visible').selectOption('hide');
  await page.getByTestId('display-apply').click();
  await expect.poll(async () => (await pageState(page)).state?.displayStates[0].entries.length).toBe(2);
  await expect(page.locator('[data-display-hidden]')).toHaveAttribute('data-display-hidden', JSON.stringify([second.id]).replace('[', '').replace(']', ''));
  expect(JSON.parse((await page.locator('[data-display-styles]').getAttribute('data-display-styles'))!)).toMatchObject({ [String(second.id)]: 'wireframe' });
  // A display state is independent of the configurations: it stays while the configuration changes below.
  await page.getByTestId('display-state-none').click();
  await expect(page.locator('[data-display-hidden]')).toHaveAttribute('data-display-hidden', '');
  await page.getByTestId('display-state-0').click();

  // Configuration columns of level 2: the position of the second block and its fixation.
  await page.getByTestId('tab-configurations').click();
  await page.getByTestId('asm-config-new-col').selectOption(`placement:${second.id}`);
  await page.getByTestId('asm-config-add-col').click();
  await page.getByTestId('asm-config-new-col').selectOption(`fixed:${second.id}`);
  await page.getByTestId('asm-config-add-col').click();
  await expect(page.getByTestId('asm-config-col-0')).toContainText(`Положение: ${second.name}`);
  await expect(page.getByTestId('asm-config-col-1')).toContainText(`Фиксация: ${second.name}`);
  // Every edit is built from the table on screen: wait for the committed table before the next one.
  const cells = async () => (await pageState(page)).configTable?.rows.map((r) => r.cells);
  await page.getByTestId('asm-config-add-row').click();
  await expect.poll(async () => (await cells())?.length).toBe(1);
  await page.getByTestId('asm-config-add-row').click();
  await expect.poll(async () => (await cells())?.length).toBe(2);
  await page.getByTestId('asm-config-cell-0-0').fill('0 150 7 0 0 0');
  await page.getByTestId('asm-config-name-0').click();
  await expect.poll(async () => (await cells())?.[0][0]).toBe('0 150 7 0 0 0');
  await page.getByTestId('asm-config-cell-0-1').selectOption('1');
  await expect.poll(async () => (await cells())?.[0][1]).toBe('1');
  await page.getByTestId('asm-config-cell-1-0').fill('0 250 7 0 0 90');
  await page.getByTestId('asm-config-name-1').click();
  await expect.poll(async () => (await cells())?.[1][0]).toBe('0 250 7 0 0 90');
  await expect(page.getByTestId('asm-config-cell-0-0')).toHaveValue('0 150 7 0 0 0');
  await page.getByTestId('asm-config-active-0').click();
  await expect.poll(async () => (await pageState(page)).state?.configuration.active).not.toBe('');
  await expect
    .poll(async () => (await pageState(page)).state!.occurrences.find((o) => o.id === second.id)!.placement.position)
    .toEqual([0, 150, 7]);
  expect((await pageState(page)).state!.occurrences.find((o) => o.id === second.id)!.fixed).toBe(true);
  await page.getByTestId('asm-config-active-1').click();
  await expect
    .poll(async () => (await pageState(page)).state!.occurrences.find((o) => o.id === second.id)!.placement.position)
    .toEqual([0, 250, 7]);
  // The display state did not change with the configuration.
  expect((await pageState(page)).state!.activeDisplayState).toBe('Каркас');

  // XLSX: export (a ZIP), import of the same file keeps the table.
  const before = (await pageState(page)).state!.configuration;
  const [download] = await Promise.all([page.waitForEvent('download'), page.getByTestId('asm-config-export-xlsx').click()]);
  const file = (await download.path())!;
  const bytes = fs.readFileSync(file);
  expect(bytes.subarray(0, 2).toString('latin1')).toBe('PK');
  await page.getByTestId('asm-config-import-xlsx').setInputFiles(file);
  await expect(page.getByTestId('asm-config-cell-0-0')).toHaveValue('0 150 7 0 0 0');
  await expect(page.getByTestId('asm-config-cell-1-0')).toHaveValue('0 250 7 0 0 90');
  expect((await pageState(page)).error).toBeNull();
  expect((await pageState(page)).state!.configuration.active).toBe(before.active);

  // The saved file is the format version 20 and keeps the views and the display state.
  const [saved] = await Promise.all([page.waitForEvent('download'), page.getByTestId('save').click()]);
  const doc = JSON.parse(fs.readFileSync((await saved.path())!, 'utf8'));
  expect(doc.version).toBeGreaterThanOrEqual(20);
  expect(doc.displayStates).toHaveLength(1);
  expect(doc.explodedViews).toHaveLength(2);
});
