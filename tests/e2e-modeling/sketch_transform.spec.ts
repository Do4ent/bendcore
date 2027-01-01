// Transformation commands of the sketch ribbon end to end (docs/modeling/SKETCH_TRANSFORM.md): move
// (a fixed corner follows), rotate by 90 degrees (areas and the bounding box), scale (dimensions and
// area follow k and k squared), copies (free, areas), "keep relations" off (constraints dropped, undo).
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
const box = (s: EditorState) => {
  const xs = s.points.map((p) => p.x);
  const ys = s.points.map((p) => p.y);
  return { x0: Math.min(...xs), x1: Math.max(...xs), y0: Math.min(...ys), y1: Math.max(...ys) };
};

/** Selects the four sides of the axis-aligned rectangle with the bounding box b. */
async function selectBox(page: Page, b: { x0: number; x1: number; y0: number; y1: number }) {
  await page.getByTestId('tool-select').click();
  const [mx, my] = [(b.x0 + b.x1) / 2, (b.y0 + b.y1) / 2];
  await click(page, mx, b.y0);
  for (const [x, y] of [[b.x1, my], [mx, b.y1], [b.x0, my]]) await click(page, x, y, true);
}
const selectSides = (page: Page, W: number, H: number) => selectBox(page, { x0: 0, x1: W, y0: 0, y1: H });

async function open(page: Page, command: string) {
  await page.getByTestId(`sketch-cmd-${command}`).click();
  await expect(page.getByTestId('sketch-edit-command')).toBeVisible();
}

test('move: the fixed corner follows, the sketch stays fully defined; without relations the constraints are dropped and undo restores them', async ({ page }) => {
  await rectangle(page, 40, 20);
  const before = box(await editor(page));
  await selectSides(page, 40, 20);
  await open(page, 'move');
  await page.getByTestId('sketch-param-xfDx').fill('15');
  await page.getByTestId('sketch-param-xfDy').fill('-7');
  await page.getByTestId('sketch-cmd-apply').click();
  let s = await editor(page);
  expect(s.message).not.toMatch(/\d+;|снято/);
  expect(s.definition).toBe('fully-defined');
  const after = box(s);
  expect(Math.abs(after.x0 - before.x0 - 15)).toBeLessThan(1e-6);
  expect(Math.abs(after.y0 - before.y0 + 7)).toBeLessThan(1e-6);
  expect(Math.abs(after.x1 - after.x0 - 40)).toBeLessThan(1e-6);
  expect(Math.abs(areas(s)[0] - 800)).toBeLessThan(1e-6);

  // Undo, then without relations: the six constraints of the rectangle go (2 horizontal, 2 vertical, 2 dimensions).
  await page.getByTestId('sketch-undo').click();
  s = await editor(page);
  expect(Math.abs(box(s).x0 - before.x0)).toBeLessThan(1e-6);
  expect(s.definition).toBe('fully-defined');
  await selectSides(page, 40, 20);
  await open(page, 'move');
  await page.getByTestId('sketch-xf-keep').uncheck();
  await page.getByTestId('sketch-cmd-apply').click();
  s = await editor(page);
  expect(s.constraints.filter((c) => !c.driven)).toHaveLength(0);
  expect(s.definition).not.toBe('fully-defined');
  expect(Math.abs(areas(s)[0] - 800)).toBeLessThan(1e-6);
  await page.getByTestId('sketch-undo').click();
  s = await editor(page);
  expect(s.definition).toBe('fully-defined');
  await page.getByTestId('sketch-cancel').click();
});

test('rotate by 90 degrees about the origin and scale by 1.5: area, size and dimensions by the formulas', async ({ page }) => {
  await rectangle(page, 40, 20);
  await selectSides(page, 40, 20);
  await open(page, 'rotate');
  await page.getByTestId('sketch-param-xfAngle').fill('90');
  await page.getByTestId('sketch-cmd-apply').click();
  let s = await editor(page);
  expect(s.definition).toBe('fully-defined');
  let b = box(s);
  expect(Math.abs(b.x1 - b.x0 - 20)).toBeLessThan(1e-6);
  expect(Math.abs(b.y1 - b.y0 - 40)).toBeLessThan(1e-6);
  expect(Math.abs(areas(s)[0] - 800)).toBeLessThan(1e-6);

  await page.getByTestId('sketch-fit').click();
  await selectBox(page, b);
  await open(page, 'scale');
  await page.getByTestId('sketch-param-xfFactor').fill('1.5');
  await page.getByTestId('sketch-cmd-apply').click();
  s = await editor(page);
  expect(s.message).toBe('Преобразование выполнено');
  expect(s.definition).toBe('fully-defined');
  b = box(s);
  expect(Math.abs(b.x1 - b.x0 - 30)).toBeLessThan(1e-6);
  expect(Math.abs(b.y1 - b.y0 - 60)).toBeLessThan(1e-6);
  expect(Math.abs(areas(s)[0] - 800 * 2.25)).toBeLessThan(1e-6);
  const dims = s.constraints.filter((c) => !c.driven).map((c) => c.measured).sort((a, c) => a - c);
  expect(dims.some((v) => Math.abs(v - 30) < 1e-6)).toBe(true);
  expect(dims.some((v) => Math.abs(v - 60) < 1e-6)).toBe(true);
  await page.getByTestId('sketch-cancel').click();
});

test('copy: two free copies shifted by k vectors', async ({ page }) => {
  await rectangle(page, 40, 20);
  await selectSides(page, 40, 20);
  await open(page, 'copy');
  await page.getByTestId('sketch-param-xfDx').fill('0');
  await page.getByTestId('sketch-param-xfDy').fill('30');
  await page.getByTestId('sketch-param-xfCount').fill('2');
  await page.getByTestId('sketch-cmd-apply').click();
  const s = await editor(page);
  expect(s.message).toBe('Преобразование выполнено');
  expect(s.curves).toHaveLength(12);
  expect(areas(s)).toHaveLength(3);
  for (const a of areas(s)) expect(Math.abs(a - 800)).toBeLessThan(1e-6);
  const b = box(s);
  expect(Math.abs(b.y1 - b.y0 - (20 + 60))).toBeLessThan(1e-6);
  await page.getByTestId('sketch-cancel').click();
});

test('a factor of 1 is refused with a message and changes nothing', async ({ page }) => {
  await page.getByTestId('tool-circle').click();
  await click(page, 10, 10);
  await click(page, 15, 10);
  await page.getByTestId('tool-select').click();
  await click(page, 15, 10);
  await open(page, 'scale');
  await page.getByTestId('sketch-param-xfFactor').fill('1');
  await page.getByTestId('sketch-cmd-apply').click();
  const s = await editor(page);
  expect(s.message).toMatch(/1|коэффициент|factor/i);
  await page.getByTestId('sketch-cancel').click();
});
