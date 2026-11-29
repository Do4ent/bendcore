// Drawing editor end to end: reference dimension from a saved measurement of the model
// (docs/ui/DRAWING_UI.md, "Справочный размер из измерения"; GOST 2.307 «*», ISO 129-1 parentheses).
// The part tests/wasm/fixtures/measured_block.part.json (block 60 × 40 × 20) keeps five saved
// measurements: width 60, height 20, depth 40 between faces, angle 90° between the faces x = 60 and
// z = 20, top area 2400. On the front view the user places «Ширина» and «Угол» from the panel of
// the command «Справочный размер из измерения»: the texts are 60* and 90°*, the dimension line on
// the sheet is 60 × the sheet scale; «Глубина» on the front view and «Площадь» are refused with
// the localized reason (RU, then EN) and nothing is added; «Глубина» on the top view gives 40*.
// The DXF of the sheet carries «60*» and the requirement «* Размеры для справок.»; Ctrl+Z removes
// the last reference dimension.
import { expect, test, Page } from '@playwright/test';
import fs from 'fs';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const block = path.join(root, 'tests/wasm/fixtures/measured_block.part.json');

interface Dim {
  id: string;
  view: string;
  type: string;
  value?: number;
  text?: string;
  reference: boolean;
  measurement: string | null;
  dimensionLine?: [[number, number], [number, number]];
}
interface EditorState {
  error: { code: string; message: string } | null;
  description: {
    measurements: { id: string; label: string; type: string; value: number }[];
    sheets: { id: string; computedScale: { ratio: [number, number] }; dimensions: Dim[]; technicalRequirements: string[]; views: { id: string }[] }[];
  } | null;
}

const state = (page: Page) =>
  page.evaluate(async () => {
    const w = window as unknown as { bendcoreDrawingEditor: EditorState; bendcoreDrawingEditorIdle: () => Promise<void> };
    await w.bendcoreDrawingEditorIdle();
    return w.bendcoreDrawingEditor;
  });

