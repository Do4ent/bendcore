// Component operations on the assembly page (docs/ui/ASSEMBLY_UI.md, "Операции с компонентами"):
// forming and dissolving a subassembly keep the world poses of the parts and the degrees of
// freedom, a free move and a rotation about a world axis give the analytic poses, the copy with
// mates waits for the new reference of the mate with the housing and undo/redo bring the states
// back; drag and drop in the tree takes a component into a subassembly and out of it.
import { expect, test } from '@playwright/test';
import type { Page } from '@playwright/test';
import path from 'path';

const root = path.resolve(__dirname, '../..');
const fixture = (name: string) => path.join(root, 'tests/assembly-fixtures', name);

interface Entity {
  type: string;
  radius?: number;
}

async function pageState(page: Page) {
  return page.evaluate(async () => {
    await window.bendcoreAssembly!.idle();
    const s = window.bendcoreAssembly!.getState();
    return {
      status: s.status,
      error: s.error,
      occurrences: s.state?.occurrences ?? [],
      mates: s.state?.mates ?? [],
      solve: s.state?.solve ?? null,
      parts: s.parts.map((p) => ({ path: p.path, position: p.world.position as number[] })),
    };
  });
}

const sortedPositions = (s: Awaited<ReturnType<typeof pageState>>) =>
  s.parts.map((p) => p.position).sort((a, b) => a[0] - b[0] || a[1] - b[1] || a[2] - b[2]);

function expectSamePoses(a: number[][], b: number[][]) {
  expect(a.length).toBe(b.length);
  a.forEach((p, i) => p.forEach((v, k) => expect(Math.abs(v - b[i][k])).toBeLessThan(1e-6)));
}

async function faceIndex(page: Page, occ: number, radius: number): Promise<number> {
  const found = await page.evaluate(
    async ([o, r]) =>
      (await window.bendcoreAssembly!.faces([o]))
        .filter((x) => x.entity && (x.entity as Entity).type === 'cylinder' && Math.abs((x.entity as Entity).radius! - r) < 1e-6)
        .map((x) => x.index),
    [occ, radius] as [number, number],
  );
  return found[0];
}

async function clickFace(page: Page, occ: number, face: number) {
  const pt = await page.evaluate(([o, f]) => window.bendcoreAssembly!.faceClientPoint([o], f), [occ, face]);
  expect(pt, `face ${face} of occurrence ${occ} is visible`).not.toBeNull();
  await page.mouse.click(pt!.x, pt!.y);
}

/** Clicks the row of a component at its left edge: the name of a subassembly row can shrink to zero width. */
async function selectRow(page: Page, id: number | string, modifiers: ('Control' | 'Shift')[] = []) {
  await page.getByTestId(`component-${id}`).click({ position: { x: 6, y: 10 }, modifiers });
}

async function ready(page: Page) {
  await page.goto('/');
  await expect.poll(async () => (await pageState(page)).status, { timeout: 120_000 }).toBe('ready');
}

