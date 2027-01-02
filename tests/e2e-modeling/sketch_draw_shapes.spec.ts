// Drawing tools of the sketch ribbon, second stage (docs/ui/SKETCH_EDITOR.md, "Фигуры ленты"):
// slot (centre to centre, end to end, arc by centre, arc by 3 points), parallelogram, rectangles
// by 3 points, centre line and the dynamic mirror. Areas are read from the regions of the solved
// profile and compared with the formulas: 2rL + πr² of a slot, w·L + π(w/2)² of an arc slot,
// base × height of a parallelogram, side × width of a rectangle. A slot is extruded and follows
// its radius dimension; the parallelogram follows its base. State is read through
// window.bendcoreSketchEditor and window.bendcorePartModeler; clicks go to sketch coordinates.
import { expect, test, Page } from '@playwright/test';

interface EditorState {
  definition: string;
  dof: number;
  constraints: { type: string; a: number; b: number; c: number; value: string; driven: boolean; measured: number; state: string }[];
  points: { x: number; y: number; fixed: boolean; defined: boolean }[];
  curves: { entity: number; type: string; construction?: boolean; defined: boolean; projection: number }[];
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

/** Changes the dimension number k (1-based, sketch data order) in place: double click on its text. */
async function redimension(page: Page, k: number, value: string) {
  await page.getByTestId(`sketch-dim-${k}`).dblclick();
  await page.getByTestId('dim-input').fill(value);
  await page.getByTestId('dim-input').press('Enter');
  await expect(page.getByTestId('dim-input')).toHaveCount(0);
}

const areas = (s: EditorState) => (s.regions ?? []).map((r) => r.area).sort((a, b) => a - b);
const dimKey = (s: EditorState, type: string, value: number) => s.constraints.findIndex((c) => c.type === type && !c.driven && Math.abs(c.measured - value) < 1e-6) + 1;

async function expectVolume(page: Page, expected: number) {
  await expect
    .poll(async () => {
      const v = (await modeler(page)).properties?.volume;
      return v === null || v === undefined ? Infinity : Math.abs(v - expected) / expected;
    })
    .toBeLessThan(1e-7);
}

test.beforeEach(async ({ page }) => {
  await page.goto('/');
  await expect(page.getByTestId('modeling-status')).toHaveText('Ядро готово');
  await page.getByTestId('sketch-draw').click();
  await expect(page.getByTestId('sketch-panel')).toBeVisible();
});

test('slot centre to centre: area 2rL + πr², radius dimension, extrusion follows it', async ({ page }) => {
  const [L, r, D] = [30, 8, 10];
  await page.getByTestId('tool-slot').click();
  await click(page, 0, 0);
  await click(page, L, 0);
  await click(page, L / 2, r);
  let s = await editor(page);
  expect(s.message).toBeNull();
  expect(s.curves.filter((c) => c.type === 'arc')).toHaveLength(2);
  expect(s.curves.filter((c) => c.type === 'line')).toHaveLength(2);
  expect(areas(s)).toHaveLength(1);
  expect(Math.abs(areas(s)[0] - (2 * r * L + Math.PI * r * r))).toBeLessThan(1e-6);
  expect(s.constraints.filter((c) => c.type === 'tangent')).toHaveLength(4);

  // Dimensions: the distance between the centres (30) and the radius (8): fully defined.
  await page.getByTestId('tool-dimension').click();
  await dimension(page, [[0, 0], [L, 0]], [L / 2, -14], String(L));
  await page.getByTestId('sketch-fit').click();
  await dimension(page, [[L + r, 0]], [L / 2 + 6, 3], String(r));
  s = await editor(page);
  expect(s.definition).toBe('fully-defined');
  expect(Math.abs(areas(s)[0] - (2 * r * L + Math.PI * r * r))).toBeLessThan(1e-6);

  // Extrude 10 mm, then change the radius to 5: the part follows (area 300 + 25π).
  await page.getByTestId('sketch-exit').click();
  const sketchId = (await modeler(page)).features[0].id;
  await page.getByTestId('add-Extrude').click();
  await expect(page.getByTestId('link-sketch')).toHaveValue(sketchId);
  await page.getByTestId('param-distance').fill(String(D));
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  await expectVolume(page, (2 * r * L + Math.PI * r * r) * D);
  await page.getByTestId(`tree-menu-${sketchId}`).click();
  await page.getByTestId('action-editSketch').click();
  await expect(page.getByTestId('sketch-panel')).toBeVisible();
  s = await editor(page);
  const k = dimKey(s, 'radius', r);
  expect(k).toBeGreaterThan(0);
  await page.getByTestId('sketch-fit').click();
  await redimension(page, k, '5');
  s = await editor(page);
  expect(s.definition).toBe('fully-defined');
  expect(Math.abs(areas(s)[0] - (300 + 25 * Math.PI))).toBeLessThan(1e-6);
  await page.getByTestId('sketch-exit').click();
  await expectVolume(page, (300 + 25 * Math.PI) * D);
  expect((await modeler(page)).features.map((f) => f.state)).toEqual(['ok', 'ok']);
});

test('slot end to end and the typed width', async ({ page }) => {
  await page.getByTestId('tool-slot-ends').click();
  await click(page, -8, 0);
  await click(page, 38, 0);
  await click(page, 15, 8);
  let s = await editor(page);
  expect(s.message).toBeNull();
  expect(Math.abs(areas(s)[0] - (480 + 64 * Math.PI))).toBeLessThan(1e-6);
  expect(s.points.some((p) => Math.abs(p.x) < 1e-9 && Math.abs(p.y) < 1e-9)).toBe(true);
  expect(s.points.some((p) => Math.abs(p.x - 30) < 1e-9 && Math.abs(p.y) < 1e-9)).toBe(true);
  await page.getByTestId('sketch-undo').click();

  // The width typed in the parameter block replaces the pick: 10 -> 300 + 25π.
  await page.getByTestId('tool-slot').click();
  await page.getByTestId('sketch-param-slotWidth').fill('10');
  await click(page, 0, 0);
  await click(page, 30, 0);
  await click(page, 15, 3);
  s = await editor(page);
  expect(s.message).toBeNull();
  expect(Math.abs(areas(s)[0] - (300 + 25 * Math.PI))).toBeLessThan(1e-6);
  await page.getByTestId('sketch-cancel').click();
});

test('arc slots: by the centre and by 3 points, area w·L + π(w/2)²', async ({ page }) => {
  const R = 50;
  const exact = 10 * ((R * Math.PI) / 2) + 25 * Math.PI;
  await page.getByTestId('tool-slot-arc').click();
  await click(page, 0, 0);
  await click(page, R, 0);
  await click(page, 0, R);
  await click(page, R + 5, 0);
  let s = await editor(page);
  expect(s.message).toBeNull();
  expect(s.curves.filter((c) => c.type === 'arc')).toHaveLength(4);
  expect(areas(s)).toHaveLength(1);
  expect(Math.abs(areas(s)[0] - exact)).toBeLessThan(1e-6);
  expect(s.constraints.filter((c) => c.type === 'tangent')).toHaveLength(4);
  await page.getByTestId('sketch-undo').click();

  await page.getByTestId('tool-slot-arc-3').click();
  const k = R / Math.SQRT2;
  await click(page, R, 0);
  await click(page, 0, R);
  await click(page, k, k);
  await click(page, R + 5, 0);
  s = await editor(page);
  expect(s.message).toBeNull();
  expect(s.curves.filter((c) => c.type === 'arc')).toHaveLength(4);
  // the pick on the arc is a free point: the centre differs from (0, 0) by the rounding of the pick only
  expect(Math.abs(areas(s)[0] - exact) / exact).toBeLessThan(1e-3);
  await page.getByTestId('sketch-cancel').click();
});

test('parallelogram: area base x height, follows the base 40 -> 50', async ({ page }) => {
  await page.getByTestId('tool-parallelogram').click();
  await click(page, 0, 0);
  await click(page, 40, 0);
  await click(page, 55, 20);
  let s = await editor(page);
  expect(s.message).toBeNull();
  expect(s.curves.filter((c) => c.type === 'line')).toHaveLength(4);
  expect(Math.abs(areas(s)[0] - 800)).toBeLessThan(1e-6);
  expect(s.constraints.filter((c) => c.type === 'parallel')).toHaveLength(2);
  expect(s.points.some((p) => Math.abs(p.x - 15) < 1e-9 && Math.abs(p.y - 20) < 1e-9)).toBe(true);

  // Base 40, height 20, shift 15 (slanted side 25): after the base is 50 the area is 50 x 20 = 1000.
  await page.getByTestId('tool-dimension').click();
  await dimension(page, [[20, 0]], [20, -8], '40');
  await page.getByTestId('sketch-fit').click();
  await dimension(page, [[0, 0], [15, 20]], [-8, 10], '20');
  await page.getByTestId('sketch-fit').click();
  await dimension(page, [[0, 0], [15, 20]], [7, 28], '15');
  await page.getByTestId('sketch-fit').click();
  s = await editor(page);
  expect(s.definition).toBe('fully-defined');
  const base = dimKey(s, 'distance', 40);
  expect(base).toBeGreaterThan(0);
  expect(Math.abs(areas(s)[0] - 800)).toBeLessThan(1e-6);
  await redimension(page, base, '50');
  s = await editor(page);
  expect(Math.abs(areas(s)[0] - 50 * 20)).toBeLessThan(1e-6);
  await page.getByTestId('sketch-cancel').click();
});

test('rectangles by 3 points: a rotated one and one about the centre', async ({ page }) => {
  // Side of length 40 at 30 degrees, width 15 on its left: area 600, diagonal sqrt(40^2 + 15^2).
  const a30 = Math.PI / 6;
  await page.getByTestId('tool-rectangle-3').click();
  await click(page, 0, 0);
  await click(page, 40 * Math.cos(a30), 40 * Math.sin(a30));
  await click(page, -15 * Math.sin(a30), 15 * Math.cos(a30));
  await expect.poll(async () => (await editor(page)).curves.filter((c) => c.type === 'line').length).toBe(4);
  let s = await editor(page);
  expect(s.message).toBeNull();
  expect(s.curves.filter((c) => c.type === 'line')).toHaveLength(4);
  expect(s.constraints.filter((c) => c.type === 'perpendicular')).toHaveLength(3);
  expect(Math.abs(areas(s)[0] - 600)).toBeLessThan(1e-2);
  const [p0, p2] = [s.points[0], s.points[2]];
  expect(Math.abs(Math.hypot(p2.x - p0.x, p2.y - p0.y) - Math.hypot(40, 15))).toBeLessThan(1e-2);
  // the side keeps its 30 degrees when it is dimensioned
  await page.getByTestId('tool-dimension').click();
  await dimension(page, [[20 * Math.cos(a30), 20 * Math.sin(a30)]], [20 * Math.cos(a30) + 6, 20 * Math.sin(a30) - 12], '40');
  s = await editor(page);
  expect(Math.abs(areas(s)[0] - 600)).toBeLessThan(1e-2);
  const side = s.points[1];
  expect(Math.abs((Math.atan2(side.y, side.x) * 180) / Math.PI - 30)).toBeLessThan(1e-6);
  await page.getByTestId('sketch-cancel').click();
});

test('rectangle about the centre by 3 points: 40 x 15, symmetric about the centre', async ({ page }) => {
  await page.getByTestId('tool-rectangle-3-center').click();
  await click(page, 0, 0);
  await click(page, 20, 0);
  await click(page, 5, 7.5);
  // A click is handled after the commit queue: wait for the four sides before reading the state.
  await expect.poll(async () => (await editor(page)).curves.filter((c) => c.type === 'line').length).toBe(4);
  const s = await editor(page);
  expect(s.message).toBeNull();
  expect(s.curves.filter((c) => c.type === 'line')).toHaveLength(4);
  expect(Math.abs(areas(s)[0] - 600)).toBeLessThan(1e-6);
  const xs = s.points.map((p) => p.x);
  const ys = s.points.map((p) => p.y);
  expect(Math.max(...xs)).toBeCloseTo(20, 6);
  expect(Math.min(...xs)).toBeCloseTo(-20, 6);
  expect(Math.max(...ys)).toBeCloseTo(7.5, 6);
  expect(Math.min(...ys)).toBeCloseTo(-7.5, 6);
  expect(s.constraints.some((c) => c.type === 'symmetric-point')).toBe(true);
  await page.getByTestId('sketch-cancel').click();
});

test('centre line is construction; dynamic mirror draws the mirror image and follows the radius', async ({ page }) => {
  // Centre line along the sketch axis Y: no profile.
  await page.getByTestId('tool-centerline').click();
  await click(page, 0, -30);
  await click(page, 0, 30);
  await page.getByTestId('tool-select').click();
  let s = await editor(page);
  expect(s.curves).toHaveLength(1);
  expect(s.curves[0]).toMatchObject({ type: 'line', construction: true });
  expect(s.regions ?? []).toHaveLength(0);

  // The mirror needs an axis: not selected -> a message and the toggle stays off.
  await page.getByTestId('sketch-cmd-dynamic-mirror').click();
  await expect.poll(async () => (await editor(page)).message).not.toBeNull();
  await click(page, 0, 20);
  await page.getByTestId('sketch-cmd-dynamic-mirror').click();
  await expect(page.getByTestId('sketch-cmd-dynamic-mirror')).toHaveClass(/sk-active/);

  // A circle R4 at (20, 10) comes with its image at (-20, 10).
  await page.getByTestId('tool-circle').click();
  await click(page, 20, 10);
  await click(page, 24, 10);
  s = await editor(page);
  expect(s.curves.filter((c) => c.type === 'circle')).toHaveLength(2);
  expect(s.points.some((p) => Math.abs(p.x - 20) < 1e-6 && Math.abs(p.y - 10) < 1e-6)).toBe(true);
  expect(s.points.some((p) => Math.abs(p.x + 20) < 1e-6 && Math.abs(p.y - 10) < 1e-6)).toBe(true);
  expect(areas(s)).toHaveLength(2);
  areas(s).forEach((a) => expect(Math.abs(a - 16 * Math.PI)).toBeLessThan(1e-6));
  // one undo takes the shape with its image
  await page.getByTestId('sketch-undo').click();
  s = await editor(page);
  expect(s.curves.filter((c) => c.type === 'circle')).toHaveLength(0);

  // A rectangle (several entities) is mirrored whole; the toggle off draws plain shapes again.
  await page.getByTestId('tool-rectangle').click();
  await click(page, 10, 2);
  await click(page, 30, 12);
  s = await editor(page);
  expect(s.curves.filter((c) => c.type === 'line' && !c.construction)).toHaveLength(8);
  expect(areas(s)).toHaveLength(2);
  expect(Math.abs(areas(s)[0] + areas(s)[1] - 400)).toBeLessThan(1e-6);
  await page.getByTestId('sketch-cmd-dynamic-mirror').click();
  await expect(page.getByTestId('sketch-cmd-dynamic-mirror')).not.toHaveClass(/sk-active/);
  await page.getByTestId('tool-circle').click();
  await click(page, 40, -20);
  await click(page, 43, -20);
  s = await editor(page);
  expect(s.curves.filter((c) => c.type === 'circle')).toHaveLength(1);
  await page.getByTestId('sketch-cancel').click();
});
