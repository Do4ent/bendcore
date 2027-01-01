// Editing commands of the sketch ribbon end to end (docs/ui/SKETCH_EDITOR.md, "Команды правки в
// ленте"): offset of a whole rectangle from one pick (ring areas 2d(W+H)+πd² and (W+2d)(H+2d)-WH),
// mirror about the sketch axis Y (areas and the follow-up of the width), a 3 x 2 grid of circles,
// a circular pattern equally over 360 degrees about the origin, construction from the ribbon.
// State is read through window.bendcoreSketchEditor; clicks go to sketch coordinates.
import { expect, test, Page } from '@playwright/test';

interface EditorState {
  definition: string;
  dof: number;
  constraints: { type: string; a: number; b: number; c: number; value: string; driven: boolean; measured: number; state: string }[];
  points: { x: number; y: number; fixed: boolean; defined: boolean }[];
  curves: { entity: number; type: string; defined: boolean; projection: number }[];
  regions: { index: number; area: number; selected: boolean }[] | null;
  message: string | null;
}

declare global {
  interface Window {
    bendcoreSketchEditor?: { getState(): EditorState; sketchToClient(x: number, y: number): { x: number; y: number } };
    bendcorePartModeler?: {
      getState(): {
        features: { id: string; type: string; state: string; messages: string[] }[];
        properties: { volume: number | null } | null;
      };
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
async function click(page: Page, x: number, y: number, shift = false) {
  const p = await page.evaluate(([a, b]) => window.bendcoreSketchEditor!.sketchToClient(a, b), [x, y]);
  await page.mouse.move(p.x, p.y);
  if (shift) await page.keyboard.down('Shift');
  await page.mouse.down();
  await page.mouse.up();
  if (shift) await page.keyboard.up('Shift');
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

/** Rectangle from the origin, dimensioned W x H (fully defined). */
async function rectangle(page: Page, W: number, H: number) {
  await page.getByTestId('tool-rectangle').click();
  await click(page, 0.2, 0.1);
  await click(page, 50, 30);
  // A click is handled after the commit queue: the dimension picks a curve of the solved sketch, so wait for the state first.
  await expect.poll(async () => (await editor(page)).curves.length).toBe(4);
  await page.getByTestId('tool-dimension').click();
  await dimension(page, [[25, 0]], [25, -8], String(W));
  await expect.poll(async () => (await editor(page)).constraints.length).toBe(5);
  await page.getByTestId('sketch-fit').click();
  await dimension(page, [[W, 15]], [W + 8, 15], String(H));
  await expect.poll(async () => (await editor(page)).definition).toBe('fully-defined');
  await page.getByTestId('sketch-fit').click();
}


test.beforeEach(async ({ page }) => {
  await page.goto('/');
  await expect(page.getByTestId('modeling-status')).toHaveText('Ядро готово');
  await page.getByTestId('sketch-draw').click();
  await expect(page.getByTestId('sketch-panel')).toBeVisible();
});

const areas = (s: EditorState) => (s.regions ?? []).map((r) => r.area).sort((a, b) => a - b);

test('offset from the ribbon: one pick takes the whole chain; rounded and extended corners', async ({ page }) => {
  const W = 60;
  const H = 40;
  await rectangle(page, W, H);
  await page.getByTestId('tool-select').click();
  await click(page, W / 2, 0);
  await page.getByTestId('sketch-cmd-offset').click();
  await expect(page.getByTestId('sketch-edit-command')).toBeVisible();
  // the side panel of the selection no longer duplicates the parameter block
  await expect(page.getByTestId('sketch-offset')).toHaveCount(0);
  await page.getByTestId('sketch-param-offset').fill('-5');
  await page.getByTestId('sketch-offset-corners').selectOption('round');
  await page.getByTestId('sketch-cmd-apply').click();
  let s = await editor(page);
  expect(s.message).toBeNull();
  expect(s.curves.filter((c) => c.type === 'arc')).toHaveLength(4);
  expect(s.curves).toHaveLength(12);
  expect(s.definition).toBe('fully-defined');
  expect(Math.abs(areas(s)[0] - (2 * 5 * (W + H) + Math.PI * 25))).toBeLessThan(1e-6);
  expect(Math.abs(areas(s)[1] - W * H)).toBeLessThan(1e-6);

  // Undo, then the same offset with extended corners: (W+10)(H+10) - WH = 1100.
  await page.getByTestId('sketch-undo').click();
  s = await editor(page);
  expect(s.curves).toHaveLength(4);
  await page.getByTestId('tool-select').click();
  await click(page, W / 2, 0);
  await page.getByTestId('sketch-cmd-offset').click();
  await page.getByTestId('sketch-offset-corners').selectOption('extend');
  await page.getByTestId('sketch-cmd-apply').click();
  s = await editor(page);
  expect(s.message).toBeNull();
  expect(s.curves).toHaveLength(8);
  expect(Math.abs(areas(s)[0] - ((W + 10) * (H + 10) - W * H))).toBeLessThan(1e-6);
  await page.getByTestId('sketch-cancel').click();
});

test('mirror about the sketch axis Y; the copy follows the width', async ({ page }) => {
  // Rectangle 20 x 10 right of the axis.
  await page.getByTestId('tool-rectangle').click();
  await click(page, 10, 2);
  await click(page, 30, 12);
  await page.getByTestId('tool-dimension').click();
  await dimension(page, [[20, 2]], [20, -6], '20');
  await page.getByTestId('sketch-fit').click();
  await dimension(page, [[30, 7]], [24, 7], '10');
  await page.getByTestId('tool-select').click();
  await click(page, 20, 2);
  for (const [x, y] of [[30, 7], [20, 12], [10, 7]]) await click(page, x, y, true);
  await page.getByTestId('sketch-cmd-mirror').click();
  await page.getByTestId('sketch-cmd-axis').selectOption('y');
  await page.getByTestId('sketch-cmd-apply').click();
  let s = await editor(page);
  expect(s.message).toBeNull();
  // 4 sides + 4 mirrored sides + the axis line
  expect(s.curves).toHaveLength(9);
  expect(areas(s)).toHaveLength(2);
  expect(Math.abs(areas(s)[0] + areas(s)[1] - 400)).toBeLessThan(1e-6);
  expect(s.points.filter((p) => p.x < 0).length).toBeGreaterThanOrEqual(4);

  // Width 20 -> 25: both rectangles, 500 in total.
  const k = s.constraints.findIndex((c) => !c.driven && Math.abs(c.measured - 20) < 1e-9) + 1;
  expect(k).toBeGreaterThan(0);
  await page.getByTestId(`sketch-dim-${k}`).dblclick();
  await page.getByTestId('dim-input').fill('25');
  await page.getByTestId('dim-input').press('Enter');
  await expect(page.getByTestId('dim-input')).toHaveCount(0);
  s = await editor(page);
  expect(Math.abs(areas(s)[0] + areas(s)[1] - 500)).toBeLessThan(1e-6);
  await page.getByTestId('sketch-cancel').click();
});

test('linear pattern with the second direction: a 3 x 2 grid of circles', async ({ page }) => {
  await page.getByTestId('tool-circle').click();
  await click(page, 50, 0);
  await click(page, 53, 0);
  await page.getByTestId('tool-select').click();
  await click(page, 50, 3);
  await page.getByTestId('sketch-cmd-linear').click();
  await page.getByTestId('sketch-param-stepX').fill('20');
  await page.getByTestId('sketch-param-stepY').fill('0');
  await page.getByTestId('sketch-param-count').fill('3');
  await page.getByTestId('sketch-cmd-second').check();
  await page.getByTestId('sketch-param-step2X').fill('0');
  await page.getByTestId('sketch-param-step2Y').fill('15');
  await page.getByTestId('sketch-param-count2').fill('2');
  await expect(page.getByTestId('sketch-cmd-total')).toHaveText('Экземпляров: 6');
  await page.getByTestId('sketch-cmd-apply').click();
  const s = await editor(page);
  expect(s.message).toBeNull();
  expect(s.curves.filter((c) => c.type === 'circle')).toHaveLength(6);
  const c0 = s.points.find((p) => Math.hypot(p.x - 50, p.y) < 1)!;
  for (let j = 0; j < 2; j++) {
    for (let i = 0; i < 3; i++) {
      expect(s.points.some((p) => Math.hypot(p.x - (c0.x + 20 * i), p.y - (c0.y + 15 * j)) < 1e-6)).toBe(true);
    }
  }
  await page.getByTestId('sketch-cancel').click();
});

test('circular pattern equally over 360 degrees about the origin', async ({ page }) => {
  await page.getByTestId('tool-circle').click();
  await click(page, 20, 0);
  await click(page, 23, 0);
  await page.getByTestId('tool-select').click();
  await click(page, 20, 3);
  await page.getByTestId('sketch-cmd-circular').click();
  await page.getByTestId('sketch-cmd-center').selectOption('origin');
  await page.getByTestId('sketch-param-count').fill('5');
  await page.getByTestId('sketch-cmd-angle-mode').selectOption('equal');
  await page.getByTestId('sketch-param-angleTotal').fill('360');
  await page.getByTestId('sketch-cmd-apply').click();
  const s = await editor(page);
  expect(s.message).toBeNull();
  expect(s.curves.filter((c) => c.type === 'circle')).toHaveLength(5);
  const c0 = s.points.find((p) => Math.hypot(p.x - 20, p.y) < 1)!;
  const r = Math.hypot(c0.x, c0.y);
  const a0 = Math.atan2(c0.y, c0.x);
  for (let k = 1; k < 5; k++) {
    const a = a0 + (k * 72 * Math.PI) / 180;
    expect(s.points.some((p) => Math.hypot(p.x - r * Math.cos(a), p.y - r * Math.sin(a)) < 1e-6)).toBe(true);
  }
  await page.getByTestId('sketch-cancel').click();
});

test('construction from the ribbon: the sketch loses the profile and gets it back', async ({ page }) => {
  await rectangle(page, 60, 40);
  await page.getByTestId('tool-select').click();
  await expect(page.getByTestId('sketch-cmd-construction')).toBeDisabled();
  await click(page, 30, 0);
  await expect(page.getByTestId('sketch-cmd-construction')).toBeEnabled();
  await page.getByTestId('sketch-cmd-construction').click();
  await expect.poll(async () => (await editor(page)).regions?.length ?? 0).toBe(0);
  await page.getByTestId('sketch-cmd-construction').click();
  await expect.poll(async () => areas(await editor(page))[0] ?? 0).toBeCloseTo(2400, 6);
  await page.getByTestId('sketch-cancel').click();
});
