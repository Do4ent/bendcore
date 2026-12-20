// Fillet, chamfer and shell of level 2 in the part modeling page (PART_LEVEL2_PLAN A2,
// docs/modeling/FEATURES.md section 5.1): fields follow the mode, the picked edge gives a
// variable-radius fillet whose volume equals the integral of (1 - pi/4) r(t)^2 over the edge
// (computed here by Simpson's rule), the tangent chain button extends the selection, a missing
// pick is shown, an impossible radius is a diagnosed node error.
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
      worldToClient(x: number, y: number, z: number): { x: number; y: number };
    };
  }
}

const state = (page: Page) =>
  page.evaluate(async () => {
    await window.bendcorePartModeler!.idle();
    return window.bendcorePartModeler!.getState();
  });

function simpson(f: (t: number) => number, lo: number, hi: number, n = 2000) {
  let s = f(lo) + f(hi);
  for (let i = 1; i < n; i++) s += (i % 2 ? 4 : 2) * f(lo + ((hi - lo) * i) / n);
  return (s * (hi - lo)) / (3 * n);
}

async function expectVolumeNear(page: Page, expected: number, rel: number) {
  await expect
    .poll(async () => {
      const v = (await state(page)).properties?.volume;
      return v === null || v === undefined ? Infinity : Math.abs(v - expected) / expected;
    })
    .toBeLessThan(rel);
}

async function buildBlock(page: Page, W: number, D: number, H: number) {
  await page.getByTestId('add-Sketch').click();
  await page.getByTestId('sketch-width').fill(String(W));
  await page.getByTestId('sketch-height').fill(String(D));
  await page.getByTestId('panel-preview').click();
  await expect(page.getByTestId('panel-state')).toHaveAttribute('data-state', 'ok');
  await page.getByTestId('panel-ok').click();
  await page.getByTestId('add-Extrude').click();
  await page.getByTestId('param-distance').fill(String(H));
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  await expectVolumeNear(page, W * D * H, 1e-9);
}

async function clickModelPoint(page: Page, x: number, y: number, z: number) {
  const p = await page.evaluate(([a, b, c]) => window.bendcorePartModeler!.worldToClient(a, b, c), [x, y, z]);
  await page.mouse.click(p.x, p.y);
}

test.beforeEach(async ({ page }) => {
  await page.goto('/');
  await expect(page.getByTestId('modeling-status')).toHaveText('Ядро готово');
});

test('fields follow the mode; variable radius equals the integral; impossible radius is an error', async ({ page }) => {
  const W = 60;
  const D = 40;
  const H = 20;
  await buildBlock(page, W, D, H);
  await page.getByTestId('add-Fillet').click();

  // Constant radius: no end radius, no face slots.
  await expect(page.getByTestId('param-radius')).toBeVisible();
  await expect(page.getByTestId('param-endRadius')).toHaveCount(0);
  await expect(page.getByTestId('slot-facesA')).toHaveCount(0);

  await page.getByTestId('option-radiusType').selectOption('variable');
  await expect(page.getByTestId('param-endRadius')).toBeVisible();
  await expect(page.getByTestId('option-law')).toBeVisible();

  await page.getByTestId('option-type').selectOption('fullRound');
  await expect(page.getByTestId('slot-side1')).toBeVisible();
  await expect(page.getByTestId('slot-middle')).toBeVisible();
  await expect(page.getByTestId('param-endRadius')).toHaveCount(0);
  // Nothing picked: the panel names what is missing and does not apply.
  await expect(page.getByTestId('panel-missing')).toBeVisible();
  await page.getByTestId('option-type').selectOption('edges');

  await page.getByTestId('param-radius').fill('2');
  await page.getByTestId('param-endRadius').fill('6');
  await clickModelPoint(page, W, 0, H / 2);
  await expect.poll(async () => (await state(page)).panel!.picks.edges.length).toBe(1);
  await page.getByTestId('panel-preview').click();
  await expect(page.getByTestId('panel-state')).toHaveAttribute('data-state', 'ok');
  const K = 1 - Math.PI / 4;
  // r(t) is linear along the edge; the end the user picked may be either, the integral is symmetric.
  const loss = K * H * simpson((t) => (2 + 4 * t) ** 2, 0, 1);
  await expectVolumeNear(page, W * D * H - loss, 4e-3);
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  await expectVolumeNear(page, W * D * H - loss, 4e-3);

  // An impossible radius: the node gets an error with a text, the previous body is kept.
  const fillet = (await state(page)).features.find((f) => f.type === 'Fillet')!;
  await page.getByTestId(`tree-menu-${fillet.id}`).click();
  await page.getByTestId('action-edit').click();
  await page.getByTestId('param-endRadius').fill('500');
  await page.getByTestId('panel-preview').click();
  await expect(page.getByTestId('panel-state')).toHaveAttribute('data-state', 'error');
  await expect(page.getByTestId('panel-state')).not.toHaveText('');
  await page.getByTestId('panel-cancel').click();
  await expectVolumeNear(page, W * D * H - loss, 4e-3);
});

test('tangent chain extends the pick of an edge of a rounded corner', async ({ page }) => {
  const W = 60;
  const D = 40;
  const H = 20;
  await buildBlock(page, W, D, H);
  await page.getByTestId('add-Fillet').click();
  await page.getByTestId('param-radius').fill('6');
  await clickModelPoint(page, W, 0, H / 2);
  await expect.poll(async () => (await state(page)).panel!.picks.edges.length).toBe(1);
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);

  // The arc of the rounded corner on the top face continues into two straight edges.
  await page.getByTestId('add-Chamfer').click();
  await page.getByTestId('param-distance').fill('1');
  const c = 6 * (1 - Math.SQRT1_2);
  await clickModelPoint(page, W - 6 + 6 * Math.SQRT1_2, c, H);
  await expect.poll(async () => (await state(page)).panel!.picks.edges.length).toBe(1);
  await page.getByTestId('slot-chain-edges').click();
  await expect.poll(async () => (await state(page)).panel!.picks.edges.length).toBe(3);
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  const s = await state(page);
  expect(s.features.map((f) => f.state)).toEqual(['ok', 'ok', 'ok', 'ok']);
});
