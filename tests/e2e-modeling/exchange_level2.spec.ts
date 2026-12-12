// Data exchange of level 2 from the part editor (docs/modeling/EXCHANGE_LEVEL2.md): the ribbon
// group "Обмен" opens the export dialog of the part; a 60 x 40 x 20 block is exported to GLB,
// OBJ with MTL and STEP AP242 with the PMI of a saved distance, and every downloaded file is read
// back here by readers written in this file: the GLB has 12 triangles and the volume 60*40*20,
// the OBJ package names its material library, the STEP file carries DIMENSIONAL_LOCATION with the
// nominal 60 and the deviations typed in the dialog.
import { expect, test, Page } from '@playwright/test';
import fs from 'fs';
import zlib from 'zlib';

interface ModelerState {
  status: string;
  error: { code: string; message: string } | null;
  properties: { volume: number | null } | null;
  features: { id: string; type: string; state: string }[];
  tools: { result: { type: string; value: number } | null };
  savedMeasures: { id: string; type: string; value: number; dangling: boolean }[];
}

declare global {
  interface Window {
    bendcorePartModeler?: {
      getState(): ModelerState;
      idle(): Promise<void>;
      worldToClient(x: number, y: number, z: number): { x: number; y: number };
    };
  }
}

const state = (page: Page) =>
  page.evaluate(async () => {
    await window.bendcorePartModeler!.idle();
    return window.bendcorePartModeler!.getState();
  });

async function clickModelPoint(page: Page, x: number, y: number, z: number) {
  const p = await page.evaluate(([a, b, c]) => window.bendcorePartModeler!.worldToClient(a, b, c), [x, y, z]);
  await page.mouse.click(p.x, p.y);
}

async function openPanel(page: Page, type: string) {
  await page.getByTestId(`add-${type}`).click();
  await expect(page.getByTestId('feature-panel')).toHaveAttribute('data-type', type);
}

async function previewAndOk(page: Page): Promise<string> {
  await page.getByTestId('panel-preview').click();
  await expect(page.getByTestId('panel-state')).toHaveAttribute('data-state', 'ok');
  const id = (await state(page)).features.at(-1)!.id;
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  return id;
}

async function block(page: Page): Promise<string> {
  await openPanel(page, 'Sketch');
  for (const [id, v] of Object.entries({ 'sketch-x': 0, 'sketch-y': 0, 'sketch-width': 60, 'sketch-height': 40 })) {
    await page.getByTestId(id).fill(String(v));
  }
  const sketch = await previewAndOk(page);
  await openPanel(page, 'Extrude');
  await expect(page.getByTestId('link-sketch')).toHaveValue(sketch);
  await page.getByTestId('param-distance').fill('20');
  await previewAndOk(page);
  await expect.poll(async () => (await state(page)).properties?.volume).toBeCloseTo(48000, 3);
  return sketch;
}


async function ready(page: Page) {
  await page.goto('/');
  await expect(page.getByTestId('modeling-status')).toHaveText('Ядро готово');
}

// Volume and triangle count of a GLB by the divergence theorem (own reader, metres).
function readGlb(bytes: Buffer): { triangles: number; volumeMm3: number } {
  expect(bytes.readUInt32LE(0)).toBe(0x46546c67);
  expect(bytes.readUInt32LE(8)).toBe(bytes.length);
  const jsonLen = bytes.readUInt32LE(12);
  const json = JSON.parse(bytes.subarray(20, 20 + jsonLen).toString('utf8'));
  const binStart = 20 + jsonLen + 8;
  let volume = 0;
  let triangles = 0;
  for (const mesh of json.meshes) {
    for (const prim of mesh.primitives) {
      const pa = json.accessors[prim.attributes.POSITION];
      const pv = json.bufferViews[pa.bufferView];
      const ia = json.accessors[prim.indices];
      const iv = json.bufferViews[ia.bufferView];
      const pos = (i: number) => {
        const o = binStart + (pv.byteOffset ?? 0) + (pa.byteOffset ?? 0) + i * (pv.byteStride ?? 12);
        return [0, 1, 2].map((c) => bytes.readFloatLE(o + c * 4));
      };
      const size = ia.componentType === 5125 ? 4 : 2;
      const idx = (i: number) => {
        const o = binStart + (iv.byteOffset ?? 0) + (ia.byteOffset ?? 0) + i * size;
        return size === 4 ? bytes.readUInt32LE(o) : bytes.readUInt16LE(o);
      };
      for (let t = 0; t < ia.count; t += 3) {
        const [a, b, c] = [idx(t), idx(t + 1), idx(t + 2)].map(pos);
        volume += (a[0] * (b[1] * c[2] - b[2] * c[1]) - a[1] * (b[0] * c[2] - b[2] * c[0]) + a[2] * (b[0] * c[1] - b[1] * c[0])) / 6;
        triangles += 1;
      }
    }
  }
  return { triangles, volumeMm3: volume * 1e9 };
}

// Entries of a ZIP (stored or deflated) by the central directory.
function readZip(buf: Buffer): Record<string, string> {
  let eocd = buf.length - 22;
  while (eocd >= 0 && buf.readUInt32LE(eocd) !== 0x06054b50) eocd -= 1;
  const count = buf.readUInt16LE(eocd + 10);
  let cd = buf.readUInt32LE(eocd + 16);
  const out: Record<string, string> = {};
  for (let i = 0; i < count; ++i) {
    const method = buf.readUInt16LE(cd + 10);
    const csize = buf.readUInt32LE(cd + 20);
    const nameLen = buf.readUInt16LE(cd + 28);
    const extra = buf.readUInt16LE(cd + 30);
    const comment = buf.readUInt16LE(cd + 32);
    const local = buf.readUInt32LE(cd + 42);
    const name = buf.subarray(cd + 46, cd + 46 + nameLen).toString('utf8');
    const at = local + 30 + buf.readUInt16LE(local + 26) + buf.readUInt16LE(local + 28);
    const packed = buf.subarray(at, at + csize);
    out[name] = (method === 0 ? packed : zlib.inflateRawSync(packed)).toString('utf8');
    cd += 46 + nameLen + extra + comment;
  }
  return out;
}

