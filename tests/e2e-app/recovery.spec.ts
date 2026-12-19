// Protection against data loss when an operation is interrupted (docs/ui/APP_SHELL.md,
// «Восстановление после прерывания и сбоя»):
//   - a long part operation cancelled with «Прервать»: the document and its undo history are back;
//   - the part worker ends in the middle of a call with no error event (self.close(), mode `exit`):
//     the lost Web Lock tells the page, the editor recovers as after an error event; a call that
//     keeps the worker busy for 25 s (mode `delay`) is not taken for a death;
//   - the assembly worker crashes (error event; also with STEP and IGES parts inserted as bytes,
//     whose replay gives the snapshot text byte for byte), the drawing module traps (ModuleFault): the
//     editor restarts the module by itself, the document comes back with its undo history, the
//     call that failed is named and not replayed;
//   - reload of the page: the draft with its edit journal is offered and restored with the history;
//   - IndexedDB closed: the shell says so, recovery in memory still works.
//
// The failures are made by the worker test hook, on only with ?bendcore-test-faults=1
// (src/ui/worker/startWorker.ts, window.bendcoreTestFaults).
//
//   npx playwright test -c web/app/playwright.config.ts tests/e2e-app/recovery.spec.ts
import { expect, test } from '@playwright/test';
import type { Locator, Page } from '@playwright/test';
import fs from 'fs';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const assemblyFixture = (name: string) => path.join(root, 'tests/assembly-fixtures', name);
const HOOKS = '/?bendcore-test-faults=1';
const corpus = path.join(root, 'tests/corpus/generated');
const corpusManifest = JSON.parse(fs.readFileSync(path.join(corpus, 'manifest.json'), 'utf8')) as {
  models: { name: string; volume: number }[];
};
const corpusModel = (name: string) => corpusManifest.models.find((m) => m.name === name)!;

interface ShellState {
  tabs: { id: string; kind: string; dirty: boolean; fault: unknown }[];
  draftSavedAt: number | null;
  storage: string;
  offeredDrafts: { id: string; kind: string; name: string }[];
}
interface DocState {
  canUndo: boolean;
  canRedo: boolean;
  undoHistory: { label: string }[];
  redoHistory: { label: string }[];
}
interface ModelerState {
  status: string;
  features: { id: string; type: string }[];
  variables: { name: string; value: number | null }[];
  properties: { volume: number | null } | null;
  doc: DocState | null;
}
interface AssemblyPageState {
  status: string;
  state: { occurrences: { id: number }[]; history: { canUndo: boolean; depth: number; undoLabel: string } } | null;
}
interface DrawingPageState {
  status: string;
  description: { sheets: { views: unknown[] }[]; history: { undoDepth: number; canUndo: boolean } } | null;
}

declare global {
  interface Window {
    bendcoreApp?: { getState(): ShellState; idle(): Promise<void> };
    bendcorePartModeler?: { getState(): ModelerState };
    bendcoreAssembly?: { getState(): AssemblyPageState };
    bendcoreDrawingEditor?: DrawingPageState;
    bendcoreTestFaults?: { arm(module: string, spec: { method: string; mode: string; ms?: number }): number };
  }
}

const shell = (page: Page) =>
  page.evaluate(async () => {
    await window.bendcoreApp!.idle();
    return window.bendcoreApp!.getState();
  });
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
const drawing = (page: Page) =>
  page.evaluate(async () => {
    await window.bendcoreApp!.idle();
    return window.bendcoreDrawingEditor!;
  });
const arm = (page: Page, module: string, spec: { method: string; mode: string; ms?: number }) =>
  page.evaluate(([m, s]) => window.bendcoreTestFaults!.arm(m as string, s as { method: string; mode: string }), [module, spec] as const);

const activePanel = (page: Page): Locator => page.locator('[data-tab-panel][data-active="true"]');

