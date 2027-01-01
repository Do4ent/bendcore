// Node check of bendcore_modeling_wasm: the part document API (docs/ui/PART_MODELING_UI.md).
//
// Three reference parts of docs/modeling/REFERENCE_PARTS.md (cover with rounded corners, bushing
// with chamfers, cast boss with draft) are built through the JS API the way the UI does it:
// sketches from templates, features with expression parameters, edge and face references made
// from element indices of the tessellated result. The edges and faces are chosen by the mesh
// geometry (polyline points, triangle vertices), not by names. Volumes are compared with the
// analytic formulas of REFERENCE_PARTS.md; then dimension changes, undo/redo, save/load and errors.
//
//   node tests/wasm/modeling_document.test.mjs --module <dir with bendcore_modeling.mjs>
//
// Registered in ctest as wasm_modeling_document (cmake/wasm_modeling.cmake).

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
const filletLoss = (r, L) => (1 - PI / 4) * r * r * L;
const ringChamfer = (d, R, side) => PI * d * d * (R - (side * d) / 3);

function relClose(actual, expected, rel, what) {
  const err = Math.abs(actual - expected) / Math.abs(expected);
  assert.ok(err <= rel, `${what}: ${actual} vs ${expected} (relative error ${err.toExponential(2)} > ${rel})`);
}

const near = (a, b, tol = 1e-3) => Math.abs(a - b) <= tol;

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

function setVariables(doc, values) {
  for (const [name, v] of Object.entries(values)) doc.setVariable(name, String(v));
}

function rebuildOk(doc) {
  const report = doc.rebuild();
  const bad = doc.features().filter((f) => f.state !== 'ok');
  assert.deepEqual(
    bad.map((f) => `${f.id}: ${f.state} ${f.messages.join('; ')}`),
    [],
    'all features ok',
  );
  return report;
}

const volume = (doc) => doc.properties('final').volume;

