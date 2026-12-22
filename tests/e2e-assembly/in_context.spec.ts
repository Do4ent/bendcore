// A part in the context of the assembly in the page (stage B1a; docs/ui/ASSEMBLY_UI.md, docs/assembly/IN_CONTEXT.md).
// The housing (top face z = 20; the plate has holes at x = 25 and 75, the part stays between them) and the plate (underside at z = 50 after the move) are inserted; a new part 12 x 10
// is drawn on the top face of the housing up to the underside of the plate: its volume is 12 * 10 * 30. The plate moves
// up by 12: the tree shows the stale icon, "Rebuild" gives 12 * 10 * 42. The part is opened in context (the other
// components are transparent), its link to the plate is frozen: moving the plate again does not change the part;
// undo returns the previous state.
import { expect, test } from '@playwright/test';
import type { Page } from '@playwright/test';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const fixture = (name: string) => path.join(root, 'tests/assembly-fixtures', name);

interface Entity {
  type: string;
  point: number[];
  direction?: number[];
}

async function pageState(page: Page) {
  return page.evaluate(async () => {
    await window.bendcoreAssembly!.idle();
    const s = window.bendcoreAssembly!.getState();
    return {
      status: s.status,
      error: s.error,
      occurrences: s.state?.occurrences ?? [],
      links: s.state?.externalLinks ?? [],
      context: s.state?.context ?? null,
      history: s.state?.history ?? null,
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

const volumeOf = async (page: Page) => Number(await page.getByTestId('context-volume').getAttribute('data-volume'));

test('new part up to a face of another component, stale link, rebuild, freeze, undo', async ({ page }) => {
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('insert-part-input').setInputFiles(fixture('block.json'));
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(1);
  await page.getByTestId('insert-part-input').setInputFiles(fixture('plate.json'));
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(2);
  const s0 = await pageState(page);
  const housing = s0.occurrences.find((o) => o.name === 'block')!;
  const plate = s0.occurrences.find((o) => o.name === 'plate')!;
  // The plate above the housing: its underside (z = 0 in the plate) at z = 50.
  await page.evaluate(([id]) => window.bendcoreAssembly!.moveComponent(id, [0, 0, 50]), [plate.id] as [number]);
  const top = (await faceIndex(page, housing.id, "e.type === 'plane' && e.direction[2] > 0.999 && Math.abs(e.point[2] - 20) < 1e-6"))[0];
  const under = (await faceIndex(page, plate.id, "e.type === 'plane' && e.direction[2] < -0.999"))[0];

  await page.getByTestId('tab-context').click();
  await expect(page.getByTestId('context-panel')).toBeVisible();
  await expect(page.getByTestId('context-create')).toBeDisabled();
  await clickFace(page, housing.id, top);
  await expect(page.getByTestId('context-pick-base-value')).not.toHaveText(/щёлкните|click a flat/);
  await page.getByTestId('context-upto-check').check();
  await page.getByTestId('context-pick-limit').click();
  await clickFace(page, plate.id, under);
  await page.getByTestId('context-width').fill('12');
  await page.getByTestId('context-height').fill('10');
  await expect(page.getByTestId('context-create')).toBeEnabled();
  await page.getByTestId('context-create').click();
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(3);
  let s = await pageState(page);
  expect(s.error).toBeNull();
  const made = s.occurrences.find((o) => o.id !== housing.id && o.id !== plate.id)!;
  expect(made.fixed).toBe(true);
  expect(s.links.length).toBe(2);
  expect(s.links.every((l) => l.state === 'current')).toBe(true);
  await expect(page.getByTestId(`link-state-${made.id}`)).toHaveAttribute('data-link-state', 'current');

  // Open the part in context: a bar, the other components transparent, the volume 12 * 10 * 30.
  await page.getByTestId(`component-${made.id}`).hover();
  await page.getByTestId(`edit-in-context-${made.id}`).click();
  await expect(page.getByTestId('context-bar')).toBeVisible();
  await expect(page.locator('[data-context-active]')).toHaveAttribute('data-context-active', String(made.id));
  await expect(page.getByTestId('context-editor')).toBeVisible();
  expect(await volumeOf(page)).toBeCloseTo(120 * 30, 3);
  await page.getByTestId('context-finish').click();
  await expect(page.getByTestId('context-bar')).toHaveCount(0);

  // The plate moves up by 12: the link is stale, the rebuild follows it.
  await page.evaluate(([id]) => window.bendcoreAssembly!.moveComponent(id, [0, 0, 62]), [plate.id] as [number]);
  await expect(page.getByTestId(`link-state-${made.id}`)).toHaveAttribute('data-link-state', 'stale');
  await page.getByTestId('context-rebuild').click();
  await expect(page.getByTestId(`link-state-${made.id}`)).toHaveAttribute('data-link-state', 'current');
  await page.getByTestId(`component-${made.id}`).hover();
  await page.getByTestId(`edit-in-context-${made.id}`).click();
  expect(await volumeOf(page)).toBeCloseTo(120 * 42, 3);

  // Freeze the link to the plate: the plate moves again, the part stays.
  const upTo = (await pageState(page)).context!.links.find((l) => l.sourceName.toLowerCase().includes('plate'))!;
  await page.getByTestId(`link-freeze-${upTo.reference}`).click();
  await expect(page.getByTestId(`context-link-${upTo.reference}`)).toHaveAttribute('data-link-state', 'frozen');
  await page.getByTestId('context-finish').click();
  await page.evaluate(([id]) => window.bendcoreAssembly!.moveComponent(id, [0, 0, 90]), [plate.id] as [number]);
  await expect(page.getByTestId(`link-state-${made.id}`)).toHaveAttribute('data-link-state', 'frozen');
  await expect(page.getByTestId('context-rebuild')).toBeDisabled();
  await page.getByTestId(`component-${made.id}`).hover();
  await page.getByTestId(`edit-in-context-${made.id}`).click();
  expect(await volumeOf(page)).toBeCloseTo(120 * 42, 3);

  // Break: the link keeps the last geometry. Undo (the page undoes the freeze) restores the link state.
  await page.getByTestId(`link-break-${upTo.reference}`).click();
  await expect(page.getByTestId(`context-link-${upTo.reference}`)).toHaveAttribute('data-link-state', 'broken');
  expect(await volumeOf(page)).toBeCloseTo(120 * 42, 3);
  await page.getByTestId('undo').click();
  await expect(page.getByTestId('context-bar')).toHaveCount(0);
  s = await pageState(page);
  expect(s.error).toBeNull();
  expect(s.links.find((l) => l.reference === upTo.reference)!.state).toBe('frozen');
});
