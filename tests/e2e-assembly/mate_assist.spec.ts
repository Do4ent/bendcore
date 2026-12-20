// Assisted mates of the assembly editor (docs/assembly/ASSEMBLY_LEVEL2_PLAN.md, stage A1b;
// docs/assembly/ASSEMBLY_DOCUMENT.md, section 18): the pair of picked elements is recognised
// (cylinder and bore -> concentric) with a preview and one undo step; Alt-drag of a face onto a face of
// another component mates the pair; a part inserted from the library with the mate reference "axis" goes
// to the same reference of the housing; mate folders and the mate search of the tree.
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
      folders: s.state?.mateFolders ?? [],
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

async function facePoint(page: Page, occ: number, face: number) {
  const pt = await page.evaluate(([o, f]) => window.bendcoreAssembly!.faceClientPoint([o], f), [occ, face]);
  expect(pt, `face ${face} of occurrence ${occ} is visible`).not.toBeNull();
  return pt!;
}

async function clickFace(page: Page, occ: number, face: number) {
  const pt = await facePoint(page, occ, face);
  await page.mouse.click(pt.x, pt.y);
}

async function ready(page: Page) {
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
}

async function insert(page: Page, file: string, count: number) {
  await page.getByTestId('insert-part-input').setInputFiles(fixture(file));
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(count);
}

test('automatic mate: the shaft side and the bore are recognised, previewed, applied and undone', async ({ page }) => {
  await ready(page);
  await insert(page, 'block.json', 1);
  await insert(page, 'shaft.json', 2);
  const occ = (await pageState(page)).occurrences;
  const block = occ.find((o) => o.name === 'block')!.id;
  const shaft = occ.find((o) => o.name === 'shaft')!.id;
  const [side] = await faceIndex(page, shaft, "e.type === 'cylinder' && Math.abs(e.radius - 10) < 1e-6");
  const [bore] = await faceIndex(page, block, "e.type === 'cylinder' && Math.abs(e.radius - 10) < 1e-6");
  await clickFace(page, shaft, side);
  await clickFace(page, block, bore);

  const box = page.getByTestId('mate-suggestion');
  await expect(box).toBeVisible();
  await expect(box).toHaveAttribute('data-kind', 'concentric');
  await page.getByTestId('mate-preview').click();
  await expect(page.getByTestId('mate-preview-state')).toBeVisible();
  expect((await pageState(page)).mates.length, 'the preview changes nothing in the document').toBe(0);
  await page.getByTestId('mate-apply-suggestion').click();
  await expect.poll(async () => (await pageState(page)).mates.length).toBe(1);
  const s = await pageState(page);
  expect(s.error).toBeNull();
  expect(s.mates[0].type).toBe('concentric');
  const placement = s.occurrences.find((o) => o.id === shaft)!.placement.position;
  expect(placement[0]).toBeCloseTo(40, 6);
  expect(placement[1]).toBeCloseTo(30, 6);

  await page.keyboard.press('Control+z');
  await expect.poll(async () => (await pageState(page)).mates.length).toBe(0);
});

test('Alt-drag of the shaft end onto the housing top mates the planes', async ({ page }) => {
  await ready(page);
  await insert(page, 'block.json', 1);
  await insert(page, 'shaft.json', 2);
  const occ = (await pageState(page)).occurrences;
  const block = occ.find((o) => o.name === 'block')!.id;
  const shaft = occ.find((o) => o.name === 'shaft')!.id;
  const [end] = await faceIndex(page, shaft, "e.type === 'plane' && e.direction[2] > 0.999");
  const [top] = await faceIndex(page, block, "e.type === 'plane' && e.direction[2] > 0.999 && Math.abs(e.point[2] - 20) < 1e-6");
  await page.getByTestId('mode-drag').check();
  const from = await facePoint(page, shaft, end);
  const to = await facePoint(page, block, top);
  await page.keyboard.down('Alt');
  await page.mouse.move(from.x, from.y);
  await page.mouse.down();
  for (let k = 1; k <= 8; ++k) await page.mouse.move(from.x + ((to.x - from.x) * k) / 8, from.y + ((to.y - from.y) * k) / 8, { steps: 2 });
  await page.evaluate(() => window.bendcoreAssembly!.idle());
  await page.mouse.up();
  await page.keyboard.up('Alt');
  await expect.poll(async () => (await pageState(page)).mates.length).toBe(1);
  const s = await pageState(page);
  expect(s.error).toBeNull();
  expect(s.mates[0].type).toBe('coincident');
  await expect(page.getByTestId('assist-note')).toBeVisible();
});

test('mate references: the library insert mates the shaft to the housing by the reference "axis"', async ({ page }) => {
  await ready(page);
  await insert(page, 'block_ref.json', 1);
  await insert(page, 'shaft_ref.json', 2);
  await expect.poll(async () => (await pageState(page)).mates.length).toBe(1);
  const s = await pageState(page);
  expect(s.error).toBeNull();
  expect(s.mates[0].type).toBe('concentric');
  expect(s.mates[0].name).toBe('axis');
  const shaft = s.occurrences.find((o) => o.name === 'shaft_ref')!;
  expect(shaft.placement.position[0]).toBeCloseTo(40, 6);
  expect(shaft.placement.position[1]).toBeCloseTo(30, 6);
  await page.keyboard.press('Control+z');
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(1);
  expect((await pageState(page)).mates.length).toBe(0);
});

test('mate folders and the mate search in the tree', async ({ page }) => {
  await ready(page);
  await insert(page, 'block_ref.json', 1);
  await insert(page, 'shaft_ref.json', 2);
  await expect.poll(async () => (await pageState(page)).mates.length).toBe(1);
  const mateId = (await pageState(page)).mates[0].id;

  await page.getByTestId('mate-folder-add').click();
  await expect.poll(async () => (await pageState(page)).folders.length).toBe(1);
  const folder = (await pageState(page)).folders[0].id;
  // The row actions show on hover.
  await page.getByTestId(`mate-${mateId}`).hover();
  await page.getByTestId(`mate-folder-select-${mateId}`).selectOption(String(folder));
  await expect.poll(async () => (await pageState(page)).folders[0].mates).toEqual([mateId]);
  await page.getByTestId(`mate-folder-${folder}`).hover();
  await page.getByTestId(`mate-folder-suppress-${folder}`).click();
  await expect.poll(async () => (await pageState(page)).mates[0].suppressed).toBe(true);
  await page.getByTestId(`mate-folder-suppress-${folder}`).click();
  await expect.poll(async () => (await pageState(page)).mates[0].suppressed).toBe(false);

  await page.getByTestId('mate-search').fill('zzz');
  await expect(page.getByTestId('mate-search-count')).toContainText('0');
  await expect(page.getByTestId(`mate-${mateId}`)).toHaveCount(0);
  await page.getByTestId('mate-search').fill('AXIS');
  await expect(page.getByTestId(`mate-${mateId}`)).toBeVisible();

  await page.getByTestId('mate-search').fill('');
  await page.getByTestId(`mate-folder-${folder}`).hover();
  await page.getByTestId(`mate-folder-remove-${folder}`).click();
  await expect.poll(async () => (await pageState(page)).folders.length).toBe(0);
  expect((await pageState(page)).mates.length, 'the mate stays when its folder goes').toBe(1);
});
