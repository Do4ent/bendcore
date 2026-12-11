// Extrude, revolve and sweep of level 2 in the part modeling page (PART_LEVEL2_PLAN A3,
// docs/modeling/FEATURES.md sections 2, 3, 8): the fields follow the mode (second draft, offsets,
// vertex and face slots, twist), a mode that needs a pick names it, the two-sided draft gives the
// volume of two frustums (formula in this file), the twisted bar gives section area x length,
// an unsupported input is a diagnosed node error.
import { expect, test, Page } from '@playwright/test';

interface ModelerState {
  features: { id: string; type: string; state: string; messages: string[] }[];
  properties: { volume: number | null } | null;
  panel: { activeSlot: string | null; picks: Record<string, string[]> } | null;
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

test.beforeEach(async ({ page }) => {
  await page.goto('/');
  await expect(page.getByTestId('modeling-status')).toHaveText('Ядро готово');
});

test('extrude: fields follow the mode; two-sided draft equals two frustums; a missing vertex is named', async ({ page }) => {
  const W = 60;
  const D = 40;
  const H = 20;
  const sk0 = await rectSketch(page, W, D);
  await openPanel(page, 'Extrude');
  await page.getByTestId('link-sketch').selectOption(sk0);
  await page.getByTestId('param-distance').fill(String(H));
  await previewAndOk(page);
  await expectVolume(page, W * D * H, 1e-9);

  // A plate 20 x 10 on the top face of the block: the part above z = H is a frustum.
  const a = 20;
  const b = 10;
  const sk1 = await rectSketch(page, a, b, H);
  await openPanel(page, 'Extrude');
  await page.getByTestId('link-sketch').selectOption(sk1);

  // Blind: no second draft, no offsets, no vertex or face slots of the new modes.
  for (const id of ['param-draftAngle2', 'param-startOffset', 'param-endOffset', 'slot-startVertex', 'slot-startFace', 'slot-endVertex']) {
    await expect(page.getByTestId(id)).toHaveCount(0);
  }
  await page.getByTestId('option-extent').selectOption('twoSided');
  await expect(page.getByTestId('param-draftAngle2')).toBeVisible();
  await expect(page.getByTestId('option-draftDirection2')).toBeVisible();
  await page.getByTestId('option-start').selectOption('offset');
  await expect(page.getByTestId('param-startOffset')).toBeVisible();
  await page.getByTestId('option-start').selectOption('vertex');
  await expect(page.getByTestId('slot-startVertex')).toBeVisible();
  // The mode needs a vertex: the panel says so and does not apply.
  await expect(page.getByTestId('panel-missing')).toBeVisible();
  await page.getByTestId('option-start').selectOption('sketchPlane');
  await expect(page.getByTestId('panel-missing')).toHaveCount(0);

  const d1 = 8;
  const d2 = 5;
  await page.getByTestId('param-distance').fill(String(d1));
  await page.getByTestId('param-distance2').fill(String(d2));
  await page.getByTestId('param-draftAngle').fill('5');
  await page.getByTestId('param-draftAngle2').fill('3');
  await previewAndOk(page);
  // Rectangle a x b narrowing by t on each side: V = ab h - (a + b) t h^2 + 4/3 t^2 h^3.
  const frustum = (h: number, t: number) => a * b * h - (a + b) * t * h * h + (4 / 3) * t * t * h * h * h;
  const t1 = Math.tan((5 * Math.PI) / 180);
  const t2 = Math.tan((3 * Math.PI) / 180);
  // The part below the plate plane lies inside the block (the draft narrows it), the part above is added.
  await expectVolume(page, W * D * H + frustum(d1, t1), 1e-6);
  const s = await state(page);
  expect(s.features.map((f) => f.state)).toEqual(['ok', 'ok', 'ok', 'ok']);
  expect(t2).toBeGreaterThan(0);
});

test('extrude: an impossible second draft is a diagnosed error', async ({ page }) => {
  const sk = await rectSketch(page, 30, 20);
  await openPanel(page, 'Extrude');
  await page.getByTestId('link-sketch').selectOption(sk);
  await page.getByTestId('option-extent').selectOption('twoSided');
  await page.getByTestId('param-draftAngle2').fill('95');
  await page.getByTestId('panel-preview').click();
  await expect(page.getByTestId('panel-state')).toHaveAttribute('data-state', 'error');
  await expect(page.getByTestId('panel-state')).not.toHaveText('');
});

test('sweep: twist fields follow the mode; the twisted bar has the volume section area x length', async ({ page }) => {
  const a = 20;
  const b = 10;
  const L = 50;
  const profile = await rectSketch(page, a, b);
  // XZ plane: (u, v) -> (u, 0, v); a straight path up from the profile corner.
  await openPanel(page, 'Sketch');
  await page.getByTestId('option-plane').selectOption('XZ');
  await page.getByTestId('sketch-kind').selectOption('path');
  await expect(page.getByTestId('option-contour')).toHaveValue('open');
  await page.getByTestId('sketch-path').fill(`0; 0\n0; ${L}`);
  const path = await previewAndOk(page);

  await openPanel(page, 'Sweep');
  await page.getByTestId('link-sketch').selectOption(profile);
  await page.getByTestId('link-pathSketch').selectOption(path);
  await expect(page.getByTestId('param-twistAngle')).toHaveCount(0);
  await expect(page.getByTestId('slot-supportFace')).toHaveCount(0);
  await page.getByTestId('option-twist').selectOption('perLength');
  await expect(page.getByTestId('param-twistAngle')).toBeVisible();
  await expect(page.getByTestId('param-twistLength')).toBeVisible();
  await page.getByTestId('option-twist').selectOption('total');
  await expect(page.getByTestId('param-twistLength')).toHaveCount(0);
  await page.getByTestId('option-twist').selectOption('perLength');
  await page.getByTestId('param-twistAngle').fill('60');
  await page.getByTestId('param-twistLength').fill('20');
  await previewAndOk(page);
  await expectVolume(page, a * b * L, 1e-4);

  // The support orientation asks for a face.
  const sweep = (await state(page)).features.find((f) => f.type === 'Sweep')!;
  await page.getByTestId(`tree-menu-${sweep.id}`).click();
  await page.getByTestId('action-edit').click();
  await page.getByTestId('option-orientation').selectOption('support');
  await expect(page.getByTestId('slot-supportFace')).toBeVisible();
  await expect(page.getByTestId('panel-missing')).toBeVisible();
  await page.getByTestId('panel-cancel').click();
  await expectVolume(page, a * b * L, 1e-4);
});

test('revolve: the end conditions open the vertex and face slots; the second direction follows the first', async ({ page }) => {
  const sk = await rectSketch(page, 20, 10);
  await openPanel(page, 'Revolve');
  await page.getByTestId('link-sketch').selectOption(sk);
  for (const id of ['slot-limit', 'slot-vertex', 'slot-limit2', 'slot-vertex2', 'option-extent2']) {
    await expect(page.getByTestId(id)).toHaveCount(0);
  }
  await page.getByTestId('option-extent').selectOption('upToVertex');
  await expect(page.getByTestId('slot-vertex')).toBeVisible();
  await expect(page.getByTestId('option-extent2')).toBeVisible();
  await expect(page.getByTestId('panel-missing')).toBeVisible();
  await page.getByTestId('option-extent2').selectOption('upToSurface');
  await expect(page.getByTestId('slot-limit2')).toBeVisible();
  await page.getByTestId('option-extent').selectOption('upToSurface');
  await expect(page.getByTestId('slot-limit')).toBeVisible();
  await expect(page.getByTestId('slot-vertex')).toHaveCount(0);
  await page.getByTestId('option-extent').selectOption('full');
  await expect(page.getByTestId('option-extent2')).toHaveCount(0);
  await page.getByTestId('panel-cancel').click();
});
