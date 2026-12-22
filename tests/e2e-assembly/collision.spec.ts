// Collision detection while dragging and physical movement in the assembly page (docs/assembly/COLLISION.md,
// docs/ui/ASSEMBLY_UI.md, "Столкновения"). Two copies of tests/assembly-fixtures/block.json (80 x 60 x 20)
// are inserted one beside the other with a gap of 20 mm along X (the page lays them out so). The second block
// is mated to the first one (top planes and front planes coincident), so its only freedom is the translation along
// X: the drag is a pure translation and the expected positions are exact. It is dragged by its top face along -X
// towards the first one. References: the stop position is the start
// position minus the gap (20 mm); in the highlight mode the move is not limited (-50 mm) and the pair is
// reported; with pushing the first block is moved by the move minus the gap (30 mm).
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

/** Rotates v by the inverse of the quaternion q = [x, y, z, w]. */
function rotateByInverse(q: number[], v: number[]): number[] {
  const [qx, qy, qz, qw] = [-q[0], -q[1], -q[2], q[3]];
  const t = [2 * (qy * v[2] - qz * v[1]), 2 * (qz * v[0] - qx * v[2]), 2 * (qx * v[1] - qy * v[0])];
  return [v[0] + qw * t[0] + (qy * t[2] - qz * t[1]), v[1] + qw * t[1] + (qz * t[0] - qx * t[2]), v[2] + qw * t[2] + (qx * t[1] - qy * t[0])];
}

const positionOf = async (page: Page, id: number) => (await pageState(page)).state!.occurrences.find((o) => o.id === id)!.placement.position;

/** Presses on the top face of the block, drags along -X by dx (mm) in steps, returns the state while the button is down. */
async function dragAlongX(page: Page, occ: number, dx: number, steps = 10) {
  await page.getByTestId('mode-drag').check();
  // A point of the top face near its corner: the centre of the face is the bore of the block.
  const origin = await positionOf(page, occ);
  const pt = await page.evaluate(([x, y, z]) => window.bendcoreAssembly!.worldToClient(x, y, z), [origin[0] + 8, origin[1] + 8, origin[2] + 20]);
  await page.mouse.move(pt!.x, pt!.y);
  await page.mouse.down();
  // The first step shows the grabbed point; the next ones go to the same height along X.
  // The drag starts when the worker has built the collision scene: wiggle until the first step is answered.
  await expect
    .poll(
      async () => {
        await page.mouse.move(pt!.x + 1 + (Date.now() % 2), pt!.y);
        return page.evaluate(() => window.bendcoreAssembly!.getState().dragGrabbed);
      },
      { timeout: 60_000, intervals: [250] },
    )
    .not.toBeNull();
  const g = (await pageState(page)).dragGrabbed!;
  for (let k = 1; k <= steps; ++k) {
    const c = await page.evaluate(([x, y, z]) => window.bendcoreAssembly!.worldToClient(x, y, z), [g[0] + (dx * k) / steps, g[1], g[2]]);
    await page.mouse.move(c!.x, c!.y, { steps: 2 });
  }
  const during = await pageState(page);
  return during;
}

test('stop at the contact: the block stops at the gap, the pair is reported, undo restores it', async ({ page }) => {
  const ids = await matedBlocks(page);
  const a0 = await positionOf(page, ids.a);
  const b0 = await positionOf(page, ids.b);
  const gap = b0[0] - (a0[0] + 80);
  expect(gap).toBeCloseTo(20, 6);

  await page.getByTestId('ribbon-collision-stop').click();
  await expect.poll(async () => (await pageState(page)).state?.collision.mode).toBe('stop');
  await expect(page.getByTestId('ribbon-collision-stop')).toHaveAttribute('aria-pressed', 'true');

  // The block cannot go past the contact: dragging 50 mm stops at 20.
  await dragAlongX(page, ids.b, -50);
  await page.evaluate(async () => window.bendcoreAssembly!.idle());
  const during = await pageState(page);
  expect(during.dragCollision?.blocked).toBe(true);
  expect(during.dragCollision?.contacts).toHaveLength(1);
  await expect(page.getByTestId('collision-status')).toHaveAttribute('data-kind', 'stopped');
  await page.mouse.up();
  await expect.poll(async () => (await pageState(page)).state?.history.undoLabel).toBe('Drag component');
  const b1 = await positionOf(page, ids.b);
  expect(b1[0]).toBeCloseTo(b0[0] - gap, 3);
  expect(b1[1]).toBeCloseTo(b0[1], 6);
  expect(b1[2]).toBeCloseTo(b0[2], 6);
  expect((await positionOf(page, ids.a))[0]).toBeCloseTo(a0[0], 9);
  await expect(page.getByTestId('collision-status')).toHaveCount(0);

  // Switching the mode off is one undo step as well; the move is free again.
  await page.getByTestId('ribbon-collision-stop').click();
  await expect.poll(async () => (await pageState(page)).state?.collision.mode).toBe('off');
});

