// Adaptive parts and cycles in the page (stage B1b; docs/ui/ASSEMBLY_UI.md, docs/assembly/IN_CONTEXT.md).
// The housing (top face z = 20) and a fixed plate (underside z = 50) are inserted; a round rod of diameter 8 is drawn on
// the top face of the housing, its length becomes the variable L, marked "adaptive" in the panel; the rod top is mated
// to the plate underside. "Solve adaptive parameters": L = 30, the tree shows the adaptive icon, the volume is
// pi 4^2 30. The plate moves up by 9, "Rebuild": L = 39. A link of the plate to the rod closes a cycle: the page shows
// the chain. Run with ASSEMBLY_PAGE_PORT=3254.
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
      definitions: s.state?.definitions ?? [],
      context: s.state?.context ?? null,
      cycle: s.state?.dependencyCycle ?? null,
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

const volumeOf = async (page: Page) => Number(await page.getByTestId('context-volume').getAttribute('data-volume'));

test('adaptive rod between a housing and a plate, follows the plate, cycle chain', async ({ page }) => {
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('insert-part-input').setInputFiles(fixture('block.json'));
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(1);
  await page.getByTestId('insert-part-input').setInputFiles(fixture('plate.json'));
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(2);
  const s0 = await pageState(page);
  const housing = s0.occurrences.find((o) => o.name === 'block')!;
  const plate = s0.occurrences.find((o) => o.name === 'plate')!;
  await page.evaluate(([h, p]) => window.bendcoreAssembly!.fixComponent(h).then(() => window.bendcoreAssembly!.fixComponent(p)), [housing.id, plate.id] as [number, number]);
  await page.evaluate(([id]) => window.bendcoreAssembly!.moveComponent(id, [0, 0, 50]), [plate.id] as [number]);
  const top = (await faceIndex(page, housing.id, "e.type === 'plane' && e.direction[2] > 0.999 && Math.abs(e.point[2] - 20) < 1e-6"))[0];
  const under = (await faceIndex(page, plate.id, "e.type === 'plane' && e.direction[2] < -0.999"))[0];

  // The rod on the top face of the housing: a circle of diameter 8, 10 long.
  await page.getByTestId('tab-context').click();
  await page.evaluate(([o, f]) => window.bendcoreAssembly!.pickFace([o], f), [housing.id, top]);
  await page.getByTestId('context-profile').selectOption('circle');
  await page.getByTestId('context-width').fill('8');
  await page.getByTestId('context-distance').fill('10');
  await page.getByTestId('context-name').fill('Rod');
  await page.getByTestId('context-create').click();
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(3);
  const rod = (await pageState(page)).occurrences.find((o) => o.name === 'Rod')!;

  // Edit in context: the variable L = 10 drives the length, and it is adaptive.
  await page.getByTestId(`component-${rod.id}`).hover();
  await page.getByTestId(`edit-in-context-${rod.id}`).click();
  await expect(page.getByTestId('context-editor')).toBeVisible();
  await page.getByTestId('context-var-name').fill('L');
  await page.getByTestId('context-var-value').fill('10');
  await page.getByTestId('context-var-add').click();
  await expect(page.getByTestId('context-variable-L')).toBeVisible();
  await page.getByTestId('context-var-bind-L').click();
  await expect(page.getByTestId('context-variable-L')).toBeVisible();
  // The box is controlled by the document: it changes when the worker answers, not on the click itself.
  await page.getByTestId('context-adaptive-L').click();
  await expect(page.getByTestId('context-adaptive-L')).toBeChecked();
  await expect(page.getByTestId('context-variable-L')).toHaveAttribute('data-adaptive', 'true');
  await page.getByTestId('context-adaptive-min-L').fill('1');
  await page.getByTestId('context-adaptive-min-L').blur();
  await page.getByTestId('context-adaptive-max-L').fill('500');
  await page.getByTestId('context-adaptive-max-L').blur();
  await expect(page.getByTestId('context-variable-L')).toHaveAttribute('data-adaptive', 'true');
  expect(await volumeOf(page)).toBeCloseTo(Math.PI * 16 * 10, 2);
  await page.getByTestId('context-finish').click();
  await expect(page.getByTestId('context-bar')).toHaveCount(0);
  await expect(page.getByTestId(`adaptive-${rod.id}`)).toHaveAttribute('data-adaptive', 'L');

  // The rod top (z = 30) is mated to the plate underside: the adaptive length makes the mate possible.
  const rodTop = (await faceIndex(page, rod.id, "e.type === 'plane' && e.direction[2] > 0.999 && Math.abs(e.point[2] - 30) < 1e-6"))[0];
  await page.evaluate(
    ([r, p, a, b]) =>
      window.bendcoreAssembly!.addMate({
        type: 'coincident',
        a: { path: [r], kind: 'face', index: a },
        b: { path: [p], kind: 'face', index: b },
        alignment: 'anti-aligned',
      }),
    [rod.id, plate.id, rodTop, under] as [number, number, number, number],
  );
  await page.getByTestId('tab-context').click();
  await expect(page.getByTestId(`adaptive-part-${(await pageState(page)).definitions.find((d) => d.name === 'Rod')!.id}`)).toBeVisible();
  await page.getByTestId('context-solve-adaptive').click();
  await expect.poll(async () => (await pageState(page)).definitions.find((d) => d.name === 'Rod')!.adaptive![0]!.value).toBeCloseTo(30, 5);
  await page.getByTestId(`component-${rod.id}`).hover();
  await page.getByTestId(`edit-in-context-${rod.id}`).click();
  expect(await volumeOf(page)).toBeCloseTo(Math.PI * 16 * 30, 2);
  await page.getByTestId('context-finish').click();

  // The plate moves up by 9: the rebuild gives L = 39.
  await page.evaluate(([id]) => window.bendcoreAssembly!.moveComponent(id, [0, 0, 59]), [plate.id] as [number]);
  await page.getByTestId('context-rebuild').click();
  await expect.poll(async () => (await pageState(page)).definitions.find((d) => d.name === 'Rod')!.adaptive![0]!.value).toBeCloseTo(39, 5);
  await page.getByTestId(`component-${rod.id}`).hover();
  await page.getByTestId(`edit-in-context-${rod.id}`).click();
  expect(await volumeOf(page)).toBeCloseTo(Math.PI * 16 * 39, 2);

  // The plate takes a face of the rod it is mated to: the cycle is refused and the chain is in the message.
  await page.getByTestId('context-finish').click();
  await page.getByTestId(`component-${plate.id}`).hover();
  await page.getByTestId(`edit-in-context-${plate.id}`).click();
  await expect(page.getByTestId('context-editor')).toBeVisible();
  const rodTopNow = (await faceIndex(page, rod.id, "e.type === 'plane' && e.direction[2] > 0.999 && Math.abs(e.point[2] - 59) < 1e-6"))[0];
  await page.getByTestId('context-pick-link').click();
  await page.evaluate(([o, f]) => window.bendcoreAssembly!.pickFace([o], f), [rod.id, rodTopNow]);
  await page.getByTestId('context-add-face').click();
  await expect.poll(async () => (await pageState(page)).error?.message ?? '').toMatch(/dependency cycle: 'plate' -> 'Rod' -> 'plate'/);
  await expect(page.getByText(/Цикл зависимостей|[Dd]ependency cycle/).first()).toBeVisible();
  await page.getByTestId('context-finish').click();
});
