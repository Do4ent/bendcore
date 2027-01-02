// Node check of bendcore_modeling_wasm: surface operations of the second part (PART_LEVEL2_PLAN B4b;
// docs/modeling/SURFACES.md): trim, cut with a surface, replace face, ruled surface, delete face, mid surface
// against closed formulas (areas of rectangles, a*b*h/2, a prism under an inclined plane), the pair preview of
// the mid surface, the faces named in errors, dimension changes, save -> open -> rebuild (format v20) and a newer file.
//
//   node tests/wasm/surfaces2.test.mjs --module <dir with bendcore_modeling.mjs>
//
// Registered in ctest as wasm_surfaces2 (cmake/wasm_modeling.cmake).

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

function relClose(actual, expected, rel, what) {
  const err = Math.abs(actual - expected) / Math.abs(expected);
  assert.ok(err <= rel, `${what}: ${actual} vs ${expected} (relative error ${err.toExponential(2)} > ${rel})`);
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
  const bad = doc.features().filter((f) => f.state !== 'ok' && f.state !== 'warning');
  assert.deepEqual(
    bad.map((f) => `${f.id}: ${f.state} ${f.messages.join('; ')}`),
    [],
    'all features built',
  );
}

function sketch(doc, id, plane, profiles, open = false, offset = '0') {
  doc.addFeature({
    type: 'Sketch',
    id,
    options: { plane, contour: open ? 'open' : 'closed' },
    parameters: { offset },
    sketch: modeling.sketchTemplate({ profiles: Array.isArray(profiles) ? profiles : [profiles] }),
  });
}

const line = (x0, y0, x1, y1) => ({ kind: 'polyline', points: [[x0, y0], [x1, y1]] });
const rect = (x, y, width, height) => ({ kind: 'rectangle', x, y, width, height });
const surfaceArea = (doc) => doc.surfaceBodies().reduce((a, b) => a + b.area, 0);
const solidVolume = (doc) => doc.properties('final').volume ?? 0;

// Index of the first face of the final shape for which the predicate on the signature holds.
function faceWhere(doc, predicate) {
  const n = doc.properties('final').counts.faces;
  const hits = [];
  for (let i = 0; i < n; ++i) {
    const sig = doc.element('final', 'face', i).signature;
    if (predicate(sig)) hits.push(i);
  }
  assert.ok(hits.length >= 1, 'a face matches the predicate');
  return hits[0];
}
const ref = (doc, index) => doc.makeReference('final', 'face', index);
const planeAtZ = (z) => (s) => s.geometry === 'Plane' && Math.abs(s.center[2] - z) < 1e-6 && Math.abs(Math.abs(s.direction[2]) - 1) < 1e-9;

