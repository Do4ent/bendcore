// Multi-body operations end to end (docs/ui/PART_MODELING_UI.md, "Операции над телами"): the user
// repeats a body by a linear and a circular pattern, mirrors one body, deletes another and sweeps
// a profile along an edge of the model — only through the operation panels of the kernel catalog
// and picks in the viewport. The number of bodies and the volume in the properties are checked
// against formulas written out here; undo and redo return the previous counts and volumes.
import { expect, test, Page } from '@playwright/test';

interface ModelerState {
  status: string;
  error: { code: string; message: string } | null;
  features: { id: string; type: string; state: string; messages: string[] }[];
  properties: {
    volume: number | null;
    counts: { solids: number };
    boundingBox: { min: number[]; max: number[] } | null;
  } | null;
  panel: { type: string; featureId: string | null; activeSlot: string | null; picks: Record<string, string[]> } | null;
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

/** Number of bodies and volume against the formula (relative tolerance tol). */
async function expectBodies(page: Page, solids: number, volume: number, tol = 1e-9) {
  await expect
    .poll(async () => {
      const p = (await state(page)).properties;
      if (!p || p.volume === null) return `no body`;
      const rel = Math.abs(p.volume - volume) / volume;
      return rel <= tol ? `${p.counts.solids}` : `${p.counts.solids} bodies, volume ${p.volume}`;
    })
    .toBe(`${solids}`);
}

/** Bounding box of all bodies against the extents computed from the entered sizes. */
async function expectBox(page: Page, min: number[], max: number[]) {
  await expect
    .poll(async () => {
      const b = (await state(page)).properties?.boundingBox;
      if (!b) return 'no box';
      const near = (a: number[], e: number[]) => a.every((v, i) => Math.abs(v - e[i]) < 1e-6);
      return near(b.min, min) && near(b.max, max) ? 'ok' : `${b.min} - ${b.max}`;
    })
    .toBe('ok');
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
  await expect(page.getByTestId('panel-state')).toHaveAttribute('data-state', 'ok');
  const id = (await state(page)).panel!.featureId!;
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  return id;
}

async function fill(page: Page, fields: Record<string, string | number>) {
  for (const [testId, value] of Object.entries(fields)) await page.getByTestId(testId).fill(String(value));
}

/** Block from (x, y, 0): rectangle sketch on XY, extrusion. */
async function box(page: Page, x: number, y: number, length: number, width: number, height: number) {
  await openPanel(page, 'Sketch');
  await fill(page, { 'sketch-x': x, 'sketch-y': y, 'sketch-width': length, 'sketch-height': width });
  const sketch = await previewAndOk(page);
  await openPanel(page, 'Extrude');
  await expect(page.getByTestId('link-sketch')).toHaveValue(sketch);
  await fill(page, { 'param-distance': height });
  return previewAndOk(page);
}

/**
 * Times the viewport framed the model by itself (data-frames of the viewport): on the first body
 * and after an operation that adds bodies outside the view (docs/ui/KERNEL_VIEWPORT.md); no "F".
 */
async function frames(page: Page): Promise<number> {
  await state(page);
  return Number((await page.getByTestId('kernel-viewport').getAttribute('data-frames')) ?? 0);
}

/** Picks a body of the active "bodies" slot by a point of its top face. */
async function pickBody(page: Page, x: number, y: number, z: number, count: number) {
  expect((await state(page)).panel!.activeSlot).toBe('bodies');
  await clickModelPoint(page, x, y, z);
  await expect.poll(async () => (await state(page)).panel!.picks.bodies.length).toBe(count);
}

async function undoRedo(page: Page, before: [number, number], after: [number, number]) {
  await page.getByTestId('undo').click();
  await expectBodies(page, ...before);
  await page.getByTestId('redo').click();
  await expectBodies(page, ...after);
}

test.beforeEach(async ({ page }) => {
  await page.goto('/');
  await expect(page.getByTestId('modeling-status')).toHaveText('Ядро готово');
});

test('linear pattern of a body, mirror of one copy, deletion of another', async ({ page }) => {
  const block = 20 * 10 * 10;
  await box(page, 0, 0, 20, 10, 10);
  await expectBodies(page, 1, block);
  const framedBlock = await frames(page);
  expect(framedBlock).toBeGreaterThan(0);

  // Three bodies along X, 30 apart: x in [0, 20], [30, 50], [60, 80]. The copies lie outside the
  // view framed on the block: the viewport shows all by itself.
  await openPanel(page, 'BodyLinearPattern');
  await pickBody(page, 10, 5, 10, 1);
  await expect(page.getByTestId('option-direction1')).toHaveValue('X');
  await fill(page, { 'param-count1': 3, 'param-spacing1': 30 });
  await previewAndOk(page);
  await expectBodies(page, 3, 3 * block);
  expect(await frames(page)).toBeGreaterThan(framedBlock);
  // Undo and redo: the copies are in view now, the camera stays.
  const framedPattern = await frames(page);
  await undoRedo(page, [1, block], [3, 3 * block]);
  expect(await frames(page)).toBe(framedPattern);

  // Mirror of the last copy about YZ: a fourth body in x in [-80, -60].
  await openPanel(page, 'BodyMirror');
  await pickBody(page, 70, 5, 10, 1);
  await expect(page.getByTestId('option-plane')).toHaveValue('YZ');
  await previewAndOk(page);
  await expectBodies(page, 4, 4 * block);
  await expectBox(page, [-80, 0, 0], [80, 10, 10]);
  await undoRedo(page, [3, 3 * block], [4, 4 * block]);

  // Delete the middle copy.
  const framedMirror = await frames(page);
  await openPanel(page, 'DeleteBody');
  await pickBody(page, 40, 5, 10, 1);
  await previewAndOk(page);
  await expectBodies(page, 3, 3 * block);
  await expectBox(page, [-80, 0, 0], [80, 10, 10]);
  await undoRedo(page, [4, 4 * block], [3, 3 * block]);
  // Deletion adds no body: the view is not changed.
  expect(await frames(page)).toBe(framedMirror);
  expect((await state(page)).features.map((f) => f.state)).toEqual(['ok', 'ok', 'ok', 'ok', 'ok']);

  // Undo everything back to the single block and redo it all.
  for (let i = 0; i < 3; i++) await page.getByTestId('undo').click();
  await expectBodies(page, 1, block);
  for (let i = 0; i < 3; i++) await page.getByTestId('redo').click();
  await expectBodies(page, 3, 3 * block);
  expect((await state(page)).error).toBeNull();
});

test('circular pattern of a body about Z', async ({ page }) => {
  const block = 10 * 10 * 10;
  await box(page, 20, 0, 10, 10, 10);
  await openPanel(page, 'BodyCircularPattern');
  await pickBody(page, 25, 5, 10, 1);
  await expect(page.getByTestId('option-axis')).toHaveValue('Z');
  await fill(page, { 'param-count': 4, 'param-angle': 360 });
  await previewAndOk(page);
  // Four copies 90° apart, none overlapping (the block lies at x >= 20).
  await expectBodies(page, 4, 4 * block);
  // Rotations by 0, 90, 180, 270 degrees of x in 20..30, y in 0..10: both extents are -30..30.
  await expectBox(page, [-30, -30, 0], [30, 30, 10]);
  await undoRedo(page, [1, block], [4, 4 * block]);
});

test('sweep along an edge of the model as a new body', async ({ page }) => {
  const r = 2;
  const L = 40;
  await box(page, 0, 0, L, 30, 10);
  // Profile: circle r on YZ around the start of the bottom front edge (0, 0, 0) -> (L, 0, 0).
  await openPanel(page, 'Sketch');
  await page.getByTestId('option-plane').selectOption('YZ');
  await page.getByTestId('sketch-kind').selectOption('circle');
  await fill(page, { 'sketch-cx': 0, 'sketch-cy': 0, 'sketch-radius': r });
  const profile = await previewAndOk(page);

  await openPanel(page, 'Sweep');
  await expect(page.getByTestId('link-sketch')).toHaveValue(profile);
  await page.getByTestId('option-path').selectOption('edges');
  await page.getByTestId('option-mode').selectOption('newBody');
  await page.getByTestId('slot-pick-pathEdges').click();
  await clickModelPoint(page, L / 2, 0, 0);
  await expect.poll(async () => (await state(page)).panel!.picks.pathEdges.length).toBe(1);
  await previewAndOk(page);
  // The tube is a second body: the properties sum the volumes of the bodies.
  const block = L * 30 * 10;
  const tube = Math.PI * r * r * L;
  await expectBodies(page, 2, block + tube, 1e-6);
  await undoRedo(page, [1, block], [2, block + tube]);
});

/** Second block as a separate body: rectangle sketch on XY and extrusion in the "new body" mode. */
async function newBodyBox(page: Page, x: number, y: number, length: number, width: number, height: number) {
  await openPanel(page, 'Sketch');
  await fill(page, { 'sketch-x': x, 'sketch-y': y, 'sketch-width': length, 'sketch-height': width });
  await previewAndOk(page);
  await openPanel(page, 'Extrude');
  await page.getByTestId('option-mode').selectOption('newBody');
  await fill(page, { 'param-distance': height });
  await previewAndOk(page);
}

// Two overlapping blocks as separate bodies. A: x 0..20, y 0..10, z 0..10 (V = 2000); B: x 10..30,
// y 5..15, z 0..6 (V = 1200). Overlap: x 10..20 (10) × y 5..10 (5) × z 0..6 (6) = 300.
const VOL_A = 20 * 10 * 10;
const VOL_B = 20 * 10 * 6;
const OVERLAP = 10 * 5 * 6;

for (const [operation, volume, min, max] of [
  ['union', VOL_A + VOL_B - OVERLAP, [0, 0, 0], [30, 15, 10]],
  ['intersect', OVERLAP, [10, 5, 0], [20, 10, 6]],
  ['subtract', VOL_A - OVERLAP, [0, 0, 0], [20, 10, 10]],
] as const) {
  test(`boolean between bodies: ${operation}`, async ({ page }) => {
    await box(page, 0, 0, 20, 10, 10);
    await newBodyBox(page, 10, 5, 20, 10, 6);
    // Two bodies: the properties sum their volumes (the overlap is counted twice).
    await expectBodies(page, 2, VOL_A + VOL_B);

    await openPanel(page, 'BodyBoolean');
    expect((await state(page)).panel!.activeSlot).toBe('target');
    await clickModelPoint(page, 5, 5, 10); // top face of A, outside B
    await expect.poll(async () => (await state(page)).panel!.picks.target.length).toBe(1);
    await page.getByTestId('slot-pick-tools').click();
    await clickModelPoint(page, 25, 10, 6); // top face of B, outside A
    await expect.poll(async () => (await state(page)).panel!.picks.tools.length).toBe(1);
    await page.getByTestId('option-operation').selectOption(operation);
    await previewAndOk(page);

    await expectBodies(page, 1, volume, 1e-6);
    await expectBox(page, [...min], [...max]);
    await undoRedo(page, [2, VOL_A + VOL_B], [1, volume]);
    expect((await state(page)).features.every((f) => f.state === 'ok')).toBe(true);
    expect((await state(page)).error).toBeNull();
  });
}