test('reference dimensions from the saved measurements of the part', async ({ page }) => {
  await page.goto('/');
  await expect(page.getByTestId('status')).toContainText('Откройте документ', { timeout: 120_000 });
  await page.getByTestId('open-model').setInputFiles(block);
  await expect(page.getByTestId('sheet-svg').locator('svg')).toHaveCount(1);
  await page.getByTestId('add-base').click();
  await expect(page.getByTestId('view-V1')).toHaveCount(1);
  await page.getByTestId('add-top').click();
  await expect(page.getByTestId('view-list').locator('li')).toHaveCount(2);

  let s = await state(page);
  const ms = s.description!.measurements;
  expect(ms.map((m) => m.label)).toEqual(['Ширина', 'Высота', 'Глубина', 'Угол', 'Площадь']);
  const id = (label: string) => ms.find((m) => m.label === label)!.id;

  // The command opens the panel with the measurements of the model.
  await page.getByTestId('ribbon-tab-dimensions').click();
  await page.getByTestId('reference-dimension').click();
  const panel = page.getByTestId('reference-panel');
  await expect(panel).toBeVisible();
  await expect(panel).toContainText('Справочные размеры из измерений модели');
  await expect(panel.getByTestId(`measurement-${id('Ширина')}`)).toContainText('60 mm');
  await expect(panel.getByTestId(`measurement-${id('Угол')}`)).toContainText('90°');

  // Width and angle on the front view V1.
  await panel.getByTestId('reference-view').selectOption('V1');
  await panel.getByTestId(`reference-add-${id('Ширина')}`).click();
  await expect(page.getByTestId('status')).toContainText('Справочный размер Ширина поставлен');
  await panel.getByTestId(`reference-add-${id('Угол')}`).click();
  await expect(page.getByTestId('status')).toContainText('Справочный размер Угол поставлен');
  s = await state(page);
  expect(s.error).toBeNull();
  const sheet = s.description!.sheets[0];
  const scale = sheet.computedScale.ratio[0] / sheet.computedScale.ratio[1];
  const width = sheet.dimensions.find((d) => d.measurement === id('Ширина'))!;
  expect(width).toMatchObject({ view: 'V1', type: 'horizontal', text: '60*', reference: true });
  expect(width.value!).toBeCloseTo(60, 9);
  const [p, q] = width.dimensionLine!;
  expect(Math.hypot(q[0] - p[0], q[1] - p[1])).toBeCloseTo(60 * scale, 6);
  const angle = sheet.dimensions.find((d) => d.measurement === id('Угол'))!;
  expect(angle).toMatchObject({ type: 'angle', text: '90°*', reference: true });
  expect(sheet.technicalRequirements).toEqual(['* Размеры для справок.']);
  await expect(page.getByTestId(`dimension-${width.id}`)).toHaveAttribute('data-reference', 'true');
  await expect(page.getByTestId(`dimension-${width.id}`)).toContainText('справочный');
  // The sheet picture shows the text.
  await expect(page.getByTestId('sheet-svg').locator('[data-text="60*"]').first()).toHaveCount(1);

  // Depth on the front view (along the line of sight) and the area: refused with the reason.
  await panel.getByTestId(`reference-add-${id('Глубина')}`).click();
  const refusal = panel.getByTestId(`reference-error-${id('Глубина')}`);
  await expect(refusal).toContainText('Расстояние не параллельно плоскости вида');
  await panel.getByTestId(`reference-add-${id('Площадь')}`).click();
  await expect(panel.getByTestId(`reference-error-${id('Площадь')}`)).toContainText('Площадь не проставляется размером вида');
  s = await state(page);
  expect(s.description!.sheets[0].dimensions).toHaveLength(2);

  // Depth on the top view V2: 40*.
  await panel.getByTestId('reference-view').selectOption('V2');
  await panel.getByTestId(`reference-add-${id('Глубина')}`).click();
  await expect(page.getByTestId('status')).toContainText('Справочный размер Глубина поставлен');
  s = await state(page);
  const depth = s.description!.sheets[0].dimensions.find((d) => d.measurement === id('Глубина'))!;
  expect(depth).toMatchObject({ view: 'V2', type: 'vertical', text: '40*' });

  // DXF of the sheet: «60*» and the technical requirement (DXF \U+XXXX escapes).
  await page.getByTestId('ribbon-tab-output').click();
  const [dxfDownload] = await Promise.all([page.waitForEvent('download'), page.getByTestId('export-dxf').click()]);
  const dxf = fs.readFileSync((await dxfDownload.path())!, 'utf8');
  expect(dxf).toMatch(/\n60\*\r?\n/);
  const escaped = [...'Размеры'].map((c) => `\\U+${c.charCodeAt(0).toString(16).toUpperCase().padStart(4, '0')}`).join('');
  expect(dxf).toContain(escaped);

  // Ctrl+Z removes the last reference dimension.
  await page.locator('body').press('Control+z');
  await expect(page.getByTestId('status')).toContainText('Отменено');
  s = await state(page);
  expect(s.description!.sheets[0].dimensions.map((d) => d.measurement)).toEqual([id('Ширина'), id('Угол')]);

  // English: the panel and the kernel's reason in English.
  await page.evaluate(() => window.localStorage.setItem('bendcore.lang', 'en'));
  await page.reload();
  await expect(page.getByTestId('status')).toContainText('Open', { timeout: 120_000 });
  await page.getByTestId('open-model').setInputFiles(block);
  await page.getByTestId('add-base').click();
  await expect(page.getByTestId('view-V1')).toHaveCount(1);
  await page.getByTestId('ribbon-tab-dimensions').click();
  await expect(page.getByTestId('reference-dimension')).toContainText('Reference dimension from measurement');
  await page.getByTestId('reference-dimension').click();
  await page.getByTestId(`reference-add-${id('Глубина')}`).click();
  await expect(page.getByTestId(`reference-error-${id('Глубина')}`)).toContainText('the distance is not parallel to the view plane');
});
