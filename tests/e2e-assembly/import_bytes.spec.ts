// STEP and IGES files reach the assembly module as bytes (docs/ui/APP_SHELL.md, «Байты файла в
// ядро»): "Import STEP/IGES" and "Insert part" read the ArrayBuffer of the file, never decode it
// to text, and move the buffer to the worker. The check is against the corpus
// (tests/corpus/generated/manifest.json, formulas of the shapes) and does not depend on how the
// file reached the module: the same components and volume as the text path gave before.
//
//   npx playwright test -c web/assembly/playwright.config.ts import_bytes
import { expect, test } from '@playwright/test';
import type { Page } from '@playwright/test';
import fs from 'fs';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const corpus = path.join(root, 'tests/corpus/generated');
const manifest = JSON.parse(fs.readFileSync(path.join(corpus, 'manifest.json'), 'utf8')) as {
  models: { name: string; volume: number; solids: number }[];
};
const model = (name: string) => manifest.models.find((m) => m.name === name)!;

async function state(page: Page) {
  return page.evaluate(async () => {
    await window.bendcoreAssembly!.idle();
    const s = window.bendcoreAssembly!.getState();
    return { status: s.status, error: s.error, occurrences: s.state?.occurrences ?? [], depth: s.state?.history.depth ?? 0 };
  });
}

async function ready(page: Page) {
  await page.goto('/');
  await expect.poll(async () => (await state(page)).status, { timeout: 120_000 }).toBe('ready');
}

/** Volume of everything in the assembly as the mass panel of the page shows it. */
async function volume(page: Page): Promise<number> {
  await page.getByTestId('tab-properties').click();
  const el = page.getByTestId('mass-volume');
  await expect(el).toHaveAttribute('data-value', /\d/);
  return Number(await el.getAttribute('data-value'));
}

const relative = (a: number, b: number) => Math.abs(a - b) / b;

for (const [label, file, name] of [
  ['STEP AP242', 'assembly_bracket_pins_ap242.step', 'assembly_bracket_pins_ap242'],
  ['STEP AP214', 'assembly_bracket_pins_ap214.step', 'assembly_bracket_pins_ap214'],
  ['IGES', 'assembly_bracket_pins.igs', 'assembly_bracket_pins_ap214'],
] as const) {
  test(`${label} assembly of the corpus: Import gives four components with the corpus volume`, async ({ page }) => {
    await ready(page);
    await page.getByTestId('import-step-input').setInputFiles(path.join(corpus, file));
    await expect.poll(async () => (await state(page)).occurrences.length, { timeout: 120_000 }).toBe(4);
    expect((await state(page)).error).toBeNull();
    expect(relative(await volume(page), model(name).volume)).toBeLessThan(1e-5);
  });
}

test('STEP and IGES parts inserted as bytes: component, volume, undo and redo', async ({ page }) => {
  await ready(page);
  const box = model('box_100x60x20');
  await page.getByTestId('insert-part-input').setInputFiles(path.join(corpus, 'box_100x60x20.step'));
  await expect.poll(async () => (await state(page)).occurrences.length).toBe(1);
  expect(relative(await volume(page), box.volume)).toBeLessThan(1e-6);

  await page.getByTestId('insert-part-input').setInputFiles(path.join(corpus, 'cylinder_r20_h50.igs'));
  await expect.poll(async () => (await state(page)).occurrences.length).toBe(2);
  const both = box.volume + model('cylinder_r20_h50').volume;
  expect(relative(await volume(page), both)).toBeLessThan(1e-6);

  // Two insertions are two steps of the undo history (the bytes stay in the journal for replay).
  await page.getByTestId('undo').click();
  await expect.poll(async () => (await state(page)).occurrences.length).toBe(1);
  expect(relative(await volume(page), box.volume)).toBeLessThan(1e-6);
  await page.getByTestId('redo').click();
  await expect.poll(async () => (await state(page)).occurrences.length).toBe(2);
  expect(relative(await volume(page), both)).toBeLessThan(1e-6);
});