/** Drafts in IndexedDB with the size of their edit journal. */
const storedDrafts = (page: Page) =>
  page.evaluate(
    () =>
      new Promise<{ id: string; kind: string; entries: number | null }[]>((resolve, reject) => {
        const req = indexedDB.open('bendcore-app');
        req.onerror = () => reject(req.error);
        req.onsuccess = () => {
          const all = req.result.transaction('drafts', 'readonly').objectStore('drafts').getAll();
          all.onsuccess = () => {
            type Row = { id: string; file: { kind: string; journal?: { entries: unknown[] } } };
            resolve((all.result as Row[]).map((d) => ({ id: d.id, kind: d.file.kind, entries: d.file.journal ? d.file.journal.entries.length : null })));
            req.result.close();
          };
          all.onerror = () => reject(all.error);
        };
      }),
  );

async function freshShell(page: Page, url = HOOKS) {
  await page.goto(url);
  await page.evaluate(
    () =>
      new Promise<void>((resolve) => {
        const req = indexedDB.deleteDatabase('bendcore-app');
        req.onsuccess = req.onerror = req.onblocked = () => resolve();
      }),
  );
  await page.reload();
  await expect(page.getByTestId('start-page')).toBeVisible();
}

async function expectVolume(page: Page, expected: number) {
  await expect
    .poll(async () => {
      const v = (await modeler(page)).properties?.volume;
      return v === null || v === undefined ? Infinity : Math.abs(v - expected) / expected;
    })
    .toBeLessThan(1e-9);
}

/** Volume of the assembly in the mass panel of the editor (formulas of tests/corpus/generated). */
async function expectAssemblyVolume(page: Page, A: Locator, expected: number) {
  await A.getByTestId('tab-properties').click();
  await expect
    .poll(async () => {
      await page.evaluate(() => window.bendcoreApp!.idle());
      const v = Number(await A.getByTestId('mass-volume').getAttribute('data-value'));
      return Number.isFinite(v) ? Math.abs(v - expected) / expected : Infinity;
    })
    .toBeLessThan(1e-6);
}

/** New part: rectangle sketch W×D, extrusion H, then variable k = 5 (each a separate undo step). */
async function buildPart(page: Page, W: number, D: number, H: number) {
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
  await addVariable(page, 'k', '5');
  await expect.poll(async () => (await modeler(page)).variables.map((v) => v.name)).toEqual(['k']);
  return P;
}

async function addVariable(page: Page, name: string, expression: string) {
  const P = activePanel(page);
  await P.getByTestId('var-new-name').fill(name);
  await P.getByTestId('var-new-expression').fill(expression);
  await P.getByTestId('var-add').click();
}

const undoLabels = (s: ModelerState) => (s.doc?.undoHistory ?? []).map((x) => x.label);

test('a cancelled part operation keeps the document and its undo history', async ({ page }) => {
  await freshShell(page);
  const P = await buildPart(page, 60, 40, 20);
  const before = await modeler(page);
  expect(undoLabels(before)).toHaveLength(3);

  // The next rebuild is held 60 s in the worker (as a long kernel operation), then cancelled.
  expect(await arm(page, 'modeling', { method: 'rebuild', mode: 'delay', ms: 60_000 })).toBe(1);
  await addVariable(page, 'm', '7');
  await expect(P.getByTestId('busy-indicator')).toBeVisible();
  await expect(P.getByTestId('busy-indicator')).toHaveAttribute('data-operation', 'rebuild');
  await P.getByTestId('busy-cancel').click();
  const notice = P.getByTestId('modeling-notice');
  await expect(notice).toContainText('Операция прервана', { timeout: 120_000 });
  await expect(notice).toContainText('история отмены сохранена');
  // The interrupted action (setVariable m, its rebuild) is named and not replayed.
  await expect(notice).toContainText('setVariable, rebuild');

  const after = await modeler(page);
  expect(after.status).toBe('ready');
  expect(after.features.map((f) => f.type)).toEqual(['Sketch', 'Extrude']);
  expect(after.variables.map((v) => v.name)).toEqual(['k']);
  expect(undoLabels(after)).toEqual(undoLabels(before));
  await expectVolume(page, 60 * 40 * 20);

  // The rebuilt history works: undo removes k, then the extrusion; redo brings both back.
  await P.getByTestId('undo').click();
  await expect.poll(async () => (await modeler(page)).variables.length).toBe(0);
  await P.getByTestId('undo').click();
  await expect.poll(async () => (await modeler(page)).features.length).toBe(1);
  await P.getByTestId('redo').click();
  await P.getByTestId('redo').click();
  await expect.poll(async () => (await modeler(page)).variables.map((v) => v.name)).toEqual(['k']);
  await expectVolume(page, 60 * 40 * 20);
  // The module works after the restart: a new change goes in.
  await addVariable(page, 'm', '7');
  await expect.poll(async () => (await modeler(page)).variables.map((v) => v.name).sort()).toEqual(['k', 'm']);
});