const parts = [
  {
    name: 'cover with rounded corners',
    base: { L: 100, W: 60, H: 12, r: 8, e: 10, dh: 6 },
    volume: (v) => v.L * v.W * v.H - 4 * filletLoss(v.r, v.H) - (4 * PI * v.dh * v.dh * v.H) / 4,
    build(doc, v) {
      doc.addFeature({
        type: 'Sketch',
        id: 'Outline',
        options: { plane: 'XY' },
        sketch: modeling.sketchTemplate({ profiles: [{ kind: 'rectangle', x: 0, y: 0, width: 'L', height: 'W' }] }),
      });
      doc.addFeature({ type: 'Extrude', id: 'Body', parameters: { distance: 'H' }, links: { sketch: 'Outline' } });
      rebuildOk(doc);
      let mesh = doc.tessellate('final', MESH);
      const corners = [
        [0, 0],
        [v.L, 0],
        [v.L, v.W],
        [0, v.W],
      ].map(([cx, cy]) =>
        doc.makeReference('final', 'edge', edgeWhere(mesh, (x, y) => near(x, cx) && near(y, cy), `corner ${cx},${cy}`)),
      );
      doc.addFeature({ type: 'Fillet', id: 'Corners', parameters: { radius: 'r' }, references: { edges: corners } });
      rebuildOk(doc);
      mesh = doc.tessellate('final', MESH);
      const top = doc.makeReference('final', 'face', faceWhere(mesh, (x, y, z) => near(z, v.H), 'top'));
      doc.addFeature({
        type: 'Sketch',
        id: 'HoleSketch',
        options: { plane: 'face' },
        parameters: { originX: 0, originY: 0, originZ: 'H' },
        references: { face: [top] },
        sketch: modeling.sketchTemplate({ profiles: [{ kind: 'point', x: 'e', y: 'e' }] }),
      });
      doc.addFeature({
        type: 'Hole',
        id: 'Screw',
        parameters: { diameter: 'dh' },
        options: { end: 'through' },
        references: { face: [top] },
        links: { sketch: 'HoleSketch' },
      });
      doc.addFeature({
        type: 'LinearPattern',
        id: 'ScrewGrid',
        parameters: { count1: 2, spacing1: 'L - 2*e', count2: 2, spacing2: 'W - 2*e' },
        options: { direction1: 'X', direction2: 'Y' },
        links: { feature: 'Screw' },
      });
    },
    scenarios: [{ L: 120 }, { W: 70 }, { H: 16 }, { r: 6 }, { e: 12 }, { dh: 5 }],
  },
  {
    name: 'bushing with chamfers',
    base: { R: 25, r: 15, h: 40, c1: 2, c2: 1.5 },
    volume: (v) => PI * (v.R * v.R - v.r * v.r) * v.h - ringChamfer(v.c1, v.R, 1) - ringChamfer(v.c2, v.r, -1),
    build(doc, v) {
      doc.addFeature({
        type: 'Sketch',
        id: 'Rings',
        options: { plane: 'XY' },
        sketch: modeling.sketchTemplate({
          profiles: [
            { kind: 'circle', cx: 0, cy: 0, radius: 'R' },
            { kind: 'circle', cx: 0, cy: 0, radius: 'r' },
          ],
        }),
      });
      doc.addFeature({ type: 'Extrude', id: 'Tube', parameters: { distance: 'h' }, links: { sketch: 'Rings' } });
      rebuildOk(doc);
      const mesh = doc.tessellate('final', MESH);
      const rim = (radius) =>
        doc.makeReference(
          'final',
          'edge',
          edgeWhere(mesh, (x, y, z) => near(z, v.h) && near(Math.hypot(x, y), radius, 1e-2), `rim ${radius}`),
        );
      doc.addFeature({ type: 'Chamfer', id: 'OuterChamfer', parameters: { distance: 'c1' }, references: { edges: [rim(v.R)] } });
      doc.addFeature({ type: 'Chamfer', id: 'InnerChamfer', parameters: { distance: 'c2' }, references: { edges: [rim(v.r)] } });
    },
    scenarios: [{ R: 30 }, { r: 12 }, { h: 50 }, { c1: 3 }, { c2: 2 }],
  },
  {
    name: 'cast boss with draft',
    base: { a: 40, h: 20, al: 5 },
    volume: (v) => {
      const a2 = v.a - 2 * v.h * Math.tan((v.al * PI) / 180);
      return (v.h / 3) * (v.a * v.a + a2 * a2 + v.a * a2);
    },
    build(doc, v) {
      doc.addFeature({
        type: 'Sketch',
        id: 'Outline',
        options: { plane: 'XY' },
        sketch: modeling.sketchTemplate({ profiles: [{ kind: 'rectangle', x: 0, y: 0, width: 'a', height: 'a' }] }),
      });
      doc.addFeature({ type: 'Extrude', id: 'Block', parameters: { distance: 'h' }, links: { sketch: 'Outline' } });
      rebuildOk(doc);
      const mesh = doc.tessellate('final', MESH);
      const face = (pred, what) => doc.makeReference('final', 'face', faceWhere(mesh, pred, what));
      const sides = [
        face((x) => near(x, 0), 'x = 0'),
        face((x) => near(x, v.a), 'x = a'),
        face((x, y) => near(y, 0), 'y = 0'),
        face((x, y) => near(y, v.a), 'y = a'),
      ];
      const bottom = face((x, y, z) => near(z, 0), 'bottom');
      doc.addFeature({
        type: 'Draft',
        id: 'Taper',
        parameters: { angle: 'al' },
        options: { neutral: 'face' },
        references: { faces: sides, neutralFace: [bottom] },
      });
    },
    scenarios: [{ a: 50 }, { h: 25 }, { al: 3 }, { al: 8 }],
  },
];

