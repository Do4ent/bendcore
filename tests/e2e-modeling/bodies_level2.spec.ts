// Bodies of level 2 in the part modeling page (PART_LEVEL2_PLAN A6, docs/modeling/BODIES_LEVEL2.md):
// split of a body by a plane (the sum of the volumes), the fields that follow the mode of the move,
// a scaled body (volume x k^3), a mirror part (the volume stays, the orientation is -1), and a part
// saved as a file of a derived part, inserted into a new part and updated through the link.
import { expect, test, Page } from '@playwright/test';
import fs from 'fs';

interface ModelerState {
  features: { id: string; type: string; state: string; messages: string[] }[];
  properties: { volume: number | null; counts: { solids: number } } | null;
  doc: { orientation: number } | null;
  derived: { id: string; name: string; revision: number; error: string; bodies: string[]; usedBy: string[] }[];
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

async function pickBody(page: Page, slot: string, x: number, y: number, z: number) {
  await clickModelPoint(page, x, y, z);
  await expect.poll(async () => (await state(page)).panel!.picks[slot]?.length ?? 0).toBeGreaterThan(0);
}

const W = 60;
const D = 40;
const H = 20;

test.beforeEach(async ({ page }) => {
  await page.goto('/');
  await expect(page.getByTestId('modeling-status')).toHaveText('Ядро готово');
});

test('split by a plane: the parts add up to the body; keeping one side', async ({ page }) => {
  await buildBlock(page, W, D, H);
  await page.getByTestId('add-SplitBody').click();
  // The fields follow the tool: faces take no offset, a planar face asks for the tool face.
  await expect(page.getByTestId('param-offset')).toBeVisible();
  await page.getByTestId('option-tool').selectOption('faces');
  await expect(page.getByTestId('param-offset')).toHaveCount(0);
  await expect(page.getByTestId('slot-toolFaces')).toBeVisible();
  await page.getByTestId('option-tool').selectOption('YZ');
  await expect(page.getByTestId('slot-toolFaces')).toHaveCount(0);
  await page.getByTestId('param-offset').fill('25');
  await pickBody(page, 'bodies', 10, 10, H);
  await page.getByTestId('panel-preview').click();
  await expect(page.getByTestId('panel-state')).toHaveAttribute('data-state', 'ok');
  await expectVolumeNear(page, W * D * H, 1e-9);
  expect((await state(page)).properties!.counts.solids).toBe(2);
  await page.getByTestId('option-keep').selectOption('positive');
  await page.getByTestId('panel-preview').click();
  await expectVolumeNear(page, (W - 25) * D * H, 1e-9);
  expect((await state(page)).properties!.counts.solids).toBe(1);
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  await expectVolumeNear(page, (W - 25) * D * H, 1e-9);
});

test('move: the fields follow the mode; a copy doubles the volume', async ({ page }) => {
  await buildBlock(page, W, D, H);
  await page.getByTestId('add-MoveBody').click();
  await expect(page.getByTestId('param-dx')).toBeVisible();
  await expect(page.getByTestId('slot-from')).toHaveCount(0);
  await page.getByTestId('option-mode').selectOption('points');
  await expect(page.getByTestId('param-dx')).toHaveCount(0);
  await expect(page.getByTestId('slot-from')).toBeVisible();
  await expect(page.getByTestId('slot-to')).toBeVisible();
  await page.getByTestId('option-mode').selectOption('rotate');
  await expect(page.getByTestId('param-angle')).toBeVisible();
  await expect(page.getByTestId('option-axis')).toBeVisible();
  await page.getByTestId('option-mode').selectOption('translate');
  await page.getByTestId('param-dx').fill('100');
  await page.getByTestId('option-copy').selectOption('true');
  await pickBody(page, 'bodies', 10, 10, H);
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  await expectVolumeNear(page, 2 * W * D * H, 1e-9);
  expect((await state(page)).properties!.counts.solids).toBe(2);
});

test('scale x2 multiplies the volume by 8; non-uniform by kx*ky*kz', async ({ page }) => {
  await buildBlock(page, W, D, H);
  await page.getByTestId('add-ScaleBody').click();
  await expect(page.getByTestId('param-factor')).toBeVisible();
  await expect(page.getByTestId('param-kx')).toHaveCount(0);
  await page.getByTestId('param-factor').fill('2');
  await pickBody(page, 'bodies', 10, 10, H);
  await page.getByTestId('panel-preview').click();
  await expect(page.getByTestId('panel-state')).toHaveAttribute('data-state', 'ok');
  await expectVolumeNear(page, 8 * W * D * H, 1e-6);
  await page.getByTestId('option-mode').selectOption('nonUniform');
  await expect(page.getByTestId('param-factor')).toHaveCount(0);
  await page.getByTestId('param-kx').fill('2');
  await page.getByTestId('param-ky').fill('0.5');
  await page.getByTestId('param-kz').fill('3');
  await page.getByTestId('panel-preview').click();
  await expectVolumeNear(page, 3 * W * D * H, 1e-6);
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
});

test('mirror part: the volume stays, the orientation is -1', async ({ page }) => {
  await buildBlock(page, W, D, H);
  expect((await state(page)).doc!.orientation).toBe(1);
  await page.getByTestId('add-MirrorPart').click();
  await expect(page.getByTestId('option-plane')).toBeVisible();
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  await expectVolumeNear(page, W * D * H, 1e-9);
  await expect.poll(async () => (await state(page)).doc!.orientation).toBe(-1);
});

test('bodies as a part: the file is inserted into a new part and the link updates it', async ({ page }) => {
  // The source part, version 1: a block 60 x 40 x 20 saved as a derived part.
  await buildBlock(page, W, D, H);
  const first = page.waitForEvent('download');
  await page.getByTestId('ribbon-save-bodies-as-part').click();
  const fileV1 = (await (await first).path())!;
  // Version 2 of the source: the same block 30 mm high.
  await page.getByTestId('doc-new').click();
  await buildBlock(page, W, D, 30);
  const second = page.waitForEvent('download');
  await page.getByTestId('ribbon-save-bodies-as-part').click();
  const fileV2 = (await (await second).path())!;
  // A new part inserts version 1 with a link.
  await page.getByTestId('doc-new').click();
  await page.getByTestId('ribbon-insert-part').setInputFiles({ name: 'plate.json', mimeType: 'application/json', buffer: fs.readFileSync(fileV1) });
  await expectVolumeNear(page, W * D * H, 1e-9);
  let s = await state(page);
  expect(s.derived).toHaveLength(1);
  expect(s.derived[0].error).toBe('');
  expect(s.features.some((f) => f.type === 'DerivedPart' && f.state === 'ok')).toBe(true);
  // The link: version 2 of the source reaches the inserted part (the only source is taken).
  await page.getByTestId('ribbon-update-links').setInputFiles({ name: 'plate.json', mimeType: 'application/json', buffer: fs.readFileSync(fileV2) });
  await expectVolumeNear(page, W * D * 30, 1e-9);
  s = await state(page);
  expect(s.derived[0].revision).toBe(2);
});
