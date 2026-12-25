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
  const xs: number[] = [];
  const ys: number[] = [];
  for (const x of [-5, 2 * PITCH + 85]) for (const z of [-5, (ROWS - 1) * PITCH + 25]) {
    const c = await client([x, -10, z]);
    xs.push(c.x);
    ys.push(c.y);
  }
  const [x0, x1, y0, y1] = [Math.min(...xs), Math.max(...xs), Math.min(...ys), Math.max(...ys)];
  await page.mouse.move(x0, y0);
  await page.mouse.down();
  await page.mouse.move((x0 + x1) / 2, (y0 + y1) / 2, { steps: 4 });
  await page.mouse.move(x1, y1, { steps: 4 });
  await expect(page.getByTestId('box-rect')).toHaveAttribute('data-direction', 'inside');
  await page.mouse.up();
  await expect.poll(async () => (await pageState(page)).state && (await page.evaluate(() => window.bendcoreAssembly!.getState().elements.components.length))).toBe(30);
  const components = await page.evaluate(() => window.bendcoreAssembly!.getState().elements.components);
  const ids = (await pageState(page)).state!.occurrences.map((o) => o.id);
  expect([...components].sort((a, b) => a - b)).toEqual(ids.filter((_, i) => i % COLUMNS < 3).sort((a, b) => a - b));
  // The selected bricks keep their instancing: only the colour of the instances changes.
  expect((await viewport.getAttribute('data-batches'))!.split(',')[0]).toBe(String(COLUMNS * ROWS));

  // The directions: a frame from the left edge to the middle of the second column (x from -5 to 130). Left to right it
  // takes only the first column (10 bricks lie entirely inside), right to left it also touches the second one (20).
  const middle = [-5, PITCH + 50];
  const rectOf = async (xa: number, xb: number) => {
    const cs: { x: number; y: number }[] = [];
    for (const x of [xa, xb]) for (const z of [-5, (ROWS - 1) * PITCH + 25]) cs.push(await client([x, -10, z]));
    return { x0: Math.min(...cs.map((c) => c.x)), x1: Math.max(...cs.map((c) => c.x)), y0: Math.min(...cs.map((c) => c.y)), y1: Math.max(...cs.map((c) => c.y)) };
  };
  const frame = async (r: { x0: number; x1: number; y0: number; y1: number }, direction: 'inside' | 'cross') => {
    const [ax, bx] = direction === 'inside' ? [r.x0, r.x1] : [r.x1, r.x0];
    await page.mouse.move(ax, r.y0);
    await page.mouse.down();
    await page.mouse.move((ax + bx) / 2, (r.y0 + r.y1) / 2, { steps: 4 });
    await page.mouse.move(bx, r.y1, { steps: 4 });
    await expect(page.getByTestId('box-rect')).toHaveAttribute('data-direction', direction);
    await page.mouse.up();
  };
  const selected = () => page.evaluate(() => window.bendcoreAssembly!.getState().elements.components.length);
  const narrow = await rectOf(middle[0], middle[1]);
  await frame(narrow, 'inside');
  await expect.poll(selected).toBe(ROWS);
  await frame(narrow, 'cross');
  await expect.poll(selected).toBe(2 * ROWS);
  expect((await viewport.getAttribute('data-batches'))!.split(',')[0]).toBe(String(COLUMNS * ROWS));
  // Faces of one column in the frame: they are picked from the meshes of the instanced bricks too (6 faces each).
  await page.getByTestId('mode-face').check();
  await frame(await rectOf(middle[0], 85), 'inside');
  await expect.poll(async () => page.evaluate(() => window.bendcoreAssembly!.getState().elements.faces.length)).toBe(6 * ROWS);
});
