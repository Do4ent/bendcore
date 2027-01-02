// Node check of bendcore_modeling_wasm: sheet metal stage SM-2 (docs/modeling/SHEET_METAL_SM2.md):
// rip (SheetRip), insert bends (SheetInsertBends), weld corner (SheetWeldCorner) through the JS API.
// References are hand formulas: the slit volume sqrt(2) g t H at a right-angle corner of a tray, the
// fillet pair (1 - pi/4)((R + t)^2 - R^2) D of a bracket, the flat length (A - R - t) + (B - R - t)
// + pi/2 (R + K t), the fillet weld leg^2/2 * L.
//
//   node tests/wasm/modeling_sheet_sm2.test.mjs --module <dir with bendcore_modeling.mjs>
//
// Registered in ctest as wasm_modeling_sheet_sm2 (cmake/wasm_modeling.cmake).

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
const { PI, SQRT2 } = Math;
const MESH = { linearDeflection: 0.02, angularDeflection: 0.1 };
const near = (a, b, tol = 1e-3) => Math.abs(a - b) <= tol;

function relClose(actual, expected, rel, what) {
  const err = Math.abs(actual - expected) / Math.abs(expected);
  assert.ok(err <= rel, `${what}: ${actual} vs ${expected} (relative error ${err.toExponential(2)} > ${rel})`);
}

