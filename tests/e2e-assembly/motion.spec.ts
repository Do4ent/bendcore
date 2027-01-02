// Motion page of the assembly (docs/assembly/MOTION.md, docs/ui/ASSEMBLY_UI.md, "Движение"). Two copies of
// tests/assembly-fixtures/block.json (80 x 60 x 20) one beside the other (gap 20 mm along X); the second block
// is mated on the top and the front planes of the first one (it slides along X) and a Distance mate holds the gap.
// References: a linear motor with the speed -5 mm/s closes the gap at t = 4 s (the analytic contact time), the
// position of the block is x0 - 5 t, its velocity is -5 mm/s; the keyframe animation holds the hidden component;
// the video of the animation is recorded in the browser (WebM).
import { expect, test } from '@playwright/test';
import type { Page } from '@playwright/test';
import { execFile } from 'child_process';
import fs from 'fs';
import path from 'path';
import { inflateSync } from 'zlib';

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

// ---- PNG frames of the animation by scripts/render_motion_frames.mjs (docs/assembly/MOTION.md, section 7)

/** Size from the IHDR chunk of a PNG file. */
function pngSize(buf: Buffer): { width: number; height: number } {
  expect(buf.subarray(0, 8).toString('hex')).toBe('89504e470d0a1a0a');
  expect(buf.subarray(12, 16).toString('ascii')).toBe('IHDR');
  return { width: buf.readUInt32BE(16), height: buf.readUInt32BE(20) };
}

/** RGBA pixels of an 8-bit RGB/RGBA PNG (the five filters, no interlace): the test needs no PNG package. */
function decodePng(buf: Buffer): { width: number; height: number; rgba: Uint8Array } {
  const { width, height } = pngSize(buf);
  const colorType = buf[25];
  expect(buf[24]).toBe(8);
  expect([2, 6]).toContain(colorType);
  expect(buf[28]).toBe(0);
  const bpp = colorType === 6 ? 4 : 3;
  const idat: Buffer[] = [];
  for (let at = 8; at < buf.length; ) {
    const length = buf.readUInt32BE(at);
    if (buf.subarray(at + 4, at + 8).toString('ascii') === 'IDAT') idat.push(buf.subarray(at + 8, at + 8 + length));
    at += 12 + length;
  }
  const raw = inflateSync(Buffer.concat(idat));
  const stride = width * bpp;
  const out = new Uint8Array(height * stride);
  for (let y = 0; y < height; ++y) {
    const filter = raw[y * (stride + 1)];
    for (let x = 0; x < stride; ++x) {
      const value = raw[y * (stride + 1) + 1 + x];
      const left = x >= bpp ? out[y * stride + x - bpp] : 0;
      const up = y > 0 ? out[(y - 1) * stride + x] : 0;
      const upLeft = y > 0 && x >= bpp ? out[(y - 1) * stride + x - bpp] : 0;
      let predictor = 0;
      if (filter === 1) predictor = left;
      else if (filter === 2) predictor = up;
      else if (filter === 3) predictor = (left + up) >> 1;
      else if (filter === 4) {
        const p = left + up - upLeft;
        const pa = Math.abs(p - left);
        const pb = Math.abs(p - up);
        const pc = Math.abs(p - upLeft);
        predictor = pa <= pb && pa <= pc ? left : pb <= pc ? up : upLeft;
      }
      out[y * stride + x] = (value + predictor) & 255;
    }
  }
  const rgba = new Uint8Array(width * height * 4);
  for (let i = 0; i < width * height; ++i) {
    rgba[i * 4] = out[i * bpp];
    rgba[i * 4 + 1] = out[i * bpp + 1];
    rgba[i * 4 + 2] = out[i * bpp + 2];
    rgba[i * 4 + 3] = bpp === 4 ? out[i * bpp + 3] : 255;
  }
  return { width, height, rgba };
}

/** Centroid (x, y) of the pixels that differ from the corner pixel (the background), and their number. */
function centroidOfModel(png: { width: number; height: number; rgba: Uint8Array }): { x: number; y: number; count: number } {
  const [r, g, b] = [png.rgba[0], png.rgba[1], png.rgba[2]];
  let sx = 0;
  let sy = 0;
  let n = 0;
  for (let y = 0; y < png.height; ++y)
    for (let x = 0; x < png.width; ++x) {
      const i = (y * png.width + x) * 4;
      if (Math.abs(png.rgba[i] - r) + Math.abs(png.rgba[i + 1] - g) + Math.abs(png.rgba[i + 2] - b) > 24) {
        sx += x;
        sy += y;
        ++n;
      }
    }
  return { x: sx / Math.max(n, 1), y: sy / Math.max(n, 1), count: n };
}

