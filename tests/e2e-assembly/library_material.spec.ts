// Material of a component from the kernel library (docs/ui/ASSEMBLY_UI.md, «Материал и масса
// компонента»): the plate АБВГ.715311.001 of 6061-T6 (tests/assembly-fixtures/part_properties.mjs,
// 100 × 60 × 10 mm) is inserted; the component mass section shows V·2700 and the centre of mass of
// the component (one component — the same as the assembly's). S235 chosen in the library list
// fills in the material name and the density 7850; after "Apply" the component mass is V·7850 and
// the BOM row shows the material and the unit mass.
import { expect, test } from '@playwright/test';
import type { Page } from '@playwright/test';
import { spawnSync } from 'child_process';
import fs from 'fs';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const modelingDir = path.resolve(process.env.BENDCORE_MODELING_WASM_DIR || path.join(root, 'build-wasm-all/wasm_modeling'));
const assemblyDir = path.resolve(process.env.BENDCORE_ASSEMBLY_WASM_DIR || path.join(root, 'build-wasm-all/wasm_assembly'));

const VOLUME = 100 * 60 * 10; // mm³

async function pageState(page: Page) {
  return page.evaluate(async () => {
    await window.bendcoreAssembly!.idle();
    const s = window.bendcoreAssembly!.getState();
    return { status: s.status, error: s.error, state: s.state };
  });
}

function plateFile(): string {
  const script = `
    const load = async (dir, glue, api, fn) => (await import(dir + '/' + api))[fn]((await import(dir + '/' + glue)).default);
    const modeling = await load(${JSON.stringify(modelingDir)}, 'bendcore_modeling.mjs', 'bendcore_modeling_api.mjs', 'loadModeling');
    const assembly = await load(${JSON.stringify(assemblyDir)}, 'bendcore_assembly.mjs', 'bendcore_assembly_api.mjs', 'loadAssembly');
    const { buildPartProperties } = await import(${JSON.stringify(path.join(root, 'tests/assembly-fixtures/part_properties.mjs'))});
    process.stdout.write(buildPartProperties(modeling, assembly).part);
  `;
  const run = spawnSync(process.execPath, ['--input-type=module', '-e', script], { maxBuffer: 1 << 28, encoding: 'utf8' });
  if (run.status !== 0) throw new Error(run.stderr);
  const dir = path.join(root, 'test-results/assembly');
  fs.mkdirSync(dir, { recursive: true });
  const file = path.join(dir, 'plate-library.bcpart.json');
  fs.writeFileSync(file, run.stdout);
  return file;
}

const numbers = (text: string | null) => (text ?? '').split(',').map(Number);

test('library material of a component gives its mass, centre of mass and the BOM mass', async ({ page }) => {
  const file = plateFile();
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('insert-part-input').setInputFiles(file);
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length).toBe(1);
  const s = (await pageState(page)).state!;
  await page.getByTestId(`component-${s.occurrences[0].id}`).locator('.as-name').click();
  await page.getByTestId('tab-properties').click();

  const component = page.getByTestId('component-mass');
  const mass = component.getByTestId('mass-value');
  await expect(mass).not.toHaveAttribute('data-value', '');
  expect(Number(await mass.getAttribute('data-value'))).toBeCloseTo(VOLUME * 1e-9 * 2700, 9);
  expect(Number(await component.getByTestId('mass-volume').getAttribute('data-value'))).toBeCloseTo(VOLUME, 3);
  // One component: its centre of mass is the assembly's.
  const own = numbers(await component.getByTestId('mass-center').getAttribute('data-value'));
  const whole = numbers(await page.getByTestId('mass-section').getByTestId('mass-center').getAttribute('data-value'));
  expect(own).toHaveLength(3);
  own.forEach((v, i) => expect(v).toBeCloseTo(whole[i], 6));

  // The material is in the library list: the list shows it; S235 is chosen and applied.
  await expect(page.getByTestId('prop-material-library')).toHaveValue('al_6061_t6');
  await page.getByTestId('prop-material-library').selectOption('steel_s235');
  await expect(page.getByTestId('prop-material')).toHaveValue('S235 (EN 10025-2)');
  await expect(page.getByTestId('prop-density')).toHaveValue('7850');
  await page.getByTestId('prop-apply').click();
  await expect
    .poll(async () => {
      const st = (await pageState(page)).state!;
      return st.definitions.find((d) => d.id === st.occurrences[0].definition)!.properties.material;
    })
    .toBe('S235 (EN 10025-2)');
  await expect.poll(async () => Number(await mass.getAttribute('data-value'))).toBeCloseTo(VOLUME * 1e-9 * 7850, 9);
  const after = numbers(await component.getByTestId('mass-center').getAttribute('data-value'));
  after.forEach((v, i) => expect(v).toBeCloseTo(own[i], 6)); // homogeneous: the density does not move it

  await page.getByTestId('tab-bom').click();
  const cells = await page
    .getByTestId('bom-table')
    .locator('tbody tr')
    .first()
    .evaluate((tr) => [...tr.querySelectorAll('td')].map((td) => td.textContent));
  expect(cells[3]).toBe('S235 (EN 10025-2)');
  await expect(page.getByTestId('bom-total-mass')).toHaveText((VOLUME * 1e-9 * 7850).toPrecision(3));
  expect((await pageState(page)).error).toBeNull();
});