test('a worker that exits silently in the middle of a call is recovered with the undo history', async ({ page }) => {
  await freshShell(page);
  const P = await buildPart(page, 60, 40, 20);
  const before = await modeler(page);
  expect(undoLabels(before)).toHaveLength(3);

  // The next rebuild: the worker calls self.close() — no answer, no error event.
  expect(await arm(page, 'modeling', { method: 'rebuild', mode: 'exit' })).toBe(1);
  await addVariable(page, 'm', '7');
  const notice = P.getByTestId('modeling-notice');
  await expect(notice).toContainText('WorkerFailed', { timeout: 120_000 });
  await expect(notice).toContainText('модуль перезапущен');
  await expect(notice).toContainText('история отмены сохранена');
  await expect(notice).toContainText('rebuild');
  await expect(P.getByTestId('fault-card')).toHaveCount(0);

  const after = await modeler(page);
  expect(after.status).toBe('ready');
  expect(after.variables.map((v) => v.name)).toEqual(['k']);
  expect(undoLabels(after)).toEqual(undoLabels(before));
  await expectVolume(page, 60 * 40 * 20);
  await P.getByTestId('undo').click();
  await expect.poll(async () => (await modeler(page)).variables.length).toBe(0);
  await P.getByTestId('redo').click();
  await expect.poll(async () => (await modeler(page)).variables.map((v) => v.name)).toEqual(['k']);
  // The new worker is watched too: the module works and a change goes in.
  await addVariable(page, 'n', '2');
  await expect.poll(async () => (await modeler(page)).variables.map((v) => v.name).sort()).toEqual(['k', 'n']);
});

test('a call that keeps the worker busy for 25 s is not taken for a dead worker', async ({ page }) => {
  await freshShell(page);
  const P = await buildPart(page, 60, 40, 20);
  expect(await arm(page, 'modeling', { method: 'rebuild', mode: 'delay', ms: 25_000 })).toBe(1);
  const started = Date.now();
  await addVariable(page, 'm', '7');
  await expect(P.getByTestId('busy-indicator')).toBeVisible();
  await expect(P.getByTestId('busy-indicator')).toHaveAttribute('data-operation', 'rebuild');
  // The call ends by itself: the variable is in, no restart, no notice about a failure.
  await expect.poll(async () => (await modeler(page)).variables.map((v) => v.name).sort(), { timeout: 120_000 }).toEqual(['k', 'm']);
  expect(Date.now() - started).toBeGreaterThanOrEqual(24_000);
  await expect(P.getByTestId('modeling-notice')).toHaveCount(0);
  await expect(P.getByTestId('fault-card')).toHaveCount(0);
  expect(undoLabels(await modeler(page))).toHaveLength(4);
});

