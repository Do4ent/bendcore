// Direct editing in the part modeling page (PART_LEVEL2_PLAN B5, docs/modeling/DIRECT_EDIT.md): a face of a block picked in
// the viewport is offset (volume a^2 (a + d)); the fillet found in the body is listed in the panel of recognised
// elements and converted to an editable node whose radius changes the volume by (1 - pi/4) r^2 L; a STEP file of a
// plate with a hole is imported, the hole is found (diameter, through) and its diameter is changed (volume
// a b h - pi r^2 h). The references are formulas that do not use the kernel.
import { expect, test, Page } from '@playwright/test';
import fs from 'fs';
import path from 'path';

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

async function clickModelPoint(page: Page, x: number, y: number, z: number, mode: 'face' | 'edge') {
  // The viewport takes the pick mode of the open slot through an effect: a click before it is a free click.
  await expect(page.getByTestId('kernel-viewport')).toHaveAttribute('data-pick-mode', mode);
  await expect.poll(async () => Number((await page.getByTestId('kernel-viewport').getAttribute('data-frames')) ?? 0)).toBeGreaterThan(0);
  const p = await page.evaluate(([a, b, c]) => window.bendcorePartModeler!.worldToClient(a, b, c), [x, y, z]);
  await page.mouse.click(p.x, p.y);
}

test.beforeEach(async ({ page }) => {
  await page.goto('/');
  await expect(page.getByTestId('modeling-status')).toHaveText('Ядро готово');
});

test('offset of a picked face and the radius of a recognised fillet', async ({ page }) => {
  const W = 60;
  const D = 40;
  const H = 20;
  const K = 1 - Math.PI / 4;
  await buildBlock(page, W, D, H);

  // The ribbon group of direct editing.
  for (const type of ['DeleteFaceHeal', 'OffsetFaces', 'MoveFace', 'FaceDimension', 'ChangeFilletRadius', 'ChangeChamfer', 'EditHole', 'EditBoss']) {
    await expect(page.getByTestId(`add-${type}`)).toBeVisible();
  }

  // Offset of the top face by 5: a^2 (a + d) generalised to W D (H + d).
  await page.getByTestId('add-OffsetFaces').click();
  await page.getByTestId('param-distance').fill('5');
  await expect(page.getByTestId('panel-missing')).toBeVisible();
  await clickModelPoint(page, W / 2, D / 2, H, 'face');
  await expect.poll(async () => (await state(page)).panel!.picks.faces.length).toBe(1);
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  await expectVolumeNear(page, W * D * (H + 5), 1e-6);

  // A fillet of the vertical edge, then its radius through the panel of recognised elements.
  const L = H + 5;
  await page.getByTestId('add-Fillet').click();
  await page.getByTestId('param-radius').fill('3');
  await clickModelPoint(page, W, 0, L / 2, 'edge');
  await expect.poll(async () => (await state(page)).panel!.picks.edges.length).toBe(1);
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  await expectVolumeNear(page, W * D * L - K * 9 * L, 1e-4);

  await page.getByTestId('ribbon-recognized').click();
  await expect(page.getByTestId('recognized-panel')).toBeVisible();
  const row = page.locator('[data-testid^="recognized-fillet:"]');
  await expect(row).toHaveCount(1);
  await expect(row.locator('button').first()).toContainText('R3');
  await row.locator('button').first().click();
  await expect(row).toHaveAttribute('data-active', 'true');
  await row.locator('button').nth(1).click();
  await expect.poll(async () => (await state(page)).features.some((f) => f.type === 'ChangeFilletRadius')).toBe(true);
  const edit = (await state(page)).features.find((f) => f.type === 'ChangeFilletRadius')!;
  expect(edit.state).toBe('ok');
  await expectVolumeNear(page, W * D * L - K * 9 * L, 1e-4);

  await page.getByTestId(`tree-menu-${edit.id}`).click();
  await page.getByTestId('action-edit').click();
  await page.getByTestId('param-radius').fill('1');
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  await expectVolumeNear(page, W * D * L - K * 1 * L, 1e-4);
});

test('a STEP body is imported, its hole is recognised and edited', async ({ page }) => {
  const file = path.join(__dirname, 'fixtures/plate_hole.step');
  await page.getByTestId('ribbon-import-body').setInputFiles({ name: 'plate_hole.step', mimeType: 'application/step', buffer: fs.readFileSync(file) });
  await expect.poll(async () => (await state(page)).features.some((f) => f.type === 'ImportBody' && f.state === 'ok')).toBe(true);
  // 40 x 30 x 10 plate with a through hole of diameter 10.
  await expectVolumeNear(page, 40 * 30 * 10 - Math.PI * 25 * 10, 1e-6);

  await page.getByTestId('ribbon-recognized').click();
  const row = page.locator('[data-testid^="recognized-hole:"]');
  await expect(row).toHaveCount(1);
  await expect(row.locator('button').first()).toContainText('Ø10');
  await expect(row.locator('button').first()).toContainText('сквозное');
  await row.locator('button').nth(1).click();
  await expect.poll(async () => (await state(page)).features.some((f) => f.type === 'EditHole')).toBe(true);
  const edit = (await state(page)).features.find((f) => f.type === 'EditHole')!;
  expect(edit.state).toBe('ok');

  await page.getByTestId(`tree-menu-${edit.id}`).click();
  await page.getByTestId('action-edit').click();
  await page.getByTestId('param-diameter').fill('8');
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  await expectVolumeNear(page, 40 * 30 * 10 - Math.PI * 16 * 10, 1e-6);
});
