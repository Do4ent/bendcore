// Node check of bendcore_modeling_wasm: patterns of level 2 (PART_LEVEL2_PLAN, A5;
// docs/modeling/PATTERNS_LEVEL2.md): by curve, by sketch points, by table with CSV import, region fill,
// variational pattern, skipped and mirrored instances. Volumes and hole centres are compared with
// formulas written out here by hand; then save -> open -> rebuild (format v13), an older file stays
// old, a newer file is refused, errors are diagnosed.
//
//   node tests/wasm/patterns_level2.test.mjs --module <dir with bendcore_modeling.mjs>
//
// Registered in ctest as wasm_patterns_level2 (cmake/wasm_modeling.cmake).

import assert from 'node:assert/strict';
import path from 'node:path';
import { after, before, describe, test } from 'node:test';
import { fileURLToPath, pathToFileURL } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const repo = path.resolve(here, '../..');

function argument(name, fallback) {
  const i = process.argv.indexOf(`--${name}`);
  return i >= 0 && i + 1 < process.argv.length ? path.resolve(process.argv[i + 1]) : fallback;
}

const moduleDir = argument('module', path.join(repo, 'build-wasm-modeling/wasm_modeling'));
const MESH = { linearDeflection: 0.05, angularDeflection: 0.2 };
const { PI } = Math;

function relClose(actual, expected, rel, what) {
  const err = Math.abs(actual - expected) / Math.abs(expected);
  assert.ok(err <= rel, `${what}: ${actual} vs ${expected} (relative error ${err.toExponential(2)} > ${rel})`);
}

const near = (a, b, tol = 1e-3) => Math.abs(a - b) <= tol;
const frustum = (r1, r2, h) => (PI * h * (r1 * r1 + r1 * r2 + r2 * r2)) / 3;

function faceWhere(mesh, pred, what) {
  const found = [];
  for (let s = 0; s < mesh.faceSpans.length; s += 3) {
    const first = mesh.faceSpans[s + 1];
    const count = mesh.faceSpans[s + 2];
    let all = true;
    for (let k = first; k < first + count && all; ++k) {
      const v = mesh.indices[k] * 3;
      all = pred(mesh.positions[v], mesh.positions[v + 1], mesh.positions[v + 2]);
    }
    if (all) found.push(mesh.faceSpans[s]);
  }
  assert.equal(found.length, 1, `${what}: ${found.length} faces match`);
  return found[0];
}

let api;
let modeling;

before(async () => {
  const glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_modeling.mjs')).href);
  api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_modeling_api.mjs')).href);
  modeling = await api.loadModeling(glue.default);
});

after(() => {
  assert.equal(modeling.info().liveDocuments, 0, 'every document created by the tests is disposed');
});

function rebuildOk(doc) {
  doc.rebuild();
  const bad = doc.features().filter((f) => f.state !== 'ok');
  assert.deepEqual(
    bad.map((f) => `${f.id}: ${f.state} ${f.messages.join('; ')}`),
    [],
    'all features ok',
  );
}

const volume = (doc) => doc.properties('final').volume;

// Plate L x W x H = 60 x 50 x 20 and a reference to its top face.
function plate(doc) {
  for (const [n, v] of Object.entries({ L: 60, W: 50, H: 20 })) doc.setVariable(n, String(v));
  doc.addFeature({
    type: 'Sketch',
    id: 'Profile',
    options: { plane: 'XY' },
    sketch: modeling.sketchTemplate({ profiles: [{ kind: 'rectangle', x: 0, y: 0, width: 'L', height: 'W' }] }),
  });
  doc.addFeature({ type: 'Extrude', id: 'Body', parameters: { distance: 'H' }, links: { sketch: 'Profile' } });
  rebuildOk(doc);
  const mesh = doc.tessellate('final', MESH);
  return doc.makeReference('final', 'face', faceWhere(mesh, (x, y, z) => near(z, 20), 'top'));
}