test('a crashed assembly worker is restarted and the assembly comes back with its undo history', async ({ page }) => {
  await freshShell(page);
  await page.getByTestId('new-assembly').click();
  const A = activePanel(page);
  await expect.poll(() => page.evaluate(() => window.bendcoreAssembly?.getState().status), { timeout: 120_000 }).toBe('ready');
  await A.getByTestId('insert-part-input').setInputFiles(assemblyFixture('block.json'));
  await expect.poll(async () => (await assembly(page)).state?.occurrences.length).toBe(1);
  await A.getByTestId('insert-part-input').setInputFiles(assemblyFixture('shaft.json'));
  await expect.poll(async () => (await assembly(page)).state?.occurrences.length).toBe(2);
  const depth = (await assembly(page)).state!.history.depth;
  expect(depth).toBeGreaterThanOrEqual(2);

  // The worker dies in the next insertPart (an uncaught exception outside a call: error event).
  expect(await arm(page, 'assembly', { method: 'insertPart', mode: 'crash' })).toBe(1);
  await A.getByTestId('insert-part-input').setInputFiles(assemblyFixture('block.json'));
  const notice = A.getByTestId('assembly-notice');
  await expect(notice).toContainText('WorkerFailed', { timeout: 120_000 });
  await expect(notice).toContainText('модуль перезапущен');
  await expect(notice).toContainText('история отмены сохранена');
  await expect(notice).toContainText('insertPart');
  // No restart card: the editor recovered by itself.
  await expect(A.getByTestId('fault-card')).toHaveCount(0);
  const s = await assembly(page);
  expect(s.status).toBe('ready');
  expect(s.state!.occurrences).toHaveLength(2);
  expect(s.state!.history.depth).toBe(depth);
  // The draft of the tab is in IndexedDB with its journal.
  const drafts = await storedDrafts(page);
  expect(drafts.map((d) => d.kind)).toEqual(['assembly']);
  expect(drafts[0].entries).toBeGreaterThanOrEqual(2);

  // Undo in the new worker: the shaft goes, then the block.
  await A.getByTestId('undo').click();
  await expect.poll(async () => (await assembly(page)).state?.occurrences.length).toBe(1);
  await A.getByTestId('undo').click();
  await expect.poll(async () => (await assembly(page)).state?.occurrences.length).toBe(0);
  await A.getByTestId('redo').click();
  await expect.poll(async () => (await assembly(page)).state?.occurrences.length).toBe(1);
});

test('STEP and IGES parts inserted as bytes survive a crashed assembly worker with the undo history', async ({ page }) => {
  await freshShell(page);
  await page.getByTestId('new-assembly').click();
  const A = activePanel(page);
  await expect.poll(() => page.evaluate(() => window.bendcoreAssembly?.getState().status), { timeout: 120_000 }).toBe('ready');
  const box = corpusModel('box_100x60x20');
  const cylinder = corpusModel('cylinder_r20_h50');
  await A.getByTestId('insert-part-input').setInputFiles(path.join(corpus, 'box_100x60x20.step'));
  await expect.poll(async () => (await assembly(page)).state?.occurrences.length).toBe(1);
  await A.getByTestId('insert-part-input').setInputFiles(path.join(corpus, 'cylinder_r20_h50.igs'));
  await expect.poll(async () => (await assembly(page)).state?.occurrences.length).toBe(2);
  await expectAssemblyVolume(page, A, box.volume + cylinder.volume);
  const depth = (await assembly(page)).state!.history.depth;
  expect(depth).toBeGreaterThanOrEqual(2);

  // The worker dies in the next insertPart. The journal holds the bytes of both files; their
  // replay in a fresh module gives the snapshot text byte for byte (the embedded BRep is written
  // in canonical form, docs/assembly/ASSEMBLY_DOCUMENT.md, section 10), so the document comes
  // back with its undo history and the failed insertion is not repeated.
  expect(await arm(page, 'assembly', { method: 'insertPart', mode: 'crash' })).toBe(1);
  await A.getByTestId('insert-part-input').setInputFiles(assemblyFixture('block.json'));
  const notice = A.getByTestId('assembly-notice');
  await expect(notice).toContainText('WorkerFailed', { timeout: 120_000 });
  await expect(notice).toContainText('модуль перезапущен');
  await expect(notice).toContainText('история отмены сохранена');
  await expect(notice).toContainText('insertPart');
  await expect(A.getByTestId('fault-card')).toHaveCount(0);
  const s = await assembly(page);
  expect(s.status).toBe('ready');
  expect(s.state!.occurrences).toHaveLength(2);
  expect(s.state!.history.depth).toBe(depth);
  await expectAssemblyVolume(page, A, box.volume + cylinder.volume);

  // Undo and redo in the new worker, volumes by the formulas of the corpus.
  await A.getByTestId('undo').click();
  await expect.poll(async () => (await assembly(page)).state?.occurrences.length).toBe(1);
  await expectAssemblyVolume(page, A, box.volume);
  await A.getByTestId('undo').click();
  await expect.poll(async () => (await assembly(page)).state?.occurrences.length).toBe(0);
  await A.getByTestId('redo').click();
  await expect.poll(async () => (await assembly(page)).state?.occurrences.length).toBe(1);
  await expectAssemblyVolume(page, A, box.volume);
  await A.getByTestId('redo').click();
  await expect.poll(async () => (await assembly(page)).state?.occurrences.length).toBe(2);
  await expectAssemblyVolume(page, A, box.volume + cylinder.volume);
});

