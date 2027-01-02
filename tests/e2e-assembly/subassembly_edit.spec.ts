// Editing a subassembly in place in the assembly page (docs/ui/ASSEMBLY_UI.md, "Правка подсборки на месте").
// The housing and the shaft are mated by a concentric mate and saved as a subassembly file; a new
// document takes the file. "Edit" in the tree opens the subassembly (the breadcrumb bar shows the
// path), the shaft is suppressed in it, "Finish" writes it back; saving the assembly downloads the
// subassembly file with the edit as well. A second version of the file inserted under the same
// name is the change in another instance: the page offers to reload it.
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


test('edit a subassembly in place, save its file, reload a changed file', async ({ page }) => {
  await ready(page);
  const unit = await buildUnitFile(page);
  await page.getByRole('button', { name: 'Новая' }).click();
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(0);
  await page.getByTestId('insert-subassembly-input').setInputFiles({ name: 'unit.json', mimeType: 'application/json', buffer: unit });
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(1);
  const unitId = (await pageState(page)).occurrences[0].id;

  // Open the subassembly: the document of the page is the unit now.
  await page.getByTestId(`component-${unitId}`).hover();
  await page.getByTestId(`edit-in-place-${unitId}`).click();
  await expect(page.getByTestId('edit-bar')).toBeVisible();
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(2);
  const inner = (await pageState(page)).occurrences;
  const shaft = inner.find((o) => o.name === 'shaft')!;
  await page.getByTestId(`component-${shaft.id}`).hover();
  await page.getByTestId(`component-${shaft.id}`).getByRole('button', { name: /Подавить|Suppress/ }).first().click();
  await expect.poll(async () => (await pageState(page)).occurrences.find((o) => o.id === shaft.id)!.suppressed).toBe(true);

  // Undo and redo work on the subassembly document.
  await page.getByTestId('undo').click();
  await expect.poll(async () => (await pageState(page)).occurrences.find((o) => o.id === shaft.id)!.suppressed).toBe(false);
  await page.getByTestId('redo').click();
  await expect.poll(async () => (await pageState(page)).occurrences.find((o) => o.id === shaft.id)!.suppressed).toBe(true);

  await page.getByTestId('finish-edit').click();
  await expect(page.getByTestId('edit-bar')).toHaveCount(0);
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(1);

  // Saving the assembly downloads the subassembly file with the edit.
  const downloads: { name: string; text: string }[] = [];
  page.on('download', async (d) => {
    const file = await d.path();
    downloads.push({ name: d.suggestedFilename(), text: fs.readFileSync(file!, 'utf8') });
  });
  await page.getByTestId('save').click();
  await expect.poll(() => downloads.length).toBe(2);
  const unitFile = downloads.find((d) => d.name === 'unit.json')!;
  expect(unitFile).toBeTruthy();
  expect(unitFile.text).toContain('"suppressed": true');
  expect(unitFile.text).not.toBe(unit.toString('utf8'));

  // The unit file changed elsewhere: registered again under the same name, it is offered for reload.
  await page.getByTestId('insert-subassembly-input').setInputFiles({ name: 'unit.json', mimeType: 'application/json', buffer: unit });
  await expect(page.getByTestId('external-changes')).toBeVisible();
  await page.locator('[data-testid^="reload-"]').first().click();
  await expect(page.getByTestId('external-changes')).toHaveCount(0);
  expect((await pageState(page)).error).toBeNull();
});
