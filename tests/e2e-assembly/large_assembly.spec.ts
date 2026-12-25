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
    return { status: s.status, state: s.state, mateSlots: s.mateSlots, selectedComponent: s.selectedComponent };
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
  // The clicked component is selected as a whole: it keeps its instance (only its colour changes, docs/assembly/
  // LARGE_ASSEMBLIES.md, section 3), while its B-rep is parsed for the pick.
  await expect.poll(async () => (await pageState(page)).selectedComponent).toBe(occ);
  expect((await viewport.getAttribute('data-batches'))!.split(',')[0]).toBe('242');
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

// ---- edges and box selection of instanced parts (docs/assembly/LARGE_ASSEMBLIES.md, section 3)

const COLUMNS = 30;
const ROWS = 10;
const PITCH = 100;

/** A plain brick 80 x 60 x 20 (the block of the fixtures without the three holes): 12 straight edges. */
function brickPart(): string {
  const part = JSON.parse(fs.readFileSync(fixture, 'utf8'));
  const sketch = part.features[0].sketch;
  sketch.points = sketch.points.slice(0, 4);
  sketch.geometry = sketch.geometry.slice(0, 4);
  sketch.constraints = sketch.constraints.slice(0, 6);
  return JSON.stringify(part);
}

/** 30 columns x 10 rows of the brick, 100 mm apart in the plane x-z (300 occurrences). */
async function latticeFile(target: string): Promise<void> {
  // eslint-disable-next-line @typescript-eslint/no-explicit-any
  const load = new Function('u', 'return import(u)') as (u: string) => Promise<any>;
  const glue = await load(pathToFileURL(path.join(moduleDir, 'bendcore_assembly.mjs')).href);
  const api = await load(pathToFileURL(path.join(moduleDir, 'bendcore_assembly_api.mjs')).href);
  const assembly = await api.loadAssembly(glue.default);
  const doc = assembly.createDocument('Lattice');
  try {
    doc.insertPart({ name: 'Brick', format: 'part-json', data: brickPart(), placement: { position: [0, 0, 0] } });
    const file = JSON.parse(doc.save({ geometryCache: true }));
    const seed = file.occurrences[0];
    const next = file.next.occurrence;
    file.occurrences = [];
    for (let i = 0; i < COLUMNS * ROWS; ++i) {
      const copy = JSON.parse(JSON.stringify(seed));
      copy.id = next + i;
      copy.name = `Brick:${i + 1}`;
      copy.placement.position = [PITCH * (i % COLUMNS), 0, PITCH * Math.floor(i / COLUMNS)];
      file.occurrences.push(copy);
    }
    file.next.occurrence = next + COLUMNS * ROWS;
    fs.writeFileSync(target, JSON.stringify(file));
  } finally {
    doc.dispose();
  }
}

