// Level-2 sheet items (format v5) in the drawing editor end to end (docs/ui/DRAWING_UI.md,
// "Размеры уровня 2"). Plate with holes (tests/wasm/fixtures/hole_plate.part.json, 60 x 50 x 20; holes
// at (10, 40), (15, 15), (45, 15), (30, 35) from the corner), top view:
//  - «Таблица координат»: the hole at (10, 40) is the origin, the other three are the points; the rows
//    are the differences of the construction coordinates; the variable hx moves the first counterbore
//    and the table follows;
//  - «Координатные от начала»: ordinates 5, 20 and 35 along X in one group;
//  - «Обозначение отверстий» (edge of the entry face): three notes, two identical counterbores in one;
//  - «Таблица отверстий по грани»: the base of the coordinates is picked on the view;
//  - general tolerances: the class m puts the line into the technical requirements.
import { expect, test, Page } from '@playwright/test';
import fs from 'fs';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const plate = path.join(root, 'tests/wasm/fixtures/hole_plate.part.json');
const out = path.join(root, 'test-results/drawing');

interface EditorState {
  error: { code: string; message: string } | null;
  description: {
    sheets: {
      dimensions: { id: string; type: string; value?: number; group: string | null; groupMode?: string }[];
      coordinateTables: { id: string; state: string | null; count: number; table?: { rows: string[][] } }[];
      holeNotes: { id: string; state: string | null; notes?: string[] }[];
      holeTables: { id: string; state: string | null; hasOrigin: boolean; hasFace: boolean; table?: { rows: string[][] } }[];
      generalTolerances: { linear: string; line: string } | null;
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
const num = (s: string) => Number(s.replace('\u2212', '-').replace(',', '.'));

/** Screen points on the smallest visible circle of each hole of the view, holes ordered by x: 10, 15, 30, 45. */
async function holePoints(page: Page, view: string) {
  const circles = await page.locator(`[data-view="${view}"][data-kind="circle"][data-visible="1"]`).evaluateAll((els) =>
    els.map((el) => {
      const path = el as unknown as SVGPathElement;
      const bb = path.getBBox();
      const pt = path.getPointAtLength(0);
      const m = path.getScreenCTM()!;
      return {
        id: el.getAttribute('data-testid')!,
        cx: bb.x + bb.width / 2,
        cy: bb.y + bb.height / 2,
        r: bb.width / 2,
        x: m.a * pt.x + m.c * pt.y + m.e,
        y: m.b * pt.x + m.d * pt.y + m.f,
      };
    }),
  );
  const holes: (typeof circles)[number][] = [];
  for (const c of circles) {
    const same = holes.findIndex((h) => Math.hypot(h.cx - c.cx, h.cy - c.cy) < 1e-3);
    if (same < 0) holes.push(c);
    else if (c.r < holes[same].r) holes[same] = c;
  }
  expect(holes).toHaveLength(4);
  return holes.sort((a, b) => a.cx - b.cx);
}

test('level-2 items: coordinate table, ordinates, hole notes, hole table by picks, general tolerances', async ({ page }) => {
  fs.mkdirSync(out, { recursive: true });
  await page.goto('/');
  await expect(page.getByTestId('status')).toContainText('Откройте документ', { timeout: 120_000 });
  await page.getByTestId('open-model').setInputFiles(plate);
  await expect(page.getByTestId('sheet-svg').locator('svg')).toHaveCount(1);
  await page.getByTestId('add-base').click();
  await expect(page.getByTestId('view-V1')).toHaveCount(1);
  await page.getByTestId('add-top').click();
  await expect(page.getByTestId('view-list').locator('li')).toHaveCount(2);
  await expectNoError(page);
  await page.getByTestId('ribbon-tab-dimensions').click();

  // Coordinate table: the origin is the hole at x = 10, then the holes at x = 15, 30, 45.
  await page.getByTestId('tool-coordinateTable').click();
  let holes = await holePoints(page, 'V2');
  for (const h of holes) await page.mouse.click(h.x, h.y);
  await expect(page.getByTestId('picks')).toHaveText('Выбрано рёбер: 4');
  await page.getByTestId('range-create-coordinateTable').click();
  await expect(page.getByTestId('status')).toContainText('Таблица координат добавлена');
  await expectNoError(page);
  let s = await sheet(page);
  expect(s.coordinateTables).toHaveLength(1);
  const rows = s.coordinateTables[0].table!.rows.map((r) => [num(r[1]), num(r[2])]);
  // Differences of the construction coordinates from (10, 40): (5, -25), (20, -5), (35, -25).
  expect(rows).toEqual([[5, -25], [20, -5], [35, -25]]);
  await expect(page.getByTestId(`coordinate-table-${s.coordinateTables[0].id}`)).toHaveAttribute('data-count', '3');

  // Ordinates along X from the same origin, one group.
  await page.getByTestId('tool-ordinateGroup').click();
  holes = await holePoints(page, 'V2');
  for (const h of holes) await page.mouse.click(h.x, h.y);
  await page.getByTestId('range-create-ordinateGroup').click();
  await expect(page.getByTestId('status')).toContainText('Координатные размеры');
  await expectNoError(page);
  s = await sheet(page);
  const ords = s.dimensions.filter((d) => d.type === 'ordinate');
  expect(ords).toHaveLength(3);
  expect(new Set(ords.map((d) => d.group)).size).toBe(1);
  expect(ords.every((d) => d.groupMode === 'ordinate')).toBe(true);
  expect(ords.map((d) => Math.abs(d.value!)).sort((a, b) => a - b)).toEqual([5, 20, 35]);

  // Simplified hole notes by the entry face: the face of the picked circle edge.
  await page.getByTestId('tool-holeNotes').click();
  holes = await holePoints(page, 'V2');
  await page.mouse.click(holes[0].x, holes[0].y); // the plain hole: its only circle is on the top face
  await expect(page.getByTestId('status')).toContainText('Упрощённое обозначение');
  await expectNoError(page);
  s = await sheet(page);
  expect(s.holeNotes).toHaveLength(1);
  expect(s.holeNotes[0].state).toBe('ok');
  expect(s.holeNotes[0].notes!.some((n) => n.startsWith('2 отв.'))).toBe(true);

  // Hole table: the face is the one of the plain hole's edge, the base of the coordinates is the hole at x = 15.
  await page.getByTestId('tool-holeTable').click();
  holes = await holePoints(page, 'V2');
  await page.mouse.click(holes[0].x, holes[0].y);
  await page.mouse.click(holes[1].x, holes[1].y);
  await page.getByTestId('range-create-holeTable').click();
  await expect(page.getByTestId('status')).toContainText('Таблица отверстий добавлена');
  await expectNoError(page);
  s = await sheet(page);
  const ht = s.holeTables[s.holeTables.length - 1];
  expect(ht.state).toBe('ok');
  expect(ht.hasOrigin && ht.hasFace).toBe(true);
  const hrows = ht.table!.rows.map((r) => [num(r[1]), num(r[2])]);
  expect(hrows).toContainEqual([0, 0]);
  expect(hrows).toContainEqual([30, 0]);

  // General tolerances: class m, then removed.
  await page.getByTestId('general-tolerances').selectOption('m');
  await expect(page.getByTestId('status')).toContainText('Общие допуски');
  await expectNoError(page);
  s = await sheet(page);
  expect(s.generalTolerances!.line).toBe('Общие допуски по ГОСТ 30893.1-m');
  await expect(page.getByTestId('sheet-svg')).toContainText('Общие допуски по ГОСТ 30893.1-m');
  await page.screenshot({ path: path.join(out, 'level2_items.png') });
  await page.getByTestId('general-tolerances').selectOption('');
  s = await sheet(page);
  expect(s.generalTolerances).toBeNull();
});
