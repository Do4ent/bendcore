// Text in the sketch, Wrap and Emboss in the part modeling page (PART_LEVEL2_PLAN C1,
// docs/modeling/TEXT_WRAP.md): the Text tool puts glyph curves into the sketch, the glyphs are regions with the area of
// the letter in the font file, the extrusion has the volume S d and follows the text height edited in the panel; the
// panels of Wrap and Emboss follow their options.
import { expect, test, Page } from '@playwright/test';
import fs from 'fs';

const GROUP = 1_000_000;

interface EditorState {
  curves: { entity: number; type: string; construction: boolean }[];
  regions: { index: number; area: number; selected: boolean }[] | null;
  message: string | null;
}

declare global {
  interface Window {
    bendcoreSketchEditor?: { getState(): EditorState; sketchToClient(x: number, y: number): { x: number; y: number } };
    bendcorePartModeler?: {
      getState(): { features: { id: string; type: string; state: string; messages: string[] }[]; properties: { volume: number | null } | null };
      idle(): Promise<void>;
    };
  }
}

const editor = (page: Page) =>
  page.evaluate(async () => {
    await window.bendcorePartModeler!.idle();
    return window.bendcoreSketchEditor!.getState();
  });
const modeler = (page: Page) =>
  page.evaluate(async () => {
    await window.bendcorePartModeler!.idle();
    return window.bendcorePartModeler!.getState();
  });

async function click(page: Page, x: number, y: number) {
  const p = await page.evaluate(([a, b]) => window.bendcoreSketchEditor!.sketchToClient(a, b), [x, y]);
  await page.mouse.click(p.x, p.y);
}

/** Area of the letter I at cap height h from the glyph header of the font file (a rectangle). */
function areaOfI(h: number): number {
  const file = ['/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf', process.env.BENDCORE_DRAWING_FONT ?? ''].find((f) => f && fs.existsSync(f));
  if (!file) throw new Error('DejaVuSans.ttf is not installed');
  const b = fs.readFileSync(file);
  const tables: Record<string, number> = {};
  for (let i = 0; i < b.readUInt16BE(4); ++i) tables[b.toString('latin1', 12 + 16 * i, 16 + 16 * i)] = b.readUInt32BE(20 + 16 * i);
  const longLoca = b.readInt16BE(tables.head + 50) !== 0;
  // cmap format 4, platform 3 / encoding 1
  let sub = -1;
  for (let i = 0; i < b.readUInt16BE(tables.cmap + 2); ++i) {
    const o = tables.cmap + 4 + 8 * i;
    if (b.readUInt16BE(o) === 3 && b.readUInt16BE(o + 2) === 1) sub = tables.cmap + b.readUInt32BE(o + 4);
  }
  const segX2 = b.readUInt16BE(sub + 6);
  const ends = sub + 14, starts = ends + segX2 + 2, deltas = starts + segX2, ranges = deltas + segX2;
  const header = (code: number) => {
    let glyph = 0;
    for (let s = 0; s < segX2; s += 2) {
      if (b.readUInt16BE(ends + s) >= code) {
        const ro = b.readUInt16BE(ranges + s);
        glyph = ro === 0 ? (code + b.readInt16BE(deltas + s)) & 0xffff : b.readUInt16BE(ranges + s + ro + 2 * (code - b.readUInt16BE(starts + s)));
        break;
      }
    }
    return tables.glyf + (longLoca ? b.readUInt32BE(tables.loca + 4 * glyph) : 2 * b.readUInt16BE(tables.loca + 2 * glyph));
  };
  const g = header(73);
  const w = b.readInt16BE(g + 6) - b.readInt16BE(g + 2);
  const hh = b.readInt16BE(g + 8) - b.readInt16BE(g + 4);
  // Cap height: OS/2 sCapHeight (version >= 2), otherwise yMax of the glyph H.
  const os2 = tables['OS/2'];
  let cap = b.readUInt16BE(os2) >= 2 ? b.readInt16BE(os2 + 88) : 0;
  if (cap <= 0) cap = b.readInt16BE(header(72) + 8);
  const k = h / cap;
  return w * k * hh * k;
}

async function expectVolume(page: Page, expected: number, rel = 1e-6) {
  await expect
    .poll(async () => {
      const v = (await modeler(page)).properties?.volume;
      return v === null || v === undefined ? Infinity : Math.abs(v - expected) / expected;
    })
    .toBeLessThan(rel);
}

test.beforeEach(async ({ page }) => {
  page.on('pageerror', (e) => console.log('pageerror:', e.message));
  await page.goto('/');
  await expect(page.getByTestId('modeling-status')).toHaveText('Ядро готово');
});

