// Exchange of level 2 in the page (stage D3; docs/assembly/EXCHANGE.md): the project files and
// references, pack and go with a prefix and unpack back, the STEP file set with external
// references, STEP by display state and the instanced glTF.
import { expect, test } from '@playwright/test';
import type { Download, Page } from '@playwright/test';
import fs from 'fs';
import { execFileSync } from 'child_process';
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

// ---------------------------------------------------------------- project folder (F9, question 44)

/**
 * A folder handle in the page: files of the in-memory map `window.__folderFiles` (path -> text), the
 * writes and removals are logged in `window.__folderLog`. The real dialog of the browser is not driven
 * in headless runs, so the picker returns this handle.
 */
const FAKE_PICKER = `
  window.__folderFiles = window.__folderFiles || {};
  window.__folderLog = { writes: [], removed: [] };
  function entryOf(prefix, name, files) {
    const path = prefix + name;
    return {
      kind: 'file', name,
      async getFile() {
        const text = files[path];
        return { name, text: async () => text, arrayBuffer: async () => new TextEncoder().encode(text).buffer };
      },
      async createWritable() {
        return { async write(data) { files[path] = typeof data === 'string' ? data : new TextDecoder().decode(data); window.__folderLog.writes.push(path); }, async close() {} };
      },
    };
  }
  function directoryOf(name, prefix, files) {
    return {
      kind: 'directory', name,
      async *values() {
        const seen = new Set();
        for (const path of Object.keys(files)) {
          if (!path.startsWith(prefix)) continue;
          const rest = path.slice(prefix.length);
          const slash = rest.indexOf('/');
          if (slash < 0) yield entryOf(prefix, rest, files);
          else if (!seen.has(rest.slice(0, slash))) { seen.add(rest.slice(0, slash)); yield directoryOf(rest.slice(0, slash), prefix + rest.slice(0, slash) + '/', files); }
        }
      },
      async getDirectoryHandle(child) { return directoryOf(child, prefix + child + '/', files); },
      async getFileHandle(child) { return entryOf(prefix, child, files); },
      async removeEntry(child) { delete files[prefix + child]; window.__folderLog.removed.push(prefix + child); },
      async queryPermission() { return 'granted'; },
      async requestPermission() { return 'granted'; },
    };
  }
  window.showDirectoryPicker = async () => directoryOf('project', '', window.__folderFiles);
`;

/** The files of a ZIP (stored or deflated), read with Python's zipfile. */
function unzip(archive: string): Record<string, string> {
  const script = 'import sys, json, zipfile\nz = zipfile.ZipFile(sys.argv[1])\nprint(json.dumps({n: z.read(n).decode("utf-8") for n in z.namelist()}))';
  return JSON.parse(execFileSync('python3', ['-I', '-c', script, archive], { encoding: 'utf8', maxBuffer: 1 << 28 }));
}

test('project folder: open, rename a part, write exactly the two changed files, old file removed only after confirmation', async ({ page }, info) => {
  await page.addInitScript(FAKE_PICKER);
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('insert-part-input').setInputFiles(fixture('block.json'));
  await expect.poll(async () => (await occurrences(page))?.length).toBe(1);
  await page.getByTestId('insert-part-input').setInputFiles(fixture('shaft.json'));
  await expect.poll(async () => (await occurrences(page))?.length).toBe(2);
  const names = await occurrences(page);
  await page.getByTestId('tab-project').click();
  await page.getByTestId('project-gather').click();
  const zip = await downloadOf(page, 'project-pack');
  const files = unzip(zip.path);
  expect(Object.keys(files)).toEqual(expect.arrayContaining(['block.json', 'shaft.json']));
  expect(Object.keys(files).filter((p) => p.endsWith('.bcasm.json'))).toHaveLength(1);

  // The folder is on the page; the assembly is emptied and reopened from the folder.
  await page.evaluate((f) => { (window as unknown as { __folderFiles: Record<string, string> }).__folderFiles = f; }, files);
  await page.getByTestId('assembly-new').click();
  await expect.poll(async () => (await occurrences(page))?.length).toBe(0);
  await page.getByTestId('tab-project').click();
  await page.getByTestId('project-open-folder').click();
  await expect.poll(async () => occurrences(page)).toEqual(names);
  expect((await pageState(page)).error).toBeNull();
  await expect(page.getByTestId('project-folder-name')).toContainText('project');
  await expect(page.getByTestId('project-write-folder')).toBeDisabled();

  // Rename the part file: the new file and the assembly (with the new reference) are the changed ones.
  const row = page.locator('[data-testid="project-files"] tr[data-path="block.json"]');
  await row.locator('input').fill('plate.json');
  await row.getByRole('button').click();
  await expect(page.getByTestId('project-write-folder')).toBeEnabled();
  await page.getByTestId('project-write-folder').click();
  await expect.poll(async () => page.evaluate(() => (window as unknown as { __folderLog: { writes: string[] } }).__folderLog.writes.length)).toBe(2);
  const log = await page.evaluate(() => (window as unknown as { __folderLog: { writes: string[]; removed: string[] } }).__folderLog);
  expect([...log.writes].sort()).toEqual(['plate.json', Object.keys(files).find((p) => p.endsWith('.bcasm.json'))!].sort());
  const folder = await page.evaluate(() => (window as unknown as { __folderFiles: Record<string, string> }).__folderFiles);
  expect(folder['plate.json']).toBe(files['block.json']);
  expect(folder[Object.keys(files).find((p) => p.endsWith('.bcasm.json'))!]).toContain('plate.json');
  // The old file is still there and is only offered for removal.
  expect(folder['block.json']).toBeDefined();
  expect(log.removed).toEqual([]);
  await expect(page.getByTestId('project-obsolete')).toContainText('block.json');
  await page.getByTestId('project-obsolete-ask').click();
  await page.getByTestId('project-obsolete-keep').click();
  expect(await page.evaluate(() => (window as unknown as { __folderFiles: Record<string, string> }).__folderFiles['block.json'])).toBeDefined();
  await page.getByTestId('project-obsolete-ask').click();
  await page.getByTestId('project-obsolete-confirm').click();
  await expect.poll(async () => page.evaluate(() => (window as unknown as { __folderLog: { removed: string[] } }).__folderLog.removed)).toEqual(['block.json']);
  await expect(page.getByTestId('project-obsolete')).toHaveCount(0);
  info.annotations.push({ type: 'note', description: 'the real folder dialog is not driven in headless runs' });
});