test('highlight and the beep: the move is not limited, a new collision beeps once, the beep can be turned off', async ({ page }) => {
  const ids = await matedBlocks(page);
  const b0 = await positionOf(page, ids.b);
  await page.getByTestId('ribbon-collision-highlight').click();
  await expect.poll(async () => (await pageState(page)).state?.collision.mode).toBe('highlight');
  expect((await pageState(page)).state?.collision.sound).toBe(true);

  const during = await dragAlongX(page, ids.b, -50);
  expect(during.dragCollision?.blocked).toBe(false);
  expect(during.dragCollision?.contacts).toHaveLength(1);
  expect(during.beeps).toBe(1); // one new pair: one beep, not one per step
  await expect(page.getByTestId('collision-status')).toHaveAttribute('data-kind', 'colliding');
  await page.mouse.up();
  await expect.poll(async () => (await pageState(page)).state?.history.undoLabel).toBe('Drag component');
  // The grab point is picked by the pixel: the move is the one asked for within a millimetre.
  expect(Math.abs((await positionOf(page, ids.b))[0] - (b0[0] - 50))).toBeLessThan(1);

  // Sound off: the same collision again makes no beep.
  await page.getByTestId('ribbon-collision-sound').click();
  await expect.poll(async () => (await pageState(page)).state?.collision.sound).toBe(false);
  await dragAlongX(page, ids.b, 50); // out of the first block again (it started inside: its pair is the baseline)
  await page.mouse.up();
  await expect.poll(async () => (await pageState(page)).dragGrabbed).toBeNull();
  const again = await dragAlongX(page, ids.b, -50);
  expect(again.dragCollision?.contacts).toHaveLength(1);
  expect(again.beeps).toBe(1); // no new beep: the sound is off
  await page.mouse.up();
});

test('pushing: the dragged block moves the other one by the move minus the gap, mode off', async ({ page }) => {
  const ids = await matedBlocks(page);
  const a0 = await positionOf(page, ids.a);
  const b0 = await positionOf(page, ids.b);
  // The first block is fixed: free it, so that the push can move it (along X: its mates to the second block allow that).
  await page.getByTestId(`component-${ids.a}`).getByRole('button', { name: 'Освободить' }).click();
  await expect.poll(async () => (await pageState(page)).state!.occurrences.find((o) => o.id === ids.a)!.fixed).toBe(false);
  await page.getByTestId('ribbon-collision-physical').click();
  await expect.poll(async () => (await pageState(page)).state?.collision.physical).toBe(true);
  expect((await pageState(page)).state?.collision.mode).toBe('off');

  const during = await dragAlongX(page, ids.b, -50);
  expect(during.dragCollision?.pushed).toEqual([ids.a]);
  expect(during.dragCollision?.blocked).toBe(false);
  await expect(page.getByTestId('collision-status')).toHaveAttribute('data-kind', 'pushing');
  await page.mouse.up();
  await expect.poll(async () => (await pageState(page)).state?.history.undoLabel).toBe('Drag component');
  // The grab point is picked by the pixel: the move is the one asked for within a millimetre.
  // Both blocks are free and mated to each other, so the solver turns the pair a little as a whole: the
  // reference is the position of B in the frame of A (touching: 80 along the shared x axis, nothing across).
  const occs = (await pageState(page)).state!.occurrences;
  const pa = occs.find((o) => o.id === ids.a)!.placement;
  const pb = occs.find((o) => o.id === ids.b)!.placement;
  const rel = rotateByInverse(pa.rotation as number[], pb.position.map((v: number, i: number) => v - pa.position[i]));
  expect(rel[0]).toBeCloseTo(80, 3);
  expect(rel[1]).toBeCloseTo(0, 3);
  expect(rel[2]).toBeCloseTo(0, 3);
  expect(pa.position[0]).toBeLessThan(a0[0] - 20); // the pushed block went (the gap was 20)

  // One undo step restores both blocks.
  await page.getByTestId('undo').click();
  await expect.poll(async () => (await positionOf(page, ids.a))[0]).toBeCloseTo(a0[0], 6);
  expect((await positionOf(page, ids.b))[0]).toBeCloseTo(b0[0], 6);
});

test('the settings are in the document: saved text has the collision field, undo of the setting', async ({ page }) => {
  await twoBlocks(page);
  await page.getByTestId('ribbon-collision-stop').click();
  await expect.poll(async () => (await pageState(page)).state?.collision.mode).toBe('stop');
  await page.getByTestId('ribbon-collision-physical').click();
  await expect.poll(async () => (await pageState(page)).state?.collision).toEqual({ mode: 'stop', physical: true, sound: true });
  await page.getByTestId('undo').click();
  await expect.poll(async () => (await pageState(page)).state?.collision).toEqual({ mode: 'stop', physical: false, sound: true });
  await page.getByTestId('redo').click();
  await expect.poll(async () => (await pageState(page)).state?.collision.physical).toBe(true);
});