test('text tool: glyph curves are regions with the area of the letter; the extrusion follows the text height', async ({ page }) => {
  await page.getByTestId('sketch-draw').click();
  await expect(page.getByTestId('sketch-panel')).toBeVisible();
  await page.getByTestId('tool-text').click();
  await page.getByTestId('sketch-param-textString').fill('I');
  await page.getByTestId('sketch-param-textHeight').fill('10');
  await click(page, 5, 5);
  await expect.poll(async () => (await editor(page)).curves.filter((c) => c.type === 'text').length).toBeGreaterThan(0);
  const s = await editor(page);
  expect(s.curves.filter((c) => c.type === 'text').every((c) => c.entity > GROUP)).toBe(true);
  expect(s.regions).not.toBeNull();
  expect(Math.abs(s.regions!.reduce((a, r) => a + r.area, 0) - areaOfI(10)) / areaOfI(10)).toBeLessThan(1e-6);
  await page.getByTestId('sketch-exit').click();
  await expect(page.getByTestId('sketch-panel')).toHaveCount(0);

  await page.getByTestId('add-Extrude').click();
  await page.getByTestId('param-distance').fill('3');
  await page.getByTestId('panel-ok').click();
  await expect(page.getByTestId('feature-panel')).toHaveCount(0);
  await expectVolume(page, areaOfI(10) * 3);

  // Edit the sketch: select the text, change the height; the dependent extrusion follows.
  const sketchId = (await modeler(page)).features[0].id;
  await page.getByTestId(`tree-menu-${sketchId}`).click();
  await page.getByTestId('action-editSketch').click();
  await expect(page.getByTestId('sketch-panel')).toBeVisible();
  await page.getByTestId('sketch-fit').click();
  const glyph = (await editor(page)).curves.find((c) => c.type === 'text')!;
  expect(glyph).toBeDefined();
  // A click on the outline of the letter selects the whole text (the left edge of the I at x = 5 + side bearing).
  const outline = await page.evaluate(() => window.bendcoreSketchEditor!.sketchToClient(5, 5));
  expect(outline.x).toBeGreaterThan(0);
  await page.getByTestId('sketch-fit').click();
  await page.getByTestId('tool-select').click();
  const before = (await editor(page)).curves.filter((c) => c.type === 'text').length;
  expect(before).toBeGreaterThan(0);
  // Pick through the context of the first text curve: its midpoint is on the outline.
  const mid = await page.evaluate(async () => {
    const st = window.bendcoreSketchEditor!.getState() as unknown as { curves: { type: string; midpoint: [number, number] | null }[] };
    return st.curves.find((c) => c.type === 'text' && c.midpoint)?.midpoint ?? null;
  });
  if (mid) await click(page, mid[0], mid[1]);
  await expect(page.getByTestId('sketch-text-edit')).toBeVisible();
  await page.getByTestId('sketch-text-height').fill('20');
  await page.getByTestId('sketch-text-height').press('Enter');
  await expect.poll(async () => Math.abs((await editor(page)).regions!.reduce((a, r) => a + r.area, 0) - areaOfI(20)) / areaOfI(20)).toBeLessThan(1e-6);
  await page.getByTestId('sketch-exit').click();
  await expect(page.getByTestId('sketch-panel')).toHaveCount(0);
  await expectVolume(page, areaOfI(20) * 3);
  expect((await modeler(page)).features.map((f) => f.state)).toEqual(['ok', 'ok']);
});

test('Wrap and Emboss: the ribbon group, the panels and their options', async ({ page }) => {
  await expect(page.getByTestId('add-Wrap')).toBeVisible();
  await expect(page.getByTestId('add-Emboss')).toBeVisible();
  await page.getByTestId('add-Wrap').click();
  await expect(page.getByTestId('feature-panel')).toHaveAttribute('data-type', 'Wrap');
  await expect(page.getByTestId('slot-face')).toBeVisible();
  await expect(page.getByTestId('link-sketch')).toBeVisible();
  await expect(page.getByTestId('param-shiftX')).toBeVisible();
  await expect(page.getByTestId('param-rotation')).toBeVisible();
  await expect(page.getByTestId('option-method')).toBeVisible();
  await page.getByTestId('panel-cancel').click();
  await page.getByTestId('add-Emboss').click();
  await expect(page.getByTestId('feature-panel')).toHaveAttribute('data-type', 'Emboss');
  await expect(page.getByTestId('param-depth')).toBeVisible();
  await expect(page.getByTestId('option-kind')).toBeVisible();
  await expect(page.getByTestId('link-source')).toBeVisible();
  await page.getByTestId('option-kind').selectOption('engrave');
  await expect(page.getByTestId('option-kind')).toHaveValue('engrave');
});
