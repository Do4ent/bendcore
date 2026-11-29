// WASM modules with pthreads in the application shell (docs/ui/APP_SHELL.md, «Многопоточность»):
//   - the page is cross-origin isolated (COOP/COEP of the dev server);
//   - a part built in the shell runs in the module the worker chose: the build with pthreads when
//     it is served (/modeling-mt/, web/wasm-threads.config.js) — its nested workers start from the
//     module's Web Worker, and the extrusion volume is exact; otherwise the single-threaded one,
//     with the reason in the status line;
//   - ?wasm-threads=off takes the single-threaded build, ?wasm-threads=2 two threads.
//
//   npx playwright test -c web/app/playwright.config.ts tests/e2e-app/wasm_threads.spec.ts
// Expected build: BENDCORE_E2E_WASM_VARIANT (threads | not-built), by default "threads" when the
// -mt build of the modeling module exists and BENDCORE_WASM_MT is not "off".
import { expect, test } from '@playwright/test';
import type { Page } from '@playwright/test';
import fs from 'fs';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const mtModelingDir = path.resolve(process.env.BENDCORE_MODELING_WASM_MT_DIR || path.join(root, 'build-wasm-mt/wasm_modeling'));
const expected =
  process.env.BENDCORE_E2E_WASM_VARIANT ||
  (process.env.BENDCORE_WASM_MT !== 'off' && fs.existsSync(path.join(mtModelingDir, 'bendcore_modeling.mjs')) ? 'threads' : 'not-built');

declare global {
  interface Window {
    bendcoreApp?: { idle(): Promise<void> };
    bendcorePartModeler?: { getState(): { properties: { volume: number | null } | null } };
  }
}

async function partVolume(page: Page): Promise<number> {
  return page.evaluate(async () => {
    await window.bendcoreApp!.idle();
    return window.bendcorePartModeler!.getState().properties?.volume ?? NaN;
  });
}

/** New part 50 × 30 × 12 in the shell; returns the status line element of the module build. */
async function buildBlock(page: Page, query: string) {
  await page.goto(`/${query}`);
  expect(await page.evaluate(() => crossOriginIsolated)).toBe(true);
  await page.getByTestId('tab-start').click();
  await page.getByTestId('new-part').click();
  const P = page.locator('[data-tab-panel][data-active="true"]');
  await expect(P.getByTestId('modeling-status')).toHaveText('Ядро готово');
  await P.getByTestId('add-Sketch').click();
  await P.getByTestId('sketch-width').fill('50');
  await P.getByTestId('sketch-height').fill('30');
  await P.getByTestId('panel-preview').click();
  await expect(P.getByTestId('panel-state')).toHaveAttribute('data-state', 'ok');
  await P.getByTestId('panel-ok').click();
  await expect(P.getByTestId('feature-panel')).toHaveCount(0);
  await P.getByTestId('add-Extrude').click();
  await P.getByTestId('param-distance').fill('12');
  await P.getByTestId('panel-ok').click();
  await expect(P.getByTestId('feature-panel')).toHaveCount(0);
  await expect.poll(async () => Math.abs((await partVolume(page)) - 50 * 30 * 12)).toBeLessThan(1e-6);
  return page.getByTestId('app-status-wasm');
}

test('the shell loads the build with pthreads when it is served, and it computes', async ({ page }) => {
  const status = await buildBlock(page, '');
  await expect(status).toHaveAttribute('data-wasm-variant', expected);
  if (expected === 'threads') {
    // Default thread count: min(4, navigator.hardwareConcurrency) of the worker.
    const cores = await page.evaluate(() => navigator.hardwareConcurrency);
    await expect(status).toHaveAttribute('data-wasm-threads', String(Math.min(4, cores)));
    await expect(status).toContainText('pthreads');
  } else {
    await expect(status).toHaveAttribute('data-wasm-threads', '1');
    await expect(status).toContainText('многопоточная сборка не найдена');
  }
});

test('?wasm-threads=off takes the single-threaded build, ?wasm-threads=2 two threads', async ({ page }) => {
  const off = await buildBlock(page, '?wasm-threads=off');
  await expect(off).toHaveAttribute('data-wasm-variant', 'disabled');
  await expect(off).toHaveAttribute('data-wasm-threads', '1');
  await expect(off).toContainText('многопоточность выключена');
  test.skip(expected !== 'threads', 'no build with pthreads');
  const two = await buildBlock(page, '?wasm-threads=2');
  await expect(two).toHaveAttribute('data-wasm-variant', 'threads');
  await expect(two).toHaveAttribute('data-wasm-threads', '2');
});
