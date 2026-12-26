// Dimension chain in the page (stage E3; docs/assembly/TOLERANCE_CHAINS.md): frame with a 100 mm pocket, sleeve
// 30 and gear 60 (tests/assembly-fixtures/chain_*.json) with two contact mates, prepared in node with the
// single-threaded module. The closing link is the gap between the gear and the right wall. Independent
// reference: the hand calculation with +0.2/0 (frame), 0/-0.1 (sleeve), 0/-0.15 (gear).
import { expect, test } from '@playwright/test';
import type { Page } from '@playwright/test';
import { spawnSync } from 'child_process';
import fs from 'fs';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const assemblyDir = path.resolve(process.env.BENDCORE_ASSEMBLY_WASM_DIR || path.join(root, 'build-wasm-all/wasm_assembly'));
// The documents of the tests are prepared in node with the single-threaded module: a threaded module cannot start in
// `node -e`. BENDCORE_ASSEMBLY_FIXTURE_WASM_DIR names that build when the page runs on the threaded one.
const fixtureDir = path.resolve(process.env.BENDCORE_ASSEMBLY_FIXTURE_WASM_DIR || assemblyDir);

async function pageState(page: Page) {
  return page.evaluate(async () => {
    await window.bendcoreAssembly!.idle();
    const s = window.bendcoreAssembly!.getState();
    return { status: s.status, error: s.error, state: s.state };
  });
}

function assemblyFile(): string {
  const script = `
    import fs from 'fs';
    const dir = ${JSON.stringify(fixtureDir)};
    const api = await import(dir + '/bendcore_assembly_api.mjs');
    const assembly = await api.loadAssembly((await import(dir + '/bendcore_assembly.mjs')).default);
    const doc = assembly.createDocument('Chain');
    const fixture = (n) => fs.readFileSync(${JSON.stringify(path.join(root, 'tests/assembly-fixtures'))} + '/' + n, 'utf8');
    const insert = (file, name, position) =>
      doc.insertPart({ name, format: 'part-json', data: fixture(file), placement: { position } }).occurrence;
    const frame = insert('chain_frame.json', 'Frame', [0, 0, 0]);
    const sleeve = insert('chain_sleeve.json', 'Sleeve', [0, 10, 0]);
    const gear = insert('chain_gear.json', 'Gear', [30, 10, 0]);
    doc.setOccurrence(frame, { fixed: true });
    const face = (occ, x, nx) => {
      for (let index = 0; index < 64; ++index) {
        const e = doc.element({ path: [occ], kind: 'face', index }).entity;
        if (e?.type === 'plane' && Math.abs(e.direction[0] - nx) < 1e-9 && Math.abs(e.point[0] - x) < 1e-7)
          return { path: [occ], kind: 'face', index };
      }
      throw new Error('no face');
    };
    doc.addMate({ type: 'coincident', a: face(frame, 0, 1), b: face(sleeve, 0, -1) });
    doc.addMate({ type: 'coincident', a: face(sleeve, 30, 1), b: face(gear, 30, -1) });
    process.stdout.write(doc.save());
    doc.dispose();
  `;
  const run = spawnSync(process.execPath, ['--input-type=module', '-e', script], { maxBuffer: 1 << 28, encoding: 'utf8' });
  if (run.status !== 0) throw new Error(run.stderr);
  const dir = path.join(root, 'test-results/assembly');
  fs.mkdirSync(dir, { recursive: true });
  const file = path.join(dir, 'chain.bcasm.json');
  fs.writeFileSync(file, run.stdout);
  return file;
}

async function pick(page: Page, occurrence: number, x: number, nx: number, button: string) {
  await page.evaluate(
    async ({ occurrence, x, nx }) => {
      const faces = await window.bendcoreAssembly!.faces([occurrence]);
      const f = faces.find((e) => e.entity?.type === 'plane' && Math.abs(e.entity.direction![0] - nx) < 1e-9 && Math.abs(e.entity.point[0] - x) < 1e-7);
      if (!f) throw new Error(`no face x=${x}`);
      await window.bendcoreAssembly!.pickFace([occurrence], f.index);
    },
    { occurrence, x, nx },
  );
  await page.getByTestId(button).click();
}

