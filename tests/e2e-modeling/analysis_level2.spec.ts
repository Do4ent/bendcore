// Geometry analysis of a part (docs/modeling/ANALYSIS_LEVEL2.md, PART_LEVEL2_PLAN B6). A 60 x 40 x 20 block is
// built through the operation panels. The "Анализ / Анализ геометрии" commands open the panel: the draft
// classes of the faces for the pull +Z (4 vertical, 1 positive, 1 negative) are computed in the kernel and
// the colour map is drawn over the model; the thickness of the block is 20; the zebra is drawn by the
// viewport without a kernel call; the check lists the 12 edges shorter than 70 mm and a click on a row
// selects its edge. The check is saved, the file is written as version 19 and opened in a fresh page; the sketch
// width 60 -> 80 changes the saved result (12 -> 8 short edges); a wrong input shows the diagnosis.
import { expect, test, Page } from '@playwright/test';
import fs from 'fs';

interface SavedAnalysis {
  id: string;
  name: string;
  kind: string;
  dangling: boolean;
}
interface ModelerState {
  status: string;
  error: { code: string; message: string } | null;
  properties: { volume: number | null } | null;
  features: { id: string; type: string; state: string }[];
  elements: { faces: number[]; edges: number[] };
  savedAnalyses: SavedAnalysis[];
  analysisKind: string | null;
  analysisHighlight: { faces: number[]; edges: number[] } | null;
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

async function openPanel(page: Page, type: string) {
  await page.getByTestId(`add-${type}`).click();
  await expect(page.getByTestId('feature-panel')).toHaveAttribute('data-type', type);
}

async function previewAndOk(page: Page): Promise<string> {
  await page.getByTestId('panel-preview').click();
  await expect(page.getByTestId('panel-state')).toHaveAttribute('data-state', 'ok');
  const id = (await state(page)).features.at(-1)!.id;
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  return id;
}

async function block(page: Page): Promise<string> {
  await openPanel(page, 'Sketch');
  for (const [id, v] of Object.entries({ 'sketch-x': 0, 'sketch-y': 0, 'sketch-width': 60, 'sketch-height': 40 })) {
    await page.getByTestId(id).fill(String(v));
  }
  const sketch = await previewAndOk(page);
  await openPanel(page, 'Extrude');
  await page.getByTestId('param-distance').fill('20');
  await previewAndOk(page);
  await expect.poll(async () => (await state(page)).properties?.volume).toBeCloseTo(48000, 3);
  return sketch;
}

async function ready(page: Page) {
  await page.goto('/');
  await expect(page.getByTestId('modeling-status')).toHaveText('Ядро готово');
}

test('geometry analysis: draft, thickness, zebra, check with a click on a finding, saved analysis in the file', async ({ page }) => {
  await ready(page);
  const sketchId = await block(page);
  await page.getByTestId('ribbon-tab-analysis').click();
  const viewport = page.getByTestId('kernel-viewport');
  await expect(viewport).toHaveAttribute('data-analysis', 'none');

  // Draft for the pull +Z: four vertical sides, the top is positive (+90), the bottom negative (-90).
  await page.getByTestId('ribbon-analysis-draft').click();
  await expect(page.getByTestId('analysis-panel')).toHaveAttribute('data-kind', 'draft');
  await page.getByTestId('analysis-run').click();
  await expect(page.getByTestId('analysis-result')).toHaveAttribute('data-kind', 'draft');
  await expect(page.getByTestId('analysis-draft-vertical')).toHaveAttribute('data-count', '4');
  await expect(page.getByTestId('analysis-draft-positive')).toHaveAttribute('data-count', '1');
  await expect(page.getByTestId('analysis-draft-negative')).toHaveAttribute('data-count', '1');
  await expect(viewport).toHaveAttribute('data-analysis', 'map');
  expect(Number(await viewport.getAttribute('data-analysis-vertices'))).toBeGreaterThanOrEqual(24);
  // A click on a class highlights its faces in the viewport.
  await page.getByTestId('analysis-draft-vertical').getByRole('button').click();
  await expect.poll(async () => (await state(page)).analysisHighlight?.faces.length).toBe(4);
  expect((await state(page)).error).toBeNull();

  // Thickness of the block: the least is 20 (the height).
  await page.getByTestId('ribbon-analysis-thickness').click();
  await expect(page.getByTestId('analysis-panel')).toHaveAttribute('data-kind', 'thickness');
  await expect(page.getByTestId('analysis-result')).toHaveCount(0);
  await page.getByTestId('analysis-run').click();
  await expect(page.getByTestId('analysis-thickness-min')).toHaveText('20');
  await expect(page.getByTestId('analysis-thickness-max')).toHaveText('60');

  // Curvature of a block: the planes are zero everywhere; the map is drawn.
  await page.getByTestId('ribbon-analysis-curvature').click();
  await page.getByTestId('analysis-run').click();
  await expect(page.getByTestId('analysis-curvature-min')).toHaveText('0');
  await expect(page.getByTestId('analysis-curvature-max')).toHaveText('0');
  await expect(viewport).toHaveAttribute('data-analysis', 'map');

  // The comb of the straight edges has no curvature; the edges are listed, the comb is drawn as lines.
  await page.getByTestId('ribbon-analysis-comb').click();
  await page.getByTestId('analysis-run').click();
  await expect(page.getByTestId('analysis-result')).toHaveAttribute('data-kind', 'comb');
  await expect(page.getByTestId('analysis-comb-max')).toHaveText('0');
  await expect(viewport).toHaveAttribute('data-analysis', 'lines');

  // Undercut for the pull +Z: a block has none.
  await page.getByTestId('ribbon-analysis-undercut').click();
  await page.getByTestId('analysis-run').click();
  await expect(page.getByTestId('analysis-result')).toHaveAttribute('data-count', '0');

  // The block against its own result: the deviation is 0.
  const extrude = (await state(page)).features.find((f) => f.type === 'Extrude')!.id;
  await page.getByTestId('ribbon-analysis-compare').click();
  await page.getByTestId('analysis-run').click();
  await expect(page.getByTestId('analysis-error')).toBeVisible();
  await page.getByTestId('analysis-against').selectOption(`after:${extrude}`);
  await page.getByTestId('analysis-run').click();
  await expect(page.getByTestId('analysis-compare-max')).toHaveText('0');
  await expect(page.getByTestId('analysis-histogram')).toHaveAttribute('data-bins', '10');

  // Zebra needs no kernel call: the viewport switches to the stripes.
  await page.getByTestId('ribbon-analysis-zebra').click();
  await expect(viewport).toHaveAttribute('data-analysis', 'zebra');
  await page.getByTestId('analysis-zebra-mode').selectOption('isophote');
  await expect(viewport).toHaveAttribute('data-analysis', 'zebra');
  await page.getByTestId('ribbon-analysis-zebra').click();
  await expect(page.getByTestId('analysis-panel')).toHaveCount(0);
  await expect(viewport).toHaveAttribute('data-analysis', 'none');

  // Check: every edge of the block is shorter than 70 mm.
  await page.getByTestId('ribbon-analysis-check').click();
  await page.getByTestId('analysis-small-edge').fill('70');
  await page.getByTestId('analysis-gap').fill('0');
  await page.getByTestId('analysis-run').click();
  await expect(page.getByTestId('analysis-check-count')).toHaveAttribute('data-count', '12');
  await expect(page.getByTestId('analysis-check-valid')).toHaveText('Тело корректно по проверке BRepCheck');
  const rows = page.getByTestId('analysis-check-list').getByRole('listitem');
  await expect(rows).toHaveCount(12);
  await rows.first().getByRole('button').click();
  await expect.poll(async () => (await state(page)).analysisHighlight?.edges.length).toBe(1);

  // A wrong input is diagnosed before the kernel is asked.
  await page.getByTestId('analysis-small-edge').fill('abc');
  await page.getByTestId('analysis-run').click();
  await expect(page.getByTestId('analysis-error')).toBeVisible();
  await page.getByTestId('analysis-small-edge').fill('70');

  // Save the analysis: the file keeps it as version 19.
  await page.getByTestId('analysis-save-name').fill('Short edges');
  await page.getByTestId('analysis-save').click();
  await expect.poll(async () => (await state(page)).savedAnalyses.length).toBe(1);
  expect((await state(page)).savedAnalyses[0]).toMatchObject({ name: 'Short edges', kind: 'check', dangling: false });
  const download = page.waitForEvent('download');
  await page.getByTestId('doc-save').click();
  const file = await (await download).path();
  const json = JSON.parse(fs.readFileSync(file!, 'utf8'));
  expect(json.version).toBe(19);
  expect(json.analyses).toHaveLength(1);
  expect(json.analyses[0]).toMatchObject({ name: 'Short edges', kind: 'check' });

  // A fresh page opens the file and shows the saved analysis.
  await ready(page);
  await page.getByTestId('doc-open').setInputFiles(file!);
  await expect.poll(async () => (await state(page)).savedAnalyses.length).toBe(1);
  await page.getByTestId('ribbon-tab-analysis').click();
  await page.getByTestId('ribbon-analysis-draft').click();
  await page.getByTestId('analysis-saved-show').click();
  await expect(page.getByTestId('analysis-panel')).toHaveAttribute('data-kind', 'check');
  await expect(page.getByTestId('analysis-check-count')).toHaveAttribute('data-count', '12');

  // The sketch width 60 -> 80: the four edges of 80 mm are no longer short.
  await page.getByTestId('analysis-close').click();
  await page.getByTestId(`tree-menu-${sketchId}`).click();
  await page.getByTestId('action-edit').click();
  const widthField = page.locator('[data-testid^="dim-c"]').first();
  await expect(widthField).toHaveValue('60');
  await widthField.fill('80');
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  await expect.poll(async () => (await state(page)).properties?.volume).toBeCloseTo(80 * 40 * 20, 3);
  await page.getByTestId('ribbon-analysis-check').click();
  await page.getByTestId('analysis-saved-show').click();
  await expect(page.getByTestId('analysis-check-count')).toHaveAttribute('data-count', '8');
  expect((await state(page)).error).toBeNull();

  // Undo removes nothing of the model but the saved analysis can be deleted and comes back with undo.
  await page.getByTestId('analysis-saved-remove').click();
  await expect.poll(async () => (await state(page)).savedAnalyses.length).toBe(0);
  await page.getByTestId('undo').click();
  await expect.poll(async () => (await state(page)).savedAnalyses.length).toBe(1);
});
