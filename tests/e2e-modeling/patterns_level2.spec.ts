// Patterns of level 2 in the part modeling page (PART_LEVEL2_PLAN A5, docs/modeling/PATTERNS_LEVEL2.md): tables
// typed and imported from CSV, skip and mirror tables follow the mode, fill, variational and curve patterns
// have the volumes of formulas over numbers typed here.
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

const hole = (d: number, h: number) => (Math.PI * d * d * h) / 4;

// Plate 100 x 60 x 10 and a through hole d = 6 at (10, 10) as the seed of the patterns.
async function plateWithSeed(page: Page) {
  await buildBlock(page, 100, 60, 10);
  await page.getByTestId('add-HoleWizard').click();
  await page.getByTestId('option-kind').selectOption('plain');
  await page.getByTestId('param-diameter').fill('6');
  await page.getByTestId('param-x').fill('10');
  await page.getByTestId('param-y').fill('10');
  await page.getByTestId('param-z').fill('10');
  await clickModelPoint(page, 70, 40, 10);
  await expect.poll(async () => (await state(page)).panel!.picks.face?.length ?? 0).toBe(1);
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  await expectVolumeNear(page, 100 * 60 * 10 - hole(6, 10), 1e-6);
}

test('table pattern: rows typed and imported from CSV, skip and mirror tables follow the mode', async ({ page }) => {
  await plateWithSeed(page);
  await page.getByTestId('add-TablePattern').click();
  await expect(page.getByTestId('table-points')).toBeVisible();
  await expect(page.getByTestId('table-skip')).toBeVisible();
  await expect(page.getByTestId('table-mirrorList')).toHaveCount(0);
  await expect(page.getByTestId('param-count')).toHaveCount(0);
  await page.getByTestId('option-coordinates').selectOption('relative');
  await page.getByTestId('table-points-addrow').click();
  await page.getByTestId('table-points-addrow').click();
  await page.getByTestId('cell-points-0-x').fill('30');
  await page.getByTestId('cell-points-1-x').fill('60');
  await page.getByTestId('cell-points-1-y').fill('20');
  await page.getByTestId('panel-preview').click();
  await expect(page.getByTestId('panel-state')).toHaveAttribute('data-state', 'ok');
  await expectVolumeNear(page, 100 * 60 * 10 - 3 * hole(6, 10), 1e-6);

  // Mirror mode shows its list; an instance number in the skip table drops that instance.
  await page.getByTestId('option-mirror').selectOption('listed');
  await expect(page.getByTestId('table-mirrorList')).toBeVisible();
  await expect(page.getByTestId('option-mirrorAxis')).toBeVisible();
  await page.getByTestId('option-mirror').selectOption('none');
  await expect(page.getByTestId('table-mirrorList')).toHaveCount(0);
  await page.getByTestId('table-skip-addrow').click();
  await page.getByTestId('cell-skip-0-index').fill('1');
  await page.getByTestId('panel-preview').click();
  await expect(page.getByTestId('panel-state')).toHaveAttribute('data-state', 'ok');
  await expectVolumeNear(page, 100 * 60 * 10 - 2 * hole(6, 10), 1e-6);

  // CSV with a header, semicolons and a decimal comma replaces the rows; a broken file is diagnosed.
  await page.getByTestId('table-points-file').setInputFiles({ name: 'points.csv', mimeType: 'text/csv', buffer: Buffer.from('x;y;z\n30,5;0;0\n50;30;0\n70;40;0\n') });
  await expect(page.getByTestId('cell-points-2-x')).toHaveValue('70');
  await expect(page.getByTestId('cell-points-0-x')).toHaveValue('30.5');
  await page.getByTestId('table-skip-delrow-0').click();
  await page.getByTestId('panel-preview').click();
  await expect(page.getByTestId('panel-state')).toHaveAttribute('data-state', 'ok');
  await expectVolumeNear(page, 100 * 60 * 10 - 4 * hole(6, 10), 1e-6);
  await page.getByTestId('table-points-file').setInputFiles({ name: 'bad.csv', mimeType: 'text/csv', buffer: Buffer.from('x;q\n1;2\n') });
  await expect(page.getByTestId('table-points-error')).toBeVisible();
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  await expectVolumeNear(page, 100 * 60 * 10 - 4 * hole(6, 10), 1e-6);
});

test('fill pattern: 5 x 3 square nodes inside the margin', async ({ page }) => {
  await plateWithSeed(page);
  await page.getByTestId('add-FillPattern').click();
  await expect(page.getByTestId('option-orientation')).toHaveCount(0);
  await page.getByTestId('param-pitch').fill('20');
  await page.getByTestId('param-margin').fill('5');
  await clickModelPoint(page, 70, 40, 10);
  await expect.poll(async () => (await state(page)).panel!.picks.face?.length ?? 0).toBe(1);
  await page.getByTestId('option-layout').selectOption('concentric');
  await expect(page.getByTestId('option-orientation')).toBeVisible();
  await expect(page.getByTestId('param-pitch2')).toBeVisible();
  await page.getByTestId('option-layout').selectOption('square');
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  // x = 10 + 20 i in [5, 95] and y = 10 + 20 j in [5, 55]: 15 holes including the seed.
  await expectVolumeNear(page, 100 * 60 * 10 - 15 * hole(6, 10), 1e-6);
});

test('variational pattern: a column per source parameter, each instance rebuilt', async ({ page }) => {
  await plateWithSeed(page);
  await page.getByTestId('add-VariationalPattern').click();
  await page.getByTestId('table-instances-newcol').fill('dx');
  await page.getByTestId('table-instances-addcol').click();
  await page.getByTestId('table-instances-newcol').fill('diameter');
  await page.getByTestId('table-instances-addcol').click();
  for (const [i, dx, d] of [[0, 20, 4], [1, 40, 8], [2, 60, 10]]) {
    await page.getByTestId('table-instances-addrow').click();
    await page.getByTestId(`cell-instances-${i}-dx`).fill(String(dx));
    await page.getByTestId(`cell-instances-${i}-diameter`).fill(String(d));
  }
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  await expectVolumeNear(page, 100 * 60 * 10 - hole(6, 10) - hole(4, 10) - hole(8, 10) - hole(10, 10), 1e-6);
});

test('curve pattern: five holes along a path sketch with the equal step', async ({ page }) => {
  await plateWithSeed(page);
  await page.getByTestId('add-Sketch').click();
  await page.getByTestId('sketch-kind').selectOption('path');
  await page.getByTestId('sketch-path').fill('10; 10\n90; 10');
  await page.getByTestId('panel-preview').click();
  await expect(page.getByTestId('panel-state')).toHaveAttribute('data-state', 'ok');
  await page.getByTestId('panel-ok').click();
  const pathId = (await state(page)).features.filter((f) => f.type === 'Sketch').pop()!.id;
  await page.getByTestId('add-CurvePattern').click();
  await expect(page.getByTestId('param-distance')).toHaveCount(0);
  await expect(page.getByTestId('slot-pathEdges')).toHaveCount(0);
  await page.getByTestId('link-pathSketch').selectOption(pathId);
  await page.getByTestId('param-count').fill('5');
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  // Length 80, step 20: holes at x = 10, 30, 50, 70, 90.
  await expectVolumeNear(page, 100 * 60 * 10 - 5 * hole(6, 10), 1e-6);
});
