// Undo history kept in the document file (docs/ui/APP_SHELL.md, «История отмены в файле»):
//   save -> open in a fresh shell -> undo returns the states before the edits, which are
//   computed here from the dimensions typed in (volume W·D·H), not read back from the file.
//
//   npx playwright test -c web/app/playwright.config.ts tests/e2e-app/undo_in_file.spec.ts
import { expect, test } from '@playwright/test';
import type { Locator, Page } from '@playwright/test';
import fs from 'fs';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const out = path.join(root, 'test-results/app-undo-file');
const assemblyFixture = (name: string) => path.join(root, 'tests/assembly-fixtures', name);

interface ShellState {
  tabs: { id: string; kind: string; dirty: boolean }[];
  storage: string;
}
interface ModelerState {
  status: string;
  features: { id: string; type: string }[];
  properties: { volume: number | null } | null;
  doc: { canUndo: boolean; canRedo: boolean; undoHistory: { label: string }[] } | null;
}
declare global {
  interface Window {
    bendcoreApp?: { getState(): ShellState; idle(): Promise<void> };
    bendcorePartModeler?: { getState(): ModelerState };
    bendcoreAssembly?: { getState(): { status: string; state: { occurrences: unknown[]; history: { depth: number } } | null } };
  }
}

const modeler = (page: Page) =>
  page.evaluate(async () => {
    await window.bendcoreApp!.idle();
    return window.bendcorePartModeler!.getState();
  });
const assembly = (page: Page) =>
  page.evaluate(async () => {
    await window.bendcoreApp!.idle();
    return window.bendcoreAssembly!.getState();
  });
const activePanel = (page: Page): Locator => page.locator('[data-tab-panel][data-active="true"]');

