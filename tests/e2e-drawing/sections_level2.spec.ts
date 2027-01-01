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
      views: { id: string; kind: string; sectionKind?: string; sectionOverlay?: boolean; sectionRotation?: number; halfSection?: { point: [number, number, number]; horizontal?: boolean; flip?: boolean } | null; sectionPath?: [number, number][]; sectionFlip?: boolean; blackenBelow?: number | null; ribsUnhatched?: boolean; sectionAreaMm2?: number; hatchedAreaMm2?: number; bounds?: { minX: number; minY: number; maxX: number; maxY: number } }[];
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

// A1c: the section by a plane at an angle (two clicks) and the broken section (three clicks and "Create section") of the tool
// "Разрез"; the flag of the direction of sight in the panel of the view; undo. The path runs through the base of the bracket
// (z 0...8 at the height 2...6 of the front view), so that every plane cuts the material.
test('broken section and section by a plane at an angle: created from the tool, flipped, undone', async ({ page }) => {
  await page.goto('/');
  await expect(page.getByTestId('status')).toContainText('Откройте документ', { timeout: 120_000 });
  await page.getByTestId('open-model').setInputFiles(bracket);
  await expect(page.getByTestId('sheet-svg').locator('svg')).toHaveCount(1);
  await page.getByTestId('add-base').click();
  await expect(page.getByTestId('view-V1')).toHaveCount(1);
  const front = (await sheet(page)).views[0].bounds!;
  const ratio = (await state(page)).description!.sheets[0].computedScale.ratio;
  const k = ratio[0] / ratio[1];
  const at = async (dx: number, dy: number) => screenOf(page, [front.minX + dx * k, front.minY + dy * k]);

  // A plane at an angle: two clicks, the second one makes the section.
  await page.getByTestId('tool-section').click();
  await page.getByTestId('section-mode').selectOption('angled');
  const a = await at(1, 2);
  const b = await at(59, 6);
  await page.mouse.click(a.x, a.y);
  await page.mouse.click(b.x, b.y);
  await expect(page.getByTestId('status')).toContainText('Разрез наклонной плоскостью добавлен');
  await expectNoError(page);
  let views = (await sheet(page)).views;
  expect(views).toHaveLength(2);
  expect(views[1].kind).toBe('section');
  expect(views[1].sectionPath).toHaveLength(2);
  expect(views[1].sectionAreaMm2).toBeGreaterThan(0);

  // A broken section: three clicks and the button.
  await page.getByTestId('section-mode').selectOption('broken');
  const p1 = await at(1, 2);
  const p2 = await at(30, 4);
  const p3 = await at(59, 6);
  for (const p of [p1, p2, p3]) await page.mouse.click(p.x, p.y);
  await page.getByTestId('section-create').click();
  await expect(page.getByTestId('status')).toContainText('Ломаный разрез добавлен');
  await expectNoError(page);
  views = (await sheet(page)).views;
  expect(views).toHaveLength(3);
  expect(views[2].sectionPath).toHaveLength(3);
  expect(views[2].sectionFlip ?? false).toBe(false);
  expect(views[2].sectionAreaMm2).toBeGreaterThan(0);

  // The direction of sight: the flag of the view, undone and redone.
  await page.getByTestId('tool-select').click();
  await page.getByTestId('view-list').locator('li').nth(2).click();
  await expect(page.getByTestId('view-section-flip')).not.toBeChecked();
  await page.getByTestId('view-section-flip').click();
  await expect(page.getByTestId('status')).toContainText('Направление взгляда разреза изменено');
  await expectNoError(page);
  expect((await sheet(page)).views[2].sectionFlip).toBe(true);
  await page.getByTestId('tool-select').click();
  await page.locator('body').press('Control+z');
  await expect(page.getByTestId('status')).toContainText('Отменено');
  expect((await sheet(page)).views[2].sectionFlip ?? false).toBe(false);
  // The ribs flag is not offered for a view with a path.
  await expect(page.getByTestId('view-ribs-unhatched')).toHaveCount(0);
});