test('instanced bricks draw their edges; the frame takes components without leaving instancing', async ({ page }, info) => {
  const file = info.outputPath('lattice.bcasm.json');
  await latticeFile(file);
  await page.goto('/');
  await expect.poll(() => page.evaluate(() => window.bendcoreAssembly?.getState().status), { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('open-input').setInputFiles(file);
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length, { timeout: 120_000 }).toBe(COLUMNS * ROWS);
  const viewport = page.getByTestId('assembly-viewport');
  // The camera looks along +y at the whole lattice (it spans 2900 x 900 mm): every brick is in the frame.
  await page.evaluate(
    ([cx, cz]) =>
      window.bendcoreAssembly!.setViewCamera({ position: [cx, -4500, cz], target: [cx, 0, cz], up: [0, 0, 1], fov: 35 }),
    [(PITCH * (COLUMNS - 1)) / 2 + 40, (PITCH * (ROWS - 1)) / 2 + 10],
  );
  await expect.poll(async () => (await viewport.getAttribute('data-batches')) ?? '').toMatch(new RegExp(`^${COLUMNS * ROWS},\\d+,\\d+$`));
  const [items, drawn, culled] = (await viewport.getAttribute('data-batches'))!.split(',').map(Number);
  expect(items).toBe(COLUMNS * ROWS);
  expect(drawn).toBeGreaterThan(0);
  // A brick has 12 straight edges: every drawn instance draws 12 segments, a culled one none.
  await expect.poll(async () => Number(await viewport.getAttribute('data-batch-edges'))).toBe(drawn * 12);
  expect(culled).toBe(items - drawn);

  // The frame around the first three columns (left to right: entirely inside) takes exactly their 3 x 10 = 30 bricks;
  // the number of items of the batches stays 300 (no brick got objects of its own).
  await page.getByTestId('mode-component').check();
  await page.getByTestId('sel-box').click();
  const client = async (p: number[]) => (await page.evaluate(([x, y, z]) => window.bendcoreAssembly!.worldToClient(x, y, z), p))!;
  // The screen rectangle of the bricks of the columns first..last (all 8 corners of every brick, 80 x 60 x 20 mm), plus
  // a margin: the camera is perspective and the lattice is wide, so a frame cannot be written in world coordinates.
  const rectOfColumns = async (first: number, last: number, lastExtent = 80, margin = 2) => {
    const cs: { x: number; y: number }[] = [];
    for (const x of [first * PITCH, last * PITCH + lastExtent])
      for (const y of [0, 60]) for (const z of [0, (ROWS - 1) * PITCH + 20]) cs.push(await client([x, y, z]));
    return {
      x0: Math.min(...cs.map((c) => c.x)) - margin,
      x1: Math.max(...cs.map((c) => c.x)) + margin,
      y0: Math.min(...cs.map((c) => c.y)) - margin,
      y1: Math.max(...cs.map((c) => c.y)) + margin,
    };
  };
  const frame = async (r: { x0: number; x1: number; y0: number; y1: number }, direction: 'inside' | 'cross') => {
    const [ax, bx] = direction === 'inside' ? [r.x0, r.x1] : [r.x1, r.x0];
    await page.mouse.move(ax, r.y0);
    await page.mouse.down();
    await page.mouse.move((ax + bx) / 2, (r.y0 + r.y1) / 2, { steps: 4 });
    await page.mouse.move(bx, r.y1, { steps: 4 });
    await expect(page.getByTestId('box-rect')).toHaveAttribute('data-direction', direction);
    await page.mouse.up();
    await expect(page.getByTestId('box-rect')).toHaveCount(0);
  };
  const selected = () => page.evaluate(() => window.bendcoreAssembly!.getState().elements.components.length);
  const ids = (await pageState(page)).state!.occurrences.map((o) => o.id);

  // The frame around the first three columns (left to right: entirely inside) takes exactly their 3 x 10 = 30 bricks;
  // the number of items of the batches stays 300 (no brick got objects of its own).
  await frame(await rectOfColumns(0, 2), 'inside');
  await expect.poll(selected).toBe(30);
  const components = await page.evaluate(() => window.bendcoreAssembly!.getState().elements.components);
  expect([...components].sort((a, b) => a - b)).toEqual(ids.filter((_, i) => i % COLUMNS < 3).sort((a, b) => a - b));
  // The selected bricks keep their instancing: only the colour of the instances changes.
  expect((await viewport.getAttribute('data-batches'))!.split(',')[0]).toBe(String(COLUMNS * ROWS));

  // The directions: a frame from the left edge to the middle of the second column. Left to right it takes only the
  // first column (its 10 bricks lie entirely inside), right to left it also touches the second one (20).
  const half = await rectOfColumns(0, 1, 40);  // x from 0 to 140: the middle of the bricks 100..180
  await frame(half, 'inside');
  await expect.poll(selected).toBe(ROWS);
  await frame(half, 'cross');
  await expect.poll(selected).toBe(2 * ROWS);
  expect((await viewport.getAttribute('data-batches'))!.split(',')[0]).toBe(String(COLUMNS * ROWS));
  // Faces of one column in the frame: they are picked from the meshes of the instanced bricks too (6 faces each).
  await page.getByTestId('mode-face').check();
  await frame(await rectOfColumns(0, 0), 'inside');
  await expect.poll(async () => page.evaluate(() => window.bendcoreAssembly!.getState().elements.faces.length)).toBe(6 * ROWS);
});

// ---- changed part files and stale envelopes in the page (docs/assembly/LARGE_ASSEMBLIES.md, sections 2 and 5)

test('a changed part file is offered for update and a stale envelope is wrapped again', async ({ page }, info) => {
  const libraryBlock = path.join(root, 'tests/assembly-fixtures/library_block.json');
  await page.goto('/');
  await expect.poll(() => page.evaluate(() => window.bendcoreAssembly?.getState().status), { timeout: 120_000 }).toBe('ready');
  // A part of the user library is inserted: it keeps the registered file of the library as its source.
  await page.getByTestId('tab-standard').click();
  await page.getByTestId('library-file').setInputFiles(libraryBlock);
  await expect(page.getByTestId('library-item')).toContainText('Брусок');
  await page.getByTestId('library-insert').click();
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length).toBe(1);
  const occurrence = (await pageState(page)).state!.occurrences[0];
  await page.getByTestId('tab-large').click();
  await expect(page.getByTestId('large-part-files')).toHaveAttribute('data-count', '0');
  await expect(page.getByTestId('external-changes')).toHaveCount(0);

  // The envelope of the part is made while the file is as inserted.
  await page.getByTestId(`component-${occurrence.id}`).locator('.as-name').click();
  await page.getByTestId('large-shrinkwrap').click();
  await expect(page.getByTestId('large-shells')).toHaveAttribute('data-count', '1');
  const shell = (await pageState(page)).state!.shrinkwraps[0];
  await expect(page.getByTestId(`large-shell-${shell.definition}`)).toHaveAttribute('data-state', 'current');
  await expect(page.getByTestId(`large-shell-update-${shell.definition}`)).toBeDisabled();

  // The file of the part changes (the same library part, a taller block, saved again): the page finds it by the hash.
  const taller = JSON.parse(fs.readFileSync(libraryBlock, 'utf8'));
  taller.configurations.rows[0].cells[2] = '25';  // the height of the base size: 20 -> 25 mm
  const tallerFile = info.outputPath('library_block_taller.json');
  fs.writeFileSync(tallerFile, JSON.stringify(taller));
  await page.getByTestId('tab-standard').click();
  await page.getByTestId('library-file').setInputFiles(tallerFile);
  await page.getByTestId('tab-large').click();
  await expect(page.getByTestId('large-part-files')).toHaveAttribute('data-count', '1');
  await expect(page.getByTestId('external-changes')).toBeVisible();
  const change = (await pageState(page)).state!.externalChanges.find((c) => c.kind === 'part')!;
  expect(change.state).toBe('Changed');
  const before = (await pageState(page)).state!.shrinkwraps[0];
  expect(before.state).toBe('current');  // the file has not been read into the document yet

  // "Update cache": the part is read again (one undo step); the envelope wraps another composition now.
  await page.getByTestId(`large-part-reload-${change.definition}`).click();
  await expect(page.getByTestId('large-part-files')).toHaveAttribute('data-count', '0');
  await expect(page.getByTestId('external-changes')).toHaveCount(0);
  await expect.poll(async () => (await pageState(page)).state!.history.undoLabel).toBe('Reload part');
  await expect(page.getByTestId(`large-shell-${shell.definition}`)).toHaveAttribute('data-state', 'stale');
  await page.getByTestId(`large-shell-update-${shell.definition}`).click();
  await expect(page.getByTestId(`large-shell-${shell.definition}`)).toHaveAttribute('data-state', 'current');
  expect((await pageState(page)).state!.history.undoLabel).toBe('Update shrinkwrap');
  expect(await page.evaluate(() => window.bendcoreAssembly!.getState().error)).toBeNull();
  // Undo returns the stale state.
  await page.getByTestId('undo').click();
  await expect(page.getByTestId(`large-shell-${shell.definition}`)).toHaveAttribute('data-state', 'stale');
});
