// Curve by an equation in the sketch (stage E5a, docs/modeling/SKETCH_EQUATION_CURVE.md), end to end:
//   - the button "Кривая по уравнению" (group "Рисование", tool-equation-curve) opens the panel; the parabola y = x^2/20 over [-10, 10]
//     closed by a line has the area of the Archimedes segment 2/3 * 20 * 5 = 66.667 and the extrusion by 10 has the volume 666.67;
//   - a circle drawn inside it with a diameter dimension 2: the volume is (66.667 - pi r^2) * 10 and follows the diameter 2 -> 3 (r 1 -> 1.5);
//   - a circle x = 10 cos t, y = 10 sin t over [0, 360] is one closed spline: area pi * 100, volume pi * 100 * 10;
//   - a polar curve r(t) (the mode changes the fields); the report under the panel and the message name the way the curve was closed;
//   - refusals: an empty expression, a reversed range, an unknown name, a value that is not finite; the sketch stays as it was.
// State is read through window.bendcoreSketchEditor / window.bendcorePartModeler; clicks go to sketch coordinates.
import { expect, test, Page } from '@playwright/test';

interface EditorState {
  tool: string;
  definition: string;
  dof: number;
  constraints: { type: string; a: number; b: number; c: number; value: string; driven: boolean; measured: number; state: string }[];
  points: { x: number; y: number; fixed: boolean; defined: boolean }[];
  curves: { entity: number; type: string; construction?: boolean; defined: boolean; projection: number }[];
  regions: { index: number; area: number; selected: boolean }[] | null;
  selection: string[];
  message: string | null;
}

declare global {
  interface Window {
    bendcoreSketchEditor?: { getState(): EditorState; sketchToClient(x: number, y: number): { x: number; y: number } };
    bendcorePartModeler?: {
      getState(): {
        features: { id: string; type: string; state: string; messages: string[] }[];
        properties: { volume: number | null } | null;
        error: string | null;
      };
      idle(): Promise<void>;
    };
  }
}

const editor = (page: Page) =>
  page.evaluate(async () => {
    await window.bendcorePartModeler!.idle();
    return window.bendcoreSketchEditor!.getState();
  });
const modeler = (page: Page) =>
  page.evaluate(async () => {
    await window.bendcorePartModeler!.idle();
    return window.bendcorePartModeler!.getState();
  });

async function click(page: Page, x: number, y: number) {
  const p = await page.evaluate(([a, b]) => window.bendcoreSketchEditor!.sketchToClient(a, b), [x, y]);
  await page.mouse.move(p.x, p.y);
  await page.mouse.down();
  await page.mouse.up();
}

async function dimension(page: Page, picks: [number, number][], text: [number, number], value: string) {
  for (const [x, y] of picks) await click(page, x, y);
  await click(page, text[0], text[1]);
  const input = page.getByTestId('dim-input');
  await expect(input).toBeVisible();
  await input.fill(value);
  await input.press('Enter');
  await expect(input).toHaveCount(0);
}

/** The editor state once `ready` holds (a click is handled after the commit queue: the state may lag a moment). */
async function until(page: Page, ready: (s: EditorState) => boolean): Promise<EditorState> {
  await expect.poll(async () => ready(await editor(page))).toBe(true);
  return editor(page);
}

const areas = (s: EditorState) => (s.regions ?? []).map((r) => r.area).sort((a, b) => a - b);

/** Volume of the final shape within a relative tolerance (the spline area is exact to (L + chord) * tolerance). */
async function expectVolumeNear(page: Page, expected: number, relative: number) {
  await expect
    .poll(async () => {
      const v = (await modeler(page)).properties?.volume;
      return v === null || v === undefined ? Infinity : Math.abs(v - expected) / expected;
    })
    .toBeLessThan(relative);
}

async function fillPanel(page: Page, fields: Record<string, string>) {
  for (const [id, value] of Object.entries(fields)) await page.getByTestId(`sketch-equation-${id}`).fill(value);
}

async function openPanel(page: Page) {
  await page.getByTestId('tool-equation-curve').click();
  await expect(page.getByTestId('sketch-equation-panel')).toBeVisible();
}