describe('reference parts through the WASM API', () => {
  for (const part of parts) {
    test(part.name, () => {
      const doc = modeling.createDocument();
      let loaded = null;
      try {
        setVariables(doc, part.base);
        part.build(doc, part.base);
        rebuildOk(doc);
        const baseVolume = volume(doc);
        relClose(baseVolume, part.volume(part.base), 1e-6, `${part.name}: volume`);

        // Dimension changes rebuild the model; every reference survives (all features ok).
        for (const change of part.scenarios) {
          const values = { ...part.base, ...change };
          setVariables(doc, change);
          rebuildOk(doc);
          relClose(volume(doc), part.volume(values), 1e-6, `${part.name} ${JSON.stringify(change)}`);
          setVariables(doc, part.base);
          rebuildOk(doc);
          assert.equal(volume(doc), baseVolume, 'return to the base values reproduces the volume exactly');
        }

        // Undo / redo of a transaction that changes two dimensions.
        const [k1, k2] = Object.keys(part.scenarios[0]).concat(Object.keys(part.scenarios[1]));
        const changed = { ...part.base, [k1]: part.base[k1] * 1.1, [k2]: part.base[k2] * 1.1 };
        doc.beginTransaction('resize');
        doc.setVariable(k1, String(changed[k1]));
        doc.setVariable(k2, String(changed[k2]));
        doc.commitTransaction();
        rebuildOk(doc);
        const changedVolume = volume(doc);
        relClose(changedVolume, part.volume(changed), 1e-6, `${part.name}: resized`);
        assert.equal(doc.state().undoHistory.at(-1).name, 'resize');
        const undo = doc.undo();
        assert.deepEqual(undo.recomputed, [], 'undo takes results from the pool');
        assert.equal(volume(doc), baseVolume, 'undo restores the volume exactly');
        assert.ok(doc.state().canRedo);
        doc.redo();
        assert.equal(volume(doc), changedVolume, 'redo restores the resized volume');
        doc.undo();

        // Save -> load: same feature states, references and volume; still parametric.
        const json = doc.save();
        assert.equal(JSON.parse(json).version, 3);
        ({ document: loaded } = modeling.loadDocument(json));
        assert.deepEqual(
          loaded.features().map((f) => [f.id, f.type, f.state, JSON.stringify(f.references)]),
          doc.features().map((f) => [f.id, f.type, f.state, JSON.stringify(f.references)]),
        );
        relClose(volume(loaded), baseVolume, 1e-9, `${part.name}: loaded volume`);
        setVariables(loaded, changed);
        rebuildOk(loaded);
        relClose(volume(loaded), part.volume(changed), 1e-6, `${part.name}: loaded and resized`);
        // With the BRep cache, the loaded results come from the cache.
        const cached = modeling.loadDocument(doc.save({ includeCache: true }));
        try {
          assert.ok(cached.report.fromCache.length > 0, 'bodies from the cache');
          relClose(volume(cached.document), baseVolume, 1e-9, 'cached volume');
        } finally {
          cached.document.dispose();
        }
      } finally {
        doc.dispose();
        loaded?.dispose();
      }
    });
  }
});