test('form and dissolve a subassembly, free move, rotation, copy with mates, undo/redo', async ({ page }) => {
  await ready(page);
  await page.getByTestId('insert-part-input').setInputFiles(fixture('block.json'));
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(1);
  await page.getByTestId('insert-part-input').setInputFiles(fixture('shaft.json'));
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(2);
  let s = await pageState(page);
  const block = s.occurrences.find((o) => o.name === 'block')!;
  const shaft = s.occurrences.find((o) => o.name === 'shaft')!;
  await clickFace(page, shaft.id, await faceIndex(page, shaft.id, 10));
  await clickFace(page, block.id, await faceIndex(page, block.id, 10));
  await expect(page.getByTestId('mate-type-concentric')).toBeChecked();
  await page.getByTestId('mate-add').click();
  await expect.poll(async () => (await pageState(page)).mates.length).toBe(1);
  s = await pageState(page);
  expect(s.error).toBeNull();
  const dof = s.solve!.totalDof;
  const poses = sortedPositions(s);

  // Form a subassembly of both components (multiple selection with Ctrl in the tree).
  await selectRow(page, block.id);
  await selectRow(page, shaft.id, ['Control']);
  await page.getByTestId('tab-components').click();
  await expect(page.getByTestId('ops-selection')).toContainText('2');
  await page.getByTestId('ops-sub-name').fill('Узел');
  await page.getByTestId('ops-form').click();
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(1);
  s = await pageState(page);
  expect(s.error).toBeNull();
  expect(s.occurrences[0].kind).toBe('assembly');
  expect(s.mates.length).toBe(0);
  expectSamePoses(sortedPositions(s), poses);
  await expect(page.getByTestId('assembly-notice')).toBeVisible();

  // Undo returns the two components and the mate, redo the subassembly.
  await page.getByTestId('undo').click();
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(2);
  s = await pageState(page);
  expect(s.mates.length).toBe(1);
  expect(s.solve!.totalDof).toBe(dof);
  await page.getByTestId('redo').click();
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(1);

  // Dissolve: the components and the mate are back, the poses and the DOF are the same.
  s = await pageState(page);
  await selectRow(page, s.occurrences[0].id);
  await page.getByTestId('ops-dissolve').click();
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(2);
  s = await pageState(page);
  expect(s.error).toBeNull();
  expect(s.mates.length).toBe(1);
  expect(s.solve!.totalDof).toBe(dof);
  expectSamePoses(sortedPositions(s), poses);

  // Free move along X by 10 mm and a 90 degree rotation about the world Z axis.
  const shaft2 = s.occurrences.find((o) => o.name === 'shaft')!;
  const before = s.occurrences.find((o) => o.id === shaft2.id)!.placement.position as number[];
  await selectRow(page, shaft2.id);
  await page.getByTestId('tab-components').click();
  await page.getByTestId('ops-move-mode').selectOption('translateAxis');
  await page.getByTestId('ops-move-axis').selectOption('x');
  await page.getByTestId('ops-move-amount').fill('10');
  await page.getByTestId('ops-move-run').click();
  await expect
    .poll(async () => (await pageState(page)).occurrences.find((o) => o.id === shaft2.id)!.placement.position[0])
    .toBeCloseTo(before[0] + 10, 6);
  await page.getByTestId('ops-move-mode').selectOption('rotateAxis');
  await page.getByTestId('ops-move-axis').selectOption('z');
  await page.getByTestId('ops-move-axis-point').fill('0, 0, 0');
  await page.getByTestId('ops-move-amount').fill('90');
  await page.getByTestId('ops-move-run').click();
  await expect
    .poll(async () => (await pageState(page)).occurrences.find((o) => o.id === shaft2.id)!.placement.position[1])
    .toBeCloseTo(before[0] + 10, 6);
  s = await pageState(page);
  const moved = s.occurrences.find((o) => o.id === shaft2.id)!.placement.position as number[];
  expect(moved[0]).toBeCloseTo(-before[1], 6);
  expect(moved[2]).toBeCloseTo(before[2], 6);

  // Copy with mates: the mate of the copy with the housing waits for a new reference.
  await page.getByTestId('ops-copy-count').fill('1');
  await page.getByTestId('ops-copy-step').fill('0, 0, 100');
  await page.getByTestId('ops-copy-run').click();
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(3);
  await expect(page.getByTestId('ops-pending')).toBeVisible();
  await page.getByTestId('ops-pending-keep').click();
  await expect.poll(async () => (await pageState(page)).mates.length).toBe(2);
  await expect(page.getByTestId('ops-pending')).toHaveCount(0);
  s = await pageState(page);
  expect(s.error).toBeNull();
  await page.getByTestId('undo').click();
  await expect.poll(async () => (await pageState(page)).mates.length).toBe(1);
});

test('drag and drop of a component between the levels of the tree', async ({ page }) => {
  await ready(page);
  await page.getByTestId('insert-part-input').setInputFiles(fixture('block.json'));
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(1);
  await page.getByTestId('insert-part-input').setInputFiles(fixture('shaft.json'));
  await expect.poll(async () => (await pageState(page)).occurrences.length).toBe(2);
  let s = await pageState(page);
  const block = s.occurrences.find((o) => o.name === 'block')!;
  const shaft = s.occurrences.find((o) => o.name === 'shaft')!;
  const poses = sortedPositions(s);

  // A subassembly of the block alone, then the shaft is dragged into it and out again.
  await selectRow(page, block.id);
  await page.getByTestId('tab-components').click();
  await page.getByTestId('ops-form').click();
  await expect.poll(async () => (await pageState(page)).occurrences.some((o) => o.kind === 'assembly')).toBe(true);
  s = await pageState(page);
  const sub = s.occurrences.find((o) => o.kind === 'assembly')!;
  await page.getByTestId(`component-${shaft.id}`).dragTo(page.getByTestId(`component-${sub.id}`));
  await expect.poll(async () => (await pageState(page)).occurrences.find((o) => o.id === sub.id)!.children?.length).toBe(2);
  s = await pageState(page);
  expect(s.error).toBeNull();
  expectSamePoses(sortedPositions(s), poses);

  await page.getByTestId(`component-${sub.id}-${shaft.id}`).dragTo(page.getByTestId('tree-drop-top'));
  await expect.poll(async () => (await pageState(page)).occurrences.find((o) => o.id === sub.id)!.children?.length).toBe(1);
  s = await pageState(page);
  expect(s.error).toBeNull();
  expectSamePoses(sortedPositions(s), poses);
});
