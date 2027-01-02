// End-to-end test of level-2 component patterns and the mirror component on the assembly page
// (docs/ui/ASSEMBLY_UI.md, "Массивы второго уровня", "Зеркальное отражение").
//
// The user inserts a shaft, makes a chain of six links on a circle (the link step is 2πR/6, so
// every link is the seed turned by 60° about the axis), skips one instance with its checkbox,
// splits the pattern into independent components (world poses stay), makes a table pattern, mirrors
// the shaft (a symmetric part: rotated copy) and a plate (a new part linked to the source).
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
      patterns: s.state?.patterns ?? [],
      definitions: s.state?.definitions ?? [],
    };
  });
}

async function ready(page: Page) {
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
}

const R = 60;
const link = (2 * Math.PI * R) / 6;

test('chain, skip, split, table and mirror through the panels', async ({ page }) => {
  await ready(page);
  await page.getByTestId('insert-part-input').setInputFiles(fixture('shaft.json'));
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(1);
  const seed = (await pageState(page)).occurrences[0];
  const p = seed.placement.position;
  // The circle axis stands R mm from the seed along -X: every link is the seed turned about it.
  const centre = [p[0] - R, p[1], p[2]];

  await page.getByTestId(`component-${seed.id}`).locator('.as-name').click();
  await page.getByTestId('tab-pattern').click();
  await page.getByTestId('pattern-kind').selectOption('chain');
  await page.getByTestId('pattern-source').selectOption('circle');
  await page.getByTestId('pattern-radius').fill(String(R));
  await page.getByTestId('pattern-axis-point').fill(centre.join(', '));
  await page.getByTestId('pattern-pitch').fill(String(link));
  await page.getByTestId('pattern-create').click();
  await expect.poll(async () => (await pageState(page)).patterns.length).toBe(1);

  let s = await pageState(page);
  const chain = s.patterns[0];
  expect(chain.kind).toBe('Chain');
  expect(chain.instances.length).toBe(5);
  const byId = (id: number) => s.occurrences.find((o) => o.id === id)!.placement.position;
  const angleOf = (q: number[]) => Math.atan2(q[1] - centre[1], q[0] - centre[0]);
  const angle0 = angleOf(p);
  const turned = chain.instances.map((id) => {
    const q = byId(id);
    expect(Math.hypot(q[0] - centre[0], q[1] - centre[1])).toBeCloseTo(R, 6);
    return (((angleOf(q) - angle0) * 180) / Math.PI + 360) % 360;
  });
  expect(turned.sort((a, b) => a - b).map((x) => Math.round(x * 1e6) / 1e6)).toEqual([60, 120, 180, 240, 300]);

  // Skip one instance by its checkbox, then bring it back.
  const key = chain.memberKeys[2];
  await page.getByTestId(`pattern-${chain.id}-key-${key}`).click();
  await expect.poll(async () => (await pageState(page)).patterns[0].instances.length).toBe(4);
  expect((await pageState(page)).patterns[0].skip).toEqual([key]);
  await page.getByTestId(`pattern-${chain.id}-key-${key}`).click();
  await expect.poll(async () => (await pageState(page)).patterns[0].instances.length).toBe(5);

  // Split: ordinary components that keep their poses.
  s = await pageState(page);
  const before = new Map(s.occurrences.map((o) => [o.id, o.placement.position]));
  await page.getByTestId(`pattern-split-${chain.id}`).click();
  await expect.poll(async () => (await pageState(page)).patterns.length).toBe(0);
  s = await pageState(page);
  expect(s.occurrences.length).toBe(6);
  for (const o of s.occurrences) {
    expect(o.pattern).toBeNull();
    const was = before.get(o.id);
    if (was) for (let i = 0; i < 3; i += 1) expect(Math.abs(o.placement.position[i] - was[i])).toBeLessThan(1e-9);
  }

  // Table pattern of the seed: positions equal to the rows.
  await page.getByTestId(`component-${seed.id}`).locator('.as-name').click();
  await page.getByTestId('pattern-kind').selectOption('table');
  await page.getByTestId('pattern-table').fill(`${p[0]}, ${p[1] + 200}, ${p[2]}, 0, 0, 0, a\n${p[0]}, ${p[1] + 300}, ${p[2]}, 0, 0, 90, b`);
  await page.getByTestId('pattern-create').click();
  await expect.poll(async () => (await pageState(page)).patterns.length).toBe(1);
  s = await pageState(page);
  expect(s.patterns[0].memberKeys).toEqual(['a', 'b']);
  const ys = s.patterns[0].instances.map((id) => s.occurrences.find((o) => o.id === id)!.placement.position[1]).sort((a, b) => a - b);
  expect(ys[0]).toBeCloseTo(p[1] + 200, 6);
  expect(ys[1]).toBeCloseTo(p[1] + 300, 6);

  // Mirror of the shaft about the plane x = 0: a symmetric part is a rotated copy of the same part.
  await page.getByTestId(`component-${seed.id}`).locator('.as-name').click();
  await page.getByTestId('tab-mirror').click();
  await page.getByTestId('mirror-create').click();
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(s.occurrences.length + 1);
  s = await pageState(page);
  const copy = s.occurrences[s.occurrences.length - 1];
  expect(copy.definition).toBe(seed.definition);
  expect(copy.placement.position[0]).toBeCloseTo(-p[0], 6);
  await expect(page.getByTestId('assembly-notice')).toContainText('повёрнутая копия');

  // The plate mirrored with the mode forced to "new part": a new definition linked to the source.
  await page.getByTestId('insert-part-input').setInputFiles(fixture('plate.json'));
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(s.occurrences.length + 1);
  s = await pageState(page);
  const plate = s.occurrences[s.occurrences.length - 1];
  await page.getByTestId(`component-${plate.id}`).locator('.as-name').click();
  await page.getByTestId('mirror-mode').selectOption('new');
  await page.getByTestId('mirror-create').click();
  await expect.poll(async () => (await pageState(page)).definitions.some((d) => d.mirror?.source === plate.definition)).toBe(true);
  expect((await pageState(page)).error).toBeNull();
});
