// Moulds in the part modeling page (PART_LEVEL2_PLAN D1, docs/modeling/MOLDS.md). A 60 x 40 x 20 block is built through
// the operation panels. The group "Пресс-форма" holds the four nodes and the check: the check panel lists the four
// vertical sides as low-draft faces for the pull +Z and highlights them on a click; the shrinkage of 1 % multiplies the
// volume by 1.01^3; the panels of the parting line, parting surface and split show their slots, links and options.
import { expect, test, Page } from '@playwright/test';

interface ModelerState {
  status: string;
  error: { code: string; message: string } | null;
  properties: { volume: number | null } | null;
  features: { id: string; type: string; state: string }[];
  elements: { faces: number[]; edges: number[] };
  analysisHighlight: { faces: number[]; edges: number[] } | null;
}

declare global {
  interface Window {
    bendcorePartModeler?: {
      getState(): ModelerState;
      idle(): Promise<void>;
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
  const id = (await state(page)).features.at(-1)!.id;
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  return id;
}

async function block(page: Page): Promise<string> {
  await openPanel(page, 'Sketch');
  for (const [id, v] of Object.entries({ 'sketch-x': 0, 'sketch-y': 0, 'sketch-width': 60, 'sketch-height': 40 })) {
    await page.getByTestId(id).fill(String(v));
  }
  const sketch = await previewAndOk(page);
  await openPanel(page, 'Extrude');
  await page.getByTestId('param-distance').fill('20');
  await previewAndOk(page);
  await expect.poll(async () => (await state(page)).properties?.volume).toBeCloseTo(48000, 3);
  return sketch;
}

async function ready(page: Page) {
  await page.goto('/');
  await expect(page.getByTestId('modeling-status')).toHaveText('Ядро готово');
}


test('moulds: the check panel, the shrinkage and the panels of the parting nodes', async ({ page }) => {
  page.on('pageerror', (e) => console.log('pageerror:', e.message));
  await page.goto('/');
  await expect(page.getByTestId('modeling-status')).toHaveText('Ядро готово');
  await block(page);

  // Check before the split: the pull +Z of a block has four vertical sides.
  await page.getByTestId('ribbon-mold-check').click();
  await expect(page.getByTestId('mold-check-panel')).toBeVisible();
  await expect(page.getByTestId('mold-check-summary')).toHaveAttribute('data-clean', 'false');
  await expect(page.getByTestId('mold-check-draft')).toBeVisible();
  await page.getByTestId('mold-check-draft-all').click();
  await expect.poll(async () => (await state(page)).analysisHighlight?.faces.length).toBe(4);
  await page.getByTestId('ribbon-mold-check').click();
  await expect(page.getByTestId('mold-check-panel')).toHaveCount(0);

  // Shrinkage 1 % -> the volume is multiplied by 1.01^3.
  await openPanel(page, 'MoldScale');
  await page.getByTestId('param-shrink').fill('1');
  await previewAndOk(page);
  await expect.poll(async () => (await state(page)).properties?.volume).toBeCloseTo(48000 * 1.01 ** 3, 1);

  await openPanel(page, 'PartingLine');
  await expect(page.getByTestId('option-pull')).toBeVisible();
  await expect(page.getByTestId('option-vertical')).toBeVisible();
  await expect(page.getByTestId('slot-include')).toBeVisible();
  await expect(page.getByTestId('slot-exclude')).toBeVisible();
  await page.getByTestId('panel-cancel').click();

  await openPanel(page, 'PartingSurface');
  await expect(page.getByTestId('param-width')).toBeVisible();
  await expect(page.getByTestId('link-line')).toBeVisible();
  await page.getByTestId('panel-cancel').click();

  await openPanel(page, 'MoldSplit');
  await expect(page.getByTestId('param-marginX')).toBeVisible();
  await expect(page.getByTestId('slot-signs')).toBeVisible();
  await expect(page.getByTestId('link-line')).toBeVisible();
  await expect(page.getByTestId('link-parting')).toBeVisible();
  await expect(page.getByTestId('option-extend')).toBeVisible();
  await page.getByTestId('panel-cancel').click();
  expect((await state(page)).error).toBeNull();
});
