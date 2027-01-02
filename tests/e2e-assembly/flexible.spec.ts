// Flexible subassemblies in the assembly page (docs/ui/ASSEMBLY_UI.md, "Гибкие подсборки").
// The housing (80 x 60 x 20, bore D20) and the shaft (D20 x 60) are mated by a concentric mate and
// saved as a subassembly file; a new document takes the file twice. The "Rigid/Flexible" switch
// of the tree turns the second unit into a set of solver variables: the DOF of the whole
// assembly grows from 6 (one rigid body) to 7-8 (housing 6 + shaft 6 - the concentric mate of
// the unit); undo and redo bring the modes back. The exploded view moves a nested part of the
// unit (a step on the shaft inside the subassembly) and keeps the housing.
import { expect, test } from '@playwright/test';
import type { Page } from '@playwright/test';
import fs from 'fs';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const fixture = (name: string) => path.join(root, 'tests/assembly-fixtures', name);

interface Entity {
  type: string;
  point: number[];
  direction?: number[];
  radius?: number;
}

async function pageState(page: Page) {
  return page.evaluate(async () => {
    await window.bendcoreAssembly!.idle();
    const s = window.bendcoreAssembly!.getState();
    return {
      status: s.status,
      error: s.error,
      occurrences: s.state?.occurrences ?? [],
      mates: s.state?.mates ?? [],
      solve: s.state?.solve ?? null,
      explode: s.explode,
      parts: s.parts.map((p) => ({ path: p.path, position: p.world.position })),
    };
  });
}

async function faceIndex(page: Page, occ: number, pred: string): Promise<number[]> {
  return page.evaluate(
    async ([o, p]) => {
      // eslint-disable-next-line no-new-func
      const f = new Function('e', `return ${p};`) as (e: Entity) => boolean;
      return (await window.bendcoreAssembly!.faces([o as number]))
        .filter((x) => x.entity && f(x.entity as Entity))
        .map((x) => x.index);
    },
    [occ, pred] as [number, string],
  );
}

async function clickFace(page: Page, occ: number, face: number) {
  const pt = await page.evaluate(([o, f]) => window.bendcoreAssembly!.faceClientPoint([o], f), [occ, face]);
  expect(pt, `face ${face} of occurrence ${occ} is visible`).not.toBeNull();
  await page.mouse.click(pt!.x, pt!.y);
}

async function ready(page: Page) {
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
}

async function buildUnitFile(page: Page): Promise<Buffer> {
  await page.getByTestId('insert-part-input').setInputFiles(fixture('block.json'));
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(1);
  await page.getByTestId('insert-part-input').setInputFiles(fixture('shaft.json'));
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(2);
  const s = await pageState(page);
  const block = s.occurrences.find((o) => o.name === 'block')!;
  const shaft = s.occurrences.find((o) => o.name === 'shaft')!;
  const [side] = await faceIndex(page, shaft.id, "e.type === 'cylinder' && Math.abs(e.radius - 10) < 1e-6");
  const [bore] = await faceIndex(page, block.id, "e.type === 'cylinder' && Math.abs(e.radius - 10) < 1e-6");
  await clickFace(page, shaft.id, side);
  await clickFace(page, block.id, bore);
  await expect(page.getByTestId('mate-type-concentric')).toBeChecked();
  await page.getByTestId('mate-add').click();
  await expect.poll(async () => (await pageState(page)).mates.length).toBe(1);
  const [download] = await Promise.all([page.waitForEvent('download'), page.getByTestId('save').click()]);
  const file = await download.path();
  expect(file).toBeTruthy();
  return fs.readFileSync(file!);
}

