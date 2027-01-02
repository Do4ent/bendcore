// Node check of bendcore_modeling_wasm: base operations of level 2 through the part document API
// (PART_LEVEL2_PLAN, A3; docs/modeling/FEATURES.md): extrude with a draft in both directions, start
// from an offset and a vertex, end up to a vertex and with an offset from a face, revolve up to a
// vertex, the twisted sweep. Volumes are compared with formulas that do not use the kernel (frustum
// volumes, Pappus theorem, section area x length). Then dimension changes, save -> open -> rebuild
// (format v10), a file of the older format, a newer file and the errors of impossible input.
//
//   node tests/wasm/base_level2.test.mjs --module <dir with bendcore_modeling.mjs>
//
// Registered in ctest as wasm_base_level2 (cmake/wasm_modeling.cmake).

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
const D = Math.PI / 180;

function relClose(actual, expected, rel, what) {
  const err = Math.abs(actual - expected) / Math.abs(expected);
  assert.ok(err <= rel, `${what}: ${actual} vs ${expected} (relative error ${err.toExponential(2)} > ${rel})`);
}

// Square of side a narrowing by the draft angle (tangent t) over the height h: frustum volume.
const frustum = (a, h, t) => {
  const A0 = a * a;
  const s = a - 2 * h * t;
  const A1 = s * s;
  return (h / 3) * (A0 + A1 + Math.sqrt(A0 * A1));
};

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

const volume = (doc) => doc.properties('final').volume;

function vertexRef(doc, x, y, z) {
  const m = doc.tessellate('final', MESH);
  for (let i = 0; i < m.vertices.length; i += 3) {
    if (Math.hypot(m.vertices[i] - x, m.vertices[i + 1] - y, m.vertices[i + 2] - z) < 1e-3) {
      return doc.makeReference('final', 'vertex', i / 3);
    }
  }
  assert.fail(`no vertex at ${x}, ${y}, ${z}`);
}

function box(doc) {
  doc.setVariable('L', '80');
  doc.setVariable('W', '50');
  doc.setVariable('H', '30');
  doc.addFeature({ type: 'Box', id: 'Body', parameters: { length: 'L', width: 'W', height: 'H' } });
  rebuildOk(doc);
}

