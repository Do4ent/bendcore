// Mechanical mates in the assembly editor (docs/assembly/SOLVER.md, section 2.2;
// docs/assembly/ASSEMBLY_LEVEL2_PLAN.md, stage A2): the ribbon group "Механические сопряжения"
// offers the types the picked pair allows; a screw mate is added from it with a pitch and a hand,
// dragging the shaft along the bore moves it by the pitch per turn (the turn follows the law
// dz = pitch * dtheta / 2 pi), undo removes the mate. Hinge and cam ask for their extra elements.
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


async function setup(page: Page) {
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('insert-part-input').setInputFiles(fixture('block.json'));
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(1);
  await page.getByTestId('insert-part-input').setInputFiles(fixture('shaft.json'));
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(2);
  const occ = (await pageState(page)).occurrences;
  const block = occ.find((o) => o.name === 'block')!.id;
  const shaft = occ.find((o) => o.name === 'shaft')!.id;
  const [side] = await faceIndex(page, shaft, "e.type === 'cylinder' && Math.abs(e.radius - 10) < 1e-6");
  const [bore] = await faceIndex(page, block, "e.type === 'cylinder' && Math.abs(e.radius - 10) < 1e-6");
  return { block, shaft, side, bore };
}

const zAngle = (q: number[]) => 2 * Math.atan2(q[2], q[3]);
const wrap = (a: number) => Math.atan2(Math.sin(a), Math.cos(a));

test('screw: added from the mechanical group, the drag follows the pitch law, undo removes it', async ({ page }) => {
  const { block, shaft, side, bore } = await setup(page);
  await clickFace(page, shaft, side);
  await clickFace(page, block, bore);
  await page.getByTestId('ribbon-tab-mates').click();
  await expect(page.getByTestId('ribbon-mate-screw')).toBeEnabled();
  await expect(page.getByTestId('ribbon-mate-path')).toBeDisabled();
  await page.getByTestId('ribbon-mate-screw').click();
  await expect(page.getByTestId('mate-type-screw')).toBeChecked();
  await page.getByTestId('mate-mech-value').fill('4');
  await page.getByTestId('mate-left-handed').check();
  await page.getByTestId('mate-add').click();
  await expect.poll(async () => (await pageState(page)).mates.length).toBe(1);
  let s = await pageState(page);
  expect(s.error).toBeNull();
  expect(s.mates[0].type).toBe('screw');
  expect(s.mates[0].value).toBeCloseTo(4, 9);
  expect(s.mates[0].leftHanded).toBe(true);

  const before = s.occurrences.find((o) => o.id === shaft)!.placement;
  const grab = [48, 30, before.position[2] + 60];
  await page.getByTestId('mode-drag').check();
  const from = await worldToClient(page, grab);
  await page.mouse.move(from.x, from.y);
  await page.mouse.down();
  for (let k = 1; k <= 10; ++k) {
    const c = await worldToClient(page, [grab[0], grab[1], grab[2] + (10 * k) / 10]);
    await page.mouse.move(c.x, c.y, { steps: 2 });
  }
  await page.evaluate(() => window.bendcoreAssembly!.idle());
  await page.mouse.up();
  await page.evaluate(() => window.bendcoreAssembly!.idle());
  s = await pageState(page);
  const after = s.occurrences.find((o) => o.id === shaft)!.placement;
  const dz = after.position[2] - before.position[2];
  expect(Math.abs(dz)).toBeGreaterThan(1);
  // Left-handed: moving along +z turns clockwise (about +z); the law dz = -pitch * dtheta / 2 pi.
  const dtheta = wrap(zAngle(after.rotation) - zAngle(before.rotation));
  expect(dtheta).toBeCloseTo((-2 * Math.PI * dz) / 4, 3);

  await page.keyboard.press('Control+z');
  await page.evaluate(() => window.bendcoreAssembly!.idle());
  await page.keyboard.press('Control+z');
  await expect.poll(async () => (await pageState(page)).mates.length).toBe(0);
});

test('hinge and cam ask for their extra elements', async ({ page }) => {
  const { block, shaft, side, bore } = await setup(page);
  await clickFace(page, shaft, side);
  await clickFace(page, block, bore);
  await page.getByTestId('ribbon-tab-mates').click();
  await page.getByTestId('ribbon-mate-hinge').click();
  await expect(page.getByTestId('mate-type-hinge')).toBeChecked();
  await expect(page.getByTestId('mate-slot-3')).toBeVisible();
  await expect(page.getByTestId('mate-slot-4')).toBeVisible();
  await expect(page.getByTestId('mate-hinge-limited')).toBeVisible();
  await expect(page.getByTestId('mate-add')).toBeDisabled();

  await page.getByTestId('ribbon-mate-rack-pinion').click();
  await expect(page.getByTestId('mate-type-rack-pinion')).toBeChecked();
  await expect(page.getByTestId('mate-mech-value')).toBeVisible();
  await expect(page.getByTestId('mate-add')).toBeEnabled();
});
