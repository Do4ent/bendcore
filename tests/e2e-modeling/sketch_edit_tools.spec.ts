// Editing tools of the sketch ribbon, stage E4 (docs/modeling/SKETCH_EDIT_TOOLS.md), end to end:
//   - Split Entities: a side of a 40 x 20 rectangle is split, the area stays 800 and the volume of the
//     extrusion is 800 * d; with the dimension option the division point is defined and the part follows
//     the width (50 x 20: 1000 * d);
//   - a circle is split at two clicks into two arcs, the region stays pi R^2;
//   - Stretch Entities: the points inside a selection rectangle move by a vector, the width dimension
//     follows (50 x 20, area 1000, volume 1000 * d) and the height 20 -> 30 gives 1500;
//   - Merge points (ribbon group "Взаимосвязи"): an open contour with a gap of 6 in the left side has no
//     region; after the merge the region is 40 x 20 = 800, the extrusion is 800 * d and follows the width;
//   - the relations panel: proposals for a selection (the same test ids as in the selection panel, shown
//     once), the list of relations of a selected side, "Удалить выбранные" and "Удалить все";
//   - Repair sketch (ribbon group "Эскиз целиком"): a duplicate side is removed, a gap of 0.5 in a 4 x 2 contour stays open under the
//     default tolerance and is listed with its place, closes under a tolerance of 1; then the dimensions, the extrusion 8 * d and
//     the width change 5 x 2 (10 * d);
//   - Modify sketch (same group): a 40 x 20 rectangle scaled by 2, rotated by 90 degrees and moved in one step (one undo restores
//     it), the corners follow the formulas; scaled by 2 the extrusion is 3200 * d and follows the width;
//   - Check sketch for a feature (ribbon "Проверка"): a closed rectangle has no problems for an extrude; without a
//     side the only problem is an open contour, "Показать" selects its curves; a revolve profile on one side of the
//     construction axis is fine and a profile across the axis is reported; the path check accepts an open chain.
// State is read through window.bendcoreSketchEditor / window.bendcorePartModeler; clicks go to sketch
// coordinates.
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

/** Drags a selection rectangle between two sketch positions (mode Select, starting on empty space). */
async function drag(page: Page, from: [number, number], to: [number, number]) {
  const a = await page.evaluate(([x, y]) => window.bendcoreSketchEditor!.sketchToClient(x, y), from);
  const b = await page.evaluate(([x, y]) => window.bendcoreSketchEditor!.sketchToClient(x, y), to);
  await page.mouse.move(a.x, a.y);
  await page.mouse.down();
  await page.mouse.move((a.x + b.x) / 2, (a.y + b.y) / 2, { steps: 4 });
  await page.mouse.move(b.x, b.y, { steps: 4 });
  await expect(page.getByTestId('sketch-marquee')).toBeVisible();
  await page.mouse.up();
  await expect(page.getByTestId('sketch-marquee')).toHaveCount(0);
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
  await until(page, (e) => e.curves.length === 4);
  await page.getByTestId('tool-dimension').click();
  await dimension(page, [[25, 0]], [25, -8], String(W));
  await until(page, (e) => e.constraints.length === 5);
  await page.getByTestId('sketch-fit').click();
  await dimension(page, [[W, 15]], [W + 8, 15], String(H));
  await until(page, (e) => e.definition === 'fully-defined');
  await page.getByTestId('sketch-fit').click();
}

/** Changes the dimension number k (1-based, sketch data order) in place: double click on its text. */
async function redimension(page: Page, k: number, value: string) {
  await page.getByTestId(`sketch-dim-${k}`).dblclick();
  await page.getByTestId('dim-input').fill(value);
  await page.getByTestId('dim-input').press('Enter');
  await expect(page.getByTestId('dim-input')).toHaveCount(0);
}