describe('surface operations, second part', () => {
  test('the catalog lists the six nodes', () => {
    const catalog = modeling.catalog();
    for (const type of ['TrimSurface', 'CutWithSurface', 'ReplaceFace', 'RuledSurface', 'DeleteFace', 'MidSurface'])
      assert.ok(catalog.some((c) => c.type === type), type);
  });

  test('cut with a mid-plane surface keeps a*b*h/2 and follows the height; file v20', () => {
    const doc = modeling.createDocument();
    try {
      doc.setVariable('h', '20');
      doc.addFeature({ type: 'Box', id: 'Block', parameters: { length: '40', width: '30', height: 'h' } });
      sketch(doc, 'S', 'XY', rect(0, 0, 100, 100), false, 'h/2');
      doc.addFeature({ type: 'PlanarSurface', id: 'Pl', links: { sketch: 'S' } });
      rebuildOk(doc);
      doc.addFeature({ type: 'CutWithSurface', id: 'Cut', references: { tools: [ref(doc, faceWhere(doc, planeAtZ(10)))] } });
      rebuildOk(doc);
      relClose(solidVolume(doc), 40 * 30 * 10, 1e-6, 'half of the block');
      doc.setVariable('h', '36');
      rebuildOk(doc);
      relClose(solidVolume(doc), 40 * 30 * 18, 1e-6, 'after h = 36');
      const json = doc.save();
      assert.equal(JSON.parse(json).version, 20, 'B4b nodes: format v20');
      const reopened = modeling.loadDocument(json);
      try {
        reopened.document.rebuild();
        relClose(solidVolume(reopened.document), 40 * 30 * 18, 1e-6, 'reopened');
      } finally {
        reopened.document.dispose();
      }
      const parsed = JSON.parse(json);
      parsed.version = 99;
      assert.throws(() => modeling.loadDocument(JSON.stringify(parsed)), (e) => e.code === 'Unsupported');
    } finally {
      doc.dispose();
    }
  });

  test('trim of a rectangle by the plane x = 15 gives the strips 15*30 and (a - 15)*30', () => {
    const doc = modeling.createDocument();
    try {
      doc.setVariable('a', '40');
      sketch(doc, 'S', 'XY', rect(0, 0, 'a', 30));
      doc.addFeature({ type: 'PlanarSurface', id: 'Pl', links: { sketch: 'S' } });
      rebuildOk(doc);
      doc.addFeature({
        type: 'TrimSurface', id: 'Tr', parameters: { offset: '15' }, options: { tool: 'YZ', keep: 'all' },
        references: { faces: [ref(doc, 0)] },
      });
      rebuildOk(doc);
      relClose(surfaceArea(doc), 40 * 30, 1e-9, 'both parts');
      doc.editFeature('Tr', { options: { keep: 'negative' } });
      rebuildOk(doc);
      relClose(surfaceArea(doc), 15 * 30, 1e-9, 'the strip [0, 15]');
      doc.editFeature('Tr', { options: { keep: 'positive' } });
      doc.setVariable('a', '60');
      rebuildOk(doc);
      relClose(surfaceArea(doc), 45 * 30, 1e-9, 'the strip [15, 60]');
    } finally {
      doc.dispose();
    }
  });

  test('replacing the top face of a block with an inclined plane gives the prism volume', () => {
    const doc = modeling.createDocument();
    try {
      doc.setVariable('z2', '14');
      doc.addFeature({ type: 'Box', id: 'Block', parameters: { length: '20', width: '20', height: '10' } });
      sketch(doc, 'S', 'XZ', line(-5, 10, 25, 'z2'), true);
      doc.addFeature({ type: 'Extrude', id: 'Slope', parameters: { distance: '100' }, options: { result: 'surface', extent: 'symmetric' }, links: { sketch: 'S' } });
      rebuildOk(doc);
      const top = faceWhere(doc, planeAtZ(10));
      const slope = faceWhere(doc, (s) => s.geometry === 'Plane' && s.size > 2000);
      doc.addFeature({ type: 'ReplaceFace', id: 'Rep', references: { faces: [ref(doc, top)], tools: [ref(doc, slope)] } });
      rebuildOk(doc);
      const mean = (z2) => 10 + ((z2 - 10) * 15) / 30;
      relClose(solidVolume(doc), 20 * 20 * mean(14), 1e-6, 'prism under the plane');
      doc.setVariable('z2', '16');
      rebuildOk(doc);
      relClose(solidVolume(doc), 20 * 20 * mean(16), 1e-6, 'after z2 = 16');
    } finally {
      doc.dispose();
    }
  });

  test('ruled surface by the normal of a wall edge adds length * width', () => {
    const doc = modeling.createDocument();
    try {
      doc.setVariable('w', '30');
      sketch(doc, 'S', 'XY', line(0, 0, 'w', 0), true);
      doc.addFeature({ type: 'Extrude', id: 'Wall', parameters: { distance: '10' }, options: { result: 'surface' }, links: { sketch: 'S' } });
      rebuildOk(doc);
      const mesh = doc.tessellate('final', { linearDeflection: 0.05, angularDeflection: 0.2 });
      const top = mesh.edges.find((e) => {
        for (let i = 0; i < e.points.length; i += 3) if (Math.abs(e.points[i + 2] - 10) > 1e-6) return false;
        return true;
      });
      assert.ok(top, 'the top edge of the wall');
      doc.addFeature({
        type: 'RuledSurface', id: 'Rul', parameters: { length: '7' }, options: { ruling: 'normal' },
        references: { edges: [doc.makeReference('final', 'edge', top.edgeIndex)] },
      });
      rebuildOk(doc);
      relClose(surfaceArea(doc), 30 * 10 + 30 * 7, 1e-9, 'wall + strip');
      doc.setVariable('w', '50');
      rebuildOk(doc);
      relClose(surfaceArea(doc), 50 * 10 + 50 * 7, 1e-9, 'after w = 50');
    } finally {
      doc.dispose();
    }
  });

  test('delete face: patch keeps the solid, open gives the shell of five faces', () => {
    const doc = modeling.createDocument();
    try {
      doc.addFeature({ type: 'Box', id: 'Block', parameters: { length: '40', width: '30', height: '20' } });
      rebuildOk(doc);
      const top = faceWhere(doc, planeAtZ(20));
      doc.addFeature({ type: 'DeleteFace', id: 'Del', options: { hole: 'patch' }, references: { faces: [ref(doc, top)] } });
      rebuildOk(doc);
      relClose(solidVolume(doc), 40 * 30 * 20, 1e-6, 'patched');
      doc.editFeature('Del', { options: { hole: 'open' } });
      rebuildOk(doc);
      assert.equal(doc.surfaceBodies().length, 1);
      relClose(doc.surfaceBodies()[0].area, 40 * 30 + 2 * 40 * 20 + 2 * 30 * 20, 1e-9, 'five faces');
      assert.equal(doc.surfaceBodies()[0].closed, false);
    } finally {
      doc.dispose();
    }
  });

  test('mid surface of a plate: pair preview, auto and manual pairs, area a*b at t/2, no pair above the threshold', () => {
    const doc = modeling.createDocument();
    try {
      doc.setVariable('t', '2');
      doc.addFeature({ type: 'Box', id: 'Plate', parameters: { length: '40', width: '30', height: 't' } });
      rebuildOk(doc);
      const pairs = doc.findMidPairs('final', 5);
      assert.equal(pairs.length, 1);
      relClose(pairs[0].thickness, 2, 1e-9, 'preview thickness');
      doc.addFeature({ type: 'MidSurface', id: 'Mid', parameters: { threshold: '5' }, options: { pairs: 'auto' } });
      rebuildOk(doc);
      relClose(surfaceArea(doc), 40 * 30, 1e-9, 'mid surface');
      const mid = faceWhere(doc, (s) => s.geometry === 'Plane' && Math.abs(s.center[2] - 1) < 1e-6 && Math.abs(s.size - 1200) < 1e-6);
      assert.ok(mid >= 0, 'the mid surface lies at t/2');
      doc.setVariable('t', '4');
      rebuildOk(doc);
      relClose(surfaceArea(doc), 40 * 30, 1e-9, 'after t = 4');
      doc.setVariable('t', '8');
      doc.rebuild();
      const mf = doc.features().find((f) => f.id === 'Mid');
      assert.equal(mf.state, 'error');
      assert.deepEqual(doc.findMidPairs('final', 5), [], 'no pair above the threshold');
    } finally {
      doc.dispose();
    }
  });
});