describe('tree editing', () => {
  function plate(doc) {
    setVariables(doc, { W: 40, D: 25, T: 10 });
    doc.addFeature({
      type: 'Sketch',
      id: 'Profile',
      options: { plane: 'XY' },
      sketch: modeling.sketchTemplate({ profiles: [{ kind: 'rectangle', x: 0, y: 0, width: 'W', height: 'D' }] }),
    });
    doc.addFeature({ type: 'Extrude', id: 'Body', parameters: { distance: 'T' }, links: { sketch: 'Profile' } });
    rebuildOk(doc);
  }

  test('fillet by a picked edge follows a sketch dimension edit; suppress, rollback, move, remove', () => {
    const doc = modeling.createDocument();
    try {
      plate(doc);
      const mesh = doc.tessellate('final', MESH);
      const edge = edgeWhere(mesh, (x, y) => near(x, 40) && near(y, 0), 'edge (40, 0)');
      const record = doc.element('final', 'edge', edge);
      assert.equal(record.name, 'G[Body](Profile:V1_2)', 'vertical edge named after the sketch vertex');
      doc.addFeature({
        type: 'Fillet',
        id: 'Round',
        parameters: { radius: 3 },
        references: { edges: [doc.makeReference('final', 'edge', edge)] },
      });
      rebuildOk(doc);
      relClose(volume(doc), 40 * 25 * 10 - filletLoss(3, 10), 1e-9, 'fillet');
      assert.equal(doc.feature('Round').referenceReports[0].method, 'exact');

      // Edit the sketch dimension itself (sketch data with a new width), as the UI does.
      const sketch = doc.feature('Profile').sketch;
      const width = sketch.constraints.findIndex((c) => c.type === 'distance' && c.value === 'W');
      sketch.constraints[width].value = '55';
      doc.editFeature('Profile', { sketch });
      rebuildOk(doc);
      relClose(volume(doc), 55 * 25 * 10 - filletLoss(3, 10), 1e-9, 'sketch width 55');
      assert.equal(doc.feature('Round').referenceReports[0].method, 'exact');
      assert.equal(doc.state().undoHistory.at(-1).name, 'Edit Profile');
      doc.undo();
      relClose(volume(doc), 40 * 25 * 10 - filletLoss(3, 10), 1e-9, 'undo sketch edit');

      doc.setSuppressed('Round', true);
      doc.rebuild();
      assert.equal(doc.feature('Round').state, 'suppressed');
      relClose(volume(doc), 40 * 25 * 10, 1e-9, 'suppressed fillet');
      doc.setSuppressed('Round', false);

      doc.setRollback(2);
      doc.rebuild();
      assert.equal(doc.feature('Round').state, 'rolled-back');
      assert.equal(doc.state().rollback, 2);
      relClose(volume(doc), 40 * 25 * 10, 1e-9, 'rolled back');
      doc.setRollback(null);
      rebuildOk(doc);

      // Moving the fillet above its body is an error state, not an exception.
      doc.moveFeature('Round', 0);
      doc.rebuild();
      assert.equal(doc.feature('Round').state, 'error');
      assert.ok(doc.feature('Round').messages.length > 0);
      doc.undo();
      rebuildOk(doc);
      doc.removeFeature('Round');
      doc.rebuild();
      relClose(volume(doc), 40 * 25 * 10, 1e-9, 'fillet removed');
      doc.undo();
      rebuildOk(doc);
      relClose(volume(doc), 40 * 25 * 10 - filletLoss(3, 10), 1e-9, 'removal undone');
    } finally {
      doc.dispose();
    }
  });

  test('preview inside a transaction, abort restores; mass from density', () => {
    const doc = modeling.createDocument();
    try {
      plate(doc);
      const undoDepth = doc.state().undoHistory.length;
      doc.beginTransaction('Add Cut');
      doc.addFeature({
        type: 'Sketch',
        id: 'Pocket',
        options: { plane: 'XY' },
        parameters: { offset: 'T' },
        sketch: modeling.sketchTemplate({ profiles: [{ kind: 'circle', cx: 20, cy: 12.5, radius: 5 }] }),
      });
      doc.addFeature({
        type: 'Extrude',
        id: 'Cut',
        parameters: { distance: 4 },
        options: { mode: 'cut', reversed: 'true' },
        links: { sketch: 'Pocket' },
      });
      doc.rebuild();
      assert.equal(doc.feature('Cut').state, 'ok', doc.feature('Cut').messages.join('; '));
      relClose(volume(doc), 40 * 25 * 10 - PI * 25 * 4, 1e-9, 'preview of the pocket');
      assert.ok(doc.state().inTransaction);
      doc.abortTransaction();
      doc.rebuild();
      assert.equal(doc.features().length, 2);
      assert.equal(doc.state().undoHistory.length, undoDepth);
      const p = doc.properties('final', 7850);
      relClose(p.mass, 40 * 25 * 10 * 1e-9 * 7850, 1e-12, 'mass, kg');
      assert.deepEqual(p.counts, { solids: 1, faces: 6, edges: 12, vertices: 8 });
      relClose(p.area, 2 * (40 * 25 + 40 * 10 + 25 * 10), 1e-9, 'area');
      const sketchMesh = doc.tessellate('sketch:Profile', MESH);
      assert.equal(sketchMesh.faceSpans.length / 3, 1, 'one sketch region');
    } finally {
      doc.dispose();
    }
  });

  test('errors become KernelError with code and message', () => {
    const doc = modeling.createDocument();
    try {
      const expectError = (fn, code, pattern) =>
        assert.throws(fn, (e) => e instanceof api.KernelError && e.code === code && pattern.test(e.detail));
      expectError(() => doc.addFeature({ type: 'Nope' }), 'Unsupported', /Nope/);
      expectError(() => doc.setVariable('A', '2 +'), 'InvalidInput', /./);
      expectError(() => doc.removeFeature('Missing'), 'InvalidInput', /Missing/);
      expectError(() => doc.undo(), 'InvalidInput', /nothing to undo/);
      expectError(() => doc.makeReference('final', 'edge', 0), 'InvalidInput', /out of range/);
      expectError(() => doc.tessellate('somewhere'), 'InvalidInput', /unknown target/);
      expectError(() => doc.addFeature({ type: 'Sketch', sketch: { points: 'x' } }), 'InvalidInput', /sketch.points/);
      expectError(() => modeling.loadDocument('{"format":"other"}'), 'ParseError', /./);
      expectError(() => modeling.sketchTemplate({ profiles: [{ kind: 'spline' }] }), 'InvalidInput', /spline/);
      // A sketch dimension referring to an unknown variable: the node is an error, not an exception.
      doc.addFeature({
        type: 'Sketch',
        id: 'S',
        options: { plane: 'XY' },
        sketch: modeling.sketchTemplate({ profiles: [{ kind: 'circle', cx: 0, cy: 0, radius: 'Q' }] }),
      });
      doc.rebuild();
      assert.equal(doc.feature('S').state, 'error');
      assert.match(doc.feature('S').messages.join(' '), /Q/);
      // The empty tree tessellates to an empty mesh.
      assert.equal(doc.tessellate('final').indices.length, 0);
    } finally {
      doc.dispose();
    }
    assert.throws(() => doc.features(), (e) => e.code === 'Disposed');
    const catalog = modeling.catalog();
    for (const type of ['Sketch', 'Extrude', 'Revolve', 'Hole', 'Fillet', 'Chamfer', 'LinearPattern', 'CircularPattern',
      'Mirror', 'Shell', 'Draft', 'DatumPlane', 'DatumAxis']) {
      assert.ok(catalog.some((c) => c.type === type), `catalog has ${type}`);
    }
    assert.ok(catalog.find((c) => c.type === 'Sketch').hasSketch);
  });
});

