// Node check of bendcore_drawing_wasm: free tables through the JS API (format v11, docs/drawing/SHEET_TABLES.md).
// A3 landscape ESKD: frame x 20...415, y 5...292; a column of tables takes at most 142 mm. Reference values:
// 4 columns 20/30/30/20 and 5 rows of 7 mm give 100 x 35 mm at the right top corner; 40 data rows with a header
// go to three columns of 19, 18 and 3 rows; 100 rows of a 100 mm wide table go to three sheets as 37 + 36 + 27.
//
//   node tests/wasm/drawing_free_tables.test.mjs --module <dir with bendcore_drawing.mjs>

import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { after, before, describe, test } from 'node:test';
import { fileURLToPath, pathToFileURL } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const repo = path.resolve(here, '../..');

function argument(name, fallback) {
  const i = process.argv.indexOf(`--${name}`);
  return i >= 0 && i + 1 < process.argv.length ? path.resolve(process.argv[i + 1]) : fallback;
}

const moduleDir = argument('module', path.join(repo, 'build-wasm-drawing/wasm_drawing'));
const partJson = fs.readFileSync(path.join(here, 'fixtures/bracket.part.json'), 'utf8');
const PROPS = { designation: 'РД.10.001', name: 'Кронштейн', material: 'Сталь 20', density: 7850 };

let api;
let kernel;
before(async () => {
  const glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_drawing.mjs')).href);
  api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_drawing_api.mjs')).href);
  kernel = await api.loadDrawingKernel(glue.default);
  const fontPath = argument('font', path.join(moduleDir, 'DejaVuSans.ttf'));
  kernel.setFont(new Uint8Array(fs.readFileSync(fontPath)), path.basename(fontPath));
});
after(() => assert.equal(kernel.info().liveDrawings, 0, 'every drawing is disposed'));

const sheetOf = (d, id = 'S1') => d.describe().sheets.find((s) => s.id === id);
const tableOf = (d, id, sheet = 'S1') => sheetOf(d, sheet).freeTables.find((t) => t.id === id);
const grid = (rows, cols) => [
  Array.from({ length: cols }, (_, c) => `G${c + 1}`),
  ...Array.from({ length: rows }, (_, r) => [`row${r + 1}`, ...Array(cols - 1).fill('')]),
];
const kernelError = (fn, part) => assert.throws(fn, (e) => e instanceof api.KernelError && e.message.includes(part));
const near = (a, b) => assert.ok(Math.abs(a - b) < 1e-6, `${a} != ${b}`);

const withDrawing = (body) => {
  const d = kernel.createFromPart(partJson, { properties: PROPS });
  try {
    body(d);
  } finally {
    d.dispose();
  }
};