test('dimension chain: construction, tolerances, both methods, export', async ({ page }) => {
  const file = assemblyFile();
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('open-input').setInputFiles(file);
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length).toBe(3);
  const [frame, , gear] = (await pageState(page)).state!.occurrences.map((o) => o.id);

  await page.getByTestId('tab-chain').click();
  await expect(page.getByTestId('chain-panel')).toBeVisible();
  await pick(page, gear, 90, 1, 'chain-take-a');
  await pick(page, frame, 100, -1, 'chain-take-b');
  await page.getByTestId('chain-build').click();
  await expect(page.getByTestId('chain-link')).toHaveCount(5);
  await expect(page.getByTestId('chain-closing')).toContainText('10.0000');
  await expect(page.getByTestId('chain-problems').locator('li')).toHaveCount(3);

  const limits = async (i: number, upper: string, lower: string) => {
    await page.getByTestId(`chain-kind-${i}`).selectOption('limits');
    await page.getByTestId(`chain-upper-${i}`).fill(upper);
    await page.getByTestId(`chain-lower-${i}`).fill(lower);
  };
  await limits(0, '0', '-0,15');
  await limits(2, '0', '-0.1');
  await limits(4, '0.2', '0');
  await page.getByTestId('chain-required-upper').fill('0.35');
  await page.getByTestId('chain-required-lower').fill('0.1');
  await page.getByTestId('chain-apply').click();

  await expect(page.getByTestId('chain-maxMin').locator('td').nth(1)).toHaveText('+0.4500');
  await expect(page.getByTestId('chain-maxMin').locator('td').nth(3)).toHaveText('0.4500');
  const t = Math.sqrt(0.2 ** 2 + 0.1 ** 2 + 0.15 ** 2);
  await expect(page.getByTestId('chain-probabilistic').locator('td').nth(3)).toHaveText(t.toFixed(4));
  await expect(page.getByTestId('chain-probabilistic').locator('td').nth(1)).toHaveText(`+${(0.225 + t / 2).toFixed(4)}`);
  await expect(page.getByTestId('chain-out')).toContainText('0.535');
  await expect(page.getByTestId('chain-shares').locator('tbody tr').nth(4).locator('td').nth(2)).toHaveText(((100 * 0.04) / 0.0725).toFixed(1));

  const download = page.waitForEvent('download');
  await page.getByTestId('chain-export-csv').click();
  expect(fs.readFileSync((await (await download).path())!, 'utf8')).toContain('+0,4500'); // the page language is Russian
  const sheet = page.waitForEvent('download');
  await page.getByTestId('chain-export-svg').click();
  expect(fs.readFileSync((await (await sheet).path())!, 'utf8')).toContain('<svg');

  // A wrong number is refused by the panel, a wrong tolerance class by the calculation.
  await page.getByTestId('chain-risk').fill('x');
  await page.getByTestId('chain-apply').click();
  await expect(page.getByTestId('chain-error')).toBeVisible();
  await page.getByTestId('chain-risk').fill('3');
  await page.getByTestId('chain-kind-0').selectOption('class');
  await page.getByTestId('chain-class-0').fill('h11');
  await page.getByTestId('chain-apply').click();
  await expect(page.getByTestId('chain-maxMin').locator('td').nth(3)).toHaveText('0.4900');
  await page.getByTestId('chain-remove').click();
  await expect(page.getByTestId('chain-editor')).toHaveCount(0);
  expect((await pageState(page)).error).toBeNull();
});

// Planar chain by hand: three shafts at (0,0), (40,0) and (40,30), the closing link is the diagonal 50 mm. Independent
// reference (hand calculation): xi = 0.8 and 0.6, T = 0.8*0.1 + 0.6*0.2 = 0.2; the same IT grade for all links with
// 0.8*IT(40) + 0.6*IT(30) <= 0.2 is IT10 (100 and 84 um: 0.1304 mm), IT11 gives 0.206 mm.
function planarFile(): string {
  const script = `
    import fs from 'fs';
    const dir = ${JSON.stringify(fixtureDir)};
    const api = await import(dir + '/bendcore_assembly_api.mjs');
    const assembly = await api.loadAssembly((await import(dir + '/bendcore_assembly.mjs')).default);
    const doc = assembly.createDocument('Planar');
    const data = fs.readFileSync(${JSON.stringify(path.join(root, 'tests/assembly-fixtures/shaft.json'))}, 'utf8');
    for (const [name, x, y] of [['S0', 0, 0], ['S1', 40, 0], ['S2', 40, 30]])
      doc.insertPart({ name, format: 'part-json', data, placement: { position: [x, y, 0] } });
    process.stdout.write(doc.save());
    doc.dispose();
  `;
  const run = spawnSync(process.execPath, ['--input-type=module', '-e', script], { maxBuffer: 1 << 28, encoding: 'utf8' });
  if (run.status !== 0) throw new Error(run.stderr);
  const dir = path.join(root, 'test-results/assembly');
  fs.mkdirSync(dir, { recursive: true });
  const file = path.join(dir, 'chain_planar.bcasm.json');
  fs.writeFileSync(file, run.stdout);
  return file;
}

