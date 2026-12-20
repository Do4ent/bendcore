// Loft of level 2 and the boundary operation in the part modeling page (PART_LEVEL2_PLAN B3,
// docs/modeling/LOFT_BOUNDARY.md): the fields follow the choices (guides, end conditions, curve
// continuity), a condition that needs a face names it, the table of matched vertices twists the
// prism (volume a^2 h 2/3), the boundary surface from four lines has the area of the rectangle and no
// volume, a solid from an open surface is a diagnosed error.
import { expect, test, Page } from '@playwright/test';

interface ModelerState {
  features: { id: string; type: string; state: string; messages: string[] }[];
  properties: { volume: number | null; area: number | null; counts: { solids: number; faces: number } } | null;
  panel: { activeSlot: string | null; featureId?: string } | null;
}
declare global {
  interface Window {
    bendcorePartModeler?: {
      getState(): ModelerState;
      idle(): Promise<void>;
    };
  }
}

const state = (page: Page) =>
  page.evaluate(async () => {
    await window.bendcorePartModeler!.idle();
    return window.bendcorePartModeler!.getState();
  });

async function expectVolume(page: Page, expected: number, rel: number) {
  await expect
    .poll(async () => {
      const v = (await state(page)).properties?.volume;
      return v === null || v === undefined ? Infinity : Math.abs(v - expected) / expected;
    })
    .toBeLessThan(rel);
}

async function openPanel(page: Page, type: string) {
  await page.getByTestId(`add-${type}`).click();
  await expect(page.getByTestId('feature-panel')).toHaveAttribute('data-type', type);
}

async function previewAndOk(page: Page): Promise<string> {
  await page.getByTestId('panel-preview').click();
  await expect(page.getByTestId('panel-state')).toHaveAttribute('data-state', 'ok');
  const id = (await state(page)).panel!.featureId!;
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  return id;
}

async function rectSketch(page: Page, w: number, h: number, offset = 0): Promise<string> {
  await openPanel(page, 'Sketch');
  await page.getByTestId('sketch-width').fill(String(w));
  await page.getByTestId('sketch-height').fill(String(h));
  await page.getByTestId('param-offset').fill(String(offset));
  return previewAndOk(page);
}

async function pathSketch(page: Page, points: string): Promise<string> {
  await openPanel(page, 'Sketch');
  await page.getByTestId('sketch-kind').selectOption('path');
  await page.getByTestId('sketch-path').fill(points);
  return previewAndOk(page);
}

test.beforeEach(async ({ page }) => {
  await page.goto('/');
  await expect(page.getByTestId('modeling-status')).toHaveText('Ядро готово');
});

test('loft: fields follow guides and end conditions; the table of vertices twists the prism', async ({ page }) => {
  const a = 30;
  const h = 40;
  const s1 = await rectSketch(page, a, a);
  const s2 = await rectSketch(page, a, a, h);
  await openPanel(page, 'Loft');
  await page.getByTestId('link-section1').selectOption(s1);
  await page.getByTestId('link-section2').selectOption(s2);
  await page.getByTestId('option-surface').selectOption('ruled');
  // Guides come from sketches by default; the edge slots, weights and faces are hidden.
  await expect(page.getByTestId('link-guide1')).toBeVisible();
  for (const id of ['slot-guideEdges1', 'param-startWeight', 'slot-startSupport', 'link-centerSketch']) {
    await expect(page.getByTestId(id)).toHaveCount(0);
  }
  await page.getByTestId('option-guides').selectOption('edges');
  await expect(page.getByTestId('slot-guideEdges1')).toBeVisible();
  await expect(page.getByTestId('link-guide1')).toHaveCount(0);
  await page.getByTestId('option-guides').selectOption('sketch');
  await page.getByTestId('option-centerline').selectOption('sketch');
  await expect(page.getByTestId('link-centerSketch')).toBeVisible();
  await expect(page.getByTestId('panel-missing')).toBeVisible();
  await page.getByTestId('option-centerline').selectOption('none');
  // A tangent condition asks for a face and a weight; a normal condition only for the weight.
  await page.getByTestId('option-startCondition').selectOption('tangentFace');
  await expect(page.getByTestId('slot-startSupport')).toBeVisible();
  await expect(page.getByTestId('param-startWeight')).toBeVisible();
  await expect(page.getByTestId('panel-missing')).toBeVisible();
  await page.getByTestId('option-startCondition').selectOption('normal');
  await expect(page.getByTestId('slot-startSupport')).toHaveCount(0);
  await page.getByTestId('option-startCondition').selectOption('none');
  await expect(page.getByTestId('param-startWeight')).toHaveCount(0);
  await expect(page.getByTestId('panel-missing')).toHaveCount(0);

  // Matched vertices: the second contour is shifted by one vertex, a quarter turn.
  await expect(page.getByTestId('table-sync')).toBeVisible();
  const rows: [string, string][] = [['1', '1'], ['1', '2'], ['1', '3'], ['1', '4'], ['2', '2'], ['2', '3'], ['2', '4'], ['2', '1']];
  for (let r = 0; r < rows.length; ++r) {
    await page.getByTestId('table-sync-addrow').click();
    await page.getByTestId(`cell-sync-${r}-section`).fill(rows[r][0]);
    await page.getByTestId(`cell-sync-${r}-vertex`).fill(rows[r][1]);
  }
  await previewAndOk(page);
  await expectVolume(page, (a * a * h * 2) / 3, 1e-5);
});

test('boundary: four lines give a free face with the area of the rectangle; a solid from it is an error', async ({ page }) => {
  const w = 30;
  const d = 20;
  const A = await pathSketch(page, `0; 0\n${w}; 0`);
  const B = await pathSketch(page, `0; ${d}\n${w}; ${d}`);
  const C = await pathSketch(page, `0; 0\n0; ${d}`);
  const D = await pathSketch(page, `${w}; 0\n${w}; ${d}`);
  await openPanel(page, 'Boundary');
  const links: [string, string][] = [['curve1', A], ['curve2', B], ['curve3', C], ['curve4', D]];
  for (const [slot, id] of links) await page.getByTestId(`link-${slot}`).selectOption(id);
  await page.getByTestId('option-curve3Direction').selectOption('2');
  await page.getByTestId('option-curve4Direction').selectOption('2');
  // A tangency condition asks for its face.
  await expect(page.getByTestId('slot-curve1Face')).toHaveCount(0);
  await page.getByTestId('option-curve1Continuity').selectOption('G1');
  await expect(page.getByTestId('slot-curve1Face')).toBeVisible();
  await expect(page.getByTestId('panel-missing')).toBeVisible();
  await page.getByTestId('option-curve1Continuity').selectOption('G0');
  await expect(page.getByTestId('panel-missing')).toHaveCount(0);
  const id = await previewAndOk(page);
  const s = await state(page);
  expect(s.properties!.counts.solids).toBe(0);
  expect(s.properties!.counts.faces).toBe(1);
  expect(s.properties!.volume).toBeNull();
  expect(Math.abs(s.properties!.area! - w * d) / (w * d)).toBeLessThan(1e-9);

  // A solid needs a closed surface: the node is an error that says so.
  await page.getByTestId(`tree-menu-${id}`).click();
  await page.getByTestId('action-edit').click();
  await page.getByTestId('option-result').selectOption('solid');
  await page.getByTestId('panel-preview').click();
  await expect(page.getByTestId('panel-state')).toHaveAttribute('data-state', 'error');
  await expect(page.getByTestId('panel-state')).toContainText(/замкнут|closed/i);
  await page.getByTestId('panel-cancel').click();
});
