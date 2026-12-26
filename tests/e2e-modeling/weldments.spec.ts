// Weldments (PART_LEVEL2_PLAN C2b, docs/modeling/FRAMES.md sections 8 and 9): on a frame along a 3D rectangle - end caps on
// both ends of a member, a plate, a fillet seam round the plate and a cosmetic seam round a cap; the cut list shows the
// parts, the weld table the marks by GOST 2.312 and the lengths; a new profile rebuilds the seams (lengths = formulas).
import { expect, test, Page } from '@playwright/test';
import fs from 'fs';

interface ModelerState {
  features: { id: string; type: string; state: string; messages: string[] }[];
  properties: { volume: number | null } | null;
}
declare global {
  interface Window {
    bendcorePartModeler?: {
      getState(): ModelerState;
      idle(): Promise<void>;
      worldToClient(x: number, y: number, z: number): { x: number; y: number };
    };
  }
}

const state = (page: Page) =>
  page.evaluate(async () => {
    await window.bendcorePartModeler!.idle();
    return window.bendcorePartModeler!.getState();
  });
const viewport = (page: Page) => page.getByTestId('kernel-viewport');

const L = 1000;
const H = 600;
// Mass of a metre (kg/m) of the table and the density the checks use (docs/modeling/FRAMES.md).
const TABLE_MASS: Record<string, number> = { '50x50x5': 3.77, '63x63x5': 4.81 };
const DENSITY = 7850;

async function drawRectangle(page: Page) {
  await page.getByTestId('add-Sketch3D').click();
  await expect(page.getByTestId('sketch3d-editor')).toBeVisible();
  await page.getByTestId('sketch3d-snap-free').click();
  for (const p of [`0 0 0`, `${L} 0 0`, `${L} ${H} 0`, `0 ${H} 0`]) {
    await page.getByTestId('sketch3d-coords').fill(p);
    await page.getByTestId('sketch3d-coords').press('Enter');
  }
  await expect(viewport(page)).toHaveAttribute('data-sketch3d-curves', '3');
  // Closing: a click on the first point reuses it (wait for the framed view first).
  await expect(viewport(page)).toHaveAttribute('data-frames', /[1-9]/);
  const p0 = await page.evaluate(() => window.bendcorePartModeler!.worldToClient(0, 0, 0));
  await page.mouse.click(p0.x, p0.y);
  await expect(viewport(page)).toHaveAttribute('data-sketch3d-curves', '4');
  await page.getByTestId('sketch3d-ok').click();
  await expect(page.getByTestId('sketch3d-editor')).toHaveCount(0);
}

test.beforeEach(async ({ page }) => {
  await page.goto('/');
  await expect(page.getByTestId('modeling-status')).toHaveText('Ядро готово');
});


async function addNode(page: Page, type: string, links: Record<string, string>, options: Record<string, string>, params: Record<string, string>) {
  await page.getByTestId(`add-${type}`).click();
  for (const [k, v] of Object.entries(links)) await page.getByTestId(`link-${k}`).selectOption(v);
  for (const [k, v] of Object.entries(options)) {
    const el = page.getByTestId(`option-${k}`);
    if ((await el.evaluate((e) => e.tagName)) === 'SELECT') await el.selectOption(v);
    else await el.fill(v);
  }
  for (const [k, v] of Object.entries(params)) await page.getByTestId(`param-${k}`).fill(v);
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
}

const lastId = async (page: Page, type: string) => (await state(page)).features.filter((f) => f.type === type).pop()!.id;
const numberOf = async (page: Page, id: string) => Number((await page.getByTestId(id).innerText()).replace(/[^\d.,-]/g, '').replace(',', '.'));

test.beforeEach(async ({ page }) => {
  await page.goto('/');
  await expect(page.getByTestId('modeling-status')).toHaveText('Ядро готово');
});