async function edit(page: Page, sketchId: string) {
  await page.getByTestId(`tree-menu-${sketchId}`).click();
  await page.getByTestId('action-editSketch').click();
  await expect(page.getByTestId('sketch-panel')).toBeVisible();
}

test.beforeEach(async ({ page }) => {
  await page.goto('/');
  await expect(page.getByTestId('modeling-status')).toHaveText('Ядро готово');
  await page.getByTestId('sketch-draw').click();
  await expect(page.getByTestId('sketch-panel')).toBeVisible();
});

test('parabola closed by a line: the Archimedes segment 66.667, extrusion 666.67; a circle with a diameter dimension inside it follows the diameter', async ({ page }) => {
  const D = 10;
  await expect(page.getByTestId('tool-equation-curve')).toHaveAttribute('aria-pressed', 'false');
  await openPanel(page);
  await expect(page.getByTestId('tool-equation-curve')).toHaveAttribute('aria-pressed', 'true');
  await expect(page.getByTestId('sketch-equation-panel')).toHaveAttribute('data-mode', 'cartesian');
  await fillPanel(page, { y: 'x^2/20', t0: '-10', t1: '10', tolerance: '0.001' });
  await page.getByTestId('sketch-equation-closed').check();
  await page.getByTestId('sketch-equation-run').click();
  const result = page.getByTestId('sketch-equation-result');
  await expect(result).toBeVisible();
  await expect(result).toHaveAttribute('data-closed', 'line');
  expect(Number(await result.getAttribute('data-deviation'))).toBeLessThanOrEqual(0.001);
  const length = 10 * (Math.sqrt(2) + Math.asinh(1));
  expect(Math.abs(Number(await result.getAttribute('data-length')) - length)).toBeLessThan(length * 1e-3);
  let s = await until(page, (e) => e.curves.length === 2 && (e.regions ?? []).length === 1);
  expect(s.curves.map((c) => c.type).sort()).toEqual(['interpolated-spline', 'line']);
  expect(s.definition).toBe('fully-defined');
  expect(Math.abs(areas(s)[0] - (2 / 3) * 20 * 5)).toBeLessThan((length + 20) * 1e-3);
  expect(s.message).toMatch(/Кривая построена и замкнута отрезком/);
  await page.getByTestId('sketch-equation-close').click();
  await expect(page.getByTestId('sketch-equation-panel')).toHaveCount(0);

  // A circle inside the segment, dimensioned by its diameter.
  await page.getByTestId('tool-circle').click();
  await click(page, 0, 2.5);
  await click(page, 1, 2.5);
  s = await until(page, (e) => e.curves.length === 3);
  // Zoom to the drawing so that the circle is many pixels wide and the pick on it is certain.
  await page.getByTestId('sketch-fit').click();
  await page.getByTestId('tool-dimension').click();
  await dimension(page, [[0, 3.5]], [3, 4], '2'); // a circle gets a diameter dimension: 2 = radius 1
  s = await until(page, (e) => e.constraints.some((c) => c.type === 'diameter' && !c.driven));
  const ring = (r: number) => 2 * 20 * 5 / 3 - Math.PI * r * r;
  await until(page, (e) => (e.regions ?? []).length === 2);
  await page.getByTestId('sketch-exit').click();
  const sketchId = (await modeler(page)).features[0].id;
  await page.getByTestId('add-Extrude').click();
  await expect(page.getByTestId('link-sketch')).toHaveValue(sketchId);
  await page.getByTestId('param-distance').fill(String(D));
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  await expectVolumeNear(page, ring(1) * D, 2e-3);

  // The diameter dimension changes (2 -> 3: radius 1.5): the extrusion follows, the curve stays (its points are numbers).
  await edit(page, sketchId);
  s = await editor(page);
  const diameterKey = s.constraints.findIndex((c) => c.type === 'diameter' && !c.driven) + 1;
  await page.getByTestId(`sketch-dim-${diameterKey}`).dblclick();
  await page.getByTestId('dim-input').fill('3');
  await page.getByTestId('dim-input').press('Enter');
  await expect(page.getByTestId('dim-input')).toHaveCount(0);
  await until(page, (e) => e.constraints.some((c) => c.type === 'diameter' && Math.abs(c.measured - 3) < 1e-9));
  await page.getByTestId('sketch-exit').click();
  await expectVolumeNear(page, ring(1.5) * D, 2e-3);
});

