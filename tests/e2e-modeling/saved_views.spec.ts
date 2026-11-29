// Saved sections and measurements of a part (docs/ui/KERNEL_VIEWPORT.md, "Сохранённые сечения и
// измерения"; docs/ui/PART_MODELING_UI.md). A 60 x 40 x 20 block is built through the operation
// panels; the distance between its two front vertical edges (60) and a section at x = 12.5 are
// saved, the file is written and opened in a fresh page; the numbers come back from the file.
// The sketch width is then changed 60 -> 80: the saved measurement follows (value by the formula:
// the distance of the two edges is the width). Without the body the measurement is dangling with
// a reason and the last value; undo brings it back.
import { expect, test, Page } from '@playwright/test';
import fs from 'fs';

interface SavedMeasure {
  id: string;
  label: string;
  type: string;
  unit: string;
  value: number;
  dangling: boolean;
  reason: string;
}
interface SavedSection {
  id: string;
  name: string;
  plane: string;
  offset: number;
  flip: boolean;
  visible: boolean;
  dangling: boolean;
}
interface ModelerState {
  status: string;
  error: { code: string; message: string } | null;
  properties: { volume: number | null } | null;
  features: { id: string; type: string; state: string }[];
  tools: { result: { type: string; value: number } | null; sectionPosition: number | null; section: { enabled: boolean } };
  savedSections: SavedSection[];
  savedMeasures: SavedMeasure[];
  shownMeasureId: string | null;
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

async function clickModelPoint(page: Page, x: number, y: number, z: number) {
  const p = await page.evaluate(([a, b, c]) => window.bendcorePartModeler!.worldToClient(a, b, c), [x, y, z]);
  await page.mouse.click(p.x, p.y);
}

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
  await expect(page.getByTestId('link-sketch')).toHaveValue(sketch);
  await page.getByTestId('param-distance').fill('20');
  await previewAndOk(page);
  await expect.poll(async () => (await state(page)).properties?.volume).toBeCloseTo(48000, 3);
  return sketch;
}

async function ready(page: Page) {
  await page.goto('/');
  await expect(page.getByTestId('modeling-status')).toHaveText('Ядро готово');
}

