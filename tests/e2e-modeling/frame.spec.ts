// Frames (PART_LEVEL2_PLAN C2a, docs/modeling/FRAMES.md): a 3D rectangle L x H, the frame of angles GOST 8509 with
// mitred corners, the cut list (2 positions x 2 members, lengths, 45 degrees), the CSV file, and the rebuild after a change of the size.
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

test('frame along a 3D rectangle: cut list of two positions with two members each, 45 degrees, CSV; a new size rebuilds the mass', async ({ page }) => {
  await drawRectangle(page);
  const sketch = (await state(page)).features.filter((f) => f.type === 'Sketch3D').pop()!;

  await page.getByTestId('add-Frame').click();
  await page.getByTestId('link-path').selectOption(sketch.id);
  await page.getByTestId('option-standard').selectOption('GOST 8509');
  await page.getByTestId('option-designation').selectOption('50x50x5');
  await page.getByTestId('option-joint').selectOption('miter');
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  await expect.poll(async () => (await state(page)).features.find((f) => f.type === 'Frame')?.state).toBe('ok');

  await page.getByTestId('ribbon-frame-cutlist').click();
  await expect(page.getByTestId('cutlist-panel')).toBeVisible();
  await expect(page.locator('[data-testid^="cutlist-row-"]')).toHaveCount(2);
  // Identical members are one position: two rows of two members each (four bodies).
  const lengths: number[] = [];
  for (let i = 1; i <= 2; i++) {
    expect(await page.getByTestId(`cutlist-quantity-${i}`).innerText()).toBe('2');
    lengths.push(Number((await page.getByTestId(`cutlist-length-${i}`).innerText()).replace(/[^\d.,-]/g, '').replace(',', '.')));
    for (const a of ['angle1', 'angle2']) {
      expect(Number((await page.getByTestId(`cutlist-${a}-${i}`).innerText()).replace(/[^\d.,-]/g, '').replace(',', '.'))).toBeCloseTo(45, 1);
    }
  }
  // Outer lengths of the mitred members: longer than the axes by the same overhang at both ends of each member, so
  // the difference of the two positions is L - H (the overhang depends on the profile and is checked natively).
  const [short, long] = [...lengths].sort((a, b) => a - b);
  expect(short).toBeGreaterThan(H);
  expect(Math.abs(long - short - (L - H))).toBeLessThan(0.5);

  const download = page.waitForEvent('download');
  await page.getByTestId('cutlist-export').click();
  const csv = fs.readFileSync((await (await download).path())!, 'utf8');
  expect(csv).toContain('50x50x5');
  const rows = csv.replace('\uFEFF', '').trim().split(/\r?\n/).slice(1).map((r) => r.split(','));
  expect(rows).toHaveLength(2);
  expect(rows.map((r) => Number(r[3])).sort((a, b) => a - b)).toEqual([short, long].map((v) => expect.closeTo(v, 1)));
  expect(rows.every((r) => Number(r[4]) === 45 && Number(r[5]) === 45 && r[6] === '2')).toBe(true);

  // Mass of the frame: the mass of a metre of the table times the length of the members (1 %).
  const volume = async () => (await state(page)).properties!.volume as number;
  await expect.poll(volume).toBeGreaterThan(0);
  const centre = 2 * (L + H);
  const massOf = (v: number) => (v * 1e-9 * DENSITY);
  expect(Math.abs(massOf(await volume()) / (TABLE_MASS['50x50x5'] * (centre / 1000)) - 1)).toBeLessThan(0.05);
  const before = await volume();

  // A different size of the angle rebuilds the part: the mass follows the table mass of a metre.
  const frameId = (await state(page)).features.find((f) => f.type === 'Frame')!.id;
  await page.getByTestId(`tree-menu-${frameId}`).click();
  await page.getByTestId('action-edit').click();
  await page.getByTestId('option-designation').selectOption('63x63x5');
  await page.getByTestId('panel-ok').click();
  await expect.poll(async () => Math.round(await volume())).not.toBe(Math.round(before));
  const after = await volume();
  expect(Math.abs(after / before / (TABLE_MASS['63x63x5'] / TABLE_MASS['50x50x5']) - 1)).toBeLessThan(0.01);
});