test('parametric circle closes on itself: area pi R^2 and the volume of the cylinder', async ({ page }) => {
  await openPanel(page);
  await page.getByTestId('sketch-equation-mode-parametric').check();
  await expect(page.getByTestId('sketch-equation-panel')).toHaveAttribute('data-mode', 'parametric');
  await expect(page.getByTestId('sketch-equation-x')).toHaveValue('10*cos(t)');
  await expect(page.getByTestId('sketch-equation-t1')).toHaveValue('360');
  await fillPanel(page, { tolerance: '0.001' });
  await page.getByTestId('sketch-equation-closed').check();
  await page.getByTestId('sketch-equation-run').click();
  const result = page.getByTestId('sketch-equation-result');
  await expect(result).toHaveAttribute('data-closed', 'curve');
  const perimeter = 20 * Math.PI;
  expect(Math.abs(Number(await result.getAttribute('data-length')) - perimeter)).toBeLessThan(perimeter * 1e-3);
  const s = await until(page, (e) => e.curves.length === 1 && (e.regions ?? []).length === 1);
  expect(s.curves[0].type).toBe('interpolated-spline');
  expect(Math.abs(areas(s)[0] - 100 * Math.PI)).toBeLessThan(perimeter * 1e-3);
  expect(s.message).toMatch(/замкнута/);
  await page.getByTestId('sketch-exit').click();
  await page.getByTestId('add-Extrude').click();
  await page.getByTestId('param-distance').fill('10');
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  await expectVolumeNear(page, 1000 * Math.PI, 1e-3);
});

test('polar mode: the spiral r = t pi / 180 stays open; a second click on the button closes the panel', async ({ page }) => {
  await openPanel(page);
  await page.getByTestId('sketch-equation-mode-polar').check();
  await expect(page.getByTestId('sketch-equation-r')).toHaveValue('t*pi/180');
  await fillPanel(page, { tolerance: '0.001' });
  await page.getByTestId('sketch-equation-run').click();
  const result = page.getByTestId('sketch-equation-result');
  await expect(result).toHaveAttribute('data-closed', 'none');
  const a = 2 * Math.PI;
  const length = 0.5 * (a * Math.sqrt(1 + a * a) + Math.asinh(a));
  expect(Math.abs(Number(await result.getAttribute('data-length')) - length)).toBeLessThan(length * 1e-3);
  const s = await until(page, (e) => e.curves.length === 1);
  expect(s.regions ?? []).toHaveLength(0);
  expect(s.message).toMatch(/Кривая построена:/);
  await page.getByTestId('tool-equation-curve').click();
  await expect(page.getByTestId('sketch-equation-panel')).toHaveCount(0);
});

test('refusals: empty expression, reversed range, unknown name and a value that is not finite leave the sketch as it was', async ({ page }) => {
  await openPanel(page);
  await fillPanel(page, { y: '' });
  await page.getByTestId('sketch-equation-run').click();
  let s = await until(page, (e) => e.message !== null);
  expect(s.message).toMatch(/Введите выражение y\(x\)/);
  await fillPanel(page, { y: 'x', t0: '5', t1: '1' });
  await page.getByTestId('sketch-equation-run').click();
  await until(page, (e) => /Верхняя граница/.test(e.message ?? ''));
  await fillPanel(page, { y: 'k*x', t0: '0', t1: '1' });
  await page.getByTestId('sketch-equation-run').click();
  await until(page, (e) => /неизвестное имя «k»/.test(e.message ?? ''));
  await fillPanel(page, { y: '1/x', t0: '0', t1: '1' });
  await page.getByTestId('sketch-equation-run').click();
  s = await until(page, (e) => /при x = 0/.test(e.message ?? ''));
  await fillPanel(page, { y: 'x', tolerance: '0' });
  await page.getByTestId('sketch-equation-run').click();
  await until(page, (e) => /Допуск должен быть числом/.test(e.message ?? ''));
  expect(s.curves).toHaveLength(0);
  expect(s.points).toHaveLength(0);
  await expect(page.getByTestId('sketch-equation-result')).toHaveCount(0);
});
