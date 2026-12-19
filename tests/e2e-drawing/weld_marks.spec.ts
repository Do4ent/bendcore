// Weld marks on the views of a part drawing (PART_LEVEL2_PLAN C2b; docs/drawing/ANNOTATIONS.md, "Сварные швы";
// docs/modeling/FRAMES.md section 12). A frame along a 3D rectangle 1000x600 with an end cap and a fillet seam of leg 4
// is built with the modeling module in node; the drawing made from the part has a GOST 2.312 leader of the seam on the
// view ("ГОСТ 5264-80-Т1" over the shelf) and the per-view toggle "Показывать швы" switches it off and on.
import { expect, test, Page } from '@playwright/test';
import { spawnSync } from 'child_process';
import fs from 'fs';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const out = path.join(root, 'test-results/drawing');
const modelingDir = path.resolve(process.env.BENDCORE_MODELING_WASM_DIR || path.join(root, 'build-wasm-all/wasm_modeling'));

interface EditorState {
  error: { code: string; message: string } | null;
}

const state = (page: Page) =>
  page.evaluate(async () => {
    const w = window as unknown as { bendcoreDrawingEditor: EditorState; bendcoreDrawingEditorIdle: () => Promise<void> };
    await w.bendcoreDrawingEditorIdle();
    return w.bendcoreDrawingEditor;
  });

/** A frame part with a seam, written by the modeling module in node. */
function weldedFramePart(): string {
  const script = `
    const dir = ${JSON.stringify(modelingDir)};
    const glue = (await import(dir + '/bendcore_modeling.mjs')).default;
    const modeling = await (await import(dir + '/bendcore_modeling_api.mjs')).loadModeling(glue);
    const pt = (x, y, z) => ({ x: String(x), y: String(y), z: String(z) });
    const con = (type, a, b = -1, value = '0', name) => ({ type, a, b, value, ...(name ? { name } : {}) });
    const doc = modeling.createDocument();
    doc.setVariable('a', '1000');
    doc.setVariable('b', '600');
    doc.addFeature({ type: 'Sketch3D', id: 'S3', sketch3d: {
      points: [pt(0, 0, 0), pt('a*0.9', 0.1, 0), pt('a*0.9', 'b*0.9', 0), pt(0.1, 'b*0.9', 0)],
      geometry: [0, 1, 2, 3].map((i) => ({ type: 'line', points: [i, (i + 1) % 4] })),
      constraints: [con('fix', 0, -1, '0', 'origin'), ...[0, 1, 0, 1].map((ax, i) => con('parallelAxis', i, ax, '0', 'axis ' + i)),
        con('length', 0, -1, 'a', 'length a'), con('length', 1, -1, 'b', 'length b')] } });
    doc.addFeature({ type: 'Frame', id: 'F', links: { path: 'S3' }, options: { standard: 'GOST 30245', designation: '40x40x3', joint: 'butt' } });
    doc.addFeature({ type: 'EndCap', id: 'C', links: { frame: 'F' }, parameters: { thickness: '5' }, options: { members: 'Pos1.1', end: 'both' } });
    doc.addFeature({ type: 'Weld', id: 'W', links: { frame: 'C' }, parameters: { leg: '4' },
      options: { bodyA: 'Pos1.1', bodyB: 'Cap1', kind: 'fillet', standard: 'GOST 5264', designation: 'T1' } });
    doc.rebuild();
    process.stdout.write(doc.save());
    doc.dispose();
  `;
  fs.mkdirSync(out, { recursive: true });
  // A file, not --eval: the pthread workers of the threaded module inherit the node arguments.
  const scriptFile = path.join(out, 'welded_frame_fixture.mjs');
  fs.writeFileSync(scriptFile, script.replace('process.stdout.write(doc.save());', `fs.writeFileSync(process.argv[2], doc.save());`).replace('const dir', "import fs from 'node:fs';\n    const dir"));
  const file = path.join(out, 'welded_frame.bcpart.json');
  const run = spawnSync(process.execPath, [scriptFile, file], { maxBuffer: 1 << 28, encoding: 'utf8' });
  if (run.status !== 0) throw new Error(run.stderr);
  return file;
}

test('weld marks: the leader of the seam is on the view and the toggle of the view hides it', async ({ page }) => {
  const file = weldedFramePart();
  await page.goto('/');
  await expect(page.getByTestId('status')).toContainText('Откройте документ', { timeout: 120_000 });
  await page.getByTestId('open-model').setInputFiles(file);
  await page.getByTestId('add-base').click();
  await expect(page.getByTestId('view-V1')).toHaveCount(1);
  expect((await state(page)).error).toBeNull();

  const svg = page.getByTestId('sheet-svg');
  await expect(svg).toContainText('5264');  // the standard text over the shelf of the leader
  await expect(svg).toContainText('4');      // the leg beside the fillet sign

  await page.getByTestId('view-list').locator('li').first().click();
  const toggle = page.getByTestId('view-welds');
  await expect(toggle).toBeChecked();
  await toggle.click();
  await expect(toggle).not.toBeChecked();
  await expect(svg).not.toContainText('5264');
  await toggle.click();
  await expect(toggle).toBeChecked();
  await expect(svg).toContainText('5264');
  expect((await state(page)).error).toBeNull();
});
