// Manual hatching of a section figure and the fill threshold (format v9) in the drawing editor end to end
// (docs/ui/DRAWING_UI.md, "Штриховка разреза"). Bracket (tests/wasm/fixtures/bracket.part.json: base 60 x 8, width 30,
// hole d = 8 at x = hx = 40), front view V1, the section V2 by the plane x = 30 (the middle of the front view: one figure 30 x 8):
//  - «Штриховка разреза» by a click in the figure with angle 30, pitch 3, shift 1 and the soil mark: an item that is not dangling;
//  - the same tool on the whole view with «Не штриховать»: a second item; both are removed from the sheet panel;
//  - the flag «Зачернять узкие сечения» puts the threshold 2 mm in the view and takes it away.
// The values that reach the drawing (angle of the lines in DXF, fills, formats) are checked in
// tests/wasm/drawing_sections.test.mjs and the native tests SectionsLevel2Doc.*.
import { expect, test, Page } from '@playwright/test';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const bracket = path.join(root, 'tests/wasm/fixtures/bracket.part.json');

interface SectionHatch {
  id: string;
  view: string;
  target: string;
  angle: number | null;
  spacing: number | null;
  shift: number | null;
  material: string | null;
  hatched: boolean;
  state: string | null;
  regions?: number[];
}
interface EditorState {
  error: { code: string; message: string } | null;
  description: {
    sheets: {
      views: { id: string; kind: string; blackenBelow?: number | null; ribsUnhatched?: boolean; sectionAreaMm2?: number; hatchedAreaMm2?: number; bounds?: { minX: number; minY: number; maxX: number; maxY: number } }[];
      sectionHatches: SectionHatch[];
      computedScale: { ratio: [number, number] };
    }[];
  } | null;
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
const sheet = async (page: Page) => (await state(page)).description!.sheets[0];

async function screenOf(page: Page, p: [number, number]) {
  const el = page.getByTestId('sheet');
  const box = (await el.boundingBox())!;
  const zoom = Number(await el.getAttribute('data-zoom'));
  const H = box.height / zoom;
  return { x: box.x + zoom * p[0], y: box.y + zoom * (H - p[1]) };
}

test('section hatching: a figure by a click, the whole view without hatching, removal, the fill threshold', async ({ page }) => {
  await page.goto('/');
  await expect(page.getByTestId('status')).toContainText('Откройте документ', { timeout: 120_000 });
  await page.getByTestId('open-model').setInputFiles(bracket);
  await expect(page.getByTestId('sheet-svg').locator('svg')).toHaveCount(1);
  await page.getByTestId('add-base').click();
  await expect(page.getByTestId('view-V1')).toHaveCount(1);

  // Section by the plane in the middle of the front view.
  await page.getByTestId('tool-section').click();
  const front = (await sheet(page)).views[0].bounds!;
  const mid = await screenOf(page, [(front.minX + front.maxX) / 2, (front.minY + front.maxY) / 2]);
  await page.mouse.click(mid.x, mid.y);
  await expect(page.getByTestId('view-list').locator('li')).toHaveCount(2);
  await expectNoError(page);
  const section = (await sheet(page)).views[1];
  expect(section.kind).toBe('section');
  // The wall behind the plane makes the view taller than the figure: 4 mm (of the model) above the bottom of the base.
  const ratio = (await state(page)).description!.sheets[0].computedScale.ratio;
  const k = ratio[0] / ratio[1];
  const centre = await screenOf(page, [(section.bounds!.minX + section.bounds!.maxX) / 2, section.bounds!.minY + 4 * k]);

  // A figure by a click with the typed values.
  await page.getByTestId('ribbon-tab-annotations').click();
  await page.getByTestId('tool-sectionHatch').click();
  await page.getByTestId('section-hatch-angle').fill('30');
  await page.getByTestId('section-hatch-spacing').fill('3');
  await page.getByTestId('section-hatch-shift').fill('1');
  await page.getByTestId('section-hatch-material').selectOption('soil');
  await page.mouse.click(centre.x, centre.y);
  await expect(page.getByTestId('status')).toContainText('Штриховка разреза задана');
  await expectNoError(page);
  let items = (await sheet(page)).sectionHatches;
  expect(items).toHaveLength(1);
  expect(items[0]).toMatchObject({ view: section.id, target: 'seed', angle: 30, spacing: 3, shift: 1, material: 'soil', hatched: true, state: 'ok' });
  expect(items[0].regions).toHaveLength(1);
  await expect(page.getByTestId(`section-hatch-${items[0].id}`)).toHaveAttribute('data-state', 'ok');

  // The whole view without hatching: a second item with a different id.
  await page.getByTestId('section-hatch-target').selectOption('view');
  await page.getByTestId('section-hatch-angle').fill('');
  await page.getByTestId('section-hatch-spacing').fill('');
  await page.getByTestId('section-hatch-shift').fill('');
  await page.getByTestId('section-hatch-material').selectOption('');
  await page.getByTestId('section-hatch-off').click();
  await page.mouse.click(centre.x, centre.y);
  await expectNoError(page);
  items = (await sheet(page)).sectionHatches;
  expect(items).toHaveLength(2);
  expect(new Set(items.map((i) => i.id)).size).toBe(2);
  expect(items[1]).toMatchObject({ target: 'view', hatched: false, state: 'ok' });

  // The threshold of the fill on the section view: on and off.
  await page.getByTestId('tool-select').click();
  await page.getByTestId('view-list').locator('li').nth(1).click();
  await page.getByTestId('view-blacken').click();
  await expect(page.getByTestId('status')).toContainText('Порог зачернения узких сечений');
  await expectNoError(page);
  expect((await sheet(page)).views[1].blackenBelow).toBe(2);
  await page.getByTestId('view-blacken').click();
  await expectNoError(page);
  expect((await sheet(page)).views[1].blackenBelow ?? null).toBeNull();

  // Ribs in a lengthwise section (A1b): a section made by the tool has the flag on. The flag is switched off, on, and Ctrl+Z / Ctrl+Y follow it.
  expect((await sheet(page)).views[1].ribsUnhatched).toBe(true);
  await expect(page.getByTestId('view-ribs-unhatched')).toBeChecked();
  await page.getByTestId('view-ribs-unhatched').click();
  await expect(page.getByTestId('status')).toContainText('Рёбра в продольном разрезе штрихуются как остальное');
  await expectNoError(page);
  expect((await sheet(page)).views[1].ribsUnhatched).toBe(false);
  await page.getByTestId('view-ribs-unhatched').click();
  await expect(page.getByTestId('status')).toContainText('Рёбра в продольном разрезе не штрихуются');
  expect((await sheet(page)).views[1].ribsUnhatched).toBe(true);
  const ribbed = (await sheet(page)).views[1];
  expect(ribbed.sectionAreaMm2).toBeGreaterThan(0);
  expect(ribbed.hatchedAreaMm2).toBe(0);  // the item of the whole view above leaves every figure unhatched
  await page.getByTestId('tool-select').click();
  await page.locator('body').press('Control+z');
  await expect(page.getByTestId('status')).toContainText('Отменено');
  expect((await sheet(page)).views[1].ribsUnhatched).toBe(false);
  await page.locator('body').press('Control+y');
  await expect(page.getByTestId('status')).toContainText('Повторено');
  expect((await sheet(page)).views[1].ribsUnhatched).toBe(true);

  // Both items are removed from the sheet panel.
  for (const i of items) {
    await page.getByTestId(`section-hatch-${i.id}`).getByRole('button').click();
  }
  await expectNoError(page);
  expect((await sheet(page)).sectionHatches).toHaveLength(0);
  // Without the items the whole figure is hatched again (no operation "Rib" in the bracket).
  const last = (await sheet(page)).views[1];
  expect(last.hatchedAreaMm2).toBeCloseTo(last.sectionAreaMm2 ?? -1, 6);
});
