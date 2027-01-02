// Measurement of the assembly page on a large assembly (docs/qa/PERFORMANCE.md, section 11):
// opening, a drag step, the frame time while the view rotates and the JS heap. Runs when
// BENDCORE_LARGE_FILE names a file written by test_assembly_document_large_performance
// (BENDCORE_LARGE_OUT); the values are printed, the bounds are loose. Headless Chromium draws in
// software (SwiftShader): the frame time is not that of a graphics processor.
import { expect, test } from '@playwright/test';
import type { Page } from '@playwright/test';

const file = process.env.BENDCORE_LARGE_FILE;

async function occurrences(page: Page) {
  return page.evaluate(async () => {
    await window.bendcoreAssembly!.idle();
    return window.bendcoreAssembly!.getState().state?.occurrences.length ?? 0;
  });
}

test('performance: large assembly in the page', async ({ page }) => {
  test.skip(!file, 'BENDCORE_LARGE_FILE is not set');
  test.setTimeout(900_000);
  await page.goto('/');
  await expect.poll(() => page.evaluate(() => window.bendcoreAssembly?.getState().status), { timeout: 120_000 }).toBe('ready');
  let start = Date.now();
  await page.getByTestId('open-input').setInputFiles(file!);
  await expect.poll(() => occurrences(page), { timeout: 600_000, intervals: [500] }).toBeGreaterThan(1000);
  const viewport = page.getByTestId('assembly-viewport');
  await expect.poll(async () => (await viewport.getAttribute('data-batches')) ?? '', { timeout: 600_000 }).toMatch(/^\d+,\d+,\d+$/);
  console.log(`[large] open in the page ${(Date.now() - start) / 1000} s; batches ${await viewport.getAttribute('data-batches')}; levels ${await viewport.getAttribute('data-lod')}`);
  // Stages of the opening (docs/qa/PERFORMANCE.md, section 11.7): the page's own and the time the module spent per call.
  await expect.poll(async () => (await page.evaluate(() => window.bendcoreAssembly!.openProfile())).page.total, { timeout: 60_000 }).not.toBeNull();
  const profile = await page.evaluate(() => window.bendcoreAssembly!.openProfile());
  console.log(`[large] profile total ${profile.page.total!.toFixed(0)} ms`);
  for (const stage of profile.page.stages) console.log(`[large]   ${stage.name.padEnd(18)} start ${stage.start.toFixed(0).padStart(6)} ms  ${stage.ms.toFixed(0).padStart(6)} ms`);
  console.log(`[large]   marks ${JSON.stringify(profile.page.marks)}`);
  for (const call of [...profile.worker].sort((a, b) => b.totalMs - a.totalMs).slice(0, 8))
    console.log(`[large]   module ${call.name.padEnd(24)} ${call.calls}x ${call.totalMs.toFixed(0).padStart(6)} ms (max ${call.maxMs.toFixed(0)} ms)`);
  expect(profile.page.stages.map((x) => x.name)).toEqual(expect.arrayContaining(['readFiles', 'loadDocument', 'state', 'tessellate']));
  const box = (await viewport.boundingBox())!;
  // Frames while the view rotates.
  const frames = page.evaluate(
    () =>
      new Promise<number>((resolve) => {
        let n = 0;
        const t0 = performance.now();
        const tick = () => {
          n += 1;
          if (performance.now() - t0 < 5000) requestAnimationFrame(tick);
          else resolve((n * 1000) / (performance.now() - t0));
        };
        requestAnimationFrame(tick);
      }),
  );
  await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2);
  await page.mouse.down();
  for (let i = 0; i < 40; ++i) await page.mouse.move(box.x + box.width / 2 + i * 5, box.y + box.height / 2 + i);
  await page.mouse.up();
  console.log(`[large] frames per second while rotating ${(await frames).toFixed(1)} (software WebGL)`);
  console.log(`[large] last frame on the page thread ${await viewport.getAttribute('data-render-ms')} ms; batches ${await viewport.getAttribute('data-batches')}`);
  // All parts near: zoom in until they are large on screen.
  for (let i = 0; i < 6; ++i) await page.mouse.wheel(0, -400);
  console.log(`[large] zoomed in: frame ${await viewport.getAttribute('data-render-ms')} ms; batches ${await viewport.getAttribute('data-batches')}; levels ${await viewport.getAttribute('data-lod')}`);
  const heap = await page.evaluate(() => (performance as unknown as { memory?: { usedJSHeapSize: number } }).memory?.usedJSHeapSize ?? 0);
  console.log(`[large] page JS heap ${(heap / 1048576).toFixed(0)} MB`);
});