/** The editor state once `ready` holds (a click is handled after the commit queue: the state may lag a moment). */
async function until(page: Page, ready: (s: EditorState) => boolean): Promise<EditorState> {
  await expect.poll(async () => ready(await editor(page))).toBe(true);
  return editor(page);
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

async function extrude(page: Page, distance: number) {
  await page.getByTestId('sketch-exit').click();
  const sketchId = (await modeler(page)).features[0].id;
  await page.getByTestId('add-Extrude').click();
  await expect(page.getByTestId('link-sketch')).toHaveValue(sketchId);
  await page.getByTestId('param-distance').fill(String(distance));
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  return sketchId;
}

async function editSketch(page: Page, sketchId: string) {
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

test('split a side of the rectangle: five curves, area 800, volume 800 d; with the dimension the part follows the width', async ({ page }) => {
  const D = 10;
  await rectangle(page, 40, 20);
  await page.getByTestId('tool-split').click();
  await expect(page.getByTestId('sketch-split-params')).toBeVisible();
  await page.getByTestId('sketch-split-dimension').check();
  await click(page, 15, 20); // the top side
  let s = await until(page, (e) => e.curves.length === 5);
  expect(s.message).toMatch(/Кривая разделена/);
  expect(s.curves).toHaveLength(5);
  expect(areas(s)).toHaveLength(1);
  expect(Math.abs(areas(s)[0] - 800)).toBeLessThan(1e-6);
  // The dimension keeps the first piece: 25 or 15 by the direction of the side; either way it is a dimension of the split.
  const pieces = s.constraints.filter((c) => c.type === 'distance' && !c.driven && Math.abs(c.measured - 40) > 1e-6 && Math.abs(c.measured - 20) > 1e-6);
  expect(pieces).toHaveLength(1);
  const first = pieces[0].measured;
  expect(Math.abs(first - 15) < 1e-6 || Math.abs(first - 25) < 1e-6).toBe(true);
  expect(s.dof).toBe(0);

  const sketchId = await extrude(page, D);
  await expectVolume(page, 800 * D);
  await editSketch(page, sketchId);
  s = await editor(page);
  await redimension(page, dimKey(s, 'distance', 40), '50');
  s = await editor(page);
  expect(Math.abs(areas(s)[0] - 1000)).toBeLessThan(1e-6);
  expect(s.definition).toBe('fully-defined');
  await page.getByTestId('sketch-exit').click();
  await expectVolume(page, 1000 * D);
});

test('split without the dimension leaves the division point free', async ({ page }) => {
  await rectangle(page, 40, 20);
  await page.getByTestId('tool-split').click();
  await click(page, 15, 20);
  const s = await until(page, (e) => e.curves.length === 5);
  expect(s.curves).toHaveLength(5);
  expect(s.dof).toBe(1);
  expect(Math.abs(areas(s)[0] - 800)).toBeLessThan(1e-6);
  await page.getByTestId('sketch-cancel').click();
});

test('split a circle at two clicks: two arcs, the region stays pi R^2', async ({ page }) => {
  await page.getByTestId('tool-circle').click();
  await click(page, 0, 0);
  await click(page, 10, 0);
  await page.getByTestId('tool-split').click();
  await click(page, 0, 10);
  let s = await until(page, (e) => /вторую точку/.test(e.message ?? ''));
  expect(s.message).toMatch(/вторую точку/);
  expect(s.curves.filter((c) => c.type === 'circle')).toHaveLength(1);
  await click(page, -10, 0);
  s = await until(page, (e) => /Кривая разделена/.test(e.message ?? ''));
  expect(s.message).toMatch(/Кривая разделена/);
  expect(s.curves.filter((c) => c.type === 'arc')).toHaveLength(2);
  expect(s.curves.filter((c) => c.type === 'circle')).toHaveLength(0);
  expect(Math.abs(areas(s)[0] - Math.PI * 100)).toBeLessThan(1e-4);
  await page.getByTestId('sketch-cancel').click();
});

test('stretch: a selection rectangle takes the right vertices, the width follows, the height 20 -> 30 gives area 1500', async ({ page }) => {
  const D = 10;
  await rectangle(page, 40, 20);
  await page.getByTestId('tool-select').click();
  await drag(page, [30, -6], [46, 26]);
  let s = await until(page, (e) => e.selection.length === 2);
  expect(s.selection).toHaveLength(2);
  await page.getByTestId('sketch-cmd-stretch').click();
  await expect(page.getByTestId('sketch-edit-command')).toBeVisible();
  await page.getByTestId('sketch-param-xfDx').fill('10');
  await page.getByTestId('sketch-param-xfDy').fill('0');
  await page.getByTestId('sketch-cmd-apply').click();
  s = await until(page, (e) => e.message === 'Преобразование выполнено');
  expect(s.message).toBe('Преобразование выполнено');
  expect(s.definition).toBe('fully-defined');
  expect(Math.abs(areas(s)[0] - 1000)).toBeLessThan(1e-6);
  expect(s.constraints.some((c) => !c.driven && Math.abs(c.measured - 50) < 1e-6)).toBe(true);
  expect(s.constraints.some((c) => !c.driven && Math.abs(c.measured - 20) < 1e-6)).toBe(true);

  const sketchId = await extrude(page, D);
  await expectVolume(page, 1000 * D);
  await editSketch(page, sketchId);
  s = await editor(page);
  await redimension(page, dimKey(s, 'distance', 20), '30');
  s = await editor(page);
  expect(Math.abs(areas(s)[0] - 1500)).toBeLessThan(1e-6);
  await page.getByTestId('sketch-exit').click();
  await expectVolume(page, 1500 * D);
});

test('stretch refuses a relation that would break and says so; without relations it goes through', async ({ page }) => {
  await rectangle(page, 40, 20);
  await page.getByTestId('tool-select').click();
  await click(page, 40, 0); // one vertex of the right side
  await page.getByTestId('sketch-cmd-stretch').click();
  await page.getByTestId('sketch-param-xfDx').fill('0');
  await page.getByTestId('sketch-param-xfDy').fill('5');
  await page.getByTestId('sketch-cmd-apply').click();
  let s = await until(page, (e) => /horizontal|vertical/i.test(e.message ?? ''));
  expect(s.message).toMatch(/horizontal|vertical/i);
  expect(Math.abs(areas(s)[0] - 800)).toBeLessThan(1e-6);
  await page.getByTestId('sketch-xf-keep').uncheck();
  await page.getByTestId('sketch-cmd-apply').click();
  s = await until(page, (e) => /снято связей/.test(e.message ?? ''));
  expect(s.message).toMatch(/снято связей/);
  expect(Math.abs(areas(s)[0] - 800)).toBeGreaterThan(1e-3);
  await page.getByTestId('sketch-cancel').click();
});

/** A click with Shift held: adds to the selection. */
async function shiftClick(page: Page, x: number, y: number) {
  await page.keyboard.down('Shift');
  await click(page, x, y);
  await page.keyboard.up('Shift');
}

/** The three sides 0,0 -> 40,0 -> 40,20 -> 0,20 and the left side from (0,14) to (0,0): the corner (0,20) stays 6 away from (0,14). */
async function gappedRectangle(page: Page) {
  // Every click is handled after the commit queue: wait for each curve before the next pick (a fast click would race the chain).
  await page.getByTestId('tool-line').click();
  await click(page, 0, 0);
  await click(page, 40, 0.1);
  await until(page, (e) => e.curves.length === 1);
  await click(page, 40, 20);
  await until(page, (e) => e.curves.length === 2);
  await click(page, 0.1, 20);
  await until(page, (e) => e.curves.length === 3);
  await page.keyboard.press('Escape');
  await click(page, 0, 14);
  await click(page, 0, 0);
  await until(page, (e) => e.curves.length === 4);
  await page.keyboard.press('Escape');
}

test('merge points: the gap closes, the region is 40 x 20, the extrusion is 800 d and follows the width', async ({ page }) => {
  const D = 10;
  await gappedRectangle(page);
  let s = await editor(page);
  expect(s.regions ?? []).toHaveLength(0);
  await page.getByTestId('tool-select').click();
  await expect(page.getByTestId('sketch-relation-merge')).toBeDisabled();
  await click(page, 0, 20);
  await shiftClick(page, 0, 14);
  s = await until(page, (e) => e.selection.length === 2);
  expect(s.selection.every((k) => k.startsWith('p'))).toBe(true);
  await expect(page.getByTestId('sketch-relation-merge')).toBeEnabled();
  await page.getByTestId('sketch-relation-merge').click();
  s = await until(page, (e) => (e.regions ?? []).length === 1);
  expect(s.constraints.some((c) => c.type === 'coincident')).toBe(true);
  expect(s.message).toMatch(/Точки объединены/);
  await page.getByTestId('tool-dimension').click();
  await dimension(page, [[20, 0]], [20, -8], '40');
  await page.getByTestId('sketch-fit').click();
  await dimension(page, [[40, 10]], [48, 10], '20');
  s = await until(page, (e) => e.definition === 'fully-defined');
  expect(Math.abs(areas(s)[0] - 800)).toBeLessThan(1e-6);

  const sketchId = await extrude(page, D);
  await expectVolume(page, 800 * D);
  await editSketch(page, sketchId);
  s = await editor(page);
  await redimension(page, dimKey(s, 'distance', 40), '50');
  s = await editor(page);
  expect(Math.abs(areas(s)[0] - 1000)).toBeLessThan(1e-6);
  await page.getByTestId('sketch-exit').click();
  await expectVolume(page, 1000 * D);
});

test('merge points refuses the two ends of one side and leaves the sketch as it was', async ({ page }) => {
  await rectangle(page, 40, 20);
  await page.getByTestId('tool-select').click();
  await click(page, 0, 0);
  await shiftClick(page, 40, 0);
  await until(page, (e) => e.selection.length === 2);
  const before = await editor(page);
  await page.getByTestId('sketch-relation-merge').click();
  const s = await until(page, (e) => e.message !== null);
  expect(s.message).toMatch(/одной кривой|one curve|collapse/i);
  expect(s.constraints).toHaveLength(before.constraints.length);
  expect(Math.abs(areas(s)[0] - 800)).toBeLessThan(1e-6);
  await page.getByTestId('sketch-cancel').click();
});

test('relations panel: proposals appear once, the list follows the selected side, delete checked and delete all', async ({ page }) => {
  await rectangle(page, 40, 20);
  await page.getByTestId('tool-select').click();
  await expect(page.getByTestId('sketch-relation-add')).toBeDisabled();
  await click(page, 20, 0); // the bottom side
  await until(page, (e) => e.selection.length === 1);
  await expect(page.getByTestId('sketch-relation-add')).toBeEnabled();
  // Proposals: in the selection panel; with the panel of the ribbon open they are shown there instead, never twice.
  await expect(page.getByTestId('constraint-horizontal')).toHaveCount(1);
  await page.getByTestId('sketch-relation-add').click();
  await expect(page.getByTestId('sketch-relation-panel')).toHaveAttribute('data-mode', 'add');
  await expect(page.getByTestId('constraint-horizontal')).toHaveCount(1);
  await expect(page.getByTestId('sketch-relation-panel').getByTestId('constraint-horizontal')).toHaveCount(1);
  await page.getByTestId('sketch-relation-add').click();
  await expect(page.getByTestId('sketch-relation-panel')).toHaveCount(0);
  await expect(page.getByTestId('sketch-selection').getByTestId('constraint-horizontal')).toHaveCount(1);

  // The list: the relations of the side only (its horizontal and the width), fewer than all of the sketch.
  const total = (await editor(page)).constraints.length;
  await page.getByTestId('sketch-relation-list').click();
  const rows = page.locator('[data-testid^="relation-row-"]');
  await expect.poll(async () => rows.count()).toBeGreaterThanOrEqual(2);
  const n = await rows.count();
  expect(n).toBeLessThan(total);
  const types = await rows.evaluateAll((els) => els.map((e) => e.getAttribute('data-type')));
  expect(types).toContain('horizontal');
  expect(types).toContain('distance');
  // Delete the checked one.
  await rows.first().locator('input[type="checkbox"]').check();
  await page.getByTestId('sketch-relation-remove-checked').click();
  await until(page, (e) => e.constraints.length === total - 1);
  await expect.poll(async () => rows.count()).toBe(n - 1);
  // Delete all of the side.
  await page.getByTestId('sketch-relation-remove-all').click();
  await until(page, (e) => e.constraints.length === total - n);
  await expect.poll(async () => rows.count()).toBe(0);
  await expect(page.getByTestId('sketch-relation-hint')).toBeVisible();
  await page.getByTestId('sketch-relation-close').click();
  await expect(page.getByTestId('sketch-relation-panel')).toHaveCount(0);
  await page.getByTestId('sketch-cancel').click();
});

test('check sketch for a feature: the rectangle is fine, without a side one open contour, "Показать" selects its curves, undo heals it', async ({ page }) => {
  await rectangle(page, 40, 20);
  await page.getByTestId('sketch-check').click();
  await expect(page.getByTestId('sketch-check-panel')).toBeVisible();
  await expect(page.getByTestId('sketch-check-ok')).toBeVisible();
  await expect(page.getByTestId('sketch-check-issue-1')).toHaveCount(0);
  // Remove the top side: the contour is open.
  await page.getByTestId('tool-select').click();
  await click(page, 20, 20);
  await until(page, (e) => e.selection.length === 1);
  await page.getByTestId('sketch-delete').click();
  await until(page, (e) => e.curves.length === 3);
  await expect(page.getByTestId('sketch-check-issue-1')).toBeVisible();
  await expect(page.getByTestId('sketch-check-issue-1')).toHaveAttribute('data-code', 'open-contour');
  await expect(page.getByTestId('sketch-check-issue-2')).toHaveCount(0);
  await expect(page.getByTestId('sketch-check-ok')).toHaveCount(0);
  // The thin-walled extrude needs the same closed profile (one operation "extrude" covers both).
  await page.getByTestId('sketch-check-show-1').click();
  const s = await until(page, (e) => e.selection.length === 3);
  expect(s.selection.every((k) => k.startsWith('e'))).toBe(true);
  // The open chain is a valid path.
  await page.getByTestId('sketch-check-feature').selectOption('sweep-path');
  await expect(page.getByTestId('sketch-check-ok')).toBeVisible();
  await page.getByTestId('sketch-check-feature').selectOption('extrude');
  await expect(page.getByTestId('sketch-check-issue-1')).toBeVisible();
  // Undo the deletion: no problems again.
  await page.getByTestId('sketch-undo').click();
  await expect(page.getByTestId('sketch-check-ok')).toBeVisible();
  await page.getByTestId('sketch-check-close').click();
  await expect(page.getByTestId('sketch-check-panel')).toHaveCount(0);
  await page.getByTestId('sketch-cancel').click();
});

test('check sketch for a revolve: the axis is the construction line, a profile across it is reported', async ({ page }) => {
  await page.getByTestId('tool-centerline').click();
  await click(page, 0, -10);
  await click(page, 0, 40);
  await until(page, (e) => e.curves.length === 1);
  await page.keyboard.press('Escape');
  await page.getByTestId('tool-rectangle').click();
  await click(page, 5, 2);
  await click(page, 15, 20);
  await until(page, (e) => e.curves.length === 5);
  await page.getByTestId('sketch-check').click();
  await page.getByTestId('sketch-check-feature').selectOption('revolve');
  await expect(page.getByTestId('sketch-check-axis')).toBeVisible();
  await expect(page.getByTestId('sketch-check-ok')).toBeVisible();
  // A second rectangle across the axis: the profile lies on both sides.
  await page.getByTestId('tool-rectangle').click();
  await click(page, -4, 25);
  await click(page, 8, 35);
  await until(page, (e) => e.curves.length === 9);
  await expect(page.getByTestId('sketch-check-issue-1')).toBeVisible();
  await expect(page.getByTestId('sketch-check-issue-1')).toHaveAttribute('data-code', 'axis-crossed');
  // No axis chosen: the operation asks for one.
  await page.getByTestId('sketch-check-axis').selectOption('');
  await expect(page.getByTestId('sketch-check-issue-1')).toHaveAttribute('data-code', 'axis-missing');
  await page.getByTestId('sketch-cancel').click();
});


/** The bounding box of the sketch points. */
const boxOf = (s: EditorState) => {
  const xs = s.points.map((p) => p.x);
  const ys = s.points.map((p) => p.y);
  return { x0: Math.min(...xs), x1: Math.max(...xs), y0: Math.min(...ys), y1: Math.max(...ys) };
};

test('repair sketch: a duplicate side goes, a gap beyond the tolerance is listed, a tolerance of 1 closes it; dimensions, extrusion and width change follow', async ({ page }) => {
  const D = 10;
  // A small contour (4 x 2) so that a gap of 0.5 is many pixels wide and is not snapped away by the mouse.
  await page.getByTestId('tool-line').click();
  await click(page, 0, 0);
  await click(page, 4, 0);
  await until(page, (e) => e.curves.length === 1);
  await page.getByTestId('sketch-fit').click();
  await click(page, 4, 2);
  await until(page, (e) => e.curves.length === 2);
  await click(page, 0, 2);
  await until(page, (e) => e.curves.length === 3);
  await page.keyboard.press('Escape');
  // The left side ends 0.5 short of the corner (0, 2).
  await click(page, 0, 1.5);
  await click(page, 0, 0);
  await until(page, (e) => e.curves.length === 4);
  await page.keyboard.press('Escape');
  // The bottom side once more, on the same two points.
  await click(page, 0, 0);
  await click(page, 4, 0);
  await until(page, (e) => e.curves.length === 5);
  await page.keyboard.press('Escape');
  await page.getByTestId('tool-select').click();
  let s = await editor(page);
  expect(s.regions ?? []).toHaveLength(0);

  await page.getByTestId('sketch-repair').click();
  await expect(page.getByTestId('sketch-repair-panel')).toBeVisible();
  await page.getByTestId('sketch-repair-run').click();
  await expect(page.getByTestId('sketch-repair-result')).toBeVisible();
  const result = page.getByTestId('sketch-repair-result');
  await expect(result).toHaveAttribute('data-merged', '1');
  await expect(result).toHaveAttribute('data-degenerate', '0');
  await expect(result).toHaveAttribute('data-closed', '0');
  await expect(page.getByTestId('sketch-repair-issue-1')).toHaveAttribute('data-code', 'open-contour');
  await expect(page.getByTestId('sketch-repair-issue-1')).toContainText('(0;');
  s = await until(page, (e) => e.curves.length === 4);
  expect(s.regions ?? []).toHaveLength(0);
  await page.getByTestId('sketch-repair-show-1').click();
  await until(page, (e) => e.selection.length > 0 && e.selection.every((k) => k.startsWith('e')));

  // An invalid tolerance is refused with a message, the sketch stays.
  await page.getByTestId('sketch-repair-tolerance').fill('5');
  await page.getByTestId('sketch-repair-run').click();
  s = await until(page, (e) => e.message !== null);
  expect(s.message).toMatch(/допуск|tolerance/i);
  expect(s.curves).toHaveLength(4);

  await page.getByTestId('sketch-repair-tolerance').fill('1');
  await page.getByTestId('sketch-repair-run').click();
  await expect(result).toHaveAttribute('data-closed', '1');
  await expect(result).toHaveAttribute('data-remaining', '0');
  s = await until(page, (e) => (e.regions ?? []).length === 1);
  expect(s.constraints.some((c) => c.type === 'coincident')).toBe(true);
  expect(s.message).toMatch(/замкнуто зазоров 1/);
  await page.getByTestId('sketch-repair-close').click();
  await expect(page.getByTestId('sketch-repair-panel')).toHaveCount(0);

  await page.getByTestId('tool-dimension').click();
  await dimension(page, [[2, 0]], [2, -0.8], '4');
  await page.getByTestId('sketch-fit').click();
  await dimension(page, [[4, 1]], [4.8, 1], '2');
  s = await until(page, (e) => e.definition === 'fully-defined');
  expect(Math.abs(areas(s)[0] - 8)).toBeLessThan(1e-6);

  const sketchId = await extrude(page, D);
  await expectVolume(page, 8 * D);
  await editSketch(page, sketchId);
  s = await editor(page);
  await redimension(page, dimKey(s, 'distance', 4), '5');
  s = await editor(page);
  expect(Math.abs(areas(s)[0] - 10)).toBeLessThan(1e-6);
  await page.getByTestId('sketch-exit').click();
  await expectVolume(page, 10 * D);
});

test('modify sketch: scale 2, rotate 90 and move in one step (one undo), the corners follow the formulas; the scaled sketch extrudes to 3200 d', async ({ page }) => {
  const D = 10;
  await rectangle(page, 40, 20);
  await page.getByTestId('tool-select').click();
  const before = await editor(page);
  const b = boxOf(before);
  expect(Math.abs(b.x1 - b.x0 - 40)).toBeLessThan(1e-6);
  expect(Math.abs(b.y1 - b.y0 - 20)).toBeLessThan(1e-6);

  await page.getByTestId('sketch-modify').click();
  await expect(page.getByTestId('sketch-modify-panel')).toBeVisible();
  await page.getByTestId('sketch-modify-factor').fill('2');
  await page.getByTestId('sketch-modify-angle').fill('90');
  await page.getByTestId('sketch-modify-dx').fill('10');
  await page.getByTestId('sketch-modify-dy').fill('5');
  await page.getByTestId('sketch-modify-apply').click();
  // (x, y) -> scale 2 -> (2x, 2y) -> rotate 90 -> (-2y, 2x) -> move (10, 5) -> (10 - 2y, 5 + 2x).
  let s = await until(page, (e) => {
    const nb = boxOf(e);
    return Math.abs(nb.x1 - nb.x0 - 40) < 1e-6 && Math.abs(nb.y1 - nb.y0 - 80) < 1e-6;
  });
  const a = boxOf(s);
  expect(Math.abs(a.x0 - (10 - 2 * b.y1))).toBeLessThan(1e-6);
  expect(Math.abs(a.x1 - (10 - 2 * b.y0))).toBeLessThan(1e-6);
  expect(Math.abs(a.y0 - (5 + 2 * b.x0))).toBeLessThan(1e-6);
  expect(Math.abs(a.y1 - (5 + 2 * b.x1))).toBeLessThan(1e-6);
  expect(s.definition).toBe('fully-defined');
  expect(Math.abs(areas(s)[0] - 3200)).toBeLessThan(1e-6);
  expect(s.constraints.filter((c) => c.type === 'distance').map((c) => c.measured).sort((p, q) => p - q).map((v) => Math.round(v * 1e6) / 1e6)).toEqual([40, 80]);
  expect(s.message).toMatch(/Эскиз изменён/);

  // The three tools are one step of the history.
  await page.getByTestId('sketch-undo').click();
  s = await until(page, (e) => Math.abs(boxOf(e).x1 - boxOf(e).x0 - 40) < 1e-6 && Math.abs(boxOf(e).y1 - boxOf(e).y0 - 20) < 1e-6);
  expect(Math.abs(boxOf(s).x0 - b.x0)).toBeLessThan(1e-6);
  expect(Math.abs(areas(s)[0] - 800)).toBeLessThan(1e-6);

  // Nothing to do / not a number: a message, the sketch stays.
  await page.getByTestId('sketch-modify-factor').fill('1');
  await page.getByTestId('sketch-modify-angle').fill('0');
  await page.getByTestId('sketch-modify-dx').fill('0');
  await page.getByTestId('sketch-modify-dy').fill('0');
  await page.getByTestId('sketch-modify-apply').click();
  s = await until(page, (e) => e.message !== null);
  expect(s.message).toMatch(/изменять нечего/);
  await page.getByTestId('sketch-modify-angle').fill('abc');
  await page.getByTestId('sketch-modify-apply').click();
  await expect.poll(async () => (await editor(page)).message).toMatch(/нужно число/);

  // Scale 2 alone: 80 x 40 = 3200, fully defined, the extrusion is 3200 d and follows the width.
  await page.getByTestId('sketch-modify-angle').fill('0');
  await page.getByTestId('sketch-modify-factor').fill('2');
  await page.getByTestId('sketch-modify-apply').click();
  s = await until(page, (e) => (e.regions ?? []).length === 1 && Math.abs(areas(e)[0] - 3200) < 1e-6);
  expect(s.definition).toBe('fully-defined');
  await page.getByTestId('sketch-modify-close').click();
  await expect(page.getByTestId('sketch-modify-panel')).toHaveCount(0);
  const sketchId = await extrude(page, D);
  await expectVolume(page, 3200 * D);
  await editSketch(page, sketchId);
  s = await editor(page);
  await redimension(page, dimKey(s, 'distance', 80), '100');
  s = await editor(page);
  expect(Math.abs(areas(s)[0] - 4000)).toBeLessThan(1e-6);
  await page.getByTestId('sketch-exit').click();
  await expectVolume(page, 4000 * D);
});
