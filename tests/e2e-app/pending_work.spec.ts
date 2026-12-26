// Unfinished work of the part editor survives a reload and a cancelled operation
// (docs/ui/APP_SHELL.md, «Незавершённая панель и эскиз»):
//   - an open edit panel with a typed value, page reloaded, draft restored: the panel is back with
//     the value, OK gives the volume of the typed dimension (W·D·H2), undo returns W·D·H;
//   - the same panel when its preview is cancelled with «Прервать» (the worker is replaced);
//   - a sketch being drawn and dimensioned: reload, restore, the sketch editor is back with the
//     curves and dimensions; leaving it and extruding gives W·H·D from the dimensions typed in.
//
//   APP_SHELL_PORT=3260 npx playwright test -c web/app/playwright.config.ts tests/e2e-app/pending_work.spec.ts
import { expect, test } from '@playwright/test';
import type { Locator, Page } from '@playwright/test';

interface ModelerState {
  status: string;
  features: { id: string; type: string }[];
  properties: { volume: number | null } | null;
  panel: { mode: string; type: string } | null;
  sketchMode: { featureId: string; isNew: boolean } | null;
}
interface SketchState {
  curves: { type: string }[];
  constraints: { type: string }[];
  points: { x: number; y: number }[];
  dof: number;
  message: string | null;
}
declare global {
  interface Window {
    bendcoreApp?: { getState(): { storage: string }; idle(): Promise<void> };
    bendcorePartModeler?: { getState(): ModelerState };
    bendcoreSketchEditor?: { getState(): SketchState; sketchToClient(x: number, y: number): { x: number; y: number } };
    bendcoreTestFaults?: { arm(module: string, spec: { method: string; mode: string; ms?: number }): number };
  }
}

const HOOKS = '/?bendcore-test-faults=1';
const modeler = (page: Page) =>
  page.evaluate(async () => {
    await window.bendcoreApp!.idle();
    return window.bendcorePartModeler!.getState();
  });
const sketch = (page: Page) =>
  page.evaluate(async () => {
    await window.bendcoreApp!.idle();
    return window.bendcoreSketchEditor!.getState();
  });
const activePanel = (page: Page): Locator => page.locator('[data-tab-panel][data-active="true"]');

async function freshShell(page: Page) {
  await page.goto(HOOKS);
  await page.evaluate(
    () =>
      new Promise<void>((resolve) => {
        const req = indexedDB.deleteDatabase('bendcore-app');
        req.onsuccess = req.onerror = req.onblocked = () => resolve();
      }),
  );
  await page.reload();
  await expect(page.getByTestId('start-page')).toBeVisible();
  await expect.poll(async () => (await page.evaluate(() => window.bendcoreApp!.getState())).storage).toBe('ready');
}

async function expectVolume(page: Page, expected: number) {
  await expect
    .poll(async () => {
      const v = (await modeler(page)).properties?.volume;
      return v === null || v === undefined ? Infinity : Math.abs(v - expected) / expected;
    })
    .toBeLessThan(1e-7);
}

async function newPart(page: Page): Promise<Locator> {
  await page.getByTestId('new-part').click();
  const P = activePanel(page);
  await expect(P.getByTestId('modeling-status')).toHaveText('Ядро готово');
  return P;
}

async function block(page: Page, P: Locator, W: number, D: number, H: number) {
  await P.getByTestId('add-Sketch').click();
  await P.getByTestId('sketch-width').fill(String(W));
  await P.getByTestId('sketch-height').fill(String(D));
  await P.getByTestId('panel-preview').click();
  await expect(P.getByTestId('panel-state')).toHaveAttribute('data-state', 'ok');
  await P.getByTestId('panel-ok').click();
  await expect(P.getByTestId('feature-panel')).toHaveCount(0);
  await P.getByTestId('add-Extrude').click();
  await P.getByTestId('param-distance').fill(String(H));
  await P.getByTestId('panel-ok').click();
  await expect(P.getByTestId('feature-panel')).toHaveCount(0);
  await expectVolume(page, W * D * H);
}

async function openExtrudeEdit(page: Page, P: Locator, H2: number) {
  const extrude = (await modeler(page)).features.find((f) => f.type === 'Extrude')!;
  await P.getByTestId(`tree-menu-${extrude.id}`).click();
  await P.getByTestId('action-edit').click();
  await P.getByTestId('param-distance').fill(String(H2));
}

/** The draft in IndexedDB carries the pending panel with the typed distance. */
const storedPanelDistance = (page: Page) =>
  page.evaluate(
    () =>
      new Promise<string | null>((resolve, reject) => {
        const req = indexedDB.open('bendcore-app');
        req.onerror = () => reject(req.error);
        req.onsuccess = () => {
          const all = req.result.transaction('drafts', 'readonly').objectStore('drafts').getAll();
          all.onsuccess = () => {
            type Row = { file: { pending?: { panel?: { form: { parameters: Record<string, string> } } } } };
            const row = (all.result as Row[])[0];
            req.result.close();
            resolve(row?.file.pending?.panel?.form.parameters.distance ?? null);
          };
          all.onerror = () => reject(all.error);
        };
      }),
  );