// Edge whose every polyline point satisfies pred(x, y, z); exactly one must match.
function edgeWhere(mesh, pred, what) {
  const found = mesh.edges.filter((e) => {
    for (let i = 0; i < e.points.length; i += 3) {
      if (!pred(e.points[i], e.points[i + 1], e.points[i + 2])) return false;
    }
    return true;
  });
  assert.equal(found.length, 1, `${what}: ${found.length} edges match`);
  return found[0].edgeIndex;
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

// Closed polygon through fixed points.
function polygon(points) {
  const point = ([x, y]) => ({ x: String(x), y: String(y), fixed: true });
  const line = (start, end) => ({ type: 'line', start, end, center: -1, radius: '0', counterClockwise: true, construction: false, projection: -1 });
  const n = points.length;
  return { points: points.map(point), geometry: points.map((_, i) => line(i, (i + 1) % n)), constraints: [], regions: [] };
}

describe('sheet metal SM-2', () => {
  test('rip: a slit through the corner of a tray, the rebuild follows the box size', () => {
    const doc = modeling.createDocument();
    try {
      const t = 2, g = 0.5;
      doc.setVariable('L', '100');
      doc.setVariable('W', '60');
      doc.setVariable('H', '20');
      doc.addFeature({
        type: 'Sketch', id: 'Outline', options: { plane: 'XY' },
        sketch: modeling.sketchTemplate({ profiles: [{ kind: 'rectangle', x: 0, y: 0, width: 'L', height: 'W' }] }),
      });
      doc.addFeature({ type: 'Extrude', id: 'Body', parameters: { distance: 'H' }, links: { sketch: 'Outline' } });
      rebuildOk(doc);
      const top = doc.makeReference('final', 'face', faceWhere(doc.tessellate('final', MESH), (x, y, z) => near(z, 20), 'top'));
      doc.addFeature({ type: 'Shell', id: 'Walls', parameters: { thickness: String(t) }, references: { faces: [top] } });
      rebuildOk(doc);
      const tray = (l, w, h) => l * w * h - (l - 2 * t) * (w - 2 * t) * (h - t);
      relClose(volume(doc), tray(100, 60, 20), 1e-6, 'tray');
      const corner = doc.makeReference('final', 'edge', edgeWhere(doc.tessellate('final', MESH), (x, y) => near(x, 0) && near(y, 0), 'corner'));
      doc.addFeature({ type: 'SheetRip', id: 'Rip', parameters: { gap: String(g) }, references: { edges: [corner] } });
      rebuildOk(doc);
      relClose(volume(doc), tray(100, 60, 20) - SQRT2 * g * t * 18, 1e-6, 'tray with a slit');
      doc.setVariable('L', '140');
      doc.setVariable('H', '30');
      rebuildOk(doc);
      relClose(volume(doc), tray(140, 60, 30) - SQRT2 * g * t * 28, 1e-6, 'wider and higher tray with a slit');
    } finally {
      doc.dispose();
    }
  });

  test('insert bends: a bracket with a sharp corner becomes a sheet with a bend', () => {
    const doc = modeling.createDocument();
    try {
      const A = 40, B = 30, t = 2, D = 30, R = 3, K = 0.44;
      doc.setSheetMetal({ thickness: String(t), radius: String(R), kFactor: String(K) });
      doc.addFeature({
        type: 'Sketch', id: 'Profile', options: { plane: 'XY' },
        sketch: polygon([[0, 0], [A, 0], [A, t], [t, t], [t, B], [0, B]]),
      });
      doc.addFeature({ type: 'Extrude', id: 'Body', parameters: { distance: String(D) }, links: { sketch: 'Profile' } });
      rebuildOk(doc);
      const v0 = (A * t + (B - t) * t) * D;
      relClose(volume(doc), v0, 1e-6, 'bracket');
      const corner = doc.makeReference('final', 'edge', edgeWhere(doc.tessellate('final', MESH), (x, y) => near(x, 0) && near(y, 0), 'outer corner'));
      doc.addFeature({ type: 'SheetInsertBends', id: 'Bend', parameters: { radius: String(R) }, references: { edges: [corner] } });
      rebuildOk(doc);
      relClose(volume(doc), v0 - (1 - PI / 4) * ((R + t) ** 2 - R ** 2) * D, 1e-6, 'bracket with a bend');
      const flat = doc.flatPattern();
      assert.equal(flat.bends.length, 1);
      relClose(flat.area, ((A - R - t) + (B - R - t) + (PI / 2) * (R + K * t)) * D, 1e-6, 'flat area');
    } finally {
      doc.dispose();
    }
  });

  test('weld corner: a triangular bead in the closed corner of two flanges', () => {
    const doc = modeling.createDocument();
    try {
      const s = 2, R = 3, K = 0.44;
      doc.setSheetMetal({ thickness: String(s), radius: String(R), kFactor: String(K) });
      doc.setVariable('Leg', '1.5');
      doc.addFeature({
        type: 'Sketch', id: 'Outline', options: { plane: 'XY' },
        sketch: modeling.sketchTemplate({ profiles: [{ kind: 'rectangle', x: 0, y: 0, width: '100', height: '60' }] }),
      });
      doc.addFeature({ type: 'SheetBaseFlange', id: 'Base', links: { sketch: 'Outline' } });
      rebuildOk(doc);
      const edge = (doc, pred, what) => doc.makeReference('final', 'edge', edgeWhere(doc.tessellate('final', MESH), pred, what));
      doc.addFeature({
        type: 'SheetEdgeFlange', id: 'FlangeA', parameters: { length: '20', radius: String(R), offsetStart: '0', offsetEnd: '8' },
        references: { edges: [edge(doc, (x, y, z) => near(x, 100) && near(z, s), 'edge x = 100')] },
      });
      rebuildOk(doc);
      doc.addFeature({
        type: 'SheetEdgeFlange', id: 'FlangeB', parameters: { length: '20', radius: String(R), offsetStart: '5.5', offsetEnd: '8' },
        references: { edges: [edge(doc, (x, y, z) => near(y, 60) && near(z, s), 'edge y = 60')] },
      });
      rebuildOk(doc);
      const face = (pred, what) => doc.makeReference('final', 'face', faceWhere(doc.tessellate('final', MESH), pred, what));
      doc.addFeature({
        type: 'SheetCloseCorner', id: 'Close', parameters: { gap: '0.5' },
        references: { endA: [face((x, y) => near(y, 52), 'end of flange A')], endB: [face((x) => near(x, 94.5), 'end of flange B')] },
      });
      rebuildOk(doc);
      const v0 = volume(doc);
      doc.addFeature({
        type: 'SheetWeldCorner', id: 'Weld', parameters: { leg: 'Leg' },
        references: {
          faceA: [face((x, y, z) => near(x, 98) && z > 4.9, 'inner face of flange A')],
          faceB: [face((x, y, z) => near(y, 58) && z > 4.9, 'inner face of flange B')],
        },
      });
      rebuildOk(doc);
      relClose(volume(doc), v0 + (1.5 * 1.5 / 2) * 15, 1e-6, 'bead 1.5');
      doc.setVariable('Leg', '3');
      rebuildOk(doc);
      relClose(volume(doc), v0 + (3 * 3 / 2) * 15, 1e-6, 'bead 3');
    } finally {
      doc.dispose();
    }
  });

  test('a square bar is not a sheet: insert bends refuses it (SM-FIX)', () => {
    const doc = modeling.createDocument();
    try {
      doc.setSheetMetal({ thickness: '2', radius: '3', kFactor: '0.44' });
      doc.addFeature({ type: 'Sketch', id: 'Square', options: { plane: 'XY' }, sketch: polygon([[0, 0], [10, 0], [10, 10], [0, 10]]) });
      doc.addFeature({ type: 'Extrude', id: 'Bar', parameters: { distance: '100' }, links: { sketch: 'Square' } });
      rebuildOk(doc);
      const edge = doc.makeReference('final', 'edge', edgeWhere(doc.tessellate('final', MESH), (x, y) => near(x, 0) && near(y, 0), 'long edge'));
      doc.addFeature({ type: 'SheetInsertBends', id: 'Bend', parameters: { radius: '1' }, references: { edges: [edge] } });
      doc.rebuild();
      const bend = doc.features().find((f) => f.id === 'Bend');
      assert.equal(bend.state, 'error');
      assert.match(bend.messages.join('; '), /too thick for a sheet/);
    } finally {
      doc.dispose();
    }
  });
});