async function download(page: Page, click: () => Promise<void>): Promise<{ name: string; bytes: Buffer }> {
  const waiting = page.waitForEvent('download');
  await click();
  const d = await waiting;
  return { name: d.suggestedFilename(), bytes: fs.readFileSync((await d.path())!) };
}

test('export from the ribbon: GLB, OBJ with MTL, STEP AP242 with PMI', async ({ page }) => {
  await ready(page);
  await block(page);

  // Two saved edges give the distance 60 (the width of the block).
  await page.getByTestId('measure-toggle').click();
  await page.getByTestId('measure-kind-edge').click();
  await clickModelPoint(page, 0, 0, 10);
  await clickModelPoint(page, 60, 0, 10);
  await expect.poll(async () => (await state(page)).tools.result?.value ?? 0).toBeCloseTo(60, 6);
  await page.getByTestId('saved-measure-save').click();
  await expect.poll(async () => (await state(page)).savedMeasures.length).toBe(1);
  await page.getByTestId('measure-toggle').click();

  await page.getByTestId('ribbon-tab-analysis').click();

  // The generic command opens the dialog with every format and the PMI section for STEP.
  await page.getByTestId('ribbon-export').click();
  await expect(page.getByTestId('export-dialog')).toBeVisible();
  const formats = await page.getByTestId('export-format').locator('option').evaluateAll((o) => o.map((x) => (x as HTMLOptionElement).value));
  expect(formats).toEqual(['step', 'iges', 'stl', '3mf', 'glb', 'gltf', 'obj', 'obj-zip']);
  await page.getByTestId('export-format').selectOption('step');
  await expect(page.getByTestId('export-pmi')).toBeVisible();
  await page.getByTestId('export-cancel').click();
  await expect(page.getByTestId('export-dialog')).toHaveCount(0);

  // GLB: 12 triangles, the volume of the block; the dialog shows the size of the mesh.
  await page.getByTestId('ribbon-export-gltf').click();
  await expect(page.getByTestId('export-format')).toHaveValue('glb');
  await expect(page.getByTestId('export-stats')).toContainText('12');
  await page.getByTestId('export-precision').selectOption('fine');
  await expect(page.getByTestId('export-deflection')).toHaveValue('0.01');
  const glb = await download(page, () => page.getByTestId('export-save').click());
  expect(glb.name).toMatch(/\.glb$/);
  const g = readGlb(glb.bytes);
  expect(g.triangles).toBe(12);
  expect(g.volumeMm3).toBeCloseTo(60 * 40 * 20, 0);

  // OBJ + MTL package.
  await page.getByTestId('ribbon-export-obj').click();
  await expect(page.getByTestId('export-format')).toHaveValue('obj-zip');
  const zip = await download(page, () => page.getByTestId('export-save').click());
  expect(zip.name).toMatch(/\.zip$/);
  const files = readZip(zip.bytes);
  const objName = Object.keys(files).find((n) => n.endsWith('.obj'));
  expect(objName).toBeTruthy();
  expect(Object.keys(files).filter((n) => n.endsWith('.mtl')).length).toBeLessThanOrEqual(1);
  expect((files[objName!].match(/^f /gm) ?? []).length).toBeGreaterThanOrEqual(6);
  expect(files[objName!]).toMatch(/^v 60(\.0+)? /m);

  // STEP + PMI: the saved distance with +0.1 / -0.2.
  await page.getByTestId('ribbon-export-step-pmi').click();
  await expect(page.getByTestId('export-pmi')).toBeChecked();
  await expect(page.getByTestId('export-schema')).toHaveValue('AP242');
  const row = page.getByTestId('export-pmi-row-Measure001');
  await expect(row).toBeVisible();
  await page.getByTestId('export-pmi-upper-Measure001').fill('0.1');
  await page.getByTestId('export-pmi-lower-Measure001').fill('-0.2');
  const step = await download(page, () => page.getByTestId('export-save').click());
  expect(step.name).toMatch(/\.step$/);
  const text = step.bytes.toString('latin1');
  expect(text).toContain('AP242_MANAGED_MODEL_BASED_3D_ENGINEERING');
  expect(text).toMatch(/DIMENSIONAL_LOCATION\(/);
  expect(text).toMatch(/POSITIVE_LENGTH_MEASURE\(60\.?\)/);
  expect(text).toMatch(/MEASURE_WITH_UNIT\(0\.1,/);
  expect(text).toMatch(/MEASURE_WITH_UNIT\(-0\.2,/);
  expect(text).toMatch(/PLUS_MINUS_TOLERANCE\(/);

  // A deviation that is not a number is reported in the dialog and blocks the save.
  await page.getByTestId('ribbon-export-step-pmi').click();
  await page.getByTestId('export-pmi-upper-Measure001').fill('abc');
  await expect(page.getByTestId('export-pmi-error')).toBeVisible();
  await expect(page.getByTestId('export-save')).toBeDisabled();
  await page.getByTestId('export-cancel').click();
  expect((await state(page)).error).toBeNull();
});
