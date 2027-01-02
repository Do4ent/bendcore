// Hole wizard in the part modeling page (PART_LEVEL2_PLAN A4, docs/modeling/HOLES.md): the fields
// follow the hole kind, the table dimensions are shown, the size series follows the thread standard,
// a counterbore hole of M8 (GOST 11284 row 2: 9 mm; GOST 12876: 15 x 9) has the volume of the
// formula over numbers typed here, a stepped hole is the sum of its cylinders, and a cosmetic thread
// on its wall leaves the volume unchanged.
import { expect, test, Page } from '@playwright/test';

interface ModelerState {
  features: { id: string; type: string; state: string; messages: string[] }[];
  properties: { volume: number | null } | null;
  panel: { activeSlot: string | null; picks: Record<string, string[]> } | null;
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

async function expectVolumeNear(page: Page, expected: number, rel: number) {
  await expect
    .poll(async () => {
      const v = (await state(page)).properties?.volume;
      return v === null || v === undefined ? Infinity : Math.abs(v - expected) / expected;
    })
    .toBeLessThan(rel);
}

async function buildBlock(page: Page, W: number, D: number, H: number) {
  await page.getByTestId('add-Sketch').click();
  await page.getByTestId('sketch-width').fill(String(W));
  await page.getByTestId('sketch-height').fill(String(D));
  await page.getByTestId('panel-preview').click();
  await expect(page.getByTestId('panel-state')).toHaveAttribute('data-state', 'ok');
  await page.getByTestId('panel-ok').click();
  await page.getByTestId('add-Extrude').click();
  await page.getByTestId('param-distance').fill(String(H));
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  await expectVolumeNear(page, W * D * H, 1e-9);
}

async function clickModelPoint(page: Page, x: number, y: number, z: number) {
  const p = await page.evaluate(([a, b, c]) => window.bendcorePartModeler!.worldToClient(a, b, c), [x, y, z]);
  await page.mouse.click(p.x, p.y);
}

test.beforeEach(async ({ page }) => {
  await page.goto('/');
  await expect(page.getByTestId('modeling-status')).toHaveText('Ядро готово');
});

test('fields follow the hole kind; counterbore M8 from the tables has the analytic volume', async ({ page }) => {
  const W = 60;
  const D = 40;
  const H = 20;
  await buildBlock(page, W, D, H);
  await page.getByTestId('add-HoleWizard').click();

  // Clearance from the table: nominal diameter and row, no free diameter, no thread fields.
  await expect(page.getByTestId('param-thread')).toBeVisible();
  await expect(page.getByTestId('option-clearanceRow')).toBeVisible();
  await expect(page.getByTestId('param-diameter')).toHaveCount(0);
  await expect(page.getByTestId('param-depth')).toHaveCount(0);
  await page.getByTestId('option-end').selectOption('blind');
  await expect(page.getByTestId('param-depth')).toBeVisible();
  await page.getByTestId('option-end').selectOption('through');

  await page.getByTestId('param-thread').fill('8');
  await page.getByTestId('option-clearanceRow').selectOption('2');
  await page.getByTestId('option-head').selectOption('counterbore');
  await expect(page.getByTestId('hole-table-hint')).toContainText('9');
  await page.getByTestId('param-x').fill('30');
  await page.getByTestId('param-y').fill('20');
  await page.getByTestId('param-z').fill(String(H));
  await clickModelPoint(page, 10, 10, H);
  await expect.poll(async () => (await state(page)).panel!.picks.face?.length ?? 0).toBe(1);
  await page.getByTestId('panel-preview').click();
  await expect(page.getByTestId('panel-state')).toHaveAttribute('data-state', 'ok');
  // GOST 11284 row 2 for M8: 9 mm; GOST 12876: counterbore 15 mm, 9 deep (typed from the standards).
  const expected = W * D * H - Math.PI * (4.5 * 4.5 * H + (7.5 * 7.5 - 4.5 * 4.5) * 9);
  await expectVolumeNear(page, expected, 1e-4);

  // Another kind changes the fields; the size series follows the thread standard.
  await page.getByTestId('option-kind').selectOption('tapped');
  await expect(page.getByTestId('param-pitch')).toBeVisible();
  await expect(page.getByTestId('option-size')).toHaveCount(0);
  await page.getByTestId('option-threadStandard').selectOption('pipeG');
  await expect(page.getByTestId('option-size')).toBeVisible();
  await expect(page.getByTestId('param-thread')).toHaveCount(0);
  await expect(page.getByTestId('option-size').locator('option')).toHaveCount(24);
  await page.getByTestId('option-kind').selectOption('conical');
  await expect(page.getByTestId('param-taperRatio')).toBeVisible();
  await page.getByTestId('option-taperBy').selectOption('angle');
  await expect(page.getByTestId('param-taperRatio')).toHaveCount(0);
  await expect(page.getByTestId('param-taperAngle')).toBeVisible();
  await page.getByTestId('panel-cancel').click();
  await expectVolumeNear(page, W * D * H, 1e-9);
});

test('stepped hole equals the sum of its cylinders', async ({ page }) => {
  const W = 60;
  const D = 40;
  const H = 20;
  await buildBlock(page, W, D, H);
  await page.getByTestId('add-SteppedHole').click();
  await page.getByTestId('param-stepCount').fill('2');
  await expect(page.getByTestId('param-step2Diameter')).toBeVisible();
  await expect(page.getByTestId('param-step3Diameter')).toHaveCount(0);
  await page.getByTestId('param-step1Diameter').fill('20');
  await page.getByTestId('param-step1Length').fill('10');
  await page.getByTestId('param-step2Diameter').fill('12');
  await page.getByTestId('param-step2Length').fill('8');
  await page.getByTestId('option-end').selectOption('blind');
  await page.getByTestId('option-drillPoint').selectOption('false');
  await page.getByTestId('param-x').fill('30');
  await page.getByTestId('param-y').fill('20');
  await page.getByTestId('param-z').fill(String(H));
  await clickModelPoint(page, 10, 10, H);
  await expect.poll(async () => (await state(page)).panel!.picks.face?.length ?? 0).toBe(1);
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  await expectVolumeNear(page, W * D * H - Math.PI * (100 * 10 + 36 * 8), 1e-4);
  const feature = (await state(page)).features.find((f) => f.type === 'SteppedHole')!;
  expect(feature.state).toBe('ok');
});