// A1d: an extracted, an overlaid and a turned cross-section from the tool "Разрез" (the field "Изображение" and the turn), the flags in
// the panel of the view, undo. The overlaid figure lies on the front view at the trace of the plane, at its scale, without a letter.
test('extracted, overlaid and turned cross-sections: created from the tool, changed in the panel, undone', async ({ page }) => {
  await page.goto('/');
  await expect(page.getByTestId('status')).toContainText('Откройте документ', { timeout: 120_000 });
  await page.getByTestId('open-model').setInputFiles(bracket);
  await expect(page.getByTestId('sheet-svg').locator('svg')).toHaveCount(1);
  await page.getByTestId('add-base').click();
  await expect(page.getByTestId('view-V1')).toHaveCount(1);
  // The layout moves when a view joins the projection group: the front view is measured again before every click.
  const at = async (dx: number, dy: number) => {
    const sh = await sheet(page);
    const front = sh.views[0].bounds!;
    const k = sh.computedScale.ratio[0] / sh.computedScale.ratio[1];
    return screenOf(page, [front.minX + dx * k, front.minY + dy * k]);
  };

  // An extracted cross-section: plane x = 30 from a click in the front view; the free orientation is not needed, the side stays.
  await page.getByTestId('tool-section').click();
  await page.getByTestId('section-figure').selectOption('slice');
  const c1 = await at(30, 4);
  await page.mouse.click(c1.x, c1.y);
  await expect(page.getByTestId('status')).toContainText('Вынесенное сечение добавлено');
  await expectNoError(page);
  let views = (await sheet(page)).views as Array<Record<string, unknown>>;
  expect(views).toHaveLength(2);
  expect(views[1].sectionKind).toBe('slice');
  expect(views[1].sectionAreaMm2 as number).toBeGreaterThan(0);

  // An overlaid one from the same tool: stands outside the projection relation, no letter, at the scale of the front view.
  await page.getByTestId('section-figure').selectOption('overlay');
  const c2 = await at(20, 4);
  await page.mouse.click(c2.x, c2.y);
  await expect(page.getByTestId('status')).toContainText('Наложенное сечение добавлено');
  await expectNoError(page);
  views = (await sheet(page)).views as Array<Record<string, unknown>>;
  expect(views).toHaveLength(3);
  expect(views[2].sectionOverlay).toBe(true);

  // A turned extracted one: the turn field of the tool.
  await page.getByTestId('section-figure').selectOption('slice');
  await page.getByTestId('section-angle').fill('90');
  const c3 = await at(40, 4);
  await page.mouse.click(c3.x, c3.y);
  await expect(page.getByTestId('status')).toContainText('Вынесенное сечение добавлено');
  await expectNoError(page);
  views = (await sheet(page)).views as Array<Record<string, unknown>>;
  expect(views).toHaveLength(4);
  expect(views[3].sectionRotation).toBe(90);

  // The panel of the extracted section: the overlay flag and the turn; both are undone.
  await page.getByTestId('tool-select').click();
  await page.getByTestId('view-list').locator('li').nth(3).click();
  await expect(page.getByTestId('view-section-overlay')).not.toBeChecked();
  await page.getByTestId('view-section-rotation').fill('30');
  await expect(page.getByTestId('status')).toContainText('Поворот сечения изменён');
  await expectNoError(page);
  expect(((await sheet(page)).views as Array<Record<string, unknown>>)[3].sectionRotation).toBe(30);
  await page.getByTestId('tool-select').click();
  await page.locator('body').press('Control+z');
  await expect(page.getByTestId('status')).toContainText('Отменено');
  expect(((await sheet(page)).views as Array<Record<string, unknown>>)[3].sectionRotation).toBe(90);
});

// A1e: half view and half section from the panel of the front view: the switch, the axis direction and the side; the axis passes through
// the middle of the picture, the cutting plane through the model origin (the bracket is symmetric about y = 0). Undo brings the view back.
test('half view and half section: switched on in the panel of the view, axis and side changed, undone', async ({ page }) => {
  await page.goto('/');
  await expect(page.getByTestId('status')).toContainText('Откройте документ', { timeout: 120_000 });
  await page.getByTestId('open-model').setInputFiles(bracket);
  await expect(page.getByTestId('sheet-svg').locator('svg')).toHaveCount(1);
  await page.getByTestId('add-base').click();
  await expect(page.getByTestId('view-V1')).toHaveCount(1);
  await page.getByTestId('tool-select').click();
  await page.getByTestId('view-list').locator('li').nth(0).click();
  await expect(page.getByTestId('view-half-section')).not.toBeChecked();
  await expect(page.getByTestId('view-half-axis')).toHaveCount(0);

  await page.getByTestId('view-half-section').click();
  await expect(page.getByTestId('status')).toContainText('Половина разреза изменена');
  await expectNoError(page);
  let v = (await sheet(page)).views[0];
  expect(v.halfSection).not.toBeNull();
  expect(v.halfSection!.horizontal ?? false).toBe(false);
  expect(v.sectionAreaMm2 as number).toBeGreaterThan(0);
  expect(v.hatchedAreaMm2 as number).toBeCloseTo(v.sectionAreaMm2 as number, 6);
  const rightArea = v.sectionAreaMm2 as number;

  // The other side of the axis: the two halves of the figure add up to the figure of the plane.
  await page.getByTestId('view-half-flip').click();
  await expect(page.getByTestId('status')).toContainText('Половина разреза изменена');
  await expectNoError(page);
  v = (await sheet(page)).views[0];
  expect(v.halfSection!.flip).toBe(true);
  const leftArea = v.sectionAreaMm2 as number;
  expect(leftArea).toBeGreaterThan(0);
  expect(leftArea + rightArea).toBeGreaterThan(Math.max(leftArea, rightArea));

  // A horizontal axis.
  await page.getByTestId('view-half-axis').selectOption('horizontal');
  await expectNoError(page);
  expect((await sheet(page)).views[0].halfSection!.horizontal).toBe(true);

  // Switched off and undone.
  await page.getByTestId('view-half-section').click();
  await expect(page.getByTestId('status')).toContainText('Половина разреза выключена');
  expect((await sheet(page)).views[0].halfSection).toBeNull();
  await page.getByTestId('tool-select').click();
  await page.locator('body').press('Control+z');
  await expect(page.getByTestId('status')).toContainText('Отменено');
  expect((await sheet(page)).views[0].halfSection).not.toBeNull();
});

