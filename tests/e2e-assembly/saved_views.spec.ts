// Saved sections and measurements of an assembly (docs/ui/ASSEMBLY_UI.md, "Сохранённые сечения и
// измерения"). The housing (80 x 60 x 20, bore D20 at (40, 30)) and the shaft (D20 x 60) are
// inserted side by side; the distance between the shaft top and the housing top is saved (by the
// formula, the gap in X and the 40 mm of height), then the mates move the shaft into the bore:
// the saved value follows (0, the faces are flush) and undo brings the first value back. The file
// keeps the measurement and the section; a file whose measurement refers to a component that is
// not in it opens with a dangling measurement and its reason.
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
      sections: s.state?.sections ?? [],
      measurements: s.state?.measurements ?? [],
      shownMeasureId: s.shownMeasureId,
      tools: s.tools,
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

async function insertParts(page: Page) {
  await page.getByTestId('insert-part-input').setInputFiles(fixture('block.json'));
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(1);
  await page.getByTestId('insert-part-input').setInputFiles(fixture('shaft.json'));
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(2);
  const s = await pageState(page);
  return { block: s.occurrences.find((o) => o.name === 'block')!, shaft: s.occurrences.find((o) => o.name === 'shaft')! };
}

test('saved measurement follows the mates; section and measurement are in the file', async ({ page }) => {
  await ready(page);
  const { block, shaft } = await insertParts(page);
  const shaftTop = (await faceIndex(page, shaft.id, "e.type === 'plane' && e.direction[2] > 0.999"))[0];
  const housingTop = (await faceIndex(page, block.id, "e.type === 'plane' && e.direction[2] > 0.999 && Math.abs(e.point[2] - 20) < 1e-6"))[0];

  // Distance between the shaft top (z = 60) and the housing top (z = 20): the disc is 100 - 80 = 20
  // mm beside the housing face in X (shaft inserted at x = 110, radius 10) and 40 mm above it.
  const gap = shaft.placement.position[0] - 10 - 80;
  await page.getByTestId('measure-toggle').click();
  await clickFace(page, shaft.id, shaftTop);
  await clickFace(page, block.id, housingTop);
  await expect.poll(async () => (await pageState(page)).tools.result?.value ?? -1).toBeCloseTo(Math.hypot(gap, 40), 6);
  await page.getByTestId('saved-measure-save').click();
  await expect.poll(async () => (await pageState(page)).measurements.length).toBe(1);
  let s = await pageState(page);
  expect(s.error).toBeNull();
  expect(s.measurements[0]).toMatchObject({ type: 'distance', unit: 'mm', dangling: false });
  expect(s.measurements[0].value).toBeCloseTo(Math.hypot(gap, 40), 6);
  // The element is saved by its name in the part's element map, not by an index.
  expect(s.measurements[0].a.name).toBeTruthy();
  expect(s.measurements[0].a.index).toBeUndefined();
  await page.getByTestId('saved-measure-label').fill('Top gap');
  await page.getByTestId('saved-measure-label').blur();
  await expect.poll(async () => (await pageState(page)).measurements[0].label).toBe('Top gap');

  // The mates put the shaft into the bore, flush with the top: the value follows to 0.
  const [shaftSide] = await faceIndex(page, shaft.id, "e.type === 'cylinder' && Math.abs(e.radius - 10) < 1e-6");
  const [bore] = await faceIndex(page, block.id, "e.type === 'cylinder' && Math.abs(e.radius - 10) < 1e-6");
  await clickFace(page, shaft.id, shaftSide);
  await clickFace(page, block.id, bore);
  await expect(page.getByTestId('mate-type-concentric')).toBeChecked();
  await page.getByTestId('mate-add').click();
  await expect.poll(async () => (await pageState(page)).mates.length).toBe(1);
  await clickFace(page, shaft.id, shaftTop);
  await clickFace(page, block.id, housingTop);
  await expect(page.getByTestId('mate-type-coincident')).toBeChecked();
  await page.getByTestId('mate-add').click();
  await expect.poll(async () => (await pageState(page)).mates.length).toBe(2);
  await expect.poll(async () => (await pageState(page)).measurements[0].value).toBeCloseTo(0, 6);
  await expect(page.getByTestId('saved-measure-value')).toHaveText('0 mm');
  expect((await pageState(page)).measurements[0].dangling).toBe(false);

  // Undo of the two mates returns the first value, redo the second.
  await page.getByTestId('undo').click();
  await page.getByTestId('undo').click();
  await expect.poll(async () => (await pageState(page)).mates.length).toBe(0);
  await expect.poll(async () => (await pageState(page)).measurements[0].value).toBeCloseTo(Math.hypot(gap, 40), 6);
  await page.getByTestId('redo').click();
  await page.getByTestId('redo').click();
  await expect.poll(async () => (await pageState(page)).mates.length).toBe(2);
  await expect.poll(async () => (await pageState(page)).measurements[0].value).toBeCloseTo(0, 6);

  // A section by the plane z = 10 (through the housing and the shaft): saved, renamed, moved to 12.5.
  await page.getByTestId('section-toggle').click();
  await page.getByTestId('section-axis').selectOption('Z');
  await page.getByTestId('section-slider').fill('500');
  await page.getByTestId('saved-section-save').click();
  await expect.poll(async () => (await pageState(page)).sections.length).toBe(1);
  expect((await pageState(page)).sections[0]).toMatchObject({ plane: 'Z', flip: false, visible: true });
  await expect(page.getByTestId('assembly-viewport')).toHaveAttribute('data-clipped', 'true');
  await page.getByTestId('saved-section-name').fill('Mid plane');
  await page.getByTestId('saved-section-name').blur();
  await page.getByTestId('saved-section-offset').fill('12.5');
  await page.getByTestId('saved-section-offset').blur();
  await expect.poll(async () => (await pageState(page)).sections[0].offset).toBeCloseTo(12.5, 9);
  expect((await pageState(page)).sections[0].name).toBe('Mid plane');
  // The section is the saved plane: the area is of the plane z = 12.5 (housing minus the bore and holes, the shaft).
  const boreArea = Math.PI * 10 * 10;
  const holeArea = Math.PI * 5.5 * 5.5;
  await expect.poll(async () => (await pageState(page)).tools.sectionArea, { timeout: 30_000 }).toBeCloseTo(80 * 60 - boreArea - 2 * holeArea + boreArea, 3);

  // The file keeps both; opened again after "New", they are back.
  const [download] = await Promise.all([page.waitForEvent('download'), page.getByTestId('save').click()]);
  const file = (await download.path())!;
  const json = JSON.parse(fs.readFileSync(file, 'utf8'));
  expect(json.version).toBeGreaterThanOrEqual(8);
  expect(json.sections).toHaveLength(1);
  expect(json.sections[0]).toMatchObject({ name: 'Mid plane', plane: 'Z', offset: 12.5, visible: true });
  expect(json.measurements).toHaveLength(1);
  expect(json.measurements[0]).toMatchObject({ label: 'Top gap', type: 'distance' });

  await page.getByRole('button', { name: 'Новая' }).click();
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(0);
  expect((await pageState(page)).measurements).toEqual([]);
  await page.getByTestId('open-input').setInputFiles({ name: 'unit.json', mimeType: 'application/json', buffer: fs.readFileSync(file) });
  await expect.poll(async () => (await pageState(page)).measurements.length).toBe(1);
  s = await pageState(page);
  expect(s.measurements[0]).toMatchObject({ label: 'Top gap', dangling: false });
  expect(s.measurements[0].value).toBeCloseTo(0, 6);
  expect(s.sections[0]).toMatchObject({ name: 'Mid plane', plane: 'Z', visible: true });
  await expect(page.getByTestId('assembly-viewport')).toHaveAttribute('data-clipped', 'true');

  // Turn the section off, delete both: the lists are empty, each step is undoable.
  await page.getByTestId('saved-section-visible').click();
  await expect(page.getByTestId('assembly-viewport')).toHaveAttribute('data-clipped', 'false');
  await page.getByTestId('saved-section-remove').click();
  await expect.poll(async () => (await pageState(page)).sections.length).toBe(0);
  await page.getByTestId('saved-measure-remove').click();
  await expect.poll(async () => (await pageState(page)).measurements.length).toBe(0);
  await page.getByTestId('undo').click();
  await expect.poll(async () => (await pageState(page)).measurements.length).toBe(1);
});