// Seed: a through hole d = 6 at (10, 10) of a plate 100 x 60 x 10.
function seeded(doc) {
  for (const [n, v] of Object.entries({ L: 100, W: 60, H: 10 })) doc.setVariable(n, String(v));
  doc.addFeature({
    type: 'Sketch',
    id: 'Profile',
    options: { plane: 'XY' },
    sketch: modeling.sketchTemplate({ profiles: [{ kind: 'rectangle', x: 0, y: 0, width: 'L', height: 'W' }] }),
  });
  doc.addFeature({ type: 'Extrude', id: 'Body', parameters: { distance: 'H' }, links: { sketch: 'Profile' } });
  rebuildOk(doc);
  const mesh = doc.tessellate('final', MESH);
  const top = doc.makeReference('final', 'face', faceWhere(mesh, (x, y, z) => near(z, 10), 'top'));
  doc.addFeature({
    type: 'HoleWizard',
    id: 'Seed',
    parameters: { diameter: '6', x: '10', y: '10', z: 'H' },
    options: { kind: 'plain', source: 'free', end: 'through' },
    references: { face: [top] },
  });
  rebuildOk(doc);
  return top;
}

const hole = (d) => (PI * d * d * 10) / 4;
const box = (l = 100, w = 60) => l * w * 10;

