// Motion page of the assembly (docs/assembly/MOTION.md, docs/ui/ASSEMBLY_UI.md, "Движение"). Two copies of
// tests/assembly-fixtures/block.json (80 x 60 x 20) one beside the other (gap 20 mm along X); the second block
// is mated on the top and the front planes of the first one (it slides along X) and a Distance mate holds the gap.
// References: a linear motor with the speed -5 mm/s closes the gap at t = 4 s (the analytic contact time), the
// position of the block is x0 - 5 t, its velocity is -5 mm/s; the keyframe animation holds the hidden component;
// the video of the animation is recorded in the browser (WebM).
import { expect, test } from '@playwright/test';
import type { Page } from '@playwright/test';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const fixture = path.join(root, 'tests/assembly-fixtures/block.json');

async function pageState(page: Page) {
  return page.evaluate(async () => {
    await window.bendcoreAssembly!.idle();
    const s = window.bendcoreAssembly!.getState();
    return { status: s.status, error: s.error, state: s.state, dragCollision: s.dragCollision, dragGrabbed: s.dragGrabbed, beeps: s.beeps };
  });
}

async function twoBlocks(page: Page) {
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('insert-part-input').setInputFiles(fixture);
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length).toBe(1);
  await page.getByTestId('insert-part-input').setInputFiles(fixture);
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length).toBe(2);
  const occ = (await pageState(page)).state!.occurrences;
  return { a: occ[0].id, b: occ[1].id };
}


async function faceIndexOf(page: Page, occ: number, pred: string): Promise<number[]> {
  return page.evaluate(
    async ([o, p]) => {
      // eslint-disable-next-line no-new-func
      const f = new Function('e', `return ${p};`) as (e: { type: string; direction?: number[]; point?: number[] }) => boolean;
      return (await window.bendcoreAssembly!.faces([o as number])).filter((x) => x.entity && f(x.entity as never)).map((x) => x.index);
    },
    [occ, pred] as [number, string],
  );
}

async function clickFace(page: Page, occ: number, face: number) {
  const pt = await page.evaluate(([o, f]) => window.bendcoreAssembly!.faceClientPoint([o], f), [occ, face]);
  expect(pt, `face ${face} of occurrence ${occ} is visible`).not.toBeNull();
  await page.mouse.click(pt!.x, pt!.y);
}

/** Coincident mate of the same-side plane faces of two blocks (the block is the moving one). */
async function mateSamePlane(page: Page, ids: { a: number; b: number }, pred: string) {
  await page.getByTestId('mode-face').check();
  const [fb] = await faceIndexOf(page, ids.b, pred);
  const [fa] = await faceIndexOf(page, ids.a, pred);
  const before = (await pageState(page)).state!.mates.length;
  await clickFace(page, ids.b, fb);
  await clickFace(page, ids.a, fa);
  await expect(page.getByTestId('mate-type-coincident')).toBeChecked();
  await page.getByTestId('mate-add').click();
  await expect.poll(async () => (await pageState(page)).state!.mates.length).toBe(before + 1);
}

/** Blocks mated so that B slides along X only. */
async function matedBlocks(page: Page) {
  const ids = await twoBlocks(page);
  await mateSamePlane(page, ids, "e.type === 'plane' && e.direction[2] > 0.999 && Math.abs(e.point[2] - 20) < 1e-6");
  // The front face y = 0 is seen from the default view; otherwise the back face y = 60.
  const front = "e.type === 'plane' && e.direction[1] < -0.999 && Math.abs(e.point[1]) < 1e-6";
  const [probe] = await faceIndexOf(page, ids.b, front);
  const visible = await page.evaluate(([o, f]) => window.bendcoreAssembly!.faceClientPoint([o], f), [ids.b, probe]);
  await mateSamePlane(page, ids, visible ? front : "e.type === 'plane' && e.direction[1] > 0.999 && Math.abs(e.point[1] - 60) < 1e-6");
  const s = (await pageState(page)).state!;
  expect(s.occurrences.find((o) => o.id === ids.b)!.dof).toBe(1);
  return ids;
}


const positionOf = async (page: Page, id: number) => (await pageState(page)).state!.occurrences.find((o) => o.id === id)!.placement.position;

