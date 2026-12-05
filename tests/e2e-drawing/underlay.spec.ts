// DXF underlay of a sheet end to end (docs/ui/DRAWING_UI.md, «Подложка DXF»). On the reference
// bracket the user adds the front view and imports tests/dxf/sketch/plate_inch.dxf (written by
// ezdxf: inches, CONTOUR 4 x 2 in of separate lines, HOLES circle r 0.25 in, DIMS line and text,
// a frozen layer and a paper-space line): the status line lists what was taken and skipped, the
// sheet SVG of the kernel has the layer UNDERLAY with the hole circle r = 0.25·25.4 mm; the scale
// 0.5 typed in the sheet properties halves it; undo returns scale 1; removing the underlay clears
// the layer; the saved drawing file keeps it.
import { expect, test, Page } from '@playwright/test';
import fs from 'fs';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const bracket = path.join(root, 'tests/wasm/fixtures/bracket.part.json');
const plate = path.join(root, 'tests/dxf/sketch/plate_inch.dxf');

interface Underlay {
  id: string;
  source: string;
  scale: number;
  position: [number, number];
  entities: number;
}
interface EditorState {
  error: { code: string; message: string } | null;
  message: string;
  description: { sheets: { id: string; underlays: Underlay[] }[] } | null;
}

const state = (page: Page) =>
  page.evaluate(async () => {
    const w = window as unknown as { bendcoreDrawingEditor: EditorState; bendcoreDrawingEditorIdle: () => Promise<void> };
    await w.bendcoreDrawingEditorIdle();
    return w.bendcoreDrawingEditor;
  });

async function expectNoError(page: Page) {
  const s = await state(page);
  expect(s.error, s.error ? `${s.error.code}: ${s.error.message}` : '').toBeNull();
}

const underlayCircles = (page: Page) =>
  page
    .getByTestId('sheet-svg')
    .locator('g#layer-UNDERLAY circle')
    .evaluateAll((cs) => cs.map((c) => Number(c.getAttribute('r'))));

test('DXF underlay: import, scale, undo, remove, save', async ({ page }) => {
  await page.goto('/');
  await expect(page.getByTestId('status')).toContainText('Откройте документ', { timeout: 120_000 });
  await page.getByTestId('open-model').setInputFiles(bracket);
  await expect(page.getByTestId('sheet-svg').locator('svg')).toHaveCount(1);
  await page.getByTestId('add-base').click();
  await expect(page.getByTestId('view-V1')).toHaveCount(1);
  await expectNoError(page);

  await page.getByTestId('import-underlay').setInputFiles(plate);
  await expect(page.getByTestId('status')).toContainText('Подложка plate_inch.dxf добавлена');
  await expectNoError(page);
  const s = await state(page);
  expect(s.message).toContain('LINE × 5');
  expect(s.message).toContain('CIRCLE × 1');
  expect(s.message).toContain('paper space × 1');
  const u = s.description!.sheets[0].underlays;
  expect(u).toHaveLength(1);
  expect(u[0]).toMatchObject({ id: 'U1', source: 'plate_inch.dxf', scale: 1, entities: 7 });
  await expect(page.getByTestId('underlay-list').locator('li')).toHaveCount(1);
  // The hole of the plate: r 0.25 in at scale 1.
  let circles = await underlayCircles(page);
  expect(circles).toHaveLength(1);
  expect(circles[0]).toBeCloseTo(6.35, 4);

  // Scale 0.5 in the sheet properties.
  await page.getByTestId('underlay-scale-U1').fill('0,5');
  await page.getByTestId('underlay-scale-U1').press('Enter');
  await expect(page.getByTestId('underlay-U1')).toHaveAttribute('data-scale', '0.5');
  await expectNoError(page);
  circles = await underlayCircles(page);
  expect(circles[0]).toBeCloseTo(3.175, 4);

  // Saved drawing file: the underlay is in it.
  const download = page.waitForEvent('download');
  await page.getByTestId('drawing-save').click();
  const file = await (await download).path();
  expect(fs.readFileSync(file!, 'utf8')).toContain('plate_inch.dxf');

  // Undo: scale 1 again.
  await page.getByTestId('drawing-undo').click();
  await expect(page.getByTestId('underlay-U1')).toHaveAttribute('data-scale', '1');
  circles = await underlayCircles(page);
  expect(circles[0]).toBeCloseTo(6.35, 4);

  // Remove: the layer is gone.
  await page.getByTestId('underlay-remove-U1').click();
  await expect(page.getByTestId('underlay-list')).toHaveCount(0);
  await expect(page.getByTestId('sheet-svg').locator('g#layer-UNDERLAY')).toHaveCount(0);
  await expectNoError(page);
});
