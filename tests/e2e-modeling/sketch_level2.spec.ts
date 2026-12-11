// Sketch level 2 end to end (docs/modeling/SKETCH.md, "Эскиз уровня 2"), against analytic
// references: a regular hexagon from the polygon tool (area 3/2 R^2 sqrt(3), four degrees of
// freedom); a conic whose measured length equals the numeric integral of the rational curve; a
// spline with a point on it; automatic constraints and dimensions; a block made, inserted rotated
// and scaled, and exploded; curves derived from a face of the body, which follow the body when it
// is widened; the context menu offers the constraints of the selection.
import { expect, test, Page } from '@playwright/test';

const GROUP = 1_000_000;

interface EditorState {
  definition: string;
  dof: number;
  constraints: { type: string; a: number; b: number; c: number; value: string; driven: boolean; measured: number; state: string }[];
  points: { x: number; y: number; fixed: boolean; defined: boolean }[];
  curves: { entity: number; type: string; construction: boolean; defined: boolean; projection: number; midpoint: [number, number] | null }[];
  regions: { index: number; area: number; selected: boolean }[] | null;
  message: string | null;
}

declare global {
  interface Window {
    bendcoreSketchEditor?: { getState(): EditorState; sketchToClient(x: number, y: number): { x: number; y: number } };
    bendcorePartModeler?: {
      getState(): { features: { id: string; type: string; state: string; messages: string[] }[]; properties: { volume: number | null } | null };
      idle(): Promise<void>;
      worldToClient(x: number, y: number, z: number): { x: number; y: number };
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

async function click(page: Page, x: number, y: number, shift = false, button: 'left' | 'right' = 'left') {
  const p = await page.evaluate(([a, b]) => window.bendcoreSketchEditor!.sketchToClient(a, b), [x, y]);
  await page.mouse.move(p.x, p.y);
  if (shift) await page.keyboard.down('Shift');
  await page.mouse.down({ button });
  await page.mouse.up({ button });
  if (shift) await page.keyboard.up('Shift');
}

async function expectVolume(page: Page, expected: number) {
  await expect
    .poll(async () => {
      const v = (await modeler(page)).properties?.volume;
      return v === null || v === undefined ? Infinity : Math.abs(v - expected) / expected;
    })
    .toBeLessThan(1e-7);
}

/** The editor solves in the worker: waits until the state satisfies the condition. */
async function until(page: Page, what: (s: EditorState) => boolean) {
  try {
    await expect.poll(async () => what(await editor(page))).toBe(true);
  } catch (e) {
    const s = await editor(page);
    throw new Error(`${(e as Error).message}\nstate: ${JSON.stringify({ ...s, points: s.points.length, curves: s.curves.map((c) => [c.entity, c.type]) })}`);
  }
}

async function openSketch(page: Page) {
  await page.getByTestId('sketch-draw').click();
  await expect(page.getByTestId('sketch-panel')).toBeVisible();
}

test.beforeEach(async ({ page }) => {
  page.on('pageerror', (e) => console.log('pageerror:', e.message));
  await page.goto('/');
  await expect(page.getByTestId('modeling-status')).toHaveText('Ядро готово');
});

test('regular polygon by the kernel: analytic area, four degrees of freedom, preview while drawing', async ({ page }) => {
  await openSketch(page);
  await page.getByTestId('tool-polygon').click();
  await page.getByTestId('sketch-param-sides').fill('6');
  await click(page, 50.4, 50.2);
  // Preview: the cursor on the rim shows the polygon before the second pick.
  const rim = await page.evaluate(() => window.bendcoreSketchEditor!.sketchToClient(70.4, 50.2));
  await page.mouse.move(rim.x, rim.y);
  await expect(page.locator('.sk-preview').first()).toBeAttached();
  await click(page, 70.4, 50.2);
  await until(page, (e) => e.curves.length === 7);
  const s = await editor(page);
  expect(s.message).toBeNull();
  expect(s.curves.filter((c) => c.type === 'line')).toHaveLength(6);
  expect(s.curves.filter((c) => c.type === 'circle' && c.construction)).toHaveLength(1);
  expect(s.dof).toBe(4);
  const R = Math.hypot(20, 0);
  expect(Math.abs(s.regions![0].area - 3 * R * R * Math.sin(Math.PI / 3)) / (1.5 * Math.sqrt(3) * R * R)).toBeLessThan(1e-6);
  // Circumscribed octagon: area of a polygon of inradius r is n r^2 tan(pi / n).
  await page.getByTestId('sketch-polygon-kind').selectOption('circumscribed');
  await page.getByTestId('sketch-param-sides').fill('8');
  await click(page, -50.4, 50.2);
  await click(page, -40.4, 50.2);
  await until(page, (e) => e.curves.length === 7 + 10);
  const s2 = await editor(page);
  expect(s2.message).toBeNull();
  expect(s2.curves.filter((c) => c.type === 'line')).toHaveLength(14);
  expect(s2.dof).toBe(8);
  const areas = s2.regions!.map((r) => r.area).sort((a, b) => a - b);
  expect(Math.abs(areas[0] - 8 * 100 * Math.tan(Math.PI / 8)) / areas[0]).toBeLessThan(1e-6);
  await page.getByTestId('sketch-cancel').click();
});

test('conic and a spline through points: measured length of the conic, point on the spline', async ({ page }) => {
  await openSketch(page);
  await page.getByTestId('tool-conic').click();
  await page.getByTestId('sketch-param-rho').fill('0.4');
  await click(page, -30.3, 0.2);
  await click(page, 29.7, 0.2);
  await click(page, -0.3, 40.2);
  await until(page, (e) => e.curves.length === 1);
  let s = await editor(page);
  expect(s.message).toBeNull();
  expect(s.curves.map((c) => c.type)).toEqual(['conic']);

  // Numeric length of the rational quadratic curve (weights 1, rho / (1 - rho), 1) by Simpson.
  const P = [[-30.3, 0.2], [-0.3, 40.2], [29.7, 0.2]];
  const w = 0.4 / 0.6;
  const at = (t: number): [number, number] => {
    const b = [(1 - t) ** 2, 2 * w * t * (1 - t), t * t];
    const d = b[0] + b[1] + b[2];
    return [(b[0] * P[0][0] + b[1] * P[1][0] + b[2] * P[2][0]) / d, (b[0] * P[0][1] + b[1] * P[1][1] + b[2] * P[2][1]) / d];
  };
  let length = 0;
  const N = 20000;
  let prev = at(0);
  for (let i = 1; i <= N; ++i) {
    const q = at(i / N);
    length += Math.hypot(q[0] - prev[0], q[1] - prev[1]);
    prev = q;
  }
  await page.getByTestId('tool-select').click();
  await click(page, at(0.5)[0], at(0.5)[1]);
  await page.getByTestId('constraint-curve-length').click();
  // The dimension is a reference one while it is entered: its text is the length measured by the kernel
  // (three decimals).
  const input = page.getByTestId('dim-input');
  await expect(input).toBeVisible();
  const measured = Number(await input.inputValue());
  expect(Math.abs(measured - length)).toBeLessThan(6e-4);
  await page.keyboard.press('Escape');

  // Spline through four points; a point is put on it.
  await page.getByTestId('tool-spline-fit').click();
  for (const [x, y] of [[-60, -40], [-20, -10], [20, -50], [60, -20]]) await click(page, x, y);
  await page.keyboard.press('Enter');
  await until(page, (e) => e.curves.length === 2);
  s = await editor(page);
  expect(s.curves.map((c) => c.type)).toEqual(['conic', 'interpolated-spline']);
  const before = s.dof;
  await page.getByTestId('tool-point').click();
  await click(page, 0, -60);
  await until(page, (e) => e.points.length === 8);
  await page.getByTestId('tool-select').click();
  s = await editor(page);
  const spline = s.curves.find((c) => c.type === 'interpolated-spline')!;
  const pointIndex = s.points.findIndex((p) => Math.hypot(p.x - 0, p.y + 60) < 1e-6);
  expect(pointIndex).toBeGreaterThanOrEqual(0);
  expect((await editor(page)).dof).toBe(before + 2);
  await click(page, spline.midpoint![0], spline.midpoint![1]);
  await click(page, 0, -60, true);
  await page.getByTestId('constraint-point-on').click();
  await until(page, (e) => e.constraints.length === 1);
  s = await editor(page);
  expect(s.message).toBeNull();
  const k = s.constraints.findIndex((c) => c.type === 'point-on');
  expect(k).toBeGreaterThanOrEqual(0);
  expect(s.constraints[k]).toMatchObject({ a: pointIndex, b: spline.entity });
  // The point left the free position: one degree of freedom of two is removed.
  expect(s.dof).toBe(before + 1);
  await page.getByTestId('sketch-cancel').click();
});

test('auto constraints and auto dimensions', async ({ page }) => {
  await openSketch(page);
  // Two circles of the same radius: equal radius is found; a triangle is dimensioned to full definition.
  await page.getByTestId('tool-circle').click();
  await click(page, -50.2, 40.1);
  await click(page, -40.2, 40.1);
  await click(page, 50.2, 40.1);
  await click(page, 60.2, 40.1);
  await until(page, (e) => e.curves.length === 2);
  await page.getByTestId('sketch-auto-constrain').click();
  await until(page, (e) => e.constraints.length === 1);
  let s = await editor(page);
  expect(s.message).toContain('1');
  expect(s.constraints.map((c) => c.type)).toEqual(['equal']);
  await page.getByTestId('tool-line').click();
  await click(page, 0.2, 0.1);
  await click(page, 30.2, 0.1);
  await click(page, 10.2, 20.1);
  await click(page, 0.2, 0.1);
  await page.keyboard.press('Escape');
  await until(page, (e) => e.curves.length === 5);
  await page.getByTestId('sketch-auto-dimension').click();
  await until(page, (e) => e.definition === 'fully-defined' && e.dof === 0);
  s = await editor(page);
  expect(s.message).not.toBeNull();
  expect(s.definition).toBe('fully-defined');
  expect(s.dof).toBe(0);
  // The dimensions were measured from the geometry: the triangle is the drawn one.
  const xs = s.points.map((p) => p.x);
  expect(Math.max(...xs.filter((x) => x < 40 && x > 5))).toBeGreaterThan(5);
  await page.getByTestId('sketch-cancel').click();
});

test('block: make, insert rotated and scaled, explode', async ({ page }) => {
  await openSketch(page);
  await page.getByTestId('tool-rectangle').click();
  await click(page, 10.2, 10.1);
  await click(page, 30.2, 25.1);
  await until(page, (e) => e.curves.length === 4);
  await page.getByTestId('tool-select').click();
  await click(page, 20.2, 10.1);
  for (const [x, y] of [[30.2, 17.6], [20.2, 25.1], [10.2, 17.6]]) await click(page, x, y, true);
  await page.getByTestId('sketch-make-block').click();
  await until(page, (e) => e.curves.length === 4 && e.curves.every((c) => c.entity > GROUP));
  let s = await editor(page);
  expect(s.message).toContain('4');
  expect(s.curves).toHaveLength(4);
  expect(s.curves.every((c) => c.entity > GROUP)).toBe(true);
  // Insert the block at (60, -40) rotated by 90 degrees and scaled 2.
  await page.getByTestId('tool-insert-block').click();
  await page.getByTestId('sketch-param-blockAngle').fill('90');
  await page.getByTestId('sketch-param-blockScale').fill('2');
  await click(page, 60, -40);
  await until(page, (e) => e.curves.length === 8);
  s = await editor(page);
  expect(s.message).toContain('вставлен');
  expect(s.curves).toHaveLength(8);
  expect(s.curves.filter((c) => c.entity > 2 * GROUP)).toHaveLength(4);
  // Explode the second instance: its four sides become plain curves.
  await page.getByTestId('tool-select').click();
  // Local x = 0..20, y = 0..15 about (60, -40): (x, y) -> (60 - 2y, -40 + 2x); the side y = 0 is x = 60, y in -40..0.
  await click(page, 60, -20);
  await page.getByTestId('sketch-explode-block').click();
  await until(page, (e) => e.curves.some((c) => c.entity < GROUP));
  s = await editor(page);
  expect(s.curves.filter((c) => c.entity < GROUP)).toHaveLength(4);
  expect(s.curves.filter((c) => c.entity > GROUP)).toHaveLength(4);
  await page.getByTestId('sketch-cancel').click();
});

test('context menu offers the constraints of the selection', async ({ page }) => {
  await openSketch(page);
  await page.getByTestId('tool-line').click();
  await click(page, 0.2, 0.1);
  await click(page, 40.2, 30.1);
  await until(page, (e) => e.curves.length === 1);
  await page.keyboard.press('Escape');
  await page.getByTestId('tool-select').click();
  await click(page, 20.2, 15.1, false, 'right');
  const menu = page.getByTestId('sketch-context-menu');
  await expect(menu.locator('.context-menu-item')).not.toHaveCount(0);
  await expect(menu.getByText('Горизонтальность')).toBeVisible();
  await menu.getByText('Горизонтальность').click();
  await until(page, (e) => e.constraints.length === 1);
  const s = await editor(page);
  expect(s.constraints.map((c) => c.type)).toContain('horizontal');
  await page.getByTestId('sketch-cancel').click();
});

test('curves derived from a face follow the body', async ({ page }) => {
  await page.getByTestId('add-Sketch').click();
  await page.getByTestId('sketch-width').fill('60');
  await page.getByTestId('sketch-height').fill('40');
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  await page.getByTestId('add-Extrude').click();
  await page.getByTestId('param-distance').fill('10');
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  await expectVolume(page, 60 * 40 * 10);
  const baseSketch = (await modeler(page)).features[0].id;

  const top = await page.evaluate(() => window.bendcorePartModeler!.worldToClient(30, 20, 10));
  await page.mouse.click(top.x, top.y);
  await page.getByTestId('sketch-plane').selectOption('face');
  await openSketch(page);
  await page.getByTestId('tool-derive-offset').click();
  await page.getByTestId('sketch-param-deriveDistance').fill('-5');
  await page.getByTestId('sketch-fit').click();
  let s = await editor(page);
  for (const [x, y] of [[30, 20], [-30, 20], [30, -20], [-30, -20]]) {
    await click(page, x, y);
    s = await editor(page);
    if (s.curves.length > 0) break;
  }
  expect(s.message).toContain('4');
  expect(s.curves).toHaveLength(4);
  expect(s.curves.every((c) => c.entity > GROUP && c.type === 'line')).toBe(true);
  expect(Math.abs(s.regions![0].area - 50 * 30)).toBeLessThan(1e-6);
  await page.getByTestId('sketch-exit').click();
  await expect(page.getByTestId('sketch-panel')).toHaveCount(0);
  const derivedSketch = (await modeler(page)).features[2].id;
  await page.getByTestId('add-Extrude').click();
  await page.getByTestId('link-sketch').selectOption(derivedSketch);
  await page.getByTestId('param-distance').fill('5');
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  await expectVolume(page, 60 * 40 * 10 + 50 * 30 * 5);

  // The block is widened 60 -> 80: the derived curves follow.
  await page.getByTestId(`tree-menu-${baseSketch}`).click();
  await page.getByTestId('action-edit').click();
  const widthField = page.locator('[data-testid^="dim-c"]').first();
  await expect(widthField).toHaveValue('60');
  await widthField.fill('80');
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  await expectVolume(page, 80 * 40 * 10 + 70 * 30 * 5);
  expect((await modeler(page)).features.map((f) => f.state)).toEqual(['ok', 'ok', 'ok', 'ok']);
});
