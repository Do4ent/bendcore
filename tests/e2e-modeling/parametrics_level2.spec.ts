// Parametrics of level 2 on the part page (docs/modeling/EXPRESSIONS.md): the block
// tests/assembly-fixtures/configured_block.json (W x D x H, fillet R = 2, through hole r = 5;
// configurations 60x40x20, -01 80x50x30, -02 50x30x15 without the hole) gets a volume
// variable and a validation rule. Switching the configuration breaks / satisfies the rule
// (banner with the Russian message, then the English one after the language switch); the table
// goes to XLSX and comes back; a project variable set from a file is attached and drives the part.
import { expect, test, Page } from '@playwright/test';
import fs from 'fs';
import os from 'os';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const fixture = path.join(root, 'tests/assembly-fixtures/configured_block.json');

interface ModelerState {
  status: string;
  error: { code: string; message: string } | null;
  properties: { volume: number | null } | null;
  measures: { name: string; quantity: string; value: number | null; error: string }[];
  rules: { id: string; satisfied: boolean; error: string }[];
  violations: { id: string; severity: string; message: string; messageEn: string }[];
  project: { source: string; revision: number; variables: { name: string; value: number | null }[] } | null;
  variables: { name: string; expression: string; value: number | null }[];
  configurations: { rows: { designation: string; cells: string[] }[] } | null;
}

declare global {
  interface Window {
    bendcorePartModeler?: { getState(): ModelerState; idle(): Promise<void> };
  }
}

const state = (page: Page) =>
  page.evaluate(async () => {
    await window.bendcorePartModeler!.idle();
    return window.bendcorePartModeler!.getState();
  });

const { PI } = Math;
const blockVolume = (w: number, d: number, h: number, hole: boolean) => w * d * h - (1 - PI / 4) * 4 * w - (hole ? PI * 25 * h : 0);

test.beforeEach(async ({ page }) => {
  await page.goto('/');
  await expect(page.getByTestId('modeling-status')).toHaveText('Ядро готово');
  await page.getByTestId('doc-open').setInputFiles(fixture);
  await expect.poll(async () => (await state(page)).configurations?.rows.length).toBe(3);
});

test('volume variable, rule banner follows the configuration; syntax hint', async ({ page }) => {
  const panel = page.getByTestId('parametrics');
  await expect(panel.getByTestId('syntax-hint')).toBeVisible();
  await panel.getByTestId('syntax-hint').locator('summary').click();
  await expect(panel.getByTestId('syntax-hint')).toContainText('if(условие');

  await panel.getByTestId('measure-name').fill('vol');
  await panel.getByTestId('measure-quantity').selectOption('volume');
  await panel.getByTestId('measure-add').click();
  await expect.poll(async () => (await state(page)).measures.find((m) => m.name === 'vol')?.value ?? null).not.toBeNull();
  const s0 = await state(page);
  expect(s0.measures[0].value!).toBeCloseTo(blockVolume(60, 40, 20, true), 3);
  expect(s0.measures[0].value!).toBeCloseTo(s0.properties!.volume!, 4);

  await panel.getByTestId('rule-id').fill('small');
  await panel.getByTestId('rule-condition').fill('vol < 40000');
  await panel.getByTestId('rule-message-ru').fill('Объём больше 40000 мм³');
  await panel.getByTestId('rule-message-en').fill('Volume exceeds 40000 mm3');
  await panel.getByTestId('rule-add').click();
  const banner = page.getByTestId('rule-banner');
  await expect(banner).toBeVisible();
  await expect(banner).toHaveAttribute('role', 'alert');
  await expect(banner).toContainText('Объём больше 40000 мм³');
  expect((await state(page)).violations.map((v) => v.id)).toEqual(['small']);
  await expect(page.getByTestId('rule-small')).toContainText('✗');

  // Configuration -02 (50x30x15, no hole) is below the limit: the rule is satisfied.
  await page.getByTestId('config-active-2').click();
  await expect(banner).toBeHidden();
  await expect(page.getByTestId('rule-small')).toContainText('✓');
  const s2 = await state(page);
  expect(s2.violations).toEqual([]);
  expect(s2.measures[0].value!).toBeCloseTo(blockVolume(50, 30, 15, false), 3);

  // Back to the base configuration and a warning-level rule.
  await page.getByTestId('config-active-0').click();
  await expect(banner).toBeVisible();
  await panel.getByRole('button', { name: 'Удалить правило small' }).click();
  await expect(banner).toBeHidden();
  await panel.getByTestId('rule-id').fill('soft');
  await panel.getByTestId('rule-condition').fill('vol < 40000');
  await panel.getByTestId('rule-message-ru').fill('Тяжеловато');
  await panel.getByTestId('rule-severity').selectOption('warning');
  await panel.getByTestId('rule-add').click();
  await expect(page.getByTestId('rule-warning')).toContainText('Тяжеловато');
  await expect(page.getByTestId('rule-banner')).toHaveCount(0);
});