test('an open edit panel comes back after a page reload with the typed value', async ({ page }) => {
  await freshShell(page);
  const P = await newPart(page);
  await block(page, P, 60, 40, 20);
  await openExtrudeEdit(page, P, 35);
  await expect(P.getByTestId('feature-panel')).toBeVisible();
  // The draft carries the panel (autosave every 2 s).
  await expect.poll(() => storedPanelDistance(page), { timeout: 20_000 }).toBe('35');

  await page.reload();
  await expect(page.getByTestId('drafts-offer')).toBeVisible();
  await page.getByTestId('drafts-restore').click();
  const R = activePanel(page);
  await expect(R.getByTestId('modeling-status')).toHaveText('Ядро готово');
  await expect(R.getByTestId('feature-panel')).toBeVisible();
  await expect(R.getByTestId('param-distance')).toHaveValue('35');
  await expect(R.getByTestId('modeling-notice')).toContainText('Открытая панель');
  // The document under the panel is still the committed one.
  await expectVolume(page, 60 * 40 * 20);
  await R.getByTestId('panel-ok').click();
  await expect(R.getByTestId('feature-panel')).toHaveCount(0);
  await expectVolume(page, 60 * 40 * 35);
  // The undo history came back with the draft: undo returns the volume before the edit.
  await page.locator('.app-status').click();
  await page.keyboard.press('Control+z');
  await expectVolume(page, 60 * 40 * 20);
});

test('a cancelled preview keeps the open panel with its typed value', async ({ page }) => {
  await freshShell(page);
  const P = await newPart(page);
  await block(page, P, 60, 40, 20);
  await openExtrudeEdit(page, P, 35);
  expect(await page.evaluate(() => window.bendcoreTestFaults!.arm('modeling', { method: 'rebuild', mode: 'delay', ms: 60_000 }))).toBe(1);
  await P.getByTestId('panel-preview').click();
  await expect(P.getByTestId('busy-indicator')).toBeVisible();
  await P.getByTestId('busy-cancel').click();
  await expect(P.getByTestId('modeling-notice')).toContainText('Операция прервана', { timeout: 120_000 });
  await expect(P.getByTestId('modeling-notice')).toContainText('Открытая панель');
  await expect(P.getByTestId('feature-panel')).toBeVisible();
  await expect(P.getByTestId('param-distance')).toHaveValue('35');
  await expectVolume(page, 60 * 40 * 20);
  await P.getByTestId('panel-ok').click();
  await expect(P.getByTestId('feature-panel')).toHaveCount(0);
  await expectVolume(page, 60 * 40 * 35);
});

async function at(page: Page, x: number, y: number) {
  return page.evaluate(([a, b]) => window.bendcoreSketchEditor!.sketchToClient(a, b), [x, y]);
}
async function click(page: Page, x: number, y: number) {
  const p = await at(page, x, y);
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

test('a sketch being drawn comes back after a page reload and extrudes to the typed dimensions', async ({ page }) => {
  const W = 60;
  const H = 40;
  const D = 10;
  await freshShell(page);
  const P = await newPart(page);
  await P.getByTestId('sketch-draw').click();
  await expect(P.getByTestId('sketch-panel')).toBeVisible();
  await P.getByTestId('tool-rectangle').click();
  await click(page, 0.2, 0.1);
  await click(page, 50, 30);
  await P.getByTestId('tool-dimension').click();
  await dimension(page, [[25, 0]], [25, -8], String(W));
  await P.getByTestId('sketch-fit').click();
  await dimension(page, [[W, 15]], [W + 8, 15], String(H));
  const before = await sketch(page);
  expect(before.dof).toBe(0);
  expect(before.curves).toHaveLength(4);

  // The draft with the sketch is written by the autosave.
  await expect
    .poll(
      () =>
        page.evaluate(
          () =>
            new Promise<number>((resolve, reject) => {
              const req = indexedDB.open('bendcore-app');
              req.onerror = () => reject(req.error);
              req.onsuccess = () => {
                const all = req.result.transaction('drafts', 'readonly').objectStore('drafts').getAll();
                all.onsuccess = () => {
                  type Row = { file: { pending?: { sketch?: { data: { constraints: unknown[] } } } } };
                  const row = (all.result as Row[])[0];
                  req.result.close();
                  resolve(row?.file.pending?.sketch?.data.constraints.length ?? -1);
                };
                all.onerror = () => reject(all.error);
              };
            }),
        ),
      { timeout: 20_000 },
    )
    .toBe(before.constraints.length);

  await page.reload();
  await page.getByTestId('drafts-restore').click();
  const R = activePanel(page);
  await expect(R.getByTestId('sketch-panel')).toBeVisible({ timeout: 120_000 });
  await expect(R.getByTestId('modeling-notice')).toContainText('Незавершённый эскиз восстановлен');
  await expect.poll(async () => (await sketch(page)).curves.length).toBe(4);
  const after = await sketch(page);
  expect(after.dof).toBe(0);
  expect(after.constraints.map((c) => c.type)).toEqual(before.constraints.map((c) => c.type));
  expect(after.points[2].x).toBeCloseTo(W, 9);
  expect(after.points[2].y).toBeCloseTo(H, 9);

  await R.getByTestId('sketch-exit').click();
  await expect(R.getByTestId('sketch-panel')).toHaveCount(0);
  await R.getByTestId('add-Extrude').click();
  await R.getByTestId('param-distance').fill(String(D));
  await R.getByTestId('panel-ok').click();
  await expect(R.getByTestId('feature-panel')).toHaveCount(0);
  await expectVolume(page, W * H * D);
});