test('caps, plate and welds on a frame: cut list parts, weld table with GOST marks, seams follow a new profile', async ({ page }) => {
  await drawRectangle(page);
  const sketch = await lastId(page, 'Sketch3D');
  await addNode(page, 'Frame', { path: sketch }, { standard: 'GOST 30245', designation: '40x40x3', joint: 'butt' }, {});
  const frame = await lastId(page, 'Frame');
  await addNode(page, 'EndCap', { frame }, { members: 'Pos1.1', end: 'both' }, { thickness: '5' });
  const cap = await lastId(page, 'EndCap');
  await addNode(page, 'Plate', { frame: cap }, { member: 'Pos1.1', face: '+y' }, { length: '100', width: '24', thickness: '4', offsetStart: '300' });
  const plate = await lastId(page, 'Plate');
  await addNode(page, 'Weld', { frame: plate }, { bodyA: 'Pos1.1', bodyB: 'Plt1', kind: 'fillet', standard: 'GOST 5264', designation: 'T1' }, { leg: '3' });
  const w1 = await lastId(page, 'Weld');
  await addNode(page, 'Weld', { frame: w1 }, { bodyA: 'Pos1.1', bodyB: 'Cap1', kind: 'cosmetic', standard: 'GOST 14771', designation: 'U4', contour: 'true' }, { leg: '4' });
  await expect.poll(async () => (await state(page)).features.filter((f) => ['EndCap', 'Plate', 'Weld'].includes(f.type)).map((f) => f.state)).toEqual(['ok', 'ok', 'ok', 'ok']);

  await page.getByTestId('ribbon-frame-cutlist').click();
  await expect(page.getByTestId('cutlist-panel')).toBeVisible();
  // The member rows (butt joints: the lengths differ, several positions), then the caps (one row of two) and the plate.
  const rows = page.locator('[data-testid^="cutlist-row-"]');
  await expect.poll(() => rows.count()).toBeGreaterThanOrEqual(4);
  const n = await rows.count();
  expect(await page.getByTestId(`cutlist-quantity-${n - 1}`).innerText()).toBe('2');
  expect(await page.getByTestId(`cutlist-row-${n - 1}`).innerText()).toContain('Заглушка');
  expect(await page.getByTestId(`cutlist-row-${n}`).innerText()).toContain('Накладка');

  // Weld table: the mark by GOST 2.312, the leg, the length of the seam round the plate 2(100 + 24).
  await expect(page.getByTestId('weld-table')).toBeVisible();
  await expect(page.getByTestId('weld-mark-W1')).toContainText('ГОСТ 5264-80-');
  expect(await numberOf(page, 'weld-leg-W1')).toBe(3);
  expect(await numberOf(page, 'weld-length-W1')).toBeCloseTo(248, 1);
  await expect(page.getByTestId('weld-mark-W2')).toContainText('ГОСТ 14771-76-');
  // The cosmetic seam round the cap of 40x40x3: 4 (40 - 2R) + 2 pi R with R = 2t = 6.
  const round = (b: number, t: number) => 4 * (b - 4 * t) + 2 * Math.PI * 2 * t;
  expect(await numberOf(page, 'weld-length-W2')).toBeCloseTo(round(40, 3), 1);

  const download = page.waitForEvent('download');
  await page.getByTestId('cutlist-export').click();
  const csv = fs.readFileSync((await (await download).path())!, 'utf8');
  expect(csv).toContain('EndCap');
  expect(csv).toContain('Plate');

  // A bigger profile rebuilds the seams: the seam round the cap follows the new outline, the plate seam does not change.
  await page.getByTestId(`tree-menu-${frame}`).click();
  await page.getByTestId('action-edit').click();
  await page.getByTestId('option-designation').selectOption('60x60x4');
  await page.getByTestId('panel-ok').click();
  await expect.poll(async () => (await state(page)).features.filter((f) => f.type === 'Weld').map((f) => f.state)).toEqual(['ok', 'ok']);
  await expect.poll(() => numberOf(page, 'weld-length-W2')).toBeCloseTo(round(60, 4), 1);
  expect(await numberOf(page, 'weld-length-W1')).toBeCloseTo(248, 1);
});

test('a gusset between two members: a leg and thickness give the volume a*b*t/2', async ({ page }) => {
  await drawRectangle(page);
  const sketch = await lastId(page, 'Sketch3D');
  await addNode(page, 'Frame', { path: sketch }, { standard: 'GOST 30245', designation: '40x40x3', joint: 'butt' }, {});
  const frame = await lastId(page, 'Frame');
  const volume = async () => (await state(page)).properties!.volume as number;
  await expect.poll(volume).toBeGreaterThan(0);
  const before = await volume();
  await addNode(page, 'Gusset', { frame }, { memberA: 'Pos1.1', memberB: 'Pos2.1', position: 'center' }, { legA: '100', legB: '80', thickness: '6' });
  await expect.poll(async () => (await state(page)).features.find((f) => f.type === 'Gusset')?.state).toBe('ok');
  // The gusset lies on the axes of the tubes and is partly inside their walls: the added volume is at most a*b*t/2.
  await expect.poll(async () => Math.round(await volume() - before)).toBeGreaterThan(0);
  expect((await volume()) - before).toBeLessThanOrEqual((100 * 80 * 6) / 2 + 1);
});