// Datum nodes through the JS API (docs/modeling/PART_DOCUMENT.md, "Вспомогательная геометрия"):
// vertex references made from the vertex positions of the tessellated result, a plane through
// three vertices carrying a sketch, a point at an edge midpoint, a coordinate system; the datum
// view reports the point and the axes; a change of the block follows through the references.
describe('datum geometry', () => {
  test('plane through three vertices, point, coordinate system', () => {
    const doc = modeling.createDocument();
    try {
      setVariables(doc, { W: 40, D: 30, H: 20 });
      doc.addFeature({
        type: 'Sketch',
        id: 'Profile',
        options: { plane: 'XY' },
        sketch: modeling.sketchTemplate({ profiles: [{ kind: 'rectangle', x: 0, y: 0, width: 'W', height: 'D' }] }),
      });
      doc.addFeature({ type: 'Extrude', id: 'Block', parameters: { distance: 'H' }, links: { sketch: 'Profile' } });
      rebuildOk(doc);
      const mesh = doc.tessellate('final', MESH);
      assert.equal(mesh.vertices.length, 8 * 3, 'a block has 8 vertices');
      const vertexAt = (x, y, z) => {
        const found = [];
        for (let i = 0; i < mesh.vertices.length / 3; ++i) {
          const v = mesh.vertices.subarray(3 * i, 3 * i + 3);
          if (near(v[0], x) && near(v[1], y) && near(v[2], z)) found.push(i);
        }
        assert.equal(found.length, 1, `vertex at ${x},${y},${z}`);
        return doc.makeReference('final', 'vertex', found[0]);
      };
      // Top plane through (W, D, H), (0, D, H), (W, 0, H): normal +Z, origin at the first vertex.
      doc.addFeature({
        type: 'DatumPlane',
        id: 'Top',
        options: { method: 'threePoints' },
        references: { vertex1: [vertexAt(40, 30, 20)], vertex2: [vertexAt(0, 30, 20)], vertex3: [vertexAt(40, 0, 20)] },
      });
      doc.addFeature({
        type: 'Sketch',
        id: 'PadSketch',
        options: { plane: 'datum' },
        links: { plane: 'Top' },
        sketch: modeling.sketchTemplate({ profiles: [{ kind: 'rectangle', x: 2, y: 3, width: 12, height: 7 }] }),
      });
      doc.addFeature({ type: 'Extrude', id: 'Pad', parameters: { distance: 9 }, links: { sketch: 'PadSketch' } });
      const topEdge = edgeWhere(mesh, (x, y, z) => near(y, 0) && near(z, 20), 'top edge along X');
      doc.addFeature({
        type: 'DatumPoint',
        id: 'Mid',
        options: { method: 'midpoint' },
        references: { edge: [doc.makeReference('final', 'edge', topEdge)] },
      });
      doc.addFeature({ type: 'DatumCsys', id: 'Cs', options: { origin: 'datum', xDirection: 'Y', xyDirection: 'X' }, links: { point: 'Mid' } });
      const check = (W, D, H) => {
        rebuildOk(doc);
        const plane = doc.feature('Top').datum;
        assert.ok(near(plane.planeNormal[2], 1, 1e-12), `normal ${plane.planeNormal}`);
        assert.ok(near(plane.planeOrigin[0], W) && near(plane.planeOrigin[1], D) && near(plane.planeOrigin[2], H));
        relClose(volume(doc), W * D * H + 12 * 7 * 9, 1e-9, 'block + pad');
        const mid = doc.feature('Mid').datum.point;
        assert.ok(near(mid[0], W / 2) && near(mid[1], 0) && near(mid[2], H), `midpoint ${mid}`);
        const cs = doc.feature('Cs').datum.csys;
        assert.ok(near(cs.origin[0], W / 2) && near(cs.origin[2], H), `origin ${cs.origin}`);
        assert.ok(near(cs.x[1], 1) && near(cs.y[0], 1) && near(cs.z[2], -1), 'X = +Y, Y = +X, Z = -Z');
      };
      check(40, 30, 20);
      setVariables(doc, { W: 56, H: 15 });
      check(56, 30, 15);
      const catalog = modeling.catalog();
      for (const type of ['DatumPoint', 'DatumCsys']) assert.ok(catalog.some((c) => c.type === type), `catalog has ${type}`);
      const plane = catalog.find((c) => c.type === 'DatumPlane');
      assert.ok(plane.options.find((o) => o.name === 'method').allowed.includes('threePoints'));
      assert.equal(plane.references.find((r) => r.name === 'vertex1').kind, 'vertex');
    } finally {
      doc.dispose();
    }
  });
});