test('Rigid/Flexible switch, undo/redo and a nested exploded step', async ({ page }) => {
  await ready(page);
  const unit = await buildUnitFile(page);
  await page.getByRole('button', { name: 'Новая' }).click();
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(0);

  for (const n of [1, 2]) {
    await page.getByTestId('insert-subassembly-input').setInputFiles({ name: 'unit.json', mimeType: 'application/json', buffer: unit });
    await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(n);
  }
  let s = await pageState(page);
  expect(s.error).toBeNull();
  const [first, second] = s.occurrences;
  expect(first.fixed).toBe(true);
  expect(second.fixed).toBe(false);
  // A rigid subassembly is one body: the fixed one 0 DOF, the free one 6.
  expect(s.solve!.totalDof).toBe(6);
  await expect(page.getByTestId(`mode-${second.id}`)).toHaveAttribute('data-flexible', 'false');

  // Flexible: the parts of the unit are variables of the top-level solver.
  // The switch is shown on hover or selection of the row.
  await page.getByTestId(`component-${second.id}`).hover();
  await page.getByTestId(`flex-${second.id}`).click();
  await expect(page.getByTestId(`mode-${second.id}`)).toHaveAttribute('data-flexible', 'true');
  await expect(page.getByTestId(`flex-${second.id}`)).toHaveAttribute('aria-pressed', 'true');
  s = await pageState(page);
  expect(s.error).toBeNull();
  // Housing 6 + shaft 6 minus the concentric mate of the unit: 8 DOF, 7 where the rank analysis
  // counts the quadratic residual of the exactly coaxial pair (the same in a flat assembly).
  const flexibleDof = s.solve!.totalDof;
  expect(flexibleDof).toBeGreaterThan(6);
  expect(flexibleDof).toBeLessThanOrEqual(8);
  const flexible = s.occurrences.find((o) => o.id === second.id)!;
  expect(flexible.flexible).toBe(true);
  expect(flexible.components).toHaveLength(2);

  await page.getByTestId('undo').click();
  await expect(page.getByTestId(`mode-${second.id}`)).toHaveAttribute('data-flexible', 'false');
  expect((await pageState(page)).solve!.totalDof).toBe(6);
  await page.getByTestId('redo').click();
  await expect(page.getByTestId(`mode-${second.id}`)).toHaveAttribute('data-flexible', 'true');
  expect((await pageState(page)).solve!.totalDof).toBe(flexibleDof);

  // Exploded view: a step on the shaft inside the flexible unit.
  const children = flexible.children ?? [];
  const shaftChild = children.find((c) => c.name === 'shaft')!;
  const blockChild = children.find((c) => c.name === 'block')!;
  const position = (st: Awaited<ReturnType<typeof pageState>>, id: number) =>
    st.parts.find((p) => p.path.length === 2 && p.path[0] === second.id && p.path[1] === id)!.position;
  const base = position(await pageState(page), shaftChild.id);
  const baseBlock = position(await pageState(page), blockChild.id);

  await page.getByTestId('tab-explode').click();
  await page.getByTestId(`component-${second.id}-${shaftChild.id}`).click();
  await page.getByTestId('explode-direction').selectOption('+Z');
  await page.getByTestId('explode-distance').fill('80');
  await page.getByTestId('explode-add-nested-step').click();
  await page.getByTestId('explode-create').click();
  await expect.poll(async () => (await pageState(page)).explode.view).toBe(0);
  await page.getByTestId('explode-slider').fill('1');
  await expect.poll(async () => position(await pageState(page), shaftChild.id)[2]).toBeCloseTo(base[2] + 80, 6);
  const moved = await pageState(page);
  expect(position(moved, shaftChild.id)[0]).toBeCloseTo(base[0], 6);
  expect(position(moved, blockChild.id)[2]).toBeCloseTo(baseBlock[2], 6);
  await page.getByTestId('explode-slider').fill('0');
  await expect.poll(async () => position(await pageState(page), shaftChild.id)[2]).toBeCloseTo(base[2], 6);

  // Save, new document, open: the unit is still flexible with the same positions of its parts.
  const [download] = await Promise.all([page.waitForEvent('download'), page.getByTestId('save').click()]);
  const file = await download.path();
  const saved = JSON.parse(fs.readFileSync(file!, 'utf8'));
  expect(saved.version).toBeGreaterThanOrEqual(7);
  expect(saved.occurrences.filter((o: { flexible?: boolean }) => o.flexible)).toHaveLength(1);
  await page.getByRole('button', { name: 'Новая' }).click();
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(0);
  await page.getByTestId('open-input').setInputFiles({ name: 'two.json', mimeType: 'application/json', buffer: fs.readFileSync(file!) });
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(2);
  const loaded = await pageState(page);
  expect(loaded.error).toBeNull();
  const again = loaded.occurrences.find((o) => o.flexible)!;
  expect(again.components).toEqual(flexible.components);
  expect(loaded.solve!.totalDof).toBe(flexibleDof);
});
