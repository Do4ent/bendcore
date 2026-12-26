// Comparison of assemblies, colouring and sensors of the assembly page (docs/assembly/ANALYSIS.md,
// sections 8-10; docs/ui/ASSEMBLY_UI.md). Two copies of tests/assembly-fixtures/block.json are
// inserted one beside the other (gap 20 mm along X); plate.json is the heavier second kind of part.
// Every expected number is the given one or an analytic formula.
import { expect, test } from '@playwright/test';
import type { Page } from '@playwright/test';
import fs from 'fs';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const block = path.join(root, 'tests/assembly-fixtures/block.json');
const plate = path.join(root, 'tests/assembly-fixtures/plate.json');
const { PI } = Math;
const blockVolume = 80 * 60 * 20 - PI * 100 * 20 - 2 * PI * 5.5 * 5.5 * 20;
const plateVolume = 100 * 60 * 20 - 2 * PI * 5.5 * 5.5 * 20;

async function pageState(page: Page) {
  return page.evaluate(async () => {
    await window.bendcoreAssembly!.idle();
    const s = window.bendcoreAssembly!.getState();
    return {
      status: s.status,
      error: s.error,
      state: s.state,
      sensors: s.sensors,
      visualization: s.visualization,
      comparison: s.comparison,
      sensorAlerts: s.sensorAlerts,
    };
  });
}

async function insert(page: Page, file: string, count: number) {
  await page.getByTestId('insert-part-input').setInputFiles(file);
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length).toBe(count);
}

async function open(page: Page) {
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
}

async function partColors(page: Page): Promise<Record<string, string>> {
  return JSON.parse((await page.locator('[data-part-colors]').first().getAttribute('data-part-colors')) ?? '{}');
}

async function setDensity(page: Page, occurrence: number, definition: number, density: number) {
  await page.getByTestId('tab-properties').click();
  await page.getByTestId(`component-${occurrence}`).locator('.as-name').click();
  await expect(page.getByTestId('properties-panel')).toHaveAttribute('data-occurrence', String(occurrence));
  await page.getByTestId('prop-density').fill(String(density));
  await page.getByTestId('prop-apply').click();
  await expect
    .poll(async () => (await pageState(page)).state!.definitions.find((d) => d.id === definition)!.properties.density)
    .toBe(density);
}

test('colouring by mass: the list is in the order of the analytic masses, the scale ends are the extreme colours', async ({ page }) => {
  await open(page);
  await insert(page, block, 1);
  await insert(page, plate, 2);
  const s = (await pageState(page)).state!;
  for (const occ of s.occurrences) await setDensity(page, occ.id, occ.definition, 7850);
  // The last pick leaves a selection highlight; the colouring is checked without it.
  const view = (await page.getByTestId('assembly-viewport').boundingBox())!;
  await page.mouse.click(view.x + 6, view.y + 6); // an empty spot of the viewport drops the selection

  await page.getByTestId('tab-visualization').click();
  await expect(page.getByTestId('viz-panel')).toBeVisible();
  expect(Object.keys(await partColors(page))).toHaveLength(0); // mode none: the own colours
  await page.getByTestId('viz-mode').selectOption('mass');
  await expect.poll(async () => (await pageState(page)).state!.visualization.mode).toBe('mass');
  const mBlock = blockVolume * 1e-9 * 7850;
  const mPlate = plateVolume * 1e-9 * 7850;
  // Descending: the plate is heavier, so it is the first row; the scale runs from the block to the plate.
  const first = page.getByTestId('viz-row-0');
  const second = page.getByTestId('viz-row-1');
  await expect(first).toHaveAttribute('data-value', String(await first.getAttribute('data-value')));
  expect(Math.abs(Number(await first.getAttribute('data-value')) / mPlate - 1)).toBeLessThan(1e-6);
  expect(Math.abs(Number(await second.getAttribute('data-value')) / mBlock - 1)).toBeLessThan(1e-6);
  const scale = page.getByTestId('viz-scale');
  expect(Math.abs(Number(await scale.getAttribute('data-min')) / mBlock - 1)).toBeLessThan(1e-6);
  expect(Math.abs(Number(await scale.getAttribute('data-max')) / mPlate - 1)).toBeLessThan(1e-6);
  const st = (await pageState(page)).visualization!;
  const css = (c: number[]) => `#${c.map((v) => Math.round(v * 255).toString(16).padStart(2, '0')).join('')}`;
  const stops = st.legend!.stops;
  expect(await first.getAttribute('data-color')).toBe(css(stops[stops.length - 1].color));
  expect(await second.getAttribute('data-color')).toBe(css(stops[0].color));
  // The viewport paints the parts with the same colours.
  await expect.poll(async () => Object.values(await partColors(page)).sort()).toEqual([css(stops[0].color), css(stops[stops.length - 1].color)].sort());

  // Ascending reverses the list; one undo step each; the mode off removes the colours.
  await page.getByTestId('viz-descending').click();
  await expect(page.getByTestId('viz-row-0')).toHaveAttribute('data-color', css(stops[0].color));
  await page.getByTestId('undo').click();
  await expect.poll(async () => (await pageState(page)).state!.visualization.descending).toBe(true);
  await page.getByTestId('viz-mode').selectOption('none');
  await expect.poll(async () => Object.keys(await partColors(page)).length).toBe(0);
  expect((await pageState(page)).error).toBeNull();
});

