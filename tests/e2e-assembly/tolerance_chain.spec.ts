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
    const dir = ${JSON.stringify(assemblyDir)};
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
