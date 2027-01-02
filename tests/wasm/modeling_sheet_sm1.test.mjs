// Node check of bendcore_modeling_wasm: sheet metal stage SM-1 (docs/modeling/SHEET_METAL_SM1.md):
// tab (SheetTab), unfold and fold with a choice of bends, no bends (SheetNoBends) through the JS API.
// References are hand formulas: prism volumes, the neutral layer length pi (R + K s) alpha / 180, the
// bounding boxes from the straight lengths of the profile.
//
//   node tests/wasm/modeling_sheet_sm1.test.mjs --module <dir with bendcore_modeling.mjs>
//
// Registered in ctest as wasm_modeling_sheet_sm1 (cmake/wasm_modeling.cmake).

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
const { PI } = Math;
const MESH = { linearDeflection: 0.02, angularDeflection: 0.1 };
const near = (a, b, tol = 1e-3) => Math.abs(a - b) <= tol;

function relClose(actual, expected, rel, what) {
  const err = Math.abs(actual - expected) / Math.abs(expected);
  assert.ok(err <= rel, `${what}: ${actual} vs ${expected} (relative error ${err.toExponential(2)} > ${rel})`);
}

// Face whose every triangle vertex satisfies pred(x, y, z); exactly one must match.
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

let modeling;

before(async () => {
  const glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_modeling.mjs')).href);
  const api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_modeling_api.mjs')).href);
  modeling = await api.loadModeling(glue.default);
});

after(() => {
  assert.equal(modeling.info().liveDocuments, 0, 'every document created by the tests is disposed');
});

function rebuildOk(doc) {
  doc.rebuild();
  const bad = doc.features().filter((f) => f.state !== 'ok');
  assert.deepEqual(bad.map((f) => `${f.id}: ${f.state} ${f.messages.join('; ')}`), [], 'all features ok');
}

const volume = (doc) => doc.properties('final').volume;
const box = (doc) => doc.properties('final').boundingBox;
const ba = (R, K, s) => (PI * (R + K * s) * 90) / 180;

// Open chain through fixed points joined by lines.
function chain(points) {
  const point = ([x, y]) => ({ x: String(x), y: String(y), fixed: true });
  const line = (start, end) => ({ type: 'line', start, end, center: -1, radius: '0', counterClockwise: true, construction: false, projection: -1 });
  return { points: points.map(point), geometry: points.slice(1).map((_, i) => line(i, i + 1)), constraints: [], regions: [] };
}