describe('base operations of level 2', () => {
  test('two-sided draft follows the variables (frustum volumes)', () => {
    const doc = modeling.createDocument();
    try {
      for (const [n, v] of Object.entries({ a: 40, d1: 20, d2: 12, al: 5, be: 3 })) doc.setVariable(n, String(v));
      doc.addFeature({
        type: 'Sketch',
        id: 'S',
        options: { plane: 'XY' },
        sketch: modeling.sketchTemplate({ profiles: [{ kind: 'rectangle', x: '-a / 2', y: '-a / 2', width: 'a', height: 'a' }] }),
      });
      doc.addFeature({
        type: 'Extrude',
        id: 'E',
        parameters: { distance: 'd1', distance2: 'd2', draftAngle: 'al', draftAngle2: 'be' },
        options: { extent: 'twoSided' },
        links: { sketch: 'S' },
      });
      rebuildOk(doc);
      const expected = (a, d1, d2, al, be) => frustum(a, d1, Math.tan(al * D)) + frustum(a, d2, Math.tan(be * D));
      relClose(volume(doc), expected(40, 20, 12, 5, 3), 1e-6, 'two-sided draft');
      doc.setVariable('a', '50');
      doc.setVariable('d1', '25');
      rebuildOk(doc);
      relClose(volume(doc), expected(50, 25, 12, 5, 3), 1e-6, 'after the change of a and d1');
    } finally {
      doc.dispose();
    }
  });

  test('start offset, start and end at vertices, offset from a face follow the box', () => {
    const doc = modeling.createDocument();
    try {
      box(doc);
      const rectSketch = (id, y0, offset) =>
        doc.addFeature({
          type: 'Sketch',
          id,
          options: { plane: 'XY' },
          parameters: { offset },
          sketch: modeling.sketchTemplate({ profiles: [{ kind: 'rectangle', x: 100, y: y0, width: 10, height: 10 }] }),
        });
      rectSketch('A', 0, '0');
      doc.addFeature({
        type: 'Extrude',
        id: 'Off',
        parameters: { distance: 15, startOffset: 6 },
        options: { start: 'offset' },
        links: { sketch: 'A' },
      });
      rectSketch('B', 20, '-5');
      doc.addFeature({
        type: 'Extrude',
        id: 'ToV',
        options: { extent: 'upToVertex' },
        references: { endVertex: [vertexRef(doc, 0, 0, 30)] },
        links: { sketch: 'B' },
      });
      rectSketch('C', 40, '0');
      doc.addFeature({
        type: 'Extrude',
        id: 'FromV',
        parameters: { distance: 9 },
        options: { start: 'vertex' },
        references: { startVertex: [vertexRef(doc, 80, 50, 30)] },
        links: { sketch: 'C' },
      });
      rebuildOk(doc);
      const expected = (H) => 80 * 50 * H + 100 * 15 + 100 * (H + 5) + 100 * 9;
      relClose(volume(doc), expected(30), 1e-9, 'pillars');
      doc.setVariable('H', '44');
      rebuildOk(doc);
      relClose(volume(doc), expected(44), 1e-9, 'after H = 44: the vertices follow the box');
    } finally {
      doc.dispose();
    }
  });

  test('revolve up to a vertex (Pappus) and the twisted sweep (area x length)', () => {
    const doc = modeling.createDocument();
    try {
      box(doc);
      doc.addFeature({
        type: 'Sketch',
        id: 'R',
        options: { plane: 'XZ' },
        sketch: modeling.sketchTemplate({ profiles: [{ kind: 'rectangle', x: 120, y: 0, width: 10, height: 10 }] }),
      });
      doc.addFeature({
        type: 'Revolve',
        id: 'ToV',
        options: { extent: 'upToVertex', axis: 'Z' },
        references: { vertex: [vertexRef(doc, 80, 50, 0)] },
        links: { sketch: 'R' },
      });
      rebuildOk(doc);
      relClose(volume(doc), 80 * 50 * 30 + Math.atan2(50, 80) * 100 * 125, 1e-5, 'revolve to a vertex');
      doc.setVariable('W', '64');
      rebuildOk(doc);
      relClose(volume(doc), 80 * 64 * 30 + Math.atan2(64, 80) * 100 * 125, 1e-5, 'the angle follows the vertex');
    } finally {
      doc.dispose();
    }
    // Twisted bar along the vertical edge of a box: a new body, volume = area x length.
    const d2 = modeling.createDocument();
    try {
      d2.addFeature({ type: 'Box', id: 'Rail', parameters: { length: 20, width: 20, height: 40 } });
      rebuildOk(d2);
      const m = d2.tessellate('final', MESH);
      const edge = m.edges.find((e) => {
        for (let i = 0; i < e.points.length; i += 3) {
          if (Math.abs(e.points[i] - 20) > 1e-3 || Math.abs(e.points[i + 1] - 20) > 1e-3) return false;
        }
        return true;
      });
      assert.ok(edge, 'vertical edge of the box');
      d2.addFeature({
        type: 'Sketch',
        id: 'P',
        options: { plane: 'XY' },
        sketch: modeling.sketchTemplate({ profiles: [{ kind: 'rectangle', x: 17, y: 18, width: 6, height: 4 }] }),
      });
      d2.addFeature({
        type: 'Sweep',
        id: 'Tw',
        parameters: { twistAngle: 45, twistLength: 20 },
        options: { mode: 'newBody', path: 'edges', twist: 'perLength' },
        references: { pathEdges: [d2.makeReference('final', 'edge', edge.edgeIndex)] },
        links: { sketch: 'P' },
      });
      rebuildOk(d2);
      relClose(volume(d2), 20 * 20 * 40 + 6 * 4 * 40, 1e-4, 'twisted bar');
      // Format v10 for the A3 content, round trip with the cache.
      const json = d2.save();
      assert.equal(JSON.parse(json).version, 10);
      const loaded = modeling.loadDocument(json);
      try {
        relClose(volume(loaded.document), 20 * 20 * 40 + 6 * 4 * 40, 1e-4, 'reopened');
      } finally {
        loaded.document.dispose();
      }
    } finally {
      d2.dispose();
    }
  });

  test('a file without A3 modes keeps the older version; a newer file is refused; errors are diagnosed', () => {
    const doc = modeling.createDocument();
    try {
      box(doc);
      assert.equal(JSON.parse(doc.save()).version, 3);
      doc.addFeature({
        type: 'Sketch',
        id: 'A',
        options: { plane: 'XY' },
        sketch: modeling.sketchTemplate({ profiles: [{ kind: 'rectangle', x: 100, y: 0, width: 10, height: 10 }] }),
      });
      doc.addFeature({ type: 'Extrude', id: 'NoV', options: { extent: 'upToVertex' }, links: { sketch: 'A' } });
      doc.rebuild();
      const f = doc.feature('NoV');
      assert.equal(f.state, 'error');
      assert.match(f.messages.join(' '), /endVertex/);
      const json = JSON.parse(doc.save());
      assert.equal(json.version, 10);
      json.version = 99;
      assert.throws(() => modeling.loadDocument(JSON.stringify(json)), (e) => e.code === 'Unsupported');
    } finally {
      doc.dispose();
    }
  });
});