test('a trap in the drawing module is recovered with the undo history, the failed view is not replayed', async ({ page }) => {
  await freshShell(page);
  const P = await buildPart(page, 50, 30, 10);
  await P.getByTestId('doc-create-drawing').click();
  const Dr = activePanel(page);
  await expect(Dr.getByTestId('add-base')).toBeEnabled({ timeout: 120_000 });
  await Dr.getByTestId('add-base').click();
  await expect(Dr.getByTestId('view-V1')).toHaveCount(1);
  await Dr.getByTestId('add-top').click();
  await expect(Dr.getByTestId('view-list').locator('li')).toHaveCount(2);
  const depth = (await drawing(page)).description!.history.undoDepth;
  expect(depth).toBeGreaterThanOrEqual(2);

  // The next addView traps in the module (WebAssembly.RuntimeError before the kernel call).
  expect(await arm(page, 'drawing', { method: 'addView', mode: 'trap' })).toBe(1);
  await Dr.getByTestId('add-isometric').click();
  const notice = Dr.getByTestId('drawing-notice');
  await expect(notice).toContainText('ModuleFault', { timeout: 120_000 });
  await expect(notice).toContainText('история отмены сохранена');
  await expect(notice).toContainText('addView');
  await expect(Dr.getByTestId('view-list').locator('li')).toHaveCount(2);
  expect((await drawing(page)).description!.history.undoDepth).toBe(depth);
  await Dr.getByTestId('drawing-undo').click();
  await expect(Dr.getByTestId('view-list').locator('li')).toHaveCount(1);
  // The isometric view can be added in the new module.
  await Dr.getByTestId('add-isometric').click();
  await expect(Dr.getByTestId('view-list').locator('li')).toHaveCount(2);
});

test('after a trap in the STEP viewer the last file is shown again in a new worker', async ({ page }) => {
  const viewer = () =>
    page.evaluate(async () => {
      await window.bendcoreApp!.idle();
      return (window as unknown as { bendcoreKernelViewer: { getState(): { kernelStatus: string; model: { fileName: string } | null } } }).bendcoreKernelViewer.getState();
    });
  await freshShell(page);
  await page.getByTestId('new-viewer').click();
  const V = activePanel(page);
  await expect.poll(async () => (await viewer()).kernelStatus, { timeout: 120_000 }).toBe('ready');
  await V.getByTestId('step-input').setInputFiles(path.join(corpus, 'box_100x60x20.step'));
  await expect.poll(async () => (await viewer()).model?.fileName).toBe('box_100x60x20.step');
  // The import of the next file traps: the module restarts and shows the box again.
  expect(await arm(page, 'kernel', { method: 'importModel', mode: 'trap' })).toBe(1);
  await V.getByTestId('step-input').setInputFiles(path.join(corpus, 'cylinder_r20_h50.step'));
  const notice = V.getByTestId('kernel-notice');
  await expect(notice).toContainText('ModuleFault', { timeout: 120_000 });
  await expect(notice).toContainText('box_100x60x20.step');
  await expect(notice).toContainText('importModel');
  await expect.poll(async () => (await viewer()).model?.fileName).toBe('box_100x60x20.step');
  await expect(V.getByTestId('fault-card')).toHaveCount(0);
  // The new worker imports the cylinder.
  await V.getByTestId('step-input').setInputFiles(path.join(corpus, 'cylinder_r20_h50.step'));
  await expect.poll(async () => (await viewer()).model?.fileName).toBe('cylinder_r20_h50.step');
});