describe('free tables', () => {
  test('size, place in the corner, ids, undo and redo, removal', () => {
    withDrawing((d) => {
      const first = d.addFreeTable('S1', { cells: grid(4, 4), columnWidths: [20, 30, 30, 20] });
      assert.equal(first.id, 'TB1');
      const t = tableOf(d, 'TB1');
      near(t.width, 100);
      near(t.chunks[0].box[0], 315);
      near(t.chunks[0].box[1], 257);
      near(t.chunks[0].box[2], 415);
      near(t.chunks[0].box[3], 292);
      assert.equal(d.addFreeTable('S1', { cells: [['a']] }).id, 'TB2');
      near(tableOf(d, 'TB2').chunks[0].box[3], 292 - 38);
      d.undo();
      assert.equal(sheetOf(d).freeTables.length, 1);
      d.redo();
      assert.equal(sheetOf(d).freeTables.length, 2);
      d.removeAnnotation('S1', 'TB2');
      assert.equal(sheetOf(d).freeTables.length, 1);
    });
  });

  test('CSV, properties, cell edits, merge, split, insert and remove', () => {
    withDrawing((d) => {
      const { id, csvPadded } = d.addFreeTable('S1', { csv: '\uFEFF"x;y";z\r\n"a""b"', caption: 'Крепёж' });
      assert.equal(csvPadded, true);
      assert.deepEqual(tableOf(d, id).cells, [['x;y', 'z'], ['a"b', '']]);
      d.setFreeTableCell('S1', id, 1, 1, '{designation}');
      assert.equal(tableOf(d, id).cells[1][1], '{designation}', 'the document keeps the reference');
      d.insertFreeTableRows('S1', id, 2, 2);
      d.mergeFreeTableCells('S1', id, { row: 2, col: 0, rows: 2, cols: 2 });
      assert.deepEqual(tableOf(d, id).merges, [{ row: 2, col: 0, rows: 2, cols: 2 }]);
      d.insertFreeTableColumns('S1', id, 1, 1);
      assert.deepEqual(tableOf(d, id).merges, [{ row: 2, col: 0, rows: 2, cols: 3 }]);
      d.removeFreeTableColumns('S1', id, 1, 1);
      d.unmergeFreeTableCells('S1', id, 3, 1);
      assert.deepEqual(tableOf(d, id).merges, []);
      d.removeFreeTableRows('S1', id, 2, 2);
      assert.equal(tableOf(d, id).cells.length, 2);
      d.setFreeTable('S1', id, { columnWidths: [30, 40], placement: 'at', at: [50, 200] });
      near(tableOf(d, id).chunks[0].box[0], 50);
      near(tableOf(d, id).chunks[0].box[3], 200);
    });
  });

  test('errors are diagnostics and leave the drawing as it was', () => {
    withDrawing((d) => {
      d.addFreeTable('S1', { cells: [['Длинноеслово', '']], columnWidths: [60, 10] });
      kernelError(() => d.setFreeTable('S1', 'TB1', { columnWidths: [10, 10] }), 'does not fit the column');
      kernelError(() => d.mergeFreeTableCells('S1', 'TB1', { row: 0, col: 0, rows: 5, cols: 1 }), 'outside the table');
      kernelError(() => d.addFreeTable('S1', { csv: '"abc' }), 'unterminated quote at line 1');
      kernelError(() => d.addFreeTable('S1', { cells: [['{scale}']] }), "'scale' is not available");
      kernelError(() => d.addFreeTable('S1', { cells: [['a']], csv: 'a' }), 'not both');
      kernelError(() => d.removeFreeTableRows('S1', 'TB1', 0, 1), 'rows to remove');
      near(tableOf(d, 'TB1').columnWidths[0], 60);
      assert.equal(sheetOf(d).freeTables.length, 1);
    });
  });

  test('columns: 19 + 18 + 3 rows', () => {
    withDrawing((d) => {
      d.addFreeTable('S1', { cells: grid(40, 3), columnWidths: [20, 20, 20], overflow: 'columns' });
      const chunks = tableOf(d, 'TB1').chunks;
      assert.deepEqual(chunks.map((c) => c.lastRow - c.firstRow + 1), [19, 18, 3]);
      assert.deepEqual(chunks.map((c) => c.column), [0, 1, 2]);
      near(chunks[1].box[2], 415 - 63);
    });
  });

  test('following sheets: 37 + 36 + 27 rows, or a warning with the number of sheets to add', () => {
    withDrawing((d) => {
      const r = d.addFreeTable('S1', { cells: grid(100, 2), columnWidths: [50, 50], overflow: 'sheets' });
      assert.equal(r.tableSheetsNeeded, 2);
      assert.ok(r.warnings.some((w) => w.includes("table 'TB1' needs more sheets: 2")), r.warnings.join('; '));
      assert.equal(d.describe().tableSheetsNeeded, 2);
      d.addSheet({});
      d.addSheet({});
      assert.equal(d.describe().tableSheetsNeeded, 0);
      const chunks = tableOf(d, 'TB1').chunks;
      const bySheet = (id) => chunks.filter((c) => c.sheet === id).reduce((n, c) => n + c.lastRow - c.firstRow + 1, 0);
      assert.deepEqual(['S1', 'S2', 'S3'].map(bySheet), [37, 36, 27]);
    });
  });
});
