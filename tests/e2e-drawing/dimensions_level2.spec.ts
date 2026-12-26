// Dimensions of level 2 (format v5) in the drawing editor end to end
// (docs/ui/DRAWING_UI.md, "Размеры уровня 2"). On the reference bracket
// (tests/wasm/fixtures/bracket.part.json, A = 60, T = 8, inner fillet r = 4) the user
// picks the fillet arc with «Длина дуги» - the value is r * pi / 2; two vertical edges with
// «Координатный» give T; a linear dimension gets the half dimension and the thickness sign from
// the list of dimensions - the value doubles and the text starts with «s».
import { expect, test, Page } from '@playwright/test';
import fs from 'fs';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const bracket = path.join(root, 'tests/wasm/fixtures/bracket.part.json');
const out = path.join(root, 'test-results/drawing');

type Bounds = { minX: number; minY: number; maxX: number; maxY: number };
interface Dim {
  id: string;
  type: string;
  value?: number;
  text?: string;
  half?: boolean;
  notation?: string;
}
interface EditorState {
  error: { code: string; message: string } | null;
  description: { sheets: { id: string; views: { id: string; bounds?: Bounds }[]; dimensions: Dim[] }[] } | null;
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

const dims = async (page: Page) => (await state(page)).description!.sheets[0].dimensions;

/** Screen point in the middle of the longest visible vertical edge of the view at sheet x. */
async function verticalEdgeAt(page: Page, view: string, x: number) {
  const edges = page.locator(`[data-view="${view}"][data-kind="line"][data-visible="1"]`);
  let best: { id: string; len: number } | null = null;
  for (let i = 0; i < (await edges.count()); ++i) {
    const pts = JSON.parse((await edges.nth(i).getAttribute('data-points'))!) as [number, number][];
    if (Math.abs(pts[0][0] - pts[1][0]) > 1e-6 || Math.abs(pts[0][0] - x) > 1e-6) continue;
    const len = Math.abs(pts[1][1] - pts[0][1]);
    if (!best || len > best.len) best = { id: (await edges.nth(i).getAttribute('data-testid'))!, len };
  }
  expect(best, `vertical edge of ${view} at x = ${x}`).not.toBeNull();
  const b = (await page.getByTestId(best!.id).boundingBox())!;
  return { x: b.x + b.width / 2, y: b.y + b.height / 2 };
}

test('level-2 dimensions: arc length, ordinate, half dimension, thickness sign', async ({ page }) => {
  fs.mkdirSync(out, { recursive: true });
  await page.goto('/');
  await expect(page.getByTestId('status')).toContainText('Откройте документ', { timeout: 120_000 });
  await page.getByTestId('open-model').setInputFiles(bracket);
  await expect(page.getByTestId('sheet-svg').locator('svg')).toHaveCount(1);
  await page.getByTestId('add-base').click();
  await expect(page.getByTestId('view-V1')).toHaveCount(1);
  await expectNoError(page);
  const b = (await state(page)).description!.sheets[0].views[0].bounds!;
  const k = (b.maxX - b.minX) / 60;
  await page.getByTestId('ribbon-tab-dimensions').click();

  // Arc length of the fillet: the arc is picked, the dimension is made at once (one pick is enough).
  await page.getByTestId('tool-arcLength').click();
  const arc = page.locator('[data-view="V1"][data-kind="arc"][data-visible="1"]').first();
  // The middle of the arc itself (the middle of its bounding box lies off the curve).
  const at = await arc.evaluate((el) => {
    const path = el as unknown as SVGPathElement;
    const pt = path.getPointAtLength(path.getTotalLength() / 2);
    const m = path.getScreenCTM()!;
    return { x: m.a * pt.x + m.c * pt.y + m.e, y: m.b * pt.x + m.d * pt.y + m.f };
  });
  await page.mouse.click(at.x, at.y);
  await expect(page.getByTestId('status')).toContainText('Длина дуги');
  await expectNoError(page);
  let all = await dims(page);
  expect(all).toHaveLength(1);
  expect(all[0].type).toBe('arcLength');
  expect(all[0].value!).toBeCloseTo((4 * Math.PI) / 2, 6);
  expect(all[0].text!.startsWith('∩')).toBe(true);

  // Ordinate T: the back of the wall (x = 0) is the origin, the inner face of the wall (x = T) the point.
  await page.getByTestId('tool-ordinate').click();
  for (const x of [0, 8]) {
    const p = await verticalEdgeAt(page, 'V1', b.minX + k * x);
    await page.mouse.click(p.x, p.y);
  }
  await expect(page.getByTestId('status')).toContainText('Координатный');
  await expectNoError(page);
  all = await dims(page);
  const ord = all.find((d) => d.type === 'ordinate')!;
  expect(Math.abs(ord.value!)).toBeCloseTo(8, 6);

  // Linear dimension T, then the half dimension and the thickness sign from the list.
  await page.getByTestId('tool-dimension').click();
  for (const x of [0, 8]) {
    const p = await verticalEdgeAt(page, 'V1', b.minX + k * x);
    await page.mouse.click(p.x, p.y);
  }
  await expectNoError(page);
  const lin = (await dims(page)).find((d) => d.type === 'horizontal')!;
  expect(lin.value).toBeCloseTo(8, 6);
  await state(page); // the editor is idle: the list of dimensions is final
  await page.getByTestId(`dimension-half-${lin.id}`).click();
  await expect(page.getByTestId(`dimension-half-${lin.id}`)).toBeChecked();
  await expectNoError(page);
  let l2 = (await dims(page)).find((d) => d.id === lin.id)!;
  expect(l2.half).toBe(true);
  expect(l2.value).toBeCloseTo(16, 6);
  await page.getByTestId(`dimension-notation-${lin.id}`).selectOption('thickness');
  await expectNoError(page);
  l2 = (await dims(page)).find((d) => d.id === lin.id)!;
  expect(l2.notation).toBe('thickness');
  expect(l2.text!.startsWith('s')).toBe(true);
  await page.screenshot({ path: path.join(out, 'dimensions_level2.png') });
});