test('motion frames: the script writes the PNG files of the animation, size of the canvas, uniform motion', async ({ page, baseURL }, info) => {
  test.setTimeout(420_000);
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
  await page.getByTestId('insert-part-input').setInputFiles(fixture);
  await expect.poll(async () => (await pageState(page)).state?.occurrences.length).toBe(1);
  const id = (await pageState(page)).state!.occurrences[0].id;
  // The block 80 x 60 x 20 slides along x by 400 mm in 2 s, symmetrically about the axis of the fixed camera (it looks
  // along +y from 1200 mm): the motion is parallel to the screen plane and uniform.
  const T = 2;
  const FPS = 4;
  const camera = { position: [0, -1200, 10] as [number, number, number], target: [0, 0, 10] as [number, number, number], up: [0, 0, 1] as [number, number, number], fov: 35 };
  const key = (time: number, x: number) => ({
    time,
    label: `t${time}`,
    ease: 'linear' as const,
    placements: [{ occurrence: id, placement: { position: [x - 40, -30, 0] as [number, number, number], rotation: [0, 0, 0, 1] as [number, number, number, number] } }],
    visibility: [{ occurrence: id, visible: true }],
    camera,
    explode: { view: -1, progress: 0 },
  });
  await page.evaluate(([a, b, fps]) => window.bendcoreAssembly!.setAnimation({ fps: fps as number, keyframes: [a, b] as never }), [key(0, -200), key(T, 200), FPS] as const);
  await expect.poll(async () => (await pageState(page)).state!.animation.keyframes.length).toBe(2);
  const download = page.waitForEvent('download', { timeout: 60_000 });
  await page.getByTestId('save').click();
  const saved = await (await download).path();
  expect(saved).not.toBeNull();
  const assemblyFile = info.outputPath('motion.bcasm.json');
  fs.copyFileSync(saved!, assemblyFile);

  const out = info.outputPath('frames');
  const summary = await new Promise<string>((resolve, reject) => {
    execFile(
      'node',
      [path.join(root, 'scripts/render_motion_frames.mjs'), '--assembly', assemblyFile, '--out', out, '--url', baseURL!],
      { cwd: root, env: process.env, timeout: 360_000, maxBuffer: 1 << 24 },
      (error, stdout, stderr) => (error ? reject(new Error(`${error.message}\n${stderr}`)) : resolve(stdout.trim().split('\n').pop()!)),
    );
  });
  const result = JSON.parse(summary) as { frames: number; width: number; height: number; fps: number; duration: number };
  expect(result.frames).toBe(Math.ceil(T * FPS) + 1);
  expect(result.duration).toBeCloseTo(T, 9);
  const files = fs.readdirSync(out).filter((f) => /^frame_\d+\.png$/.test(f)).sort();
  expect(files).toHaveLength(Math.ceil(T * FPS) + 1);
  expect(files[0]).toBe('frame_0001.png');
  // Every PNG has the size of the canvas (IHDR): the one the script's page reports for its canvas. The layout of that
  // page may differ from this one (notices, panels), so the size of this page's canvas is not the reference.
  for (const f of files) expect(pngSize(fs.readFileSync(path.join(out, f)))).toEqual({ width: result.width, height: result.height });
  expect(result.width).toBeGreaterThan(300);
  expect(result.height).toBeGreaterThan(300);

  // The centroid of the pixels of the block: uniform steps, and the middle frame is the half-sum of the extreme ones.
  const centres = files.map((f) => centroidOfModel(decodePng(fs.readFileSync(path.join(out, f)))));
  for (const c of centres) expect(c.count).toBeGreaterThan(500);
  const first = centres[0].x;
  const last = centres[centres.length - 1].x;
  expect(Math.abs(last - first)).toBeGreaterThan(100);
  const mid = centres[Math.floor(centres.length / 2)].x;
  console.log(`[frames] ${files.length} files ${result.width}x${result.height}; centroid x of the first, middle, last frame ${first.toFixed(1)}, ${mid.toFixed(1)}, ${last.toFixed(1)} px (half-sum ${((first + last) / 2).toFixed(1)}); step ${((last - first) / (files.length - 1)).toFixed(2)} px`);
  expect(Math.abs(mid - (first + last) / 2)).toBeLessThanOrEqual(2);
  centres.forEach((c, k) => expect(Math.abs(c.x - (first + ((last - first) * k) / (centres.length - 1)))).toBeLessThanOrEqual(5));
  // The camera does not move and the block stays at the same height of the screen.
  for (const c of centres) expect(Math.abs(c.y - centres[0].y)).toBeLessThanOrEqual(2);
});
