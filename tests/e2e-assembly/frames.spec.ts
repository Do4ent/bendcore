// Frames in the page (stage E4; docs/assembly/FRAMES_IN_ASSEMBLY.md). The fixtures are mitred rectangles 1000 x 600
// and 1500 x 600 of square tube 40x40x3 GOST 30245 (table mass 3.30 kg/m): 2 (1040 + 640) = 3360 mm of profile.
import { expect, test } from '@playwright/test';
import type { Page } from '@playwright/test';
import path from 'path';

const fixtures = path.resolve(__dirname, '../wasm/fixtures');

async function pageState(page: Page) {
  return page.evaluate(async () => {
    await window.bendcoreAssembly!.idle();
    const s = window.bendcoreAssembly!.getState();
    return { status: s.status, error: s.error, occurrences: s.state?.occurrences ?? [] };
  });
}

test('frames: members as components, bill of materials in metres, update from a file', async ({ page }) => {
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('tab-frames').click();
  await expect(page.getByTestId('frames-panel')).toBeVisible();
  await page.getByTestId('frames-insert').setInputFiles(path.join(fixtures, 'frame_rect.part.json'));
  await expect.poll(async () => (await pageState(page)).occurrences.length, { timeout: 120_000 }).toBe(1);
  const s = await pageState(page);
  expect(s.error).toBeNull();
  expect(s.occurrences[0].children).toHaveLength(4);

  await page.getByTestId('tab-bom').click();
  await expect(page.getByTestId('bom-materials')).toBeVisible();
  await expect(page.getByTestId('bom-material-length')).toHaveText('3,36');
  await expect(page.getByTestId('bom-material-pieces')).toHaveText('4');

  await page.getByTestId('tab-frames').click();
  await page.getByTestId(`frame-update-${s.occurrences[0].id}`).setInputFiles(path.join(fixtures, 'frame_rect_long.part.json'));
  await page.getByTestId('tab-bom').click();
  await expect(page.getByTestId('bom-material-length')).toHaveText('4,36', { timeout: 120_000 });
  expect((await pageState(page)).error).toBeNull();
});
