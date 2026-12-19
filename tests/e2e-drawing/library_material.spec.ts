// Library material in the drawing editor (docs/drawing/DRAWING_DOCUMENT.md, «Свойства детали в
// основной надписи»; docs/ui/DRAWING_UI.md). A plate 100 × 60 × 10 mm without document properties
// (made with the modeling module) has no material and no mass in the title block. S235 chosen in
// the library list of the model properties fills in its name and density 7850: after "Apply" the
// title block shows «S235 (EN 10025-2)» and the mass V·ρ = 60000·1e-9·7850 = 0,471 kg; a material
// chosen for the title block field is a manual override of the «Материал» field only. The
// specification of the unit of two 6061-T6 plates (tests/assembly-fixtures/part_properties.mjs)
// shows the mass of a plate, 0,162 kg.
import { expect, test, Page } from '@playwright/test';
import { spawnSync } from 'child_process';
import fs from 'fs';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const out = path.join(root, 'test-results/drawing');
const modelingDir = path.resolve(process.env.BENDCORE_MODELING_WASM_DIR || path.join(root, 'build-wasm-all/wasm_modeling'));
const assemblyDir = path.resolve(process.env.BENDCORE_ASSEMBLY_WASM_DIR || path.join(root, 'build-wasm-all/wasm_assembly'));

const VOLUME = 100 * 60 * 10; // mm³

interface EditorState {
  status: string;
  error: { code: string; message: string } | null;
  description: {
    model: { kind: string; properties: { material: string; density: number | null } };
    sheets: { titleShown?: Record<string, string | number> }[];
  } | null;
}

const state = (page: Page) =>
  page.evaluate(async () => {
    const w = window as unknown as { bendcoreDrawingEditor: EditorState; bendcoreDrawingEditorIdle: () => Promise<void> };
    await w.bendcoreDrawingEditorIdle();
    return w.bendcoreDrawingEditor;
  });

/** A bare plate (no document properties) and the unit of two 6061-T6 plates, written by the modules in node. */
function fixtures(): { bare: string; assembly: string } {
  const script = `
    const load = async (dir, glue, api, fn) => (await import(dir + '/' + api))[fn]((await import(dir + '/' + glue)).default);
    const modeling = await load(${JSON.stringify(modelingDir)}, 'bendcore_modeling.mjs', 'bendcore_modeling_api.mjs', 'loadModeling');
    const assembly = await load(${JSON.stringify(assemblyDir)}, 'bendcore_assembly.mjs', 'bendcore_assembly_api.mjs', 'loadAssembly');
    const { buildPartProperties } = await import(${JSON.stringify(path.join(root, 'tests/assembly-fixtures/part_properties.mjs'))});
    const doc = modeling.createDocument();
    doc.addFeature({ type: 'Box', id: 'Body', parameters: { length: '100', width: '60', height: '10' } });
    doc.rebuild();
    const bare = doc.save();
    doc.dispose();
    process.stdout.write(JSON.stringify({ bare, assembly: buildPartProperties(modeling, assembly).assembly }));
  `;
  const run = spawnSync(process.execPath, ['--input-type=module', '-e', script], { maxBuffer: 1 << 28, encoding: 'utf8' });
  if (run.status !== 0) throw new Error(run.stderr);
  const { bare, assembly } = JSON.parse(run.stdout);
  fs.mkdirSync(out, { recursive: true });
  const files = { bare: path.join(out, 'plate_bare.bcpart.json'), assembly: path.join(out, 'plates_unit_mass.bcasm.json') };
  fs.writeFileSync(files.bare, bare);
  fs.writeFileSync(files.assembly, assembly);
  return files;
}

test('library material: title block material and mass of the part drawing, part mass in the specification', async ({ page }) => {
  const files = fixtures();
  await page.goto('/');
  await expect(page.getByTestId('status')).toContainText('Откройте документ', { timeout: 120_000 });

  await page.getByTestId('open-model').setInputFiles(files.bare);
  await expect(page.getByTestId('sheet-svg').locator('svg')).toHaveCount(1);
  let s = await state(page);
  expect(s.error).toBeNull();
  expect(s.description!.model.kind).toBe('part');
  expect(s.description!.sheets[0].titleShown!.material ?? '').toBe('');
  expect(s.description!.sheets[0].titleShown!.mass ?? '').toBe('');

  // The library list of the model properties: S235 fills in the name and the density.
  await expect(page.getByTestId('model-material-library')).toHaveValue('');
  await page.getByTestId('model-material-library').selectOption('steel_s235');
  await expect(page.getByTestId('model-material')).toHaveValue('S235 (EN 10025-2)');
  await expect(page.getByTestId('model-density')).toHaveValue('7850');
  await page.getByTestId('model-apply').click();
  await expect.poll(async () => (await state(page)).description!.sheets[0].titleShown!.material).toBe('S235 (EN 10025-2)');
  s = await state(page);
  expect(s.error).toBeNull();
  expect(s.description!.model.properties.density).toBe(7850);
  expect(s.description!.sheets[0].titleShown!.mass).toBe((VOLUME * 1e-9 * 7850).toFixed(3).replace('.', ','));
  await expect(page.getByTestId('sheet-svg')).toContainText('S235 (EN 10025-2)');
  await expect(page.getByTestId('model-material-library')).toHaveValue('steel_s235');

  // The title block field: a library material chosen there replaces the «Материал» text only.
  await page.getByTestId('title-material-library').selectOption('al_6061_t6');
  await expect(page.getByTestId('title-material')).toHaveValue('6061-T6');
  await page.getByTestId('title-apply').click();
  await expect.poll(async () => (await state(page)).description!.sheets[0].titleShown!.material).toBe('6061-T6');
  expect((await state(page)).description!.sheets[0].titleShown!.mass).toBe('0,471');

  // Specification of the unit of two 6061-T6 plates: the mass of one plate.
  await page.getByTestId('open-model').setInputFiles(files.assembly);
  await expect.poll(async () => (await state(page)).description?.model.kind).toBe('assembly');
  await page.getByTestId('add-base').click();
  await page.getByTestId('tab-specification').click();
  const mass = page.getByTestId('spec-mass-1');
  await expect(mass).toHaveText('0,162');
  expect(Number(await mass.getAttribute('data-value'))).toBeCloseTo(VOLUME * 1e-9 * 2700, 9);
  expect((await state(page)).error).toBeNull();
});
