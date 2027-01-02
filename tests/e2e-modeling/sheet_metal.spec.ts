// Sheet metal end to end (docs/modeling/SHEET_METAL.md): the user sets the sheet parameters,
// draws an open profile (an angle bracket 40 x 60), builds a base flange through the panel of the
// ribbon group "Листовой металл" and reads the flat pattern: the unfolded length is compared with
// the hand formula L = (a - (R + s)) + (b - (R + s)) + pi (R + K s) alpha / 180 written out here,
// the area with L times the width; the bend table, the DXF download and the change of the K-factor
// through the settings panel are checked as well.
import { expect, test, Page } from '@playwright/test';

declare global {
  interface Window {
    bendcorePartModeler?: {
      getState(): {
        error: { code: string; message: string } | null;
        features: { id: string; type: string; state: string; messages: string[] }[];
        properties: { volume: number | null } | null;
      };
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

async function openPanel(page: Page, type: string) {
  await page.getByTestId(`add-${type}`).click();
  await expect(page.getByTestId('feature-panel')).toHaveAttribute('data-type', type);
}

async function previewAndOk(page: Page): Promise<string> {
  await page.getByTestId('panel-preview').click();
  await expect(page.getByTestId('panel-state')).toHaveAttribute('data-state', 'ok');
  const id = (await state(page)).panel!.featureId!;
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  return id;
}

const sheetLength = (a: number, b: number, s: number, R: number, K: number) =>
  a - (R + s) + (b - (R + s)) + (Math.PI * (R + K * s) * 90) / 180;

const SHEET_TYPES = [
  'SheetBaseFlange', 'SheetTab', 'SheetRip', 'SheetInsertBends', 'SheetWeldCorner', 'SheetConvert', 'SheetEdgeFlange', 'SheetContourFlange', 'SheetHem', 'SheetSketchedBend', 'SheetJog',
  'SheetNormalCut', 'SheetCornerRelief', 'SheetCloseCorner', 'SheetForm', 'SheetUnfold', 'SheetFold', 'SheetNoBends',
];

test.beforeEach(async ({ page }) => {
  await page.goto('/');
  await expect(page.getByTestId('modeling-status')).toHaveText('Ядро готово');
});

test('every sheet metal command of the ribbon opens its panel', async ({ page }) => {
  await page.getByTestId('ribbon-tab-features').click();
  for (const type of SHEET_TYPES) {
    await expect(page.getByTestId(`add-${type}`)).toBeVisible();
    await openPanel(page, type);
    await page.getByTestId('panel-cancel').click();
    await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  }
});

test('angle bracket: settings, base flange, flat pattern, bend table, DXF', async ({ page }) => {
  const a = 40;
  const b = 60;
  const s = 2;
  const R = 3;
  const K = 0.44;
  const depth = 30;

  // Sheet parameters of the document.
  await page.getByTestId('sheet-enable').click();
  await expect(page.getByTestId('sheet-thickness')).toHaveValue('2');
  await page.getByTestId('sheet-radius').fill(String(R));
  await page.getByTestId('sheet-radius').press('Enter');
  await expect(page.getByTestId('sheet-radius')).toHaveValue(String(R));
  await page.getByTestId('sheet-kFactor').fill(String(K));
  await page.getByTestId('sheet-kFactor').press('Enter');
  await expect(page.getByTestId('var-KFactor')).toBeVisible();

  // Open profile (0, 40) - (0, 0) - (60, 0) on the plane XY.
  await openPanel(page, 'Sketch');
  await page.getByTestId('sketch-kind').selectOption('path');
  await expect(page.getByTestId('option-contour')).toHaveValue('open');
  await page.getByTestId('sketch-path').fill(`0; ${a}\n0; 0\n${b}; 0`);
  const sketch = await previewAndOk(page);

  await page.getByTestId('ribbon-tab-features').click();
  await openPanel(page, 'SheetBaseFlange');
  await page.getByTestId('link-sketch').selectOption(sketch);
  await page.getByTestId('param-depth').fill(String(depth));
  await page.getByTestId('option-side').selectOption('left');
  await previewAndOk(page);
  expect((await state(page)).features.map((f) => f.state)).toEqual(['ok', 'ok']);

  // Flat pattern against the hand formula.
  await page.getByTestId('flat-show').click();
  await expect(page.getByTestId('flat-pattern')).toBeVisible();
  const L = sheetLength(a, b, s, R, K);
  const size = (await page.getByTestId('flat-size').innerText()).match(/(-?\d+(?:\.\d+)?) × (-?\d+(?:\.\d+)?)/)!;
  const dims = [Number(size[1]), Number(size[2])].sort((x, y) => y - x);
  expect(Math.abs(dims[0] - L)).toBeLessThan(1e-3);
  expect(Math.abs(dims[1] - depth)).toBeLessThan(1e-3);
  const area = Number((await page.getByTestId('flat-area').innerText()).match(/(\d+(?:\.\d+)?)/)![1]);
  expect(Math.abs(area - L * depth)).toBeLessThan(0.01);
  await expect(page.getByTestId('bend-table').locator('tbody tr')).toHaveCount(1);
  const cells = await page.getByTestId('bend-table').locator('tbody tr').first().locator('td').allInnerTexts();
  expect(Number(cells[2])).toBe(90);
  expect(Math.abs(Number(cells[5]) - (Math.PI * (R + K * s) * 90) / 180)).toBeLessThan(1e-3);
  await expect(page.locator('[data-testid^="flat-bend-line-"]')).toHaveCount(1);

  // DXF download of the flat pattern.
  const download = page.waitForEvent('download');
  await page.getByTestId('flat-dxf').click();
  const file = await download;
  const text = await (await import('fs')).promises.readFile((await file.path())!, 'utf8');
  expect(text).toContain('SECTION');
  expect(text).toMatch(/BEND_(UP|DOWN)/);

  // K-factor through the settings: the pattern follows (the panel is open and refreshes itself).
  await page.getByTestId('sheet-kFactor').fill('0.5');
  await page.getByTestId('sheet-kFactor').press('Enter');
  const L5 = sheetLength(a, b, s, R, 0.5);
  await expect
    .poll(async () => {
      const m = (await page.getByTestId('flat-size').innerText()).match(/(-?\d+(?:\.\d+)?) × (-?\d+(?:\.\d+)?)/)!;
      return Math.abs(Math.max(Number(m[1]), Number(m[2])) - L5) < 1e-3;
    })
    .toBe(true);

  // Unfold through the ribbon: the part becomes flat, the volume is L * width * s.
  await page.getByTestId('ribbon-tab-features').click();
  await openPanel(page, 'SheetUnfold');
  await previewAndOk(page);
  await expect
    .poll(async () => ((await state(page)).properties?.volume ?? 0) / (L5 * depth * s))
    .toBeCloseTo(1, 6);
});

async function sheetSettings(page: Page, s: number, R: number, K: number) {
  await page.getByTestId('sheet-enable').click();
  await page.getByTestId('sheet-thickness').fill(String(s));
  await page.getByTestId('sheet-thickness').press('Enter');
  await page.getByTestId('sheet-radius').fill(String(R));
  await page.getByTestId('sheet-radius').press('Enter');
  await page.getByTestId('sheet-kFactor').fill(String(K));
  await page.getByTestId('sheet-kFactor').press('Enter');
  await expect(page.getByTestId('var-KFactor')).toBeVisible();
}

async function expectVolume(page: Page, volume: number) {
  await expect.poll(async () => ((await state(page)).properties?.volume ?? 0) / volume).toBeCloseTo(1, 6);
}

// SM-1: unfold of all the bends of a U channel, fold of the listed bend only. The volume is a hand
// formula: straight parts s * depth * (25 + 40 + 25) + the neutral strip of the flat bend + the sector
// of the bend that is folded.
test('channel: fold of the listed bend (the bends option of the Fold panel)', async ({ page }) => {
  const s = 2;
  const R = 3;
  const K = 0.44;
  const depth = 30;
  await sheetSettings(page, s, R, K);
  await openPanel(page, 'Sketch');
  await page.getByTestId('sketch-kind').selectOption('path');
  await page.getByTestId('sketch-path').fill('0; 30\n0; 0\n50; 0\n50; 30');
  const sketch = await previewAndOk(page);
  await page.getByTestId('ribbon-tab-features').click();
  await openPanel(page, 'SheetBaseFlange');
  await page.getByTestId('link-sketch').selectOption(sketch);
  await page.getByTestId('param-depth').fill(String(depth));
  await page.getByTestId('option-side').selectOption('left');
  await previewAndOk(page);
  const BA = (Math.PI * (R + K * s) * 90) / 180;
  const straight = 2 * (30 - (R + s)) + (50 - 2 * (R + s));
  const sector = depth * (Math.PI / 4) * ((R + s) ** 2 - R ** 2);
  await expectVolume(page, depth * s * straight + 2 * sector);
  await openPanel(page, 'SheetUnfold');
  const unfold = await previewAndOk(page);
  await expectVolume(page, depth * s * (straight + 2 * BA));
  await openPanel(page, 'SheetFold');
  await page.getByTestId('link-unfold').selectOption(unfold);
  await page.getByTestId('option-bends').fill('B1');
  await previewAndOk(page);
  await expectVolume(page, depth * s * (straight + BA) + sector);
  expect((await state(page)).features.map((f) => f.state)).toEqual(['ok', 'ok', 'ok', 'ok']);
});

// SM-1: tab on a plate, picked by a click on the face; the volume is plate + tab.
test('plate: tab flush with the top face, picked in the viewport', async ({ page }) => {
  const s = 2;
  await sheetSettings(page, s, 3, 0.44);
  await openPanel(page, 'Sketch');
  for (const [id, v] of Object.entries({ 'sketch-x': 0, 'sketch-y': 0, 'sketch-width': 100, 'sketch-height': 60 })) {
    await page.getByTestId(id).fill(String(v));
  }
  const plate = await previewAndOk(page);
  await openPanel(page, 'Sketch');
  for (const [id, v] of Object.entries({ 'sketch-x': 100, 'sketch-y': 10, 'sketch-width': 20, 'sketch-height': 20 })) {
    await page.getByTestId(id).fill(String(v));
  }
  const tabSketch = await previewAndOk(page);
  await page.getByTestId('ribbon-tab-features').click();
  await openPanel(page, 'SheetBaseFlange');
  await page.getByTestId('link-sketch').selectOption(plate);
  await previewAndOk(page);
  await expectVolume(page, 100 * 60 * s);
  await openPanel(page, 'SheetTab');
  await page.getByTestId('link-sketch').selectOption(tabSketch);
  await expect(page.getByTestId('kernel-viewport')).toHaveAttribute('data-pick-mode', 'face');
  await expect(page.getByTestId('kernel-viewport')).toHaveAttribute('data-frames', /[1-9]/);
  const p = await page.evaluate(([a, b, c]) => window.bendcorePartModeler!.worldToClient(a, b, c), [50, 30, s]);
  await page.mouse.click(p.x, p.y);
  await expect.poll(async () => ((await state(page)) as { panel?: { picks: Record<string, string[]> } }).panel?.picks.face?.length ?? 0).toBeGreaterThan(0);
  await previewAndOk(page);
  await expectVolume(page, 100 * 60 * s + 20 * 20 * s);
});
