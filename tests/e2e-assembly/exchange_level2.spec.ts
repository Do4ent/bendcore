// Exchange of level 2 in the page (stage D3; docs/assembly/EXCHANGE.md): the project files and
// references, pack and go with a prefix and unpack back, the STEP file set with external
// references, STEP by display state and the instanced glTF.
import { expect, test } from '@playwright/test';
import type { Download, Page } from '@playwright/test';
import fs from 'fs';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const fixture = (name: string) => path.join(root, 'tests/assembly-fixtures', name);

async function pageState(page: Page) {
  return page.evaluate(async () => {
    await window.bendcoreAssembly!.idle();
    const s = window.bendcoreAssembly!.getState();
    return { status: s.status, error: s.error, state: s.state };
  });
}

const occurrences = async (page: Page) => (await pageState(page)).state?.occurrences.map((o) => o.name).sort();

async function downloadOf(page: Page, testId: string): Promise<{ name: string; bytes: Buffer; path: string }> {
  const [download] = await Promise.all([page.waitForEvent('download'), page.getByTestId(testId).click()]);
  const file = (await download.path())!;
  return { name: download.suggestedFilename(), bytes: fs.readFileSync(file), path: file };
}

test('pack and unpack, references, STEP file set, STEP by display state and glTF', async ({ page }, info) => {
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('insert-part-input').setInputFiles(fixture('block.json'));
  await expect.poll(async () => (await occurrences(page))?.length).toBe(1);
  await page.getByTestId('insert-part-input').setInputFiles(fixture('shaft.json'));
  await expect.poll(async () => (await occurrences(page))?.length).toBe(2);
  const names = await occurrences(page);

  await page.getByTestId('tab-project').click();
  await expect(page.getByTestId('project-panel')).toBeVisible();
  await page.getByTestId('project-gather').click();
  await expect(page.getByTestId('project-files').locator('tbody tr')).toHaveCount(3);
  const references = page.getByTestId('project-references').locator('tbody tr');
  await expect(references).toHaveCount(2);
  await expect(page.locator('[data-testid="project-references"] tr[data-missing="yes"]')).toHaveCount(0);

  await page.getByTestId('project-prefix').fill('N7_');
  await page.getByTestId('project-suffix').fill('-b');
  const zip = await downloadOf(page, 'project-pack');
  expect(zip.name).toMatch(/^N7_.*-b\.zip$/);
  expect(zip.bytes.subarray(0, 2).toString()).toBe('PK');
  expect(zip.bytes.includes(Buffer.from('N7_block-b.json'))).toBe(true);
  const archive = info.outputPath('project.zip');
  fs.writeFileSync(archive, zip.bytes);

  await page.getByTestId('assembly-new').click();
  await expect.poll(async () => (await occurrences(page))?.length).toBe(0);
  await page.getByTestId('project-unpack-input').setInputFiles(archive);
  await expect.poll(async () => occurrences(page)).toEqual(names);
  expect((await pageState(page)).error).toBeNull();
  await expect(page.locator('[data-testid="project-files"] tr[data-path="N7_shaft-b.json"]')).toBeVisible();

  const gltf = await downloadOf(page, 'project-gltf');
  const json = JSON.parse(gltf.bytes.toString());
  expect(json.nodes).toHaveLength(3);
  expect(json.meshes).toHaveLength(2);

  const downloads: Download[] = [];
  page.on('download', (d) => downloads.push(d));
  await page.getByTestId('project-step-set').click();
  await expect.poll(() => downloads.length).toBe(3);
  const set: string[] = [];
  for (const d of downloads) {
    const to = info.outputPath(d.suggestedFilename());
    await d.saveAs(to);
    set.push(to);
  }
  page.removeAllListeners('download');
  await page.getByTestId('assembly-new').click();
  await expect.poll(async () => (await occurrences(page))?.length).toBe(0);
  await page.getByTestId('project-step-set-input').setInputFiles(set);
  await expect.poll(async () => (await occurrences(page))?.length).toBe(2);

  await page.getByTestId('tab-display').click();
  await page.getByTestId('display-state-name').fill('Open');
  await page.getByTestId('display-state-add').click();
  await page.getByTestId('tab-project').click();
  await expect(page.getByTestId('project-display-state')).toHaveValue('Open');
  const step = await downloadOf(page, 'project-step-state');
  expect(step.bytes.toString()).toContain("PRESENTATION_LAYER_ASSIGNMENT('Open'");
});
