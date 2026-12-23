// Large assemblies in the page (docs/assembly/LARGE_ASSEMBLIES.md): a file with a geometry cache is
// opened lightweight, repeated parts are drawn instanced, a click on an instanced part parses it
// only, a representation hides the small parts, the envelope replaces a component.
// The file is built by the same WebAssembly module under node: a block, 240 copies of it and a plate
// scaled by placement in a grid (80 x 60 x 20 each, so the threshold of instancing is passed).
import { expect, test } from '@playwright/test';
import type { Page } from '@playwright/test';
import fs from 'fs';
import path from 'path';
import { pathToFileURL } from 'url';

const root = path.resolve(__dirname, '../..');
const moduleDir = path.resolve(root, process.env.BENDCORE_ASSEMBLY_WASM_DIR || 'build-wasm/wasm_assembly');
const fixture = path.join(root, 'tests/assembly-fixtures/block.json');
const plate = path.join(root, 'tests/assembly-fixtures/plate.json');
const COPIES = 240;

async function largeFile(target: string): Promise<void> {
  // eslint-disable-next-line @typescript-eslint/no-explicit-any
  const load = new Function('u', 'return import(u)') as (u: string) => Promise<any>;
  const glue = await load(pathToFileURL(path.join(moduleDir, 'bendcore_assembly.mjs')).href);
  const api = await load(pathToFileURL(path.join(moduleDir, 'bendcore_assembly_api.mjs')).href);
  const assembly = await api.loadAssembly(glue.default);
  const doc = assembly.createDocument('Grid');
  try {
    const first = doc.insertPart({ name: 'Block', format: 'part-json', data: fs.readFileSync(fixture, 'utf8'), placement: { position: [0, 0, 0] } });
    const text = doc.save({ geometryCache: true });
    doc.insertPart({ name: 'Plate', format: 'part-json', data: fs.readFileSync(plate, 'utf8'), placement: { position: [-300, 0, 0] } });
    const file = JSON.parse(doc.save({ geometryCache: true }));
    expect(text.length).toBeGreaterThan(0);
    const seed = file.occurrences[0];
    const next = file.next.occurrence;
    for (let i = 1; i <= COPIES; ++i) {
      const copy = JSON.parse(JSON.stringify(seed));
      copy.id = next + i - 1;
      copy.name = `Block:${i + 1}`;
      copy.placement.position = [100 * (i % 16), 80 * Math.floor(i / 16), 0];
      file.occurrences.push(copy);
    }
    file.next.occurrence = next + COPIES;
    expect(first.definition).toBeGreaterThan(0);
    fs.writeFileSync(target, JSON.stringify(file));
  } finally {
    doc.dispose();
  }
}

async function pageState(page: Page) {
  return page.evaluate(async () => {
    await window.bendcoreAssembly!.idle();
    const s = window.bendcoreAssembly!.getState();
    return { status: s.status, state: s.state, mateSlots: s.mateSlots };
  });
}

test('lightweight open, instancing, representation and envelope', async ({ page }, info) => {
  const file = info.outputPath('grid.bcasm.json');
  await largeFile(file);
  await page.goto('/');
  await expect.poll(() => page.evaluate(() => window.bendcoreAssembly?.getState().status), { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('open-input').setInputFiles(file);
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length, { timeout: 120_000 }).toBe(COPIES + 2);
  await expect.poll(async () => (await pageState(page)).state!.pendingGeometry).toBe(2);

  const viewport = page.getByTestId('assembly-viewport');
  // Every occurrence is in the batches; drawn + culled = all of them.
  await expect.poll(async () => (await viewport.getAttribute('data-batches')) ?? '').toMatch(/^242,\d+,\d+$/);
  const [items, drawn, culled] = (await viewport.getAttribute('data-batches'))!.split(',').map(Number);
  expect(drawn + culled).toBe(items);
  expect(drawn).toBeGreaterThan(0);

  await page.getByTestId('tab-large').click();
  await expect(page.getByTestId('large-pending')).toHaveAttribute('data-count', '2');

  // A click on an instanced part picks its face: the part gets its own objects and its B-rep.
  await page.getByTestId('mode-face').check();
  const occ = (await pageState(page)).state!.occurrences[0].id;
  let point: { x: number; y: number } | null = null;
  for (let face = 0; face < 12 && !point; ++face)
    point = await page.evaluate(([o, f]) => window.bendcoreAssembly!.faceClientPoint([o], f), [occ, face]);
  expect(point).not.toBeNull();
  await page.mouse.click(point!.x, point!.y);
  await expect.poll(async () => (await viewport.getAttribute('data-batches'))!.split(',')[0]).toBe('241');

  await expect(page.getByTestId('large-pending')).toHaveAttribute('data-count', '1');

  // Representation: the block is about 102 mm across, the plate 118 mm, so a 200 mm limit excludes everything.
  await page.getByTestId('large-min-size').fill('200');
  await page.getByTestId('large-preview').click();
  await expect(page.getByTestId('large-excluded')).toHaveAttribute('data-count', String(COPIES + 2));
  await page.getByTestId('large-save').click();
  await expect(page.getByTestId('large-representation')).toHaveCount(1);
  await page.getByTestId('large-show-all').click();
  await expect(page.getByTestId('large-excluded')).toHaveCount(0);

  await page.getByTestId('large-resolve').click();
  await expect(page.getByTestId('large-pending')).toHaveAttribute('data-count', '0');
});