test('colouring by material and by quantity', async ({ page }) => {
  await open(page);
  await insert(page, block, 1);
  await insert(page, block, 2);
  const s = (await pageState(page)).state!;
  await page.getByTestId('tab-properties').click();
  await page.getByTestId(`component-${s.occurrences[0].id}`).locator('.as-name').click();
  await page.getByTestId('prop-material').fill('Steel');
  await page.getByTestId('prop-apply').click();
  await expect
    .poll(async () => (await pageState(page)).state!.definitions.find((d) => d.id === s.occurrences[0].definition)!.properties.material)
    .toBe('Steel');
  await page.getByTestId('tab-visualization').click();
  await page.getByTestId('viz-mode').selectOption('material');
  // Steel and the part without a material: two categories, the empty one last.
  await expect(page.getByTestId('viz-category-0')).toHaveAttribute('data-label', 'Steel');
  await expect(page.getByTestId('viz-category-1')).toHaveAttribute('data-label', '');
  await expect(page.getByTestId('viz-category-0')).toHaveAttribute('data-count', '1');
  await page.getByTestId('viz-mode').selectOption('count');
  // Each insert makes its own definition: both parts have quantity 1, the scale is a single value.
  const scale = page.getByTestId('viz-scale');
  await expect(scale).toHaveAttribute('data-max', '1');
  await expect(scale).toHaveAttribute('data-unit', 'pcs');
  await page.getByTestId('viz-mode').selectOption('property');
  await page.getByTestId('viz-property').selectOption('density');
  await expect(page.getByTestId('viz-scale')).toHaveAttribute('data-unit', 'kg/m^3');
});

test('sensors: a clearance sensor warns when the gap falls below the threshold, once per rebuild; undo', async ({ page }) => {
  await open(page);
  await insert(page, block, 1);
  await insert(page, block, 2);
  const s = (await pageState(page)).state!;
  const [a, b] = s.occurrences.map((o) => o.id);
  await page.getByTestId('tab-sensors').click();
  await expect(page.getByTestId('sensors-panel')).toBeVisible();
  await page.getByTestId('sensor-kind').selectOption('clearance');
  await page.getByTestId(`component-${a}`).locator('.as-name').click();
  await page.getByTestId('sensor-take-a').click();
  await page.getByTestId(`component-${b}`).locator('.as-name').click();
  await page.getByTestId('sensor-take-b').click();
  await page.getByTestId('sensor-threshold').fill('15');
  await page.getByTestId('sensor-threshold').press('Enter');
  await page.getByTestId('sensor-add').click();
  await expect.poll(async () => (await pageState(page)).state!.sensors.length).toBe(1);
  // The gap is 20 mm (analytic: the blocks are 80 mm wide, placed 100 mm apart): no alert at 15.
  const sensor = page.getByTestId('sensor-Sensor001');
  await expect(sensor).toHaveAttribute('data-status', 'ok');
  expect(Math.abs(Number(await sensor.getAttribute('data-value')) - 20)).toBeLessThan(1e-6);
  await expect(page.getByTestId('sensor-warning')).toHaveCount(0);
  await expect(page.getByTestId('tree-sensor-Sensor001')).toHaveAttribute('data-status', 'ok');

  // The threshold is raised to 25: the sensor alerts, the warning appears, the tree row shows it.
  await page.getByTestId('sensor-edit-threshold-Sensor001').fill('25');
  await page.getByTestId('sensor-edit-threshold-Sensor001').press('Enter');
  await expect(sensor).toHaveAttribute('data-status', 'alert');
  await expect(page.getByTestId('sensor-warning')).toBeVisible();
  await expect(page.getByTestId('tree-sensor-Sensor001')).toHaveAttribute('data-status', 'alert');
  expect((await pageState(page)).sensorAlerts).toEqual(['Sensor001']);

  // Undo of the edit: back to 15, no alert, no warning; redo: the alert again.
  await page.getByTestId('undo').click();
  await expect(sensor).toHaveAttribute('data-status', 'ok');
  await expect(page.getByTestId('sensor-warning')).toHaveCount(0);
  await page.getByTestId('redo').click();
  await expect(sensor).toHaveAttribute('data-status', 'alert');
  await expect(page.getByTestId('sensor-warning')).toBeVisible();

  // The range condition: allowed 10..30 — the gap 20 is inside.
  await page.getByTestId('sensor-edit-condition-Sensor001').selectOption('outside');
  await page.getByTestId('sensor-edit-threshold-Sensor001').fill('10');
  await page.getByTestId('sensor-edit-threshold-Sensor001').press('Enter');
  await page.getByTestId('sensor-edit-threshold-max-Sensor001').fill('30');
  await page.getByTestId('sensor-edit-threshold-max-Sensor001').press('Enter');
  await expect(sensor).toHaveAttribute('data-status', 'ok');

  // Removing a component makes the sensor dangling; removing the sensor empties the list; undo brings it back.
  await page.getByTestId(`component-${b}`).hover();
  await page.getByTestId(`component-${b}`).getByTitle(/./).last().click();
  await expect(sensor).toHaveAttribute('data-status', 'dangling');
  await page.getByTestId('sensor-remove-Sensor001').click();
  await expect.poll(async () => (await pageState(page)).state!.sensors.length).toBe(0);
  await page.getByTestId('undo').click();
  await expect.poll(async () => (await pageState(page)).state!.sensors.length).toBe(1);
  expect((await pageState(page)).error).toBeNull();
});