async function pickShaft(page: Page, occurrence: number, button: string) {
  await page.evaluate(async (occurrence) => {
    const faces = await window.bendcoreAssembly!.faces([occurrence]);
    const f = faces.find((e) => e.entity?.type === 'cylinder');
    if (!f) throw new Error('no cylindrical face');
    await window.bendcoreAssembly!.pickFace([occurrence], f.index);
  }, occurrence);
  await page.getByTestId(button).click();
}

test('planar dimension chain: manual links, xi, inverse problem applied by the button', async ({ page }) => {
  const file = planarFile();
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('open-input').setInputFiles(file);
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length).toBe(3);
  const [s0, s1, s2] = (await pageState(page)).state!.occurrences.map((o) => o.id);

  await page.getByTestId('tab-chain').click();
  await page.getByTestId('chain-type').selectOption('planar');
  await expect(page.getByTestId('chain-build')).toBeDisabled();
  await pickShaft(page, s0, 'chain-take-a');
  await pickShaft(page, s2, 'chain-take-b');
  await page.getByTestId('chain-empty').click();
  await expect(page.getByTestId('chain-editor')).toBeVisible();
  await expect(page.getByTestId('chain-closing')).toContainText('50.0000');

  await pickShaft(page, s0, 'chain-take-from');
  await pickShaft(page, s1, 'chain-take-to');
  await page.getByTestId('chain-add-link').click();
  await pickShaft(page, s1, 'chain-take-from');
  await pickShaft(page, s2, 'chain-take-to');
  await page.getByTestId('chain-add-link').click();
  await expect(page.getByTestId('chain-link')).toHaveCount(2);
  await expect(page.getByTestId('chain-xi-0')).toContainText('0.8000');
  await expect(page.getByTestId('chain-xi-1')).toContainText('0.6000');

  const limits = async (i: number, upper: string, lower: string) => {
    await page.getByTestId(`chain-kind-${i}`).selectOption('limits');
    await page.getByTestId(`chain-upper-${i}`).fill(upper);
    await page.getByTestId(`chain-lower-${i}`).fill(lower);
  };
  await limits(0, '0.05', '-0.05');
  await limits(1, '0.1', '-0.1');
  await page.getByTestId('chain-apply').click();
  await expect(page.getByTestId('chain-maxMin').locator('td').nth(3)).toHaveText('0.2000');
  await expect(page.getByTestId('chain-probabilistic').locator('td').nth(3)).toHaveText(Math.sqrt(0.08 ** 2 + 0.12 ** 2).toFixed(4));

  // The angular tolerance of the second link is a term of its own: 30 sin(53.13 deg) * 0.2 deg = 0.0838 mm.
  await page.getByTestId('chain-angle-upper-1').fill('0.1');
  await page.getByTestId('chain-angle-lower-1').fill('-0.1');
  await page.getByTestId('chain-apply').click();
  await expect(page.getByTestId('chain-angle-term')).toHaveCount(1);
  await expect(page.getByTestId('chain-maxMin').locator('td').nth(3)).toHaveText((0.2 + 24 * 0.2 * (Math.PI / 180)).toFixed(4));
  await page.getByTestId('chain-angle-upper-1').fill('');
  await page.getByTestId('chain-angle-lower-1').fill('');
  await page.getByTestId('chain-apply').click();
  await expect(page.getByTestId('chain-angle-term')).toHaveCount(0);

  // Inverse problem: a proposal, applied by the button.
  await page.getByTestId('chain-distribute-rule').selectOption('sameGrade');
  await page.getByTestId('chain-distribute-required').fill('0.2');
  await page.getByTestId('chain-distribute-run').click();
  await expect(page.getByTestId('chain-distribute-row')).toHaveCount(2);
  await expect(page.getByTestId('chain-distribute-row').nth(0)).toContainText('js10');
  await expect(page.getByTestId('chain-distribute-reserve')).toContainText('IT10');
  await expect(page.getByTestId('chain-distribute-reserve')).toContainText('0.0696');
  await page.getByTestId('chain-distribute-apply').click();
  await expect(page.getByTestId('chain-maxMin').locator('td').nth(3)).toHaveText('0.1304');
  expect((await pageState(page)).error).toBeNull();
});
