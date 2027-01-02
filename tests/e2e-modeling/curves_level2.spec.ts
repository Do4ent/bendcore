// Spatial curves, springs and the modeled thread in the part modeling page (PART_LEVEL2_PLAN B2a,
// docs/modeling/CURVES_LEVEL2.md): the panels follow the modes, the curve is drawn in the viewport and
// can be picked, lengths and volumes have the values of formulas over the numbers typed here.
import { expect, test, Page } from '@playwright/test';

interface ModelerState {
  features: { id: string; type: string; state: string; messages: string[] }[];
  curves: { id: string; kind: string; length: number; closed: boolean; components: number; deviation: number; points: number; middle: [number, number, number] }[];
  properties: { volume: number | null } | null;
  panel: { featureId: string | null; activeSlot: string | null; picks: Record<string, string[]> } | null;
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

async function expectVolumeNear(page: Page, expected: number, rel: number) {
  await expect
    .poll(async () => {
      const v = (await state(page)).properties?.volume;
      return v === null || v === undefined ? Infinity : Math.abs(v - expected) / expected;
    })
    .toBeLessThan(rel);
}

async function clickModelPoint(page: Page, x: number, y: number, z: number) {
  const p = await page.evaluate(([a, b, c]) => window.bendcorePartModeler!.worldToClient(a, b, c), [x, y, z]);
  await page.mouse.click(p.x, p.y);
}

async function openPanel(page: Page, type: string) {
  await page.getByTestId(`add-${type}`).click();
  await expect(page.getByTestId('feature-panel')).toHaveAttribute('data-type', type);
}

async function previewAndOk(page: Page): Promise<string> {
  await page.getByTestId('panel-preview').click();
  try {
    await expect(page.getByTestId('panel-state')).toHaveAttribute('data-state', 'ok');
  } catch (e) {
    throw new Error(`${(e as Error).message}\npanel: ${await page.getByTestId('feature-panel').textContent()}`);
  }
  const id = (await state(page)).panel!.featureId!;
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  return id;
}

const helixLength = (r: number, p: number, n: number) => n * Math.hypot(2 * Math.PI * r, p);

test.beforeEach(async ({ page }) => {
  await page.goto('/');
  await expect(page.getByTestId('modeling-status')).toHaveText('Ядро готово');
});

test('helix: the panel follows the definition mode, the curve is drawn with the formula length and is pickable', async ({ page }) => {
  await openPanel(page, 'Helix');
  // Pitch and turns: no height, no taper of a spiral.
  await expect(page.getByTestId('param-pitch')).toBeVisible();
  await expect(page.getByTestId('param-turns')).toBeVisible();
  await expect(page.getByTestId('param-height')).toHaveCount(0);
  await page.getByTestId('option-definition').selectOption('heightPitch');
  await expect(page.getByTestId('param-height')).toBeVisible();
  await expect(page.getByTestId('param-turns')).toHaveCount(0);
  await page.getByTestId('option-definition').selectOption('heightTurns');
  await expect(page.getByTestId('param-pitch')).toHaveCount(0);
  await page.getByTestId('option-axis').selectOption('edge');
  await expect(page.getByTestId('slot-axisEdge')).toBeVisible();
  await expect(page.getByTestId('slot-axisFace')).toHaveCount(0);
  await page.getByTestId('option-axis').selectOption('Z');
  await page.getByTestId('option-definition').selectOption('pitchTurns');
  await page.getByTestId('param-radius').fill('10');
  await page.getByTestId('param-pitch').fill('4');
  await page.getByTestId('param-turns').fill('6');
  const id = await previewAndOk(page);

  const s = await state(page);
  expect(s.features.find((f) => f.id === id)!.state).toBe('ok');
  const c = s.curves.find((x) => x.id === id)!;
  expect(c.kind).toBe('helix');
  expect(Math.abs(c.length - helixLength(10, 4, 6)) / helixLength(10, 4, 6)).toBeLessThan(1e-6);
  expect(c.points).toBeGreaterThan(100);
  const viewport = page.getByTestId('kernel-viewport');
  await expect(viewport).toHaveAttribute('data-curve-count', '1');

  // A click on the drawn curve selects its node.
  await expect(viewport).toHaveAttribute('data-curve-selected', '');
  await clickModelPoint(page, ...c.middle);
  await expect(viewport).toHaveAttribute('data-curve-selected', id);

  // The flat spiral takes the radius change per turn.
  await openPanel(page, 'Helix');
  await page.getByTestId('option-definition').selectOption('spiral');
  await expect(page.getByTestId('param-height')).toHaveCount(0);
  await page.getByTestId('param-radius').fill('5');
  await page.getByTestId('param-pitch').fill('3');
  await page.getByTestId('param-turns').fill('4');
  const spiral = await previewAndOk(page);
  const sp = (await state(page)).curves.find((x) => x.id === spiral)!;
  expect(sp.kind).toBe('spiral');
  // Archimedean spiral r = 5 + 3 t / (2 pi): arc length by the integral of sqrt(r^2 + b^2) dtheta.
  const b = 3 / (2 * Math.PI);
  const steps = 200000;
  let ref = 0;
  for (let k = 0; k < steps; ++k) {
    const th = ((k + 0.5) / steps) * 8 * Math.PI;
    ref += Math.hypot(5 + b * th, b) * ((8 * Math.PI) / steps);
  }
  expect(Math.abs(sp.length - ref) / ref).toBeLessThan(1e-4);
  await expect(viewport).toHaveAttribute('data-curve-count', '2');
});

test('equation curve: x(t), y(t), z(t) typed as formulas give the length of the curve', async ({ page }) => {
  await openPanel(page, 'EquationCurve');
  await page.getByTestId('option-x').fill('10*cos(t)');
  await page.getByTestId('option-y').fill('10*sin(t)');
  await page.getByTestId('option-z').fill('t/36');
  await page.getByTestId('param-tMax').fill('360');
  const id = await previewAndOk(page);
  const c = (await state(page)).curves.find((x) => x.id === id)!;
  expect(c.kind).toBe('equation');
  const expected = Math.hypot(2 * Math.PI * 10, 10);
  expect(Math.abs(c.length - expected) / expected).toBeLessThan(2e-3);
  expect(c.deviation).toBeLessThan(0.01);
});

test('spring: the coil volume is the area of the wire section times the length of the helix', async ({ page }) => {
  await openPanel(page, 'Spring');
  await page.getByTestId('param-wireDiameter').fill('2');
  await page.getByTestId('param-meanDiameter').fill('12');
  await page.getByTestId('param-pitch').fill('4');
  await page.getByTestId('param-turns').fill('6');
  await previewAndOk(page);
  await expectVolumeNear(page, Math.PI * 1 * helixLength(6, 4, 6), 3e-3);
});

test('modeled thread M6 on a shaft: the volume follows the profile of GOST 9150', async ({ page }) => {
  await openPanel(page, 'Sketch');
  await page.getByTestId('sketch-kind').selectOption('circle');
  await page.getByTestId('sketch-cx').fill('0');
  await page.getByTestId('sketch-cy').fill('0');
  await page.getByTestId('sketch-radius').fill('3');
  await previewAndOk(page);
  await openPanel(page, 'Extrude');
  await page.getByTestId('param-distance').fill('4');
  await previewAndOk(page);
  await expectVolumeNear(page, Math.PI * 9 * 4, 1e-6);

  await openPanel(page, 'ModeledThread');
  await page.getByTestId('option-ends').selectOption('runOut');
  const a = Math.SQRT1_2;
  // The side of the cylinder that faces the default isometric view (+X, -Y).
  await clickModelPoint(page, 3 * a, -3 * a, 2);
  await expect.poll(async () => (await state(page)).panel!.picks.face?.length ?? 0).toBe(1);
  await previewAndOk(page);

  const P = 1;
  const H = (Math.sqrt(3) / 2) * P;
  const H1 = 0.625 * H;
  const wBase = P / 4;
  const wMouth = (7 * P) / 8;
  const A = 0.5 * (wBase + wMouth) * H1;
  const rc = 3 - H1 + (H1 * (wBase + 2 * wMouth)) / (3 * (wBase + wMouth));
  await expectVolumeNear(page, Math.PI * 9 * 4 - (4 / P) * 2 * Math.PI * A * rc, 3e-3);
});
