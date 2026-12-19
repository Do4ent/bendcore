// Level-2 mates in the assembly editor (docs/assembly/SOLVER.md, section 5; docs/assembly/ASSEMBLY_LEVEL2_PLAN.md,
// stage A1a): a limit-distance mate between the shaft top and the housing top is added from the
// ribbon with a lower and an upper bound; dragging the shaft far past either bound stops it exactly
// on the bound and the mate tree shows which bound is active. The width mate asks for its extra faces.
// Faces are identified by kernel geometry, as in assembly.spec.ts.
import { expect, test } from '@playwright/test';
import type { Page } from '@playwright/test';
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

async function worldToClient(page: Page, p: number[]) {
  const c = await page.evaluate(([x, y, z]) => window.bendcoreAssembly!.worldToClient(x, y, z), p);
  return c!;
}

// The shaft is 60 mm long and its origin is at the bottom end: top z = placement z + 60.
const shaftTop = async (page: Page, shaft: number) =>
  (await pageState(page)).occurrences.find((o) => o.id === shaft)!.placement.position[2] + 60;

async function dragTop(page: Page, toZ: number) {
  await page.getByTestId('mode-drag').check();
  const from = await worldToClient(page, [48, 30, 20]);
  await page.mouse.move(from.x, from.y);
  await page.mouse.down();
  for (let k = 1; k <= 10; ++k) {
    const c = await worldToClient(page, [48, 30, 20 + ((toZ - 20) * k) / 10]);
    await page.mouse.move(c.x, c.y, { steps: 2 });
  }
  await page.evaluate(() => window.bendcoreAssembly!.idle());
  await page.mouse.up();
  await page.evaluate(() => window.bendcoreAssembly!.idle());
}

test('limit distance: bounds from the ribbon, drag past either bound stops on it', async ({ page }) => {
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('insert-part-input').setInputFiles(fixture('block.json'));
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(1);
  await page.getByTestId('insert-part-input').setInputFiles(fixture('shaft.json'));
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(2);
  const occ = (await pageState(page)).occurrences;
  const block = occ.find((o) => o.name === 'block')!.id;
  const shaft = occ.find((o) => o.name === 'shaft')!.id;

  // Shaft in the bore.
  const [side] = await faceIndex(page, shaft, "e.type === 'cylinder' && Math.abs(e.radius - 10) < 1e-6");
  const [bore] = await faceIndex(page, block, "e.type === 'cylinder' && Math.abs(e.radius - 10) < 1e-6");
  await clickFace(page, shaft, side);
  await clickFace(page, block, bore);
  await page.getByTestId('mate-add').click();
  await expect.poll(async () => (await pageState(page)).mates.length).toBe(1);

  // Limit distance between the shaft top and the housing top, chosen on the ribbon.
  const [top] = await faceIndex(page, shaft, "e.type === 'plane' && e.direction[2] > 0.999");
  const [housingTop] = await faceIndex(page, block, "e.type === 'plane' && e.direction[2] > 0.999 && Math.abs(e.point[2] - 20) < 1e-6");
  await clickFace(page, shaft, top);
  await clickFace(page, block, housingTop);
  await page.getByTestId('ribbon-tab-mates').click();
  await page.getByTestId('ribbon-mate-limit-distance').click();
  await expect(page.getByTestId('mate-type-limit-distance')).toBeChecked();
  await page.getByTestId('mate-value').fill('5');
  await page.getByTestId('mate-max').fill('25');
  await page.getByTestId('mate-add').click();
  await expect.poll(async () => (await pageState(page)).mates.length).toBe(2);
  let s = await pageState(page);
  expect(s.error).toBeNull();
  expect(s.mates[1].type).toBe('limit-distance');
  expect(s.mates[1].max).toBeCloseTo(25, 9);
  // Far up, then far down: each time the shaft top stops exactly on one bound (distance 5 or 25 from
  // the housing top), the two stops are different bounds and the tree names the active one.
  await dragTop(page, 20 + 200);
  const up = Math.abs(20 - (await shaftTop(page, shaft)));
  s = await pageState(page);
  const upState = s.mates[1].limit?.state;
  expect(upState === 'min' || upState === 'max').toBe(true);
  expect(up).toBeCloseTo(upState === 'min' ? 5 : 25, 6);
  await expect(page.getByTestId(`mate-limit-${s.mates[1].id}`)).toContainText(upState === 'min' ? 'нижнем' : 'верхнем');

  await dragTop(page, 20 - 400);
  const down = Math.abs(20 - (await shaftTop(page, shaft)));
  s = await pageState(page);
  const downState = s.mates[1].limit?.state;
  expect(downState === 'min' || downState === 'max').toBe(true);
  expect(downState).not.toBe(upState);
  expect(down).toBeCloseTo(downState === 'min' ? 5 : 25, 6);
  await expect(page.getByTestId(`mate-limit-${s.mates[1].id}`)).toContainText(downState === 'min' ? 'нижнем' : 'верхнем');

  // Undo: the two drags first, then the mate itself leaves the document.
  for (let k = 0; k < 2; ++k) {
    await page.keyboard.press('Control+z');
    await page.evaluate(() => window.bendcoreAssembly!.idle());
  }
  expect((await pageState(page)).mates.length).toBe(2);
  await page.keyboard.press('Control+z');
  await expect.poll(async () => (await pageState(page)).mates.length).toBe(1);
});

test('width and symmetric mates ask for their extra faces', async ({ page }) => {
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('insert-part-input').setInputFiles(fixture('block.json'));
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(1);
  await page.getByTestId('insert-part-input').setInputFiles(fixture('shaft.json'));
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(2);
  const occ = (await pageState(page)).occurrences;
  const block = occ.find((o) => o.name === 'block')!.id;
  const shaft = occ.find((o) => o.name === 'shaft')!.id;
  const [top] = await faceIndex(page, shaft, "e.type === 'plane' && e.direction[2] > 0.999");
  const [housingTop] = await faceIndex(page, block, "e.type === 'plane' && e.direction[2] > 0.999 && Math.abs(e.point[2] - 20) < 1e-6");
  await clickFace(page, shaft, top);
  await clickFace(page, block, housingTop);
  await page.getByTestId('ribbon-tab-mates').click();

  await page.getByTestId('ribbon-mate-symmetric').click();
  await expect(page.getByTestId('mate-type-symmetric')).toBeChecked();
  await expect(page.getByTestId('mate-slot-3')).toBeVisible();
  await expect(page.getByTestId('mate-add')).toBeDisabled();

  await page.getByTestId('ribbon-mate-width').click();
  await expect(page.getByTestId('mate-type-width')).toBeChecked();
  await expect(page.getByTestId('mate-slot-3')).toBeVisible();
  await expect(page.getByTestId('mate-slot-4')).toBeVisible();
  await expect(page.getByTestId('mate-fraction')).toBeVisible();
  await expect(page.getByTestId('mate-add')).toBeDisabled();
});