// A1f: the line of the boundary of a local section (with breaks) and the cutaway of a quarter on the isometric view. The local section is drawn
// on the front view as in drawing_tools.spec.ts; the cutaway tool is applied by a click on the isometric view (the edge along z through the point
// of the plane of the view under the click), shows in the panel of the view with a remove button and is undone. The areas and the lines that
// reach the files are checked in tests/wasm/drawing_sections.test.mjs and the native tests SectionsLevel2DocLocal.*, SectionsLevel2DocCutaway.*.
test('local section with a zigzag boundary and the cutaway of a quarter on the isometric view', async ({ page }) => {
  await page.goto('/');
  await expect(page.getByTestId('status')).toContainText('Откройте документ', { timeout: 120_000 });
  await page.getByTestId('open-model').setInputFiles(bracket);
  await expect(page.getByTestId('sheet-svg').locator('svg')).toHaveCount(1);
  await page.getByTestId('add-base').click();
  await expect(page.getByTestId('view-V1')).toHaveCount(1);
  await page.getByTestId('add-isometric').click();
  await expect(page.getByTestId('view-V2')).toHaveCount(1);
  await expectNoError(page);

  // Local section on the front view with the boundary with breaks (bounds = the profile 60 x 50 at the scale of the sheet).
  const b = (await sheet(page)).views[0].bounds!;
  const k = (b.maxX - b.minX) / 60;
  await page.getByTestId('tool-localSection').click();
  await page.getByTestId('local-depth').fill('15');
  await page.getByTestId('local-break').selectOption('zigzag');
  for (const [x, z] of [[33, 1], [47, 1], [47, 7], [33, 7]] as [number, number][]) {
    const p = await screenOf(page, [b.minX + k * x, b.minY + k * z]);
    await page.mouse.click(p.x, p.y);
  }
  await page.getByTestId('local-done').click();
  await expect(page.getByTestId('status')).toContainText('Местный разрез добавлен');
  await expectNoError(page);
  const ls = ((await sheet(page)).views[0] as unknown as { localSections: { breakStyle: string }[] }).localSections;
  expect(ls).toHaveLength(1);
  expect(ls[0].breakStyle).toBe('zigzag');
  await page.getByTestId('tool-select').click();
  await page.getByTestId('view-list').locator('li').nth(0).click();
  await expect(page.getByTestId('local-section-V1-0')).toContainText('с изломами');

  // Cutaway on the isometric view: the tool, a click in the middle of the view.
  const iso = (await sheet(page)).views[1].bounds!;
  await page.getByTestId('tool-cutaway').click();
  await page.getByTestId('cutaway-axis').selectOption('z');
  const mid = await screenOf(page, [(iso.minX + iso.maxX) / 2, (iso.minY + iso.maxY) / 2]);
  await page.mouse.click(mid.x, mid.y);
  await expect(page.getByTestId('status')).toContainText('Вырез четверти добавлен');
  await expectNoError(page);
  let v = (await sheet(page)).views[1] as unknown as { cutaway: { a: number[]; b: number[] } | null; sectionAreaMm2?: number; hatchedAreaMm2?: number };
  expect(v.cutaway).not.toBeNull();
  expect(v.cutaway!.a).toEqual([1, 0, 0]);
  expect(v.cutaway!.b).toEqual([0, -1, 0]);
  expect(v.sectionAreaMm2 as number).toBeGreaterThan(0);
  expect(v.hatchedAreaMm2 as number).toBeCloseTo(v.sectionAreaMm2 as number, 6);

  // The panel of the view lists it; removal and undo.
  await page.getByTestId('tool-select').click();
  await page.getByTestId('view-list').locator('li').nth(1).click();
  await expect(page.getByTestId('cutaway-V2')).toContainText('вырез четверти');
  await page.getByTestId('cutaway-V2').getByRole('button').click();
  await expect(page.getByTestId('status')).toContainText('Вырез четверти удалён');
  expect(((await sheet(page)).views[1] as unknown as { cutaway: unknown }).cutaway).toBeNull();
  await page.getByTestId('tool-select').click();
  await page.locator('body').press('Control+z');
  await expect(page.getByTestId('status')).toContainText('Отменено');
  v = (await sheet(page)).views[1] as unknown as typeof v;
  expect(v.cutaway).not.toBeNull();
});