test('project folder: without showDirectoryPicker there are no folder buttons and the file path stays', async ({ page }) => {
  await page.addInitScript('delete window.showDirectoryPicker;');
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('tab-project').click();
  await expect(page.getByTestId('project-panel')).toBeVisible();
  await expect(page.getByTestId('project-open-folder')).toHaveCount(0);
  await expect(page.getByTestId('project-write-folder')).toHaveCount(0);
  await expect(page.getByTestId('project-folder-input')).toHaveCount(1);
  await expect(page.getByTestId('project-files-input')).toHaveCount(1);
});

// ---------------------------------------------------------------- PMI in the STEP set (F9, question 45)

test('STEP file set with PMI: nominal dimensions of the saved measurements are written and read back', async ({ page }, info) => {
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  // plate_pmi.json: 80 x 60 x 20 plate with a bore of diameter 12 and two saved measurements.
  await page.getByTestId('insert-part-input').setInputFiles(fixture('plate_pmi.json'));
  await expect.poll(async () => (await occurrences(page))?.length).toBe(1);
  await page.getByTestId('tab-project').click();

  const downloads: Download[] = [];
  page.on('download', (d) => downloads.push(d));
  await page.getByTestId('project-step-set-pmi').check();
  await page.getByTestId('project-step-set').click();
  await expect.poll(() => downloads.length).toBe(2);  // the main file and the plate
  const set: string[] = [];
  const texts: string[] = [];
  for (const d of downloads) {
    const to = info.outputPath(d.suggestedFilename());
    await d.saveAs(to);
    set.push(to);
    texts.push(fs.readFileSync(to, 'utf8'));
  }
  page.removeAllListeners('download');
  expect(texts.filter((t) => /DIMENSIONAL_(LOCATION|SIZE)/.test(t))).toHaveLength(1);

  await page.getByTestId('assembly-new').click();
  await expect.poll(async () => (await occurrences(page))?.length).toBe(0);
  await page.getByTestId('tab-project').click();
  await page.getByTestId('project-step-set-input').setInputFiles(set);
  await expect.poll(async () => (await occurrences(page))?.length).toBe(1);
  expect((await pageState(page)).error).toBeNull();
  const rows = page.locator('[data-testid="project-imported-dimensions"] tr');
  await expect(rows).toHaveCount(2);
  await expect(page.locator('[data-testid="project-imported-dimensions"] tr[data-type="distance"]')).toContainText('80');
  await expect(page.locator('[data-testid="project-imported-dimensions"] tr[data-type="diameter"]')).toContainText('12');

  // Without the option no dimension is written.
  await page.getByTestId('assembly-new').click();
  await expect.poll(async () => (await occurrences(page))?.length).toBe(0);
  await page.getByTestId('insert-part-input').setInputFiles(fixture('plate_pmi.json'));
  await expect.poll(async () => (await occurrences(page))?.length).toBe(1);
  await page.getByTestId('tab-project').click();
  const plain: Download[] = [];
  page.on('download', (d) => plain.push(d));
  await page.getByTestId('project-step-set-pmi').uncheck();
  await page.getByTestId('project-step-set').click();
  await expect.poll(() => plain.length).toBe(2);
  for (const d of plain) expect(fs.readFileSync((await d.path())!, 'utf8')).not.toContain('DIMENSIONAL_');
  page.removeAllListeners('download');
});