test('motion: motor on the distance mate, graphs, collision report, keyframes, playback, video', async ({ page }) => {
  test.setTimeout(240_000);
  const ids = await matedBlocks(page);
  await expect(page.locator('[data-frames]').first()).not.toHaveAttribute('data-frames', '0');
  const b0 = await positionOf(page, ids.b);
  const a0 = await positionOf(page, ids.a);

  // The distance mate between the facing X planes of the blocks.
  await page.getByTestId('mode-face').check();
  const [fb] = await faceIndexOf(page, ids.b, `e.type === 'plane' && e.direction[0] < -0.999 && Math.abs(e.point[0] - ${b0[0]}) < 1e-6`);
  const [fa] = await faceIndexOf(page, ids.a, `e.type === 'plane' && e.direction[0] > 0.999 && Math.abs(e.point[0] - ${a0[0] + 80}) < 1e-6`);
  await page.evaluate(([o, f]) => window.bendcoreAssembly!.pickFace([o], f), [ids.b, fb]);
  await page.evaluate(([o, f]) => window.bendcoreAssembly!.pickFace([o], f), [ids.a, fa]);
  const mates = (await pageState(page)).state!.mates.length;
  await page.getByTestId('mate-type-distance').check();
  await page.getByTestId('mate-value').fill('20');
  await page.getByTestId('mate-add').click();
  await expect.poll(async () => (await pageState(page)).state!.mates.length).toBe(mates + 1);

  await page.getByTestId('ribbon-tab-analysis').click();
  await page.getByTestId('tab-motion').click();
  await expect(page.getByTestId('motion-panel')).toBeVisible();

  // The motor: constant speed from the current value.
  await page.getByTestId('motor-take-current').click();
  await expect(page.getByTestId('motor-start')).toHaveValue('20');
  await page.getByTestId('motor-speed').fill('-5');
  await page.getByTestId('motor-speed').blur();
  await page.getByTestId('motor-add').click();
  await expect.poll(async () => (await pageState(page)).state!.motors.length).toBe(1);
  const motor = (await pageState(page)).state!.motors[0];
  expect(motor.kind).toBe('linear');
  expect(motor.law).toMatchObject({ kind: 'constant', start: 20, speed: -5 });

  // The study: 8 s, 16 steps, a probe at the origin of the moving block.
  await page.getByTestId('study-duration').fill('8');
  await page.getByTestId('study-duration').blur();
  await expect.poll(async () => (await pageState(page)).state!.motionStudy.duration).toBe(8);
  await page.getByTestId('study-steps').fill('16');
  await page.getByTestId('study-steps').blur();
  await expect.poll(async () => (await pageState(page)).state!.motionStudy.steps).toBe(16);
  await page.getByTestId('probe-part').selectOption(String(ids.b));
  await page.getByTestId('probe-add').click();
  await expect.poll(async () => (await pageState(page)).state!.motionStudy.probes.length).toBe(1);
  await page.getByTestId('study-run').click();
  await expect(page.getByTestId('motion-result')).toHaveAttribute('data-completed', 'true', { timeout: 120_000 });
  await expect(page.getByTestId('motion-result')).toHaveAttribute('data-samples', '17');

  // Graphs: x = x0 - 5 t, v = -5 mm/s.
  await page.getByTestId('graph-component').selectOption('0');
  const graph = page.getByTestId('motion-graph');
  await expect(graph).toHaveAttribute('data-quantity', 'position');
  expect(Number(await graph.getAttribute('data-max'))).toBeCloseTo(b0[0], 5);
  expect(Number(await graph.getAttribute('data-min'))).toBeCloseTo(b0[0] - 40, 5);
  await page.getByTestId('graph-quantity').selectOption('velocity');
  await expect(graph).toHaveAttribute('data-quantity', 'velocity');
  const mid = (Number(await graph.getAttribute('data-min')) + Number(await graph.getAttribute('data-max'))) / 2;
  expect(mid).toBeCloseTo(-5, 3);

  // The collision report: the blocks meet when the gap of 20 mm is closed at 5 mm/s, at t = 4 s.
  const row = page.getByTestId('collision-row-0');
  await expect(row).toBeVisible();
  expect(Number(await row.getAttribute('data-start'))).toBeCloseTo(4, 2);
  await expect(row).toHaveAttribute('data-open', 'true');

  // The playback: the end of the run puts the block at x0 - 40; the document itself is not changed.
  await page.getByTestId('playback-time').fill('8');
  await expect
    .poll(async () => page.evaluate((id) => window.bendcoreAssembly!.getState().parts.find((p) => p.path[0] === id)!.world.matrix[12], ids.b))
    .toBeCloseTo(b0[0] - 40, 4);
  expect((await positionOf(page, ids.b))[0]).toBeCloseTo(b0[0], 9);

  // The trajectory of the probe as a sketch curve.
  await page.getByTestId('trace-make').click();
  await expect(page.getByTestId('trace-info')).toHaveAttribute('data-closed', 'false');

  // Keyframes: the first with everything visible, the second with the first block hidden.
  await page.getByTestId('playback-stop').click();
  await page.getByTestId('key-time').fill('0');
  await page.getByTestId('key-time').blur();
  await page.getByTestId('key-capture').click();
  await expect.poll(async () => (await pageState(page)).state!.animation.keyframes.length).toBe(1);
  await page.getByTestId(`vis-toggle-${ids.a}`).uncheck();
  await expect(page.getByTestId(`vis-${ids.a}`)).toHaveAttribute('data-hidden', 'true');
  await page.getByTestId('key-time').fill('2');
  await page.getByTestId('key-time').blur();
  await page.getByTestId('key-capture').click();
  await expect.poll(async () => (await pageState(page)).state!.animation.keyframes.length).toBe(2);
  const keys = (await pageState(page)).state!.animation.keyframes;
  expect(keys[0].visibility.find((v) => v.occurrence === ids.a)?.visible).toBe(true);
  expect(keys[1].visibility.find((v) => v.occurrence === ids.a)?.visible).toBe(false);
  expect(keys[1].camera).not.toBeNull();

  // The video of the animation: WebM through MediaRecorder.
  await page.getByTestId('playback-source').selectOption('animation');
  // The name of the file as the page asks for it (headless Chromium reports "download" for a Cyrillic name).
  await page.evaluate(() => {
    const click = HTMLAnchorElement.prototype.click;
    HTMLAnchorElement.prototype.click = function () {
      (window as unknown as { lastDownload?: string }).lastDownload = this.download;
      click.call(this);
    };
  });
  const download = page.waitForEvent('download', { timeout: 120_000 });
  await page.getByTestId('video-export').click();
  const file = await download;
  expect(await page.evaluate(() => (window as unknown as { lastDownload?: string }).lastDownload)).toMatch(/\.(webm|mp4)$/);
  const saved = await file.path();
  expect(saved).not.toBeNull();
  expect((await import('fs')).statSync(saved!).size).toBeGreaterThan(1000);

  // The motor is one undo step; the study and the animation edits too.
  await expect.poll(async () => (await pageState(page)).state!.history.undoLabel).toBeTruthy();
});