describe('sheet metal SM-1', () => {
  const s = 2, R = 3, K = 0.44, depth = 30;
  const outer = R + s;
  const BA = ba(R, K, s);

  // U channel 50 x 30 (outer contour on side A, thickness inside).
  function channel(doc) {
    doc.setSheetMetal({ thickness: String(s), radius: String(R), kFactor: String(K) });
    doc.addFeature({
      type: 'Sketch', id: 'Profile', options: { plane: 'XY', contour: 'open' },
      sketch: chain([[0, 30], [0, 0], [50, 0], [50, 30]]),
    });
    doc.addFeature({ type: 'SheetBaseFlange', id: 'Base', parameters: { depth: String(depth) }, options: { side: 'left' }, links: { sketch: 'Profile' } });
    rebuildOk(doc);
  }

  // Side A face of the left bend: the cylinder of radius R + s around the axis (R + s, R + s).
  function leftBendFace(doc) {
    const mesh = doc.tessellate('final', MESH);
    return doc.makeReference('final', 'face', faceWhere(mesh, (x, y) => near(Math.hypot(x - outer, y - outer), outer, 1e-2) && x < outer + 1e-3 && y < outer + 1e-3, 'left bend'));
  }

  const straight = (30 - outer) * 2 + (50 - 2 * outer);
  const sector = depth * (PI / 4) * (outer * outer - R * R);

  test('catalog lists the new commands', () => {
    const types = modeling.catalog().map((c) => c.type);
    for (const t of ['SheetTab', 'SheetNoBends']) assert.ok(types.includes(t), `catalog has ${t}`);
    const fold = modeling.catalog().find((c) => c.type === 'SheetFold');
    assert.ok(fold.options.some((o) => o.name === 'bends'), 'fold has the bends option');
  });

  test('unfold of one chosen bend and fold of the chosen bends', () => {
    const doc = modeling.createDocument();
    try {
      channel(doc);
      const folded = volume(doc);
      relClose(folded, depth * s * straight + 2 * sector, 1e-6, 'folded volume');
      doc.addFeature({ type: 'SheetUnfold', id: 'Half', references: { bends: [leftBendFace(doc)] } });
      rebuildOk(doc);
      relClose(volume(doc), depth * s * (straight + BA) + sector, 1e-6, 'one bend unfolded: volume');
      const b = box(doc);
      assert.ok(near(b.min[0], outer - BA - (30 - outer), 1e-3), `x min ${b.min[0]}`);
      assert.ok(near(b.max[0], 50, 1e-3), `x max ${b.max[0]}`);
      doc.addFeature({ type: 'SheetFold', id: 'Back', links: { unfold: 'Half' } });
      rebuildOk(doc);
      relClose(volume(doc), folded, 1e-6, 'fold restores the volume');
    } finally {
      doc.dispose();
    }
  });

  test('a fold with an unknown bend id lists the unfolded bends', () => {
    const doc = modeling.createDocument();
    try {
      channel(doc);
      doc.addFeature({ type: 'SheetUnfold', id: 'Flat' });
      doc.addFeature({ type: 'SheetFold', id: 'Some', options: { bends: 'B1' }, links: { unfold: 'Flat' } });
      rebuildOk(doc);
      relClose(volume(doc), depth * s * (straight + BA) + sector, 1e-6, 'one of two bends folded');
      doc.removeFeature('Some');
      doc.addFeature({ type: 'SheetFold', id: 'Bad', options: { bends: 'B9' }, links: { unfold: 'Flat' } });
      doc.rebuild();
      const f = doc.features().find((x) => x.id === 'Bad');
      assert.equal(f.state, 'error');
      assert.ok(f.messages.join(' ').includes('B1, B2'), f.messages.join(' '));
    } finally {
      doc.dispose();
    }
  });

  test('no bends replaces the bend by flat material; the flat pattern area stays', () => {
    const doc = modeling.createDocument();
    try {
      channel(doc);
      const area0 = doc.flatPattern().area;
      relClose(area0, (straight + 2 * BA) * depth, 1e-6, 'flat area before');
      doc.addFeature({ type: 'SheetNoBends', id: 'NoBend', references: { bends: [leftBendFace(doc)] } });
      rebuildOk(doc);
      relClose(volume(doc), depth * s * (straight + BA) + sector, 1e-6, 'volume after no bends');
      const flat = doc.flatPattern();
      assert.equal(flat.bends.length, 1);
      relClose(flat.area, area0, 1e-6, 'flat area after');
    } finally {
      doc.dispose();
    }
  });

  test('tab extends the plate; the rebuild follows the sketch size', () => {
    const doc = modeling.createDocument();
    try {
      doc.setSheetMetal({ thickness: String(s), radius: String(R), kFactor: String(K) });
      doc.setVariable('TabW', '20');
      doc.addFeature({
        type: 'Sketch', id: 'Outline', options: { plane: 'XY' },
        sketch: modeling.sketchTemplate({ profiles: [{ kind: 'rectangle', x: 0, y: 0, width: '100', height: '60' }] }),
      });
      doc.addFeature({ type: 'SheetBaseFlange', id: 'Base', links: { sketch: 'Outline' } });
      rebuildOk(doc);
      const top = doc.makeReference('final', 'face', faceWhere(doc.tessellate('final', MESH), (x, y, z) => near(z, s), 'top'));
      doc.addFeature({
        type: 'Sketch', id: 'TabSketch', options: { plane: 'XY' },
        sketch: modeling.sketchTemplate({ profiles: [{ kind: 'rectangle', x: '100', y: '10', width: 'TabW', height: '20' }] }),
      });
      doc.addFeature({ type: 'SheetTab', id: 'Tab', references: { face: [top] }, links: { sketch: 'TabSketch' } });
      rebuildOk(doc);
      relClose(volume(doc), 100 * 60 * s + 20 * 20 * s, 1e-6, 'plate + tab');
      relClose(doc.flatPattern().area, 100 * 60 + 20 * 20, 1e-6, 'flat area with the tab');
      doc.setVariable('TabW', '35');
      rebuildOk(doc);
      relClose(volume(doc), 100 * 60 * s + 35 * 20 * s, 1e-6, 'plate + wider tab');
      const b = box(doc);
      assert.ok(near(b.max[0], 135, 1e-3), `x max ${b.max[0]}`);
    } finally {
      doc.dispose();
    }
  });

  test('tab with a rounded contour is accepted on a flat plate (SM-FIX)', () => {
    const doc = modeling.createDocument();
    try {
      doc.setSheetMetal({ thickness: String(s), radius: String(R), kFactor: String(K) });
      doc.addFeature({
        type: 'Sketch', id: 'Outline', options: { plane: 'XY' },
        sketch: modeling.sketchTemplate({ profiles: [{ kind: 'rectangle', x: 0, y: 0, width: '100', height: '60' }] }),
      });
      doc.addFeature({ type: 'SheetBaseFlange', id: 'Base', links: { sketch: 'Outline' } });
      rebuildOk(doc);
      const top = doc.makeReference('final', 'face', faceWhere(doc.tessellate('final', MESH), (x, y, z) => near(z, s), 'top'));
      // A disc of radius 10 centred on the edge x = 100: half of it is new material.
      doc.addFeature({
        type: 'Sketch', id: 'EarSketch', options: { plane: 'XY' },
        sketch: modeling.sketchTemplate({ profiles: [{ kind: 'circle', cx: 100, cy: 30, radius: 10 }] }),
      });
      doc.addFeature({ type: 'SheetTab', id: 'Tab', references: { face: [top] }, links: { sketch: 'EarSketch' } });
      rebuildOk(doc);
      relClose(volume(doc), (100 * 60 + (PI * 100) / 2) * s, 1e-6, 'plate + half disc');
    } finally {
      doc.dispose();
    }
  });
});