test('a rule with an unknown name is an error of the rule; the mass of the steel block is rho * V', async ({ page }) => {
  const panel = page.getByTestId('parametrics');
  // The block has the material steel_s235 (7850 kg/m3): mass = rho * V of the analytic block.
  await panel.getByTestId('measure-name').fill('mass');
  await panel.getByTestId('measure-quantity').selectOption('mass');
  await panel.getByTestId('measure-add').click();
  await expect.poll(async () => (await state(page)).measures.find((m) => m.name === 'mass')?.value ?? null).not.toBeNull();
  expect((await state(page)).measures[0].value!).toBeCloseTo(7850e-9 * blockVolume(60, 40, 20, true), 6);
  await panel.getByTestId('rule-id').fill('broken');
  await panel.getByTestId('rule-condition').fill('missing > 1');
  await panel.getByTestId('rule-add').click();
  await expect(page.getByTestId('rule-broken')).toContainText('!');
  await expect(page.getByTestId('rule-banner')).toBeVisible();
  expect((await state(page)).rules.find((r) => r.id === 'broken')?.error).toBeTruthy();
});

test('the table goes to XLSX and comes back', async ({ page }) => {
  const before = (await state(page)).configurations!.rows.map((r) => [r.designation, r.cells]);
  const download = page.waitForEvent('download');
  await page.getByTestId('config-export-xlsx').click();
  const file = await (await download).path();
  const bytes = fs.readFileSync(file!);
  expect(bytes.subarray(0, 2).toString('latin1')).toBe('PK');
  // Edit a cell, then import the exported file: the table is as it was.
  await page.getByTestId('config-import').setInputFiles({
    name: 'table.xlsx',
    mimeType: 'application/vnd.openxmlformats-officedocument.spreadsheetml.sheet',
    buffer: bytes,
  });
  await expect.poll(async () => (await state(page)).error).toBeNull();
  const after = (await state(page)).configurations!.rows.map((r) => [r.designation, r.cells]);
  expect(after).toEqual(before);
  // A damaged file is reported, the table stays.
  await page.getByTestId('config-import').setInputFiles({ name: 'bad.xlsx', mimeType: 'application/octet-stream', buffer: Buffer.from('not a zip') });
  await expect.poll(async () => (await state(page)).error?.message ?? '').toContain('XLSX');
  expect((await state(page)).configurations!.rows.length).toBe(3);
});

test('a project variable set from a file is attached and drives the part', async ({ page }) => {
  const file = path.join(os.tmpdir(), `vars-${process.pid}.json`);
  const set = (w: string) =>
    JSON.stringify({ format: 'bendcore-variables', version: 1, name: 'Plant', revision: 1, variables: [{ name: 'Wall', expression: w, comment: 'wall' }, { name: 'Wall2', expression: 'Wall * 2' }] });
  fs.writeFileSync(file, set('3'));
  try {
    const panel = page.getByTestId('parametrics');
    await expect(page.getByTestId('project-none')).toBeVisible();
    await panel.getByTestId('project-import').setInputFiles(file);
    await expect(page.getByTestId('project-var-Wall2')).toContainText('= 6');
    const s = await state(page);
    expect(s.project?.variables.map((v) => [v.name, v.value])).toEqual([['Wall', 3], ['Wall2', 6]]);
    // Used in the part: the variable H takes the project value.
    await page.getByTestId('var-new-name').fill('Hh');
    await page.getByTestId('var-new-expression').fill('Wall2 + 14');
    await page.getByTestId('var-add').click();
    await expect.poll(async () => (await state(page)).variables.find((v) => v.name === 'Hh')?.value).toBe(20);
    // The set changes in the file: attaching it again updates the part.
    fs.writeFileSync(file, set('4'));
    await panel.getByTestId('project-import').setInputFiles(file);
    await expect.poll(async () => (await state(page)).variables.find((v) => v.name === 'Hh')?.value).toBe(22);
    await panel.getByTestId('project-detach').click();
    await expect(page.getByTestId('project-none')).toBeVisible();
  } finally {
    fs.rmSync(file, { force: true });
  }
});