test('sensors: a mass sensor of the assembly', async ({ page }) => {
  await open(page);
  await insert(page, block, 1);
  const occ = (await pageState(page)).state!.occurrences[0];
  await setDensity(page, occ.id, occ.definition, 7850);
  const m = blockVolume * 1e-9 * 7850;
  await page.getByTestId('tab-sensors').click();
  await page.getByTestId('sensor-kind').selectOption('mass');
  await page.getByTestId('sensor-condition').selectOption('greater');
  await page.getByTestId('sensor-threshold').fill(String(m * 0.99));
  await page.getByTestId('sensor-threshold').press('Enter');
  await page.getByTestId('sensor-add').click();
  const sensor = page.getByTestId('sensor-Sensor001');
  await expect(sensor).toHaveAttribute('data-status', 'alert');
  expect(Math.abs(Number(await sensor.getAttribute('data-value')) / m - 1)).toBeLessThan(1e-6);
});

test('comparison: added, removed and a part shifted and rotated by the given values; highlight, CSV, clear', async ({ page }) => {
  await open(page);
  await insert(page, block, 1);
  await insert(page, block, 2);
  const current = (await pageState(page)).state!;
  const [a, b] = current.occurrences.map((o) => o.id);
  const [download] = await Promise.all([page.waitForEvent('download'), page.getByTestId('save').click()]);
  const text = fs.readFileSync((await download.path())!, 'utf8');

  // The base: the first block was shifted by (3, -4, 12) and turned by 37 degrees about (1, 2, 2); the
  // second block is absent; a part "Ghost" exists that the current assembly does not have.
  const shift = [3, -4, 12];
  const axis = [1, 2, 2].map((v) => v / 3);
  const angle = 37;
  const base = JSON.parse(text);
  const occs = base.occurrences as { id: number; name: string; placement: { position: number[]; rotation: number[] } }[];
  const first = occs.find((o) => o.id === a)!;
  const ghost = JSON.parse(JSON.stringify(occs.find((o) => o.id === b)!));
  first.placement.position = first.placement.position.map((v, i) => v - shift[i]);
  const half = (angle * PI) / 360;
  first.placement.rotation = [Math.cos(half), ...axis.map((v) => -Math.sin(half) * v)];
  ghost.id = 900;
  ghost.name = 'Ghost';
  base.occurrences = [first, { ...ghost }];
  base.next.occurrence = 1000;

  await page.getByTestId('tab-compare').click();
  await expect(page.getByTestId('compare-panel')).toBeVisible();
  await page.getByTestId('compare-input').setInputFiles({ name: 'base.bcasm.json', mimeType: 'application/json', buffer: Buffer.from(JSON.stringify(base)) });
  const summary = page.getByTestId('compare-summary');
  await expect(summary).toHaveAttribute('data-added', '1');
  await expect(summary).toHaveAttribute('data-removed', '1');
  await expect(summary).toHaveAttribute('data-changed', '1');
  await expect(summary).toHaveAttribute('data-unchanged', '0');

  const rows = page.locator('[data-testid^="compare-change-"]');
  await expect(rows).toHaveCount(3);
  const moved = page.locator('[data-testid^="compare-change-"][data-moved="true"]');
  await expect(moved).toHaveCount(1);
  expect(Math.abs(Number(await moved.getAttribute('data-shift')) - Math.hypot(...shift))).toBeLessThan(1e-6);
  expect(Math.abs(Number(await moved.getAttribute('data-angle')) - angle)).toBeLessThan(1e-6);
  await expect(page.locator('[data-testid^="compare-change-"][data-kind="added"]')).toHaveCount(1);
  await expect(page.locator('[data-testid^="compare-change-"][data-kind="removed"]')).toHaveAttribute('data-path', 'Ghost');

  // The viewport marks the moved part orange and the added one green; the removed one is not in the model.
  await expect.poll(async () => (await partColors(page))[String(a)]).toBe('#e0902a');
  expect((await partColors(page))[String(b)]).toBe('#2e9e5b');

  const [csv] = await Promise.all([page.waitForEvent('download'), page.getByTestId('compare-download').click()]);
  const report = fs.readFileSync((await csv.path())!, 'utf8');
  expect(report).toContain('added;');
  expect(report).toContain('removed;Ghost');

  await page.getByTestId('compare-clear').click();
  await expect.poll(async () => Object.keys(await partColors(page)).length).toBe(0);
  expect((await pageState(page)).comparison).toBeNull();
  expect((await pageState(page)).error).toBeNull();
});