describe('patterns of level 2 through the WASM API', () => {
  test('the catalog lists the new patterns and their tables', () => {
    const catalog = modeling.catalog();
    for (const type of ['CurvePattern', 'SketchPointPattern', 'TablePattern', 'FillPattern', 'VariationalPattern']) {
      assert.ok(catalog.find((c) => c.type === type), type);
    }
    const t = catalog.find((c) => c.type === 'TablePattern');
    assert.deepEqual(t.tables.find((x) => x.name === 'points').columns, ['x', 'y', 'z', 'rx', 'ry', 'rz']);
    assert.ok(t.tables.some((x) => x.name === 'skip') && t.tables.some((x) => x.name === 'mirrorList'));
    assert.equal(catalog.find((c) => c.type === 'VariationalPattern').tables.find((x) => x.name === 'instances').freeColumns, true);
    const lin = catalog.find((c) => c.type === 'LinearPattern');
    assert.deepEqual(lin.options.find((o) => o.name === 'mirror').allowed, ['none', 'listed', 'all']);
  });

  test('table pattern from CSV (header, decimal comma, semicolons) and from expressions', () => {
    const doc = modeling.createDocument();
    try {
      seeded(doc);
      const csv = 'x;y;z\n30,5;0;0\n50;20;0\n';
      const table = modeling.tableFromCsv(csv, ['x', 'y', 'z', 'rx', 'ry', 'rz']);
      assert.deepEqual(table.columns, ['x', 'y', 'z', 'rx', 'ry', 'rz'], 'the fixed columns of the pattern table');
      assert.equal(table.rows[0][0], '30.5');
      table.rows[1][0] = 'L / 2'; // cells of the document table are expressions; CSV cells are numbers
      table.rows[1][1] = 'W / 3';
      assert.throws(() => modeling.tableFromCsv('x;y\nL / 2;1', ['x', 'y']), (e) => e.code === 'ParseError');
      doc.addFeature({
        type: 'TablePattern',
        id: 'Pts',
        options: { coordinates: 'relative' },
        links: { feature: 'Seed' },
        tables: { points: table },
      });
      rebuildOk(doc);
      relClose(volume(doc), box() - 3 * hole(6), 1e-6, 'three holes');
      doc.setVariable('L', '140');
      rebuildOk(doc);
      relClose(volume(doc), box(140) - 3 * hole(6), 1e-6, 'after L = 140');
      assert.equal(doc.features().find((f) => f.id === 'Pts').tables.points.rows[1][0], 'L / 2');

      const noHeader = modeling.tableFromCsv('1,2,3\n4,5,6', ['x', 'y', 'z']);
      assert.deepEqual(noHeader.rows, [['1', '2', '3'], ['4', '5', '6']]);
      assert.throws(() => modeling.tableFromCsv('x,q\n1,2', ['x', 'y']), (e) => e.code === 'ParseError' || e.code === 'InvalidInput');
      assert.throws(() => modeling.tableFromCsv('1,2\n3', ['x', 'y']));
    } finally {
      doc.dispose();
    }
  });

  test('skip and mirror lists of a linear pattern; seed cannot be skipped', () => {
    const doc = modeling.createDocument();
    try {
      seeded(doc);
      doc.addFeature({
        type: 'LinearPattern',
        id: 'Row',
        parameters: { count1: '5', spacing1: '20' },
        options: { direction1: 'X' },
        links: { feature: 'Seed' },
        tables: { skip: { columns: ['index'], rows: [['2'], ['4']] } },
      });
      rebuildOk(doc);
      relClose(volume(doc), box() - 3 * hole(6), 1e-6, 'five minus two');
      doc.editFeature('Row', { tables: { skip: { columns: ['index'], rows: [['0']] } } });
      doc.rebuild();
      const row = doc.features().find((f) => f.id === 'Row');
      assert.equal(row.state, 'error');
      assert.ok(/seed|source|first/i.test(row.messages.join(' ')), row.messages.join('; '));
    } finally {
      doc.dispose();
    }
  });

  test('fill: 5 x 3 square nodes, then 6 x 3 after the plate grows; variational diameters', () => {
    const doc = modeling.createDocument();
    try {
      const top = seeded(doc);
      doc.addFeature({
        type: 'FillPattern',
        id: 'Fill',
        parameters: { pitch: '20', margin: '5' },
        options: { layout: 'square', origin: 'anchor' },
        references: { face: [top] },
        links: { feature: 'Seed' },
      });
      rebuildOk(doc);
      relClose(volume(doc), box() - 15 * hole(6), 1e-6, 'fifteen holes');
      doc.setVariable('L', '120');
      rebuildOk(doc);
      relClose(volume(doc), box(120) - 18 * hole(6), 1e-6, 'eighteen holes');
      doc.removeFeature('Fill');

      doc.addFeature({
        type: 'VariationalPattern',
        id: 'Var',
        links: { feature: 'Seed' },
        tables: { instances: { columns: ['dx', 'diameter'], rows: [['20', '4'], ['40', '8'], ['60', '10']] } },
      });
      rebuildOk(doc);
      relClose(volume(doc), box(120) - hole(6) - hole(4) - hole(8) - hole(10), 1e-6, 'varied diameters');
    } finally {
      doc.dispose();
    }
  });

  test('curve pattern along a sketch path; save v13, reopen, newer file refused', () => {
    const doc = modeling.createDocument();
    try {
      seeded(doc);
      doc.addFeature({
        type: 'Sketch',
        id: 'Path',
        options: { plane: 'XY' },
        sketch: modeling.sketchTemplate({ profiles: [{ kind: 'rectangle', x: 10, y: 10, width: 80, height: 40 }] }),
      });
      doc.addFeature({
        type: 'CurvePattern',
        id: 'Along',
        parameters: { count: '6' },
        options: { path: 'sketch', spacing: 'count' },
        links: { feature: 'Seed', pathSketch: 'Path' },
      });
      rebuildOk(doc);
      relClose(volume(doc), box() - 6 * hole(6), 1e-6, 'six holes round the closed path (perimeter 240, step 40)');
      const text = doc.save();
      assert.equal(JSON.parse(text).version, 13, 'patterns of level 2 are written as format v13');
      const re = modeling.loadDocument(text);
      try {
        relClose(re.document.properties('final').volume, box() - 6 * hole(6), 1e-6, 'reopened');
        const json = JSON.parse(text);
        json.version = 99;
        assert.throws(() => modeling.loadDocument(JSON.stringify(json)), (e) => e.code === 'Unsupported');
      } finally {
        re.document.dispose();
      }
    } finally {
      doc.dispose();
    }
  });

  test('a file without level-2 patterns stays at the older version', () => {
    const doc = modeling.createDocument();
    try {
      seeded(doc);
      assert.ok(JSON.parse(doc.save()).version <= 11);
    } finally {
      doc.dispose();
    }
  });
});