async function freshShell(page: Page) {
  await page.goto('/');
  await page.evaluate(
    () =>
      new Promise<void>((resolve) => {
        localStorage.removeItem('bendcore.fileHistory');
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
    .toBeLessThan(1e-9);
}

/** New part: rectangle sketch W×D, extrusion H; then the sketch width is edited to W2. */
async function buildAndEdit(page: Page, W: number, D: number, H: number, W2: number) {
  await page.getByTestId('tab-start').click();
  await page.getByTestId('new-part').click();
  const P = activePanel(page);
  await expect(P.getByTestId('modeling-status')).toHaveText('Ядро готово');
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
  const sketchId = (await modeler(page)).features[0].id;
  await P.getByTestId(`tree-menu-${sketchId}`).click();
  await P.getByTestId('action-edit').click();
  const widthField = page.locator('[data-testid^="dim-c"]').first();
  await expect(widthField).toHaveValue(String(W));
  await widthField.fill(String(W2));
  await P.getByTestId('panel-ok').click();
  await expect(P.getByTestId('feature-panel')).toHaveCount(0);
  await expectVolume(page, W2 * D * H);
  return P;
}

async function saveWithCtrlS(page: Page, name: string): Promise<{ file: string; text: string }> {
  await page.locator('.app-status').click();
  const [download] = await Promise.all([page.waitForEvent('download'), page.keyboard.press('Control+s')]);
  const file = path.join(out, name);
  await download.saveAs(file);
  return { file, text: fs.readFileSync(file, 'utf8') };
}

test('part: save, open in a fresh shell, undo returns the volume before the edit', async ({ page }) => {
  fs.mkdirSync(out, { recursive: true });
  await freshShell(page);
  const W = 60;
  const D = 40;
  const H = 20;
  await buildAndEdit(page, W, D, H, 80);
  const saved = await saveWithCtrlS(page, 'part_with_history.bcpart.json');
  const doc = JSON.parse(saved.text) as { format: string; undoHistory?: { version: number; entries: { method: string }[] } };
  expect(doc.format).toBe('bendcore-part');
  expect(doc.undoHistory?.version).toBe(1);
  expect(doc.undoHistory!.entries.map((e) => e.method)).toContain('editFeature');

  // A fresh shell (nothing in IndexedDB): the file is opened from disk.
  await freshShell(page);
  await page.getByTestId('open-files').setInputFiles(saved.file);
  const P = activePanel(page);
  await expect(P.getByTestId('modeling-status')).toHaveText('Ядро готово');
  await expectVolume(page, 80 * D * H);
  await expect(P.getByTestId('modeling-notice')).toContainText('Файл открыт вместе с историей отмены');
  expect((await modeler(page)).doc!.canUndo).toBe(true);
  // Opening does not modify the file.
  await expect(page.getByTestId('doc-tab-part').getByTestId('tab-dirty')).toHaveCount(0);

  await page.locator('.app-status').click();
  await page.keyboard.press('Control+z');
  await expectVolume(page, W * D * H);
  await page.keyboard.press('Control+y');
  await expectVolume(page, 80 * D * H);
  await page.keyboard.press('Control+z');
  await expectVolume(page, W * D * H);
  // Back through the extrusion to the sketch, then to the empty document.
  await page.keyboard.press('Control+z');
  await expect.poll(async () => (await modeler(page)).features.map((f) => f.type)).toEqual(['Sketch']);
  await page.keyboard.press('Control+z');
  await expect.poll(async () => (await modeler(page)).features.length).toBe(0);
  expect((await modeler(page)).doc!.canUndo).toBe(false);
});

test('part: with the setting off the history is not written and the file opens as before', async ({ page }) => {
  fs.mkdirSync(out, { recursive: true });
  await freshShell(page);
  await buildAndEdit(page, 60, 40, 20, 80);
  await page.getByTestId('history-setting').selectOption('off');
  const off = await saveWithCtrlS(page, 'part_without_history.bcpart.json');
  expect('undoHistory' in (JSON.parse(off.text) as object)).toBe(false);

  await freshShell(page);
  await page.getByTestId('open-files').setInputFiles(off.file);
  const P = activePanel(page);
  await expect(P.getByTestId('modeling-status')).toHaveText('Ядро готово');
  await expectVolume(page, 80 * 40 * 20);
  expect((await modeler(page)).doc!.canUndo).toBe(false);
  await expect(P.getByTestId('modeling-notice')).toHaveCount(0);
});

test('assembly: save, open in a fresh shell, undo removes the components in reverse order', async ({ page }) => {
  fs.mkdirSync(out, { recursive: true });
  await freshShell(page);
  await page.getByTestId('new-assembly').click();
  const A = activePanel(page);
  await expect.poll(() => page.evaluate(() => window.bendcoreAssembly?.getState().status), { timeout: 120_000 }).toBe('ready');
  await A.getByTestId('insert-part-input').setInputFiles(assemblyFixture('block.json'));
  await expect.poll(async () => (await assembly(page)).state?.occurrences.length).toBe(1);
  await A.getByTestId('insert-part-input').setInputFiles(assemblyFixture('shaft.json'));
  await expect.poll(async () => (await assembly(page)).state?.occurrences.length).toBe(2);
  const saved = await saveWithCtrlS(page, 'assembly_with_history.json');
  expect((JSON.parse(saved.text) as { undoHistory?: unknown }).undoHistory).toBeDefined();

  await freshShell(page);
  await page.getByTestId('open-files').setInputFiles(saved.file);
  const B = activePanel(page);
  await expect.poll(() => page.evaluate(() => window.bendcoreAssembly?.getState().status), { timeout: 120_000 }).toBe('ready');
  await expect.poll(async () => (await assembly(page)).state?.occurrences.length).toBe(2);
  await expect(B.getByTestId('assembly-notice')).toContainText('Файл открыт вместе с историей отмены');
  await expect(page.getByTestId('doc-tab-assembly').getByTestId('tab-dirty')).toHaveCount(0);
  await B.getByTestId('undo').click();
  await expect.poll(async () => (await assembly(page)).state?.occurrences.length).toBe(1);
  await B.getByTestId('undo').click();
  await expect.poll(async () => (await assembly(page)).state?.occurrences.length).toBe(0);
  await B.getByTestId('redo').click();
  await expect.poll(async () => (await assembly(page)).state?.occurrences.length).toBe(1);
});

test('drawing: save, open in a fresh shell, undo removes the views in reverse order', async ({ page }) => {
  fs.mkdirSync(out, { recursive: true });
  await freshShell(page);
  const P = await buildAndEdit(page, 50, 30, 10, 50);
  await P.getByTestId('doc-create-drawing').click();
  const Dr = activePanel(page);
  await expect(Dr.getByTestId('add-base')).toBeEnabled({ timeout: 120_000 });
  await Dr.getByTestId('add-base').click();
  await expect(Dr.getByTestId('view-V1')).toHaveCount(1);
  await Dr.getByTestId('add-top').click();
  await expect(Dr.getByTestId('view-list').locator('li')).toHaveCount(2);
  const [download] = await Promise.all([page.waitForEvent('download'), Dr.getByTestId('drawing-save').click()]);
  const file = path.join(out, 'drawing_with_history.bcdrw.json');
  await download.saveAs(file);
  expect((JSON.parse(fs.readFileSync(file, 'utf8')) as { undoHistory?: unknown }).undoHistory).toBeDefined();

  await freshShell(page);
  await page.getByTestId('open-files').setInputFiles(file);
  const D2 = activePanel(page);
  await expect(D2.getByTestId('view-list').locator('li')).toHaveCount(2, { timeout: 120_000 });
  await expect(D2.getByTestId('drawing-notice')).toContainText('Файл открыт вместе с историей отмены');
  await expect(page.getByTestId('doc-tab-drawing').getByTestId('tab-dirty')).toHaveCount(0);
  await D2.getByTestId('drawing-undo').click();
  await expect(D2.getByTestId('view-list').locator('li')).toHaveCount(1);
  await D2.getByTestId('drawing-undo').click();
  await expect(D2.getByTestId('view-list').locator('li')).toHaveCount(0);
  await D2.getByTestId('drawing-redo').click();
  await expect(D2.getByTestId('view-list').locator('li')).toHaveCount(1);
});