test('after a reload the draft is restored with its undo history', async ({ page }) => {
  await freshShell(page);
  const P = await buildPart(page, 40, 20, 10);
  await addVariable(page, 'm', '3');
  await expect.poll(async () => (await modeler(page)).variables.length).toBe(2);
  const before = await modeler(page);
  expect(undoLabels(before)).toHaveLength(4);
  // Autosave: the draft with the journal of all four steps is in IndexedDB.
  await expect.poll(async () => (await storedDrafts(page))[0]?.entries ?? -1, { timeout: 30_000 }).toBeGreaterThanOrEqual(4);
  void P;

  await page.reload();
  await expect(page.getByTestId('drafts-offer')).toBeVisible();
  await page.getByTestId('drafts-restore').click();
  const R = activePanel(page);
  await expect(R.getByTestId('modeling-status')).toHaveText('Ядро готово', { timeout: 120_000 });
  await expect(R.getByTestId('modeling-notice')).toContainText('Черновик восстановлен вместе с историей отмены');
  const after = await modeler(page);
  expect(after.variables.map((v) => v.name).sort()).toEqual(['k', 'm']);
  expect(undoLabels(after)).toEqual(undoLabels(before));
  await expectVolume(page, 40 * 20 * 10);
  await expect(page.getByTestId('doc-tab-part').getByTestId('tab-dirty')).toHaveCount(1);
  // Undo reaches back to before the reload.
  for (let i = 0; i < 3; i++) await R.getByTestId('undo').click();
  await expect.poll(async () => (await modeler(page)).features.length).toBe(1);

  // Discard: the draft and its journal are deleted.
  await page.reload();
  await expect(page.getByTestId('drafts-offer')).toBeVisible();
  await page.getByTestId('drafts-discard').click();
  await expect(page.getByTestId('drafts-offer')).toHaveCount(0);
  await expect.poll(async () => (await storedDrafts(page)).length).toBe(0);
});

test('a saved file clears the draft and its journal', async ({ page }) => {
  await freshShell(page);
  await buildPart(page, 30, 30, 10);
  await expect.poll(async () => (await storedDrafts(page)).length, { timeout: 30_000 }).toBe(1);
  await page.locator('.app-status').click();
  await Promise.all([page.waitForEvent('download'), page.keyboard.press('Control+s')]);
  await expect(page.getByTestId('doc-tab-part').getByTestId('tab-dirty')).toHaveCount(0);
  await expect.poll(async () => (await storedDrafts(page)).length, { timeout: 30_000 }).toBe(0);
});

test('without IndexedDB the shell says so and recovery works in memory', async ({ page }) => {
  await page.addInitScript(() => {
    Object.defineProperty(window, 'indexedDB', { value: undefined, configurable: true });
  });
  await page.goto(HOOKS);
  await expect(page.getByTestId('start-page')).toBeVisible();
  await expect.poll(async () => (await shell(page)).storage).toBe('unavailable');
  await expect(page.locator('.app-status')).toContainText('журнала правок недоступно');
  const P = await buildPart(page, 20, 20, 5);
  expect(await arm(page, 'modeling', { method: 'rebuild', mode: 'delay', ms: 60_000 })).toBe(1);
  await addVariable(page, 'm', '7');
  await expect(P.getByTestId('busy-cancel')).toBeVisible();
  await P.getByTestId('busy-cancel').click();
  await expect(P.getByTestId('modeling-notice')).toContainText('история отмены сохранена', { timeout: 120_000 });
  expect(undoLabels(await modeler(page))).toHaveLength(3);
});

test('the test fault hook is off without the page parameter', async ({ page }) => {
  await page.goto('/');
  await expect(page.getByTestId('start-page')).toBeVisible();
  // A worker is running (the hook would be installed when the first one starts).
  await page.getByTestId('new-part').click();
  await expect(activePanel(page).getByTestId('modeling-status')).toHaveText('Ядро готово', { timeout: 120_000 });
  expect(await page.evaluate(() => typeof window.bendcoreTestFaults)).toBe('undefined');
});