test('saved measurement and section: file, reopening, rebuild, dangling, undo', async ({ page }) => {
  await ready(page);
  const sketchId = await block(page);

  // Distance between the two front vertical edges: the width of the block.
  await page.getByTestId('measure-toggle').click();
  await page.getByTestId('measure-kind-edge').click();
  await clickModelPoint(page, 0, 0, 10);
  await expect.poll(async () => (await state(page)).tools.result?.type ?? null, { timeout: 1000 }).toBeNull();
  await clickModelPoint(page, 60, 0, 10);
  await expect.poll(async () => (await state(page)).tools.result?.value ?? 0).toBeCloseTo(60, 6);
  await page.getByTestId('saved-measure-save').click();
  await expect.poll(async () => (await state(page)).savedMeasures.length).toBe(1);
  let s = await state(page);
  expect(s.error).toBeNull();
  expect(s.savedMeasures[0]).toMatchObject({ type: 'distance', unit: 'mm', dangling: false });
  expect(s.savedMeasures[0].value).toBeCloseTo(60, 6);
  // Saving ends the live measurement; the saved one is drawn.
  await expect(page.getByTestId('measure-label')).toHaveAttribute('data-label', '60 mm');
  await page.getByTestId('saved-measure-label').fill('Width');
  await page.getByTestId('saved-measure-label').blur();
  await expect.poll(async () => (await state(page)).savedMeasures[0].label).toBe('Width');

  // A section at x = 12.5: the live section is saved with its axis and position.
  await page.getByTestId('section-toggle').click();
  await page.getByTestId('section-axis').selectOption('X');
  await page.getByTestId('section-slider').fill('500');
  await expect(page.getByTestId('section-position')).toHaveAttribute('data-value', '30');
  await page.getByTestId('saved-section-save').click();
  await expect.poll(async () => (await state(page)).savedSections.length).toBe(1);
  s = await state(page);
  expect(s.savedSections[0]).toMatchObject({ plane: 'X', flip: false, visible: true, dangling: false });
  expect(s.savedSections[0].offset).toBeCloseTo(30, 6);
  await expect(page.getByTestId('kernel-viewport')).toHaveAttribute('data-clipped', 'true');
  // Rename, change the offset to 12.5.
  await page.getByTestId('saved-section-name').fill('Mid cut');
  await page.getByTestId('saved-section-name').blur();
  await expect.poll(async () => (await state(page)).savedSections[0].name).toBe('Mid cut');
  await page.getByTestId('saved-section-offset').fill('12.5');
  await page.getByTestId('saved-section-offset').blur();
  await expect.poll(async () => (await state(page)).savedSections[0].offset).toBeCloseTo(12.5, 9);

  // The file keeps both.
  const download = page.waitForEvent('download');
  await page.getByTestId('doc-save').click();
  const file = await (await download).path();
  const json = JSON.parse(fs.readFileSync(file!, 'utf8'));
  expect(json.version).toBe(6);
  expect(json.sections).toHaveLength(1);
  expect(json.sections[0]).toMatchObject({ name: 'Mid cut', plane: 'X', offset: 12.5, visible: true });
  expect(json.measurements).toHaveLength(1);
  expect(json.measurements[0]).toMatchObject({ label: 'Width', type: 'distance', unit: 'mm' });
  expect(json.measurements[0].value).toBeCloseTo(60, 6);

  // A fresh page opens the file: the list and the cut are back.
  await ready(page);
  expect((await state(page)).savedMeasures).toEqual([]);
  await page.getByTestId('doc-open').setInputFiles(file!);
  await expect.poll(async () => (await state(page)).savedMeasures.length).toBe(1);
  s = await state(page);
  expect(s.savedMeasures[0]).toMatchObject({ label: 'Width', dangling: false });
  expect(s.savedMeasures[0].value).toBeCloseTo(60, 6);
  expect(s.savedSections[0]).toMatchObject({ name: 'Mid cut', plane: 'X', visible: true });
  await expect(page.getByTestId('kernel-viewport')).toHaveAttribute('data-clipped', 'true');
  await expect(page.getByTestId('saved-measure-value')).toHaveText('60 mm');

  // The sketch width changes 60 -> 80: the saved measurement follows the model.
  await page.getByTestId(`tree-menu-${sketchId}`).click();
  await page.getByTestId('action-edit').click();
  const widthField = page.locator('[data-testid^="dim-c"]').first();
  await expect(widthField).toHaveValue('60');
  await widthField.fill('80');
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  await expect.poll(async () => (await state(page)).properties?.volume).toBeCloseTo(80 * 40 * 20, 3);
  await expect.poll(async () => (await state(page)).savedMeasures[0].value).toBeCloseTo(80, 6);
  await expect(page.getByTestId('saved-measure-value')).toHaveText('80 mm');
  expect((await state(page)).savedMeasures[0].dangling).toBe(false);

  // Without the body the elements are gone: dangling with the reason, the last value stays.
  const body = (await state(page)).features.find((f) => f.type === 'Extrude')!.id;
  await page.getByTestId(`tree-menu-${body}`).click();
  await page.getByTestId('action-suppress').click();
  await expect.poll(async () => (await state(page)).savedMeasures[0].dangling).toBe(true);
  s = await state(page);
  expect(s.savedMeasures[0].reason).not.toBe('');
  expect(s.savedMeasures[0].value).toBeCloseTo(80, 6);
  await expect(page.getByTestId('saved-measure-reason')).toBeVisible();
  // Undo brings the body and the measurement back.
  await page.getByTestId('undo').click();
  await expect.poll(async () => (await state(page)).savedMeasures[0].dangling).toBe(false);

  // Turn the section off and on, delete both: each is one undo step.
  await page.getByTestId('saved-section-visible').uncheck();
  await expect(page.getByTestId('kernel-viewport')).toHaveAttribute('data-clipped', 'false');
  await page.getByTestId('saved-section-visible').check();
  await expect(page.getByTestId('kernel-viewport')).toHaveAttribute('data-clipped', 'true');
  await page.getByTestId('saved-section-remove').click();
  await expect.poll(async () => (await state(page)).savedSections.length).toBe(0);
  await expect(page.getByTestId('kernel-viewport')).toHaveAttribute('data-clipped', 'false');
  await page.getByTestId('undo').click();
  await expect.poll(async () => (await state(page)).savedSections.length).toBe(1);
  await page.getByTestId('saved-measure-remove').click();
  await expect.poll(async () => (await state(page)).savedMeasures.length).toBe(0);
  await page.getByTestId('undo').click();
  await expect.poll(async () => (await state(page)).savedMeasures.length).toBe(1);
});

test('a section by a datum plane follows the plane and is dangling without it', async ({ page }) => {
  await ready(page);
  await block(page);
  await openPanel(page, 'DatumPlane');
  await expect(page.getByTestId('feature-panel')).toHaveAttribute('data-type', 'DatumPlane');
  await page.getByTestId('param-offset').fill('5');
  await previewAndOk(page);
  const datum = (await state(page)).features.find((f) => f.type === 'DatumPlane')!.id;
  await expect(page.getByTestId('saved-section-datum')).toHaveValue(datum);
  await page.getByTestId('saved-section-datum-offset').fill('3');
  await page.getByTestId('saved-section-add-datum').click();
  await expect.poll(async () => (await state(page)).savedSections.length).toBe(1);
  const row = (await state(page)).savedSections[0];
  expect(row).toMatchObject({ plane: 'datum', offset: 3, dangling: false });
  await expect(page.getByTestId('kernel-viewport')).toHaveAttribute('data-clipped', 'true');
  // The plane z = 5 + 3 cuts the 20 mm block: the section is the 60 x 40 rectangle.
  await expect(page.getByTestId('section-area')).toHaveCount(0);

  // Removing the datum plane leaves the section dangling with the reason.
  await page.getByTestId(`tree-menu-${datum}`).click();
  await page.getByTestId('action-remove').click();
  await expect.poll(async () => (await state(page)).savedSections[0].dangling).toBe(true);
  await expect(page.getByTestId('saved-section-reason')).toBeVisible();
  await expect(page.getByTestId('kernel-viewport')).toHaveAttribute('data-clipped', 'false');
  await page.getByTestId('undo').click();
  await expect.poll(async () => (await state(page)).savedSections[0].dangling).toBe(false);
});
