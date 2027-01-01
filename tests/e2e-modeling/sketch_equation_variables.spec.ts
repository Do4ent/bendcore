// Curve by an equation linked to the document variables (stage E5b, docs/modeling/SKETCH_EQUATION_CURVE.md, section 5a), end to end:
//   - a circle x = R cos t, y = R sin t with the variable R = 10: volume of the extrusion by 10 is pi * 100 * 10 = 3141.6; R = 15 gives
//     pi * 225 * 10 = 7068.6, R = 5 gives 785.4 (the points of the spline are expressions of R);
//   - a parabola y = x^2/k closed by the chord follows the variable k: the Archimedes segment 2/3 * 20 * (100 / k), times 10;
//   - with "Связать с переменными документа" off the values are taken once and a later change of R does not move the curve.
// Volumes are compared with the tolerance L * delta of the sampling (the spline has the deviation 0.001 at most).
import { expect, test, Page } from '@playwright/test';

declare global {
  interface Window {
    bendcorePartModeler?: {
      getState(): {
        features: { id: string; type: string; state: string; messages: string[] }[];
        variables: { name: string; expression: string; value: number | null }[];
        properties: { volume: number | null } | null;
        error: string | null;
      };
      idle(): Promise<void>;
    };
  }
}

const modeler = (page: Page) =>
  page.evaluate(async () => {
    await window.bendcorePartModeler!.idle();
    return window.bendcorePartModeler!.getState();
  });

async function expectVolumeNear(page: Page, expected: number, relative: number) {
  await expect
    .poll(async () => {
      const v = (await modeler(page)).properties?.volume;
      return v === null || v === undefined ? Infinity : Math.abs(v - expected) / expected;
    })
    .toBeLessThan(relative);
}

async function addVariable(page: Page, name: string, expression: string) {
  await page.getByTestId('var-new-name').fill(name);
  await page.getByTestId('var-new-expression').fill(expression);
  await page.getByTestId('var-add').click();
  await expect.poll(async () => (await modeler(page)).variables.find((v) => v.name === name)?.expression).toBe(expression);
}

async function setVariable(page: Page, name: string, expression: string) {
  const input = page.getByTestId(`var-${name}`).locator('input');
  await input.fill(expression);
  await input.blur();
  await expect.poll(async () => (await modeler(page)).variables.find((v) => v.name === name)?.expression).toBe(expression);
}

async function drawCurve(page: Page, fields: Record<string, string>, mode: 'cartesian' | 'parametric', link = true) {
  await page.getByTestId('sketch-draw').click();
  await expect(page.getByTestId('sketch-panel')).toBeVisible();
  await page.getByTestId('tool-equation-curve').click();
  await expect(page.getByTestId('sketch-equation-panel')).toBeVisible();
  if (mode === 'parametric') await page.getByTestId('sketch-equation-mode-parametric').check();
  for (const [id, value] of Object.entries(fields)) await page.getByTestId(`sketch-equation-${id}`).fill(value);
  await page.getByTestId('sketch-equation-closed').check();
  if (!link) await page.getByTestId('sketch-equation-link').uncheck();
  await page.getByTestId('sketch-equation-run').click();
  await expect(page.getByTestId('sketch-equation-result')).toBeVisible();
}

async function extrude(page: Page, distance: string) {
  await page.getByTestId('sketch-exit').click();
  await page.getByTestId('add-Extrude').click();
  await page.getByTestId('param-distance').fill(distance);
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
}

test.beforeEach(async ({ page }) => {
  await page.goto('/');
  await expect(page.getByTestId('modeling-status')).toHaveText('Ядро готово');
});

test('circle R cos t, R sin t linked to the variable R: volume 3141.6 -> 7068.6 -> 785.4 as R = 10, 15, 5', async ({ page }) => {
  await addVariable(page, 'R', '10');
  await drawCurve(page, { x: 'R*cos(t)', y: 'R*sin(t)', t0: '0', t1: '360', tolerance: '0.001' }, 'parametric');
  const result = page.getByTestId('sketch-equation-result');
  await expect(result).toHaveAttribute('data-linked', 'true');
  await expect(result).toHaveAttribute('data-variables', 'R');
  await expect(result).toHaveAttribute('data-closed', 'curve');
  await expect(result).toContainText('R');
  await extrude(page, '10');
  await expectVolumeNear(page, 1000 * Math.PI, 2e-3);
  await setVariable(page, 'R', '15');
  await expectVolumeNear(page, 2250 * Math.PI, 2e-3);
  await setVariable(page, 'R', '5');
  await expectVolumeNear(page, 250 * Math.PI, 2e-3);
  const features = (await modeler(page)).features;
  expect(features.every((f) => f.state === 'ok')).toBe(true);
});

test('parabola y = x^2/k closed by the chord follows k: the Archimedes segment 66.667 -> 33.333 times 10', async ({ page }) => {
  await addVariable(page, 'k', '20');
  await drawCurve(page, { y: 'x^2/k', t0: '-10', t1: '10', tolerance: '0.001' }, 'cartesian');
  await expect(page.getByTestId('sketch-equation-result')).toHaveAttribute('data-variables', 'k');
  await extrude(page, '10');
  await expectVolumeNear(page, 10 * (2 / 3) * 20 * 5, 3e-3);
  await setVariable(page, 'k', '40');
  await expectVolumeNear(page, 10 * (2 / 3) * 20 * 2.5, 3e-3);
  await setVariable(page, 'k', '50');
  await expectVolumeNear(page, 10 * (2 / 3) * 20 * 2, 3e-3);
});

test('with the link off the value of R is taken once: a later change of R does not move the curve', async ({ page }) => {
  await addVariable(page, 'R', '10');
  await drawCurve(page, { x: 'R*cos(t)', y: 'R*sin(t)', t0: '0', t1: '360', tolerance: '0.001' }, 'parametric', false);
  const result = page.getByTestId('sketch-equation-result');
  await expect(result).toHaveAttribute('data-linked', 'false');
  await expect(result).toHaveAttribute('data-variables', 'R');
  await extrude(page, '10');
  await expectVolumeNear(page, 1000 * Math.PI, 2e-3);
  await setVariable(page, 'R', '15');
  await expectVolumeNear(page, 1000 * Math.PI, 2e-3);
});
