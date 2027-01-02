// Outline images of the standard fasteners on an assembly view end to end (docs/ui/DRAWING_UI.md, "Позиции",
// docs/drawing/ANNOTATIONS.md, "Крепёж и пружины"). The shaft unit (two bolts with washers and nuts) is opened in
// the drawing editor; the user turns on "fasteners" of the front view: the model lines of the fasteners are replaced
// by their outline images, the flag is the view's, and turning it off brings the model lines back.
import { expect, test, Page } from '@playwright/test';
import { spawnSync } from 'child_process';
import fs from 'fs';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const out = path.join(root, 'test-results/drawing');
const assemblyDir = path.resolve(process.env.BENDCORE_ASSEMBLY_WASM_DIR || path.join(root, 'build-wasm-all/wasm_assembly'));

interface EditorState {
  status: string;
  error: { code: string; message: string } | null;
  description: {
    model: { kind: string };
    sheets: {
      id: string;
      height: number;
      views: { id: string; bounds?: { minX: number; minY: number; maxX: number; maxY: number } }[];
    }[];
  } | null;
}

const state = (page: Page) =>
  page.evaluate(async () => {
    const w = window as unknown as { bendcoreDrawingEditor: EditorState; bendcoreDrawingEditorIdle: () => Promise<void> };
    await w.bendcoreDrawingEditorIdle();
    return w.bendcoreDrawingEditor;
  });

async function expectNoError(page: Page) {
  const s = await state(page);
  expect(s.error, s.error ? `${s.error.code}: ${s.error.message}` : '').toBeNull();
}

/** The shaft unit assembled by the assembly module in node; written to test-results. */
function shaftUnit(): string {
  const script = `
    const dir = ${JSON.stringify(assemblyDir)};
    const { buildShaftUnit } = await import(${JSON.stringify(path.join(root, 'tests/assembly-fixtures/shaft_unit.mjs'))});
    const api = await import(dir + '/bendcore_assembly_api.mjs');
    const k = await api.loadAssembly((await import(dir + '/bendcore_assembly.mjs')).default);
    process.stdout.write(buildShaftUnit(k));
  `;
  const run = spawnSync(process.execPath, ['--input-type=module', '-e', script], { maxBuffer: 1 << 28, encoding: 'utf8' });
  if (run.status !== 0) throw new Error(run.stderr);
  fs.mkdirSync(out, { recursive: true });
  const file = path.join(out, 'shaft_unit.bcasm.json');
  fs.writeFileSync(file, run.stdout);
  return file;
}


test('assembly view: the fasteners flag replaces the model lines of the bolts and nuts, and back', async ({ page }) => {
  const file = shaftUnit();
  await page.goto('/');
  await expect(page.getByTestId('status')).toContainText('Откройте документ', { timeout: 120_000 });
  await page.getByTestId('open-model').setInputFiles(file);
  await expect(page.getByTestId('sheet-svg').locator('svg')).toHaveCount(1);
  await page.getByTestId('add-base').click();
  await expect(page.getByTestId('view-V1')).toHaveCount(1);
  await page.getByTestId('view-list').locator('li').first().click();

  const flags = (p: Page) => p.evaluate(async () => {
    const w = window as unknown as { bendcoreDrawingEditor: { description: { sheets: { views: { id: string; fasteners?: boolean; springs?: boolean }[] }[] } }; bendcoreDrawingEditorIdle: () => Promise<void> };
    await w.bendcoreDrawingEditorIdle();
    const v = w.bendcoreDrawingEditor.description.sheets[0].views.find((x) => x.id === 'V1')!;
    return { fasteners: v.fasteners, springs: v.springs };
  });
  const lines = () => page.locator('[data-view="V1"][data-kind]').count();

  await expect(page.getByTestId('view-fasteners')).not.toBeChecked();
  await expect(page.getByTestId('view-springs')).not.toBeChecked();
  expect(await flags(page)).toEqual({ fasteners: false, springs: false });
  const before = await lines();
  expect(before).toBeGreaterThan(0);

  await page.getByTestId('view-fasteners').click();
  await expect(page.getByTestId('view-fasteners')).toBeChecked();
  expect(await flags(page)).toEqual({ fasteners: true, springs: false });
  await expectNoError(page);
  // Pickable edges are the kernel's model edges: those of the fasteners are gone, the plates keep theirs.
  await expect.poll(lines).toBeLessThan(before);
  const after = await lines();

  await page.getByTestId('view-fasteners').click();
  await expect(page.getByTestId('view-fasteners')).not.toBeChecked();
  await expect.poll(lines).toBe(before);
  expect(after).toBeLessThan(before);
  await expectNoError(page);
});