test('a measurement of a component that is not in the file opens dangling with the reason', async ({ page }) => {
  await ready(page);
  const { block, shaft } = await insertParts(page);
  const shaftTop = (await faceIndex(page, shaft.id, "e.type === 'plane' && e.direction[2] > 0.999"))[0];
  const housingTop = (await faceIndex(page, block.id, "e.type === 'plane' && e.direction[2] > 0.999 && Math.abs(e.point[2] - 20) < 1e-6"))[0];
  await page.getByTestId('measure-toggle').click();
  await clickFace(page, shaft.id, shaftTop);
  await clickFace(page, block.id, housingTop);
  await expect.poll(async () => (await pageState(page)).tools.result).not.toBeNull();
  await page.getByTestId('saved-measure-save').click();
  await expect.poll(async () => (await pageState(page)).measurements.length).toBe(1);
  const value = (await pageState(page)).measurements[0].value;

  const [download] = await Promise.all([page.waitForEvent('download'), page.getByTestId('save').click()]);
  const json = JSON.parse(fs.readFileSync((await download.path())!, 'utf8'));
  // The second element's component is not in the file (it was removed elsewhere).
  json.measurements[0].b.path = [987654];
  await page.getByRole('button', { name: 'Новая' }).click();
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(0);
  await page.getByTestId('open-input').setInputFiles({ name: 'broken.json', mimeType: 'application/json', buffer: Buffer.from(JSON.stringify(json)) });
  await expect.poll(async () => (await pageState(page)).measurements.length).toBe(1);
  const s = await pageState(page);
  expect(s.error).toBeNull();
  expect(s.measurements[0].dangling).toBe(true);
  expect(s.measurements[0].reason).not.toBe('');
  expect(s.measurements[0].value).toBeCloseTo(value, 6);
  await expect(page.getByTestId('saved-measure-reason')).toBeVisible();
  await expect(page.getByTestId('saved-measure-show')).toBeDisabled();
});