// Sheet metal through the JS API (docs/modeling/SHEET_METAL.md): an angle bracket built from an open
// two-segment profile, the unfolded length compared with the hand formula
// L = (a - (R + s)) + (b - (R + s)) + pi (R + K s) alpha / 180, the bend table, the DXF text,
// settings and variables, Unfold / Fold, save and load.
describe('sheet metal', () => {
  const sheetLength = (a, b, s, R, K) => a - (R + s) + (b - (R + s)) + (PI * (R + K * s) * 90) / 180;

  // Open chain (0, a) - (0, 0) - (b, 0): vertices are fixed points, lines join them
  // (the "path" template of the editor, src/ui/modeling/sketchDimensions.ts).
  function profile(a, b) {
    const point = (x, y) => ({ x: String(x), y: String(y), fixed: true });
    const line = (start, end) => ({ type: 'line', start, end, center: -1, radius: '0', counterClockwise: true, construction: false, projection: -1 });
    return { points: [point(0, a), point(0, 0), point(b, 0)], geometry: [line(0, 1), line(1, 2)], constraints: [], regions: [] };
  }

  function bracket(doc, { s, R, K, a, b, depth }) {
    doc.setSheetMetal({ thickness: String(s), radius: String(R), kFactor: String(K) });
    doc.addFeature({ type: 'Sketch', id: 'Profile', options: { plane: 'XY', contour: 'open' }, sketch: profile(a, b) });
    doc.addFeature({
      type: 'SheetBaseFlange',
      id: 'Base',
      parameters: { depth: String(depth) },
      options: { side: 'left' },
      links: { sketch: 'Profile' },
    });
    rebuildOk(doc);
  }

  test('catalog has the sheet metal features', () => {
    const types = modeling.catalog().map((c) => c.type);
    for (const t of [
      'SheetBaseFlange', 'SheetTab', 'SheetRip', 'SheetInsertBends', 'SheetWeldCorner', 'SheetEdgeFlange', 'SheetContourFlange', 'SheetHem', 'SheetSketchedBend', 'SheetJog',
      'SheetNormalCut', 'SheetCornerRelief', 'SheetCloseCorner', 'SheetForm', 'SheetConvert', 'SheetUnfold', 'SheetFold', 'SheetNoBends',
    ]) {
      assert.ok(types.includes(t), `catalog has ${t}`);
    }
  });

  test('angle bracket: flat pattern, bend table, DXF, K-factor and thickness changes', () => {
    const doc = modeling.createDocument();
    try {
      assert.equal(doc.sheetMetal(), null, 'no settings in a new document');
      const p = { s: 2, R: 3, K: 0.44, a: 40, b: 60, depth: 30 };
      bracket(doc, p);
      assert.equal(doc.sheetMetal().kFactor, '0.44');
      const flat = doc.flatPattern();
      const L = sheetLength(p.a, p.b, p.s, p.R, p.K);
      relClose(L, 96.09469, 1e-6, 'hand formula');
      const [w, h] = flat.width > flat.height ? [flat.width, flat.height] : [flat.height, flat.width];
      relClose(w, L, 1e-6, 'flat length');
      relClose(h, p.depth, 1e-6, 'flat width');
      relClose(flat.area, L * p.depth, 1e-6, 'flat area is the mid-surface area');
      assert.equal(flat.thickness, 2);
      assert.equal(flat.bends.length, 1);
      const bend = flat.bends[0];
      relClose(bend.angle, 90, 1e-9, 'bend angle');
      relClose(bend.radius, p.R, 1e-9, 'bend radius');
      relClose(bend.allowance, (PI * (p.R + p.K * p.s) * 90) / 180, 1e-6, 'bend allowance');
      relClose(bend.deduction, 2 * (p.R + p.s) - bend.allowance, 1e-6, 'bend deduction');
      assert.ok(flat.dxf.startsWith('0\nSECTION') || flat.dxf.includes('SECTION'), 'DXF text');
      assert.ok(flat.dxf.includes('BEND_UP') || flat.dxf.includes('BEND_DOWN'), 'bend layer');
      assert.ok(flat.dxf.trimEnd().endsWith('EOF'));
      assert.ok(flat.bendTableCsv.split('\n').length >= 2, 'bend table has a header and a row');
      assert.deepEqual(flat.warnings, [], 'thickness 2 and radius 3 are a standard gauge and radius');

      // K-factor of the settings: the flat length follows the formula.
      doc.setSheetMetal({ kFactor: '0.5' });
      rebuildOk(doc);
      const flat5 = doc.flatPattern();
      const L5 = sheetLength(p.a, p.b, p.s, p.R, 0.5);
      relClose(Math.max(flat5.width, flat5.height), L5, 1e-6, 'flat length for K = 0.5');

      // Thickness through the document variable that the settings define.
      doc.setVariable('SheetThickness', '1.5');
      rebuildOk(doc);
      const L15 = sheetLength(p.a, p.b, 1.5, p.R, 0.5);
      relClose(Math.max(doc.flatPattern().width, doc.flatPattern().height), L15, 1e-6, 'flat length for s = 1.5');
    } finally {
      doc.dispose();
    }
  });

  test('unfold and fold return the volume; the unfolded body is flat', () => {
    const doc = modeling.createDocument();
    try {
      const p = { s: 2, R: 3, K: 0.44, a: 40, b: 60, depth: 30 };
      bracket(doc, p);
      const folded = volume(doc);
      // Bent volume: straight parts plus a 90 degree sector between R and R + s.
      relClose(
        folded,
        p.depth * p.s * (p.a - (p.R + p.s) + (p.b - (p.R + p.s))) + p.depth * (PI / 4) * ((p.R + p.s) ** 2 - p.R ** 2),
        1e-6,
        'folded volume',
      );
      doc.addFeature({ type: 'SheetUnfold', id: 'Flat' });
      rebuildOk(doc);
      relClose(volume(doc), sheetLength(p.a, p.b, p.s, p.R, p.K) * p.depth * p.s, 1e-6, 'unfolded volume = L * width * s');
      const box = doc.properties('final').boundingBox;
      const size = [0, 1, 2].map((i) => box.max[i] - box.min[i]).sort((x, y) => x - y);
      relClose(size[0], p.s, 1e-6, 'unfolded thickness');
      doc.addFeature({ type: 'SheetFold', id: 'Bent', links: { unfold: 'Flat' } });
      rebuildOk(doc);
      relClose(volume(doc), folded, 1e-6, 'fold restores the volume');
    } finally {
      doc.dispose();
    }
  });

  test('save and load keep the settings and the flat pattern; format version 8', () => {
    const doc = modeling.createDocument();
    try {
      const p = { s: 2, R: 3, K: 0.44, a: 40, b: 60, depth: 30 };
      bracket(doc, p);
      const text = doc.save();
      assert.equal(JSON.parse(text).version, 8);
      assert.equal(JSON.parse(text).sheetMetal.kFactor, '0.44');
      const loaded = modeling.loadDocument(text);
      try {
        assert.equal(loaded.document.sheetMetal().thickness, '2');
        relClose(Math.max(loaded.document.flatPattern().width, loaded.document.flatPattern().height), sheetLength(p.a, p.b, p.s, p.R, p.K), 1e-6, 'loaded flat length');
      } finally {
        loaded.document.dispose();
      }
      doc.setSheetMetal(null);
      assert.equal(doc.sheetMetal(), null);
      assert.equal(JSON.parse(doc.save()).sheetMetal, undefined);
    } finally {
      doc.dispose();
    }
  });

  test('a part that is not a sheet gives a KernelError', () => {
    const doc = modeling.createDocument();
    try {
      doc.addFeature({
        type: 'Sketch', id: 'S', options: { plane: 'XY' },
        sketch: modeling.sketchTemplate({ profiles: [{ kind: 'rectangle', x: 0, y: 0, width: 10, height: 10 }] }),
      });
      doc.addFeature({ type: 'Extrude', id: 'Block', parameters: { distance: 5 }, links: { sketch: 'S' } });
      rebuildOk(doc);
      assert.throws(() => doc.flatPattern(), (e) => e instanceof api.KernelError || /sheet/i.test(String(e.message)));
    } finally {
      doc.dispose();
    }
  });
});
