// Node check of bendcore_modeling_wasm: fillet, chamfer and shell of level 2 through the part document
// API (PART_LEVEL2_PLAN, A2; docs/modeling/FEATURES.md). Every volume is compared with a formula that
// does not use the kernel: the integral of the section area (1 − π/4)·r(t)² along the edge (Simpson
// rule in this file), the conic segment by Archimedes, the half circle of a full round, the difference
// of box volumes of a shell. Then dimension changes, save → open → rebuild (format v7), a file of the
// older format and the errors of impossible input.
//
//   node tests/wasm/dress_up_level2.test.mjs --module <dir with bendcore_modeling.mjs>
//
// Registered in ctest as wasm_dress_up_level2 (cmake/wasm_modeling.cmake).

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
const K = 1 - PI / 4;

function relClose(actual, expected, rel, what) {
  const err = Math.abs(actual - expected) / Math.abs(expected);
  assert.ok(err <= rel, `${what}: ${actual} vs ${expected} (relative error ${err.toExponential(2)} > ${rel})`);
}

const near = (a, b, tol = 1e-3) => Math.abs(a - b) <= tol;

function simpson(f, lo, hi, n = 2000) {
  let s = f(lo) + f(hi);
  for (let i = 1; i < n; i++) s += (i % 2 ? 4 : 2) * f(lo + ((hi - lo) * i) / n);
  return (s * (hi - lo)) / (3 * n);
}

function edgeWhere(mesh, pred, what) {
  const found = mesh.edges.filter((e) => {
    for (let i = 0; i < e.points.length; i += 3) if (!pred(e.points[i], e.points[i + 1], e.points[i + 2])) return false;
    return true;
  });
  assert.equal(found.length, 1, `${what}: ${found.length} edges match`);
  return found[0].edgeIndex;
}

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
  doc.rebuild();
  const bad = doc.features().filter((f) => f.state !== 'ok');
  assert.deepEqual(
    bad.map((f) => `${f.id}: ${f.state} ${f.messages.join('; ')}`),
    [],
    'all features ok',
  );
}

const volume = (doc) => doc.properties('final').volume;

// Block L × W × H: a sketch rectangle at the origin and a blind extrusion.
function block(doc, L = 80, W = 50, H = 30) {
  setVariables(doc, { L, W, H });
  doc.addFeature({
    type: 'Sketch',
    id: 'Profile',
    options: { plane: 'XY' },
    sketch: modeling.sketchTemplate({ profiles: [{ kind: 'rectangle', x: 0, y: 0, width: 'L', height: 'W' }] }),
  });
  doc.addFeature({ type: 'Extrude', id: 'Body', parameters: { distance: 'H' }, links: { sketch: 'Profile' } });
  rebuildOk(doc);
}

const edgeRef = (doc, pred, what) => {
  const mesh = doc.tessellate('final', MESH);
  return doc.makeReference('final', 'edge', edgeWhere(mesh, pred, what));
};

describe('fillet of level 2 through the WASM API', () => {
  test('the catalog lists the modes of level 2', () => {
    const catalog = modeling.catalog();
    const fillet = catalog.find((c) => c.type === 'Fillet');
    assert.ok(fillet.options.find((o) => o.name === 'type').allowed.includes('fullRound'));
    assert.deepEqual(fillet.options.find((o) => o.name === 'profile').allowed, ['circular', 'conic', 'curvatureContinuous']);
    for (const slot of ['edges', 'faces', 'vertices', 'facesA', 'facesB', 'side1', 'middle', 'side2'])
      assert.ok(fillet.references.some((r) => r.name === slot), `slot ${slot}`);
    assert.ok(fillet.parameters.some((p) => p.name === 'endRadius'));
    assert.ok(fillet.links.some((l) => l.name === 'feature'));
    const chamfer = catalog.find((c) => c.type === 'Chamfer');
    assert.ok(chamfer.options.some((o) => o.name === 'flip'));
    assert.ok(chamfer.options.find((o) => o.name === 'target').allowed.includes('vertices'));
    const shell = catalog.find((c) => c.type === 'Shell');
    assert.ok(shell.references.some((r) => r.name === 'thickFaces'));
  });

  test('variable radius: volume is the integral of the section area; expressions and rebuild', () => {
    const doc = modeling.createDocument();
    try {
      block(doc);
      setVariables(doc, { ra: 3, rb: 6 });
      const edge = edgeRef(doc, (x, y) => near(x, 80) && near(y, 50), 'vertical edge');
      doc.addFeature({
        type: 'Fillet',
        id: 'Var',
        parameters: { radius: 'ra', endRadius: 'rb' },
        options: { radiusType: 'variable', law: 'linear' },
        references: { edges: [edge] },
      });
      rebuildOk(doc);
      // The kernel measures r(t) from the first vertex of the edge: read the end that has radius ra.
      const lossLinear = (H, a, b) => K * simpson((z) => (a + ((b - a) * z) / H) ** 2, 0, H);
      relClose(volume(doc), 80 * 50 * 30 - lossLinear(30, 3, 6), 4e-3 * 1, 'linear law');
      relClose(80 * 50 * 30 - volume(doc), lossLinear(30, 3, 6), 4e-3, 'removed volume, linear law');
      setVariables(doc, { rb: 4, H: 40, L: 100 });
      rebuildOk(doc);
      relClose(100 * 50 * 40 - volume(doc), lossLinear(40, 3, 4), 4e-3, 'after a change of rb, H, L');
      assert.notEqual(doc.feature('Var').referenceReports[0].method, 'broken');
      doc.editFeature('Var', { options: { radiusType: 'variable', law: 'smooth' } });
      rebuildOk(doc);
      // Smooth law of two points: r(t) = r1 + (r2 − r1)(3t² − 2t³).
      const lossSmooth = K * 40 * simpson((t) => (3 + (4 - 3) * (3 * t * t - 2 * t * t * t)) ** 2, 0, 1);
      relClose(100 * 50 * 40 - volume(doc), lossSmooth, 4e-3, 'smooth law');
      doc.setSuppressed('Var', true);
      doc.rebuild();
      relClose(volume(doc), 100 * 50 * 40, 1e-9, 'suppressed');
      doc.setSuppressed('Var', false);
      rebuildOk(doc);
    } finally {
      doc.dispose();
    }
  });

  test('conic section: a parabola removes r²/6 per unit length; save, open, rebuild', () => {
    const doc = modeling.createDocument();
    let loaded = null;
    try {
      block(doc);
      setVariables(doc, { r: 5 });
      doc.addFeature({
        type: 'Fillet',
        id: 'Conic',
        parameters: { radius: 'r', rho: 0.5 },
        options: { profile: 'conic' },
        references: { edges: [edgeRef(doc, (x, y) => near(x, 80) && near(y, 50), 'vertical edge')] },
      });
      rebuildOk(doc);
      relClose(80 * 50 * 30 - volume(doc), (25 / 6) * 30, 1e-4, 'conic section area');
      const json = doc.save();
      assert.equal(JSON.parse(json).version, 7, 'level-2 content is written as format v7');
      ({ document: loaded } = modeling.loadDocument(json));
      relClose(volume(loaded), volume(doc), 1e-9, 'loaded volume');
      assert.deepEqual(
        loaded.features().map((f) => [f.id, f.state]),
        doc.features().map((f) => [f.id, f.state]),
      );
      setVariables(loaded, { r: 7 });
      rebuildOk(loaded);
      relClose(80 * 50 * 30 - volume(loaded), (49 / 6) * 30, 1e-4, 'opened document stays parametric');
      // A document saved with the cache is opened from it.
      const cached = modeling.loadDocument(doc.save({ includeCache: true }));
      try {
        relClose(volume(cached.document), volume(doc), 1e-9, 'loaded from cache');
      } finally {
        cached.document.dispose();
      }
    } finally {
      doc.dispose();
      loaded?.dispose();
    }
  });

  test('a file without level-2 modes keeps the older version and opens; a newer file is refused', () => {
    const doc = modeling.createDocument();
    try {
      block(doc);
      doc.addFeature({
        type: 'Fillet',
        id: 'Plain',
        parameters: { radius: 3 },
        references: { edges: [edgeRef(doc, (x, y) => near(x, 80) && near(y, 50), 'vertical edge')] },
      });
      rebuildOk(doc);
      const json = JSON.parse(doc.save());
      assert.equal(json.version, 3);
      // As an older release wrote it: no option and no new slot of the fillet.
      json.version = 6;
      for (const f of json.features) if (f.type === 'Fillet') f.options = {};
      const old = modeling.loadDocument(JSON.stringify(json));
      try {
        relClose(old.document.properties('final').volume, 80 * 50 * 30 - K * 9 * 30, 1e-9, 'older file');
      } finally {
        old.document.dispose();
      }
      json.version = 99;
      assert.throws(() => modeling.loadDocument(JSON.stringify(json)), (e) => e.code === 'Unsupported');
    } finally {
      doc.dispose();
    }
  });

  test('edge selection: tangent chain and the edges of faces', () => {
    const doc = modeling.createDocument();
    try {
      block(doc);
      doc.addFeature({
        type: 'Fillet',
        id: 'Corner',
        parameters: { radius: 6 },
        references: { edges: [edgeRef(doc, (x, y) => near(x, 80) && near(y, 50), 'vertical edge')] },
      });
      rebuildOk(doc);
      const mesh = doc.tessellate('final', MESH);
      // The arc of the rounded corner on the top face continues smoothly into the two straight edges.
      const arc = edgeWhere(
        mesh,
        (x, y, z) => near(z, 30) && x > 73.9 && y > 43.9 && (near(x, 80) || near(y, 50) || Math.hypot(x - 74, y - 44) < 6.01),
        'top arc',
      );
      const chain = doc.expandEdges('final', 'tangentChain', [arc]);
      assert.equal(chain.length, 3, `tangent chain of the arc: ${chain}`);
      assert.ok(chain.includes(arc));
      const topFace = faceWhere(mesh, (x, y, z) => near(z, 30), 'top face');
      const edges = doc.expandEdges('final', 'faceEdges', [topFace]);
      assert.equal(edges.length, 5, 'four sides of the top face and the arc');
      assert.throws(() => doc.expandEdges('final', 'faceEdges', [100000]), (e) => e.code === 'InvalidInput');
      assert.throws(() => doc.expandEdges('final', 'sideways', [0]), (e) => e.code === 'InvalidInput');
      // A fillet of "all edges of a face" through the faces slot of the tree.
      doc.addFeature({
        type: 'Chamfer',
        id: 'TopChamfer',
        parameters: { distance: 1 },
        references: { faces: [doc.makeReference('final', 'face', topFace)] },
      });
      rebuildOk(doc);
      assert.ok(volume(doc) < 80 * 50 * 30 - K * 36 * 30);
    } finally {
      doc.dispose();
    }
  });

  test('full round of a rib: radius is half the width, volume follows the half circle', () => {
    const doc = modeling.createDocument();
    try {
      block(doc, 80, 50, 10);
      setVariables(doc, { w: 8, hr: 12 });
      const top = doc.makeReference('final', 'face', faceWhere(doc.tessellate('final', MESH), (x, y, z) => near(z, 10), 'base top'));
      doc.addFeature({
        type: 'Sketch',
        id: 'RibSketch',
        options: { plane: 'face' },
        parameters: { originX: 'L/2', originY: 'W/2', originZ: 'H' },
        references: { face: [top] },
        sketch: modeling.sketchTemplate({ profiles: [{ kind: 'rectangle', x: '-w/2', y: '-W/2', width: 'w', height: 'W' }] }),
      });
      doc.addFeature({ type: 'Extrude', id: 'Rib', parameters: { distance: 'hr' }, links: { sketch: 'RibSketch' } });
      rebuildOk(doc);
      const ribbed = volume(doc);
      relClose(ribbed, 80 * 50 * 10 + 8 * 50 * 12, 1e-9, 'rib');
      const mesh = doc.tessellate('final', MESH);
      const side1 = faceWhere(mesh, (x, y, z) => near(x, 36) && z >= 9.99, 'side 1');
      const side2 = faceWhere(mesh, (x, y, z) => near(x, 44) && z >= 9.99, 'side 2');
      const middle = faceWhere(mesh, (x, y, z) => near(z, 22), 'rib top');
      doc.addFeature({
        type: 'Fillet',
        id: 'Full',
        options: { type: 'fullRound' },
        references: {
          side1: [doc.makeReference('final', 'face', side1)],
          middle: [doc.makeReference('final', 'face', middle)],
          side2: [doc.makeReference('final', 'face', side2)],
        },
      });
      rebuildOk(doc);
      const lost = (w) => (w * (w / 2) - (PI * (w / 2) ** 2) / 2) * 50;
      relClose(ribbed - volume(doc), lost(8), 1e-6, 'full round, w = 8');
      const faces = doc.tessellate('final', MESH);
      assert.ok(faces.edges.some((e) => e.points.length > 6), 'the arcs of the round top are in the mesh');
      setVariables(doc, { w: 12, hr: 20 });
      rebuildOk(doc);
      relClose(80 * 50 * 10 + 12 * 50 * 20 - volume(doc), lost(12), 1e-6, 'full round after the rib changed');
      const json = JSON.parse(doc.save());
      assert.equal(json.version, 7);
      const reopened = modeling.loadDocument(JSON.stringify(json));
      try {
        relClose(volume(reopened.document), volume(doc), 1e-9, 'reopened');
      } finally {
        reopened.document.dispose();
      }
    } finally {
      doc.dispose();
    }
  });

  test('vertex chamfer, flipped asymmetric chamfer and a shell with face thickness', () => {
    const doc = modeling.createDocument();
    try {
      block(doc);
      const mesh = doc.tessellate('final', MESH);
      const topFace = faceWhere(mesh, (x, y, z) => near(z, 30), 'top face');
      const topFront = edgeWhere(mesh, (x, y, z) => near(y, 0) && near(z, 30), 'top front edge');
      // Asymmetric chamfer 8 / 3 on the face side and its flip.
      doc.addFeature({
        type: 'Chamfer',
        id: 'Asym',
        parameters: { distance: 8, distance2: 3 },
        options: { type: 'twoDistances', flip: 'false' },
        references: { edges: [doc.makeReference('final', 'edge', topFront)], face: [doc.makeReference('final', 'face', topFace)] },
      });
      rebuildOk(doc);
      relClose(80 * 50 * 30 - volume(doc), 0.5 * 8 * 3 * 80, 1e-9, 'asymmetric chamfer');
      doc.editFeature('Asym', { options: { type: 'twoDistances', flip: 'true' } });
      rebuildOk(doc);
      relClose(80 * 50 * 30 - volume(doc), 0.5 * 8 * 3 * 80, 1e-9, 'flipped chamfer, same volume');
      doc.removeFeature('Asym');
      rebuildOk(doc);
      const m2 = doc.tessellate('final', MESH);
      const top = doc.makeReference('final', 'face', faceWhere(m2, (x, y, z) => near(z, 30), 'top face'));
      // Shell: top face removed, the bottom thicker.
      setVariables(doc, { t: 2, tb: 5 });
      const m3 = doc.tessellate('final', MESH);
      const bottom = doc.makeReference('final', 'face', faceWhere(m3, (x, y, z) => near(z, 0), 'bottom'));
      doc.addFeature({
        type: 'Shell',
        id: 'Hollow',
        parameters: { thickness: 't', faceThickness: 'tb' },
        references: { faces: [top], thickFaces: [bottom] },
      });
      rebuildOk(doc);
      relClose(volume(doc), 80 * 50 * 30 - 76 * 46 * 25, 1e-6, 'shell with a thicker bottom');
      setVariables(doc, { tb: 8, H: 40 });
      rebuildOk(doc);
      relClose(volume(doc), 80 * 50 * 40 - 76 * 46 * 32, 1e-6, 'shell after the changes');
      doc.editFeature('Hollow', { options: { direction: 'outward' } });
      rebuildOk(doc);
      relClose(volume(doc), 84 * 54 * 48 - 80 * 50 * 40, 1e-6, 'outward shell');
    } finally {
      doc.dispose();
    }
  });

  test('impossible input is a diagnosed feature error, not an exception', () => {
    const doc = modeling.createDocument();
    try {
      block(doc);
      doc.addFeature({
        type: 'Fillet',
        id: 'Bad',
        parameters: { radius: 3, endRadius: 5, t1: 1.5, r1: 4 },
        options: { radiusType: 'variable', interior: '1' },
        references: { edges: [edgeRef(doc, (x, y) => near(x, 80) && near(y, 50), 'vertical edge')] },
      });
      doc.rebuild();
      const bad = doc.feature('Bad');
      assert.equal(bad.state, 'error');
      assert.ok(bad.messages.length > 0 && /\S/.test(bad.messages[0]), `message: ${bad.messages}`);
      doc.editFeature('Bad', { options: { radiusType: 'constant' }, parameters: { radius: 200 } });
      doc.rebuild();
      assert.equal(doc.feature('Bad').state, 'error', 'a radius larger than the faces');
      assert.ok(doc.feature('Bad').messages.length > 0);
      doc.editFeature('Bad', { options: { type: 'fullRound' }, references: { edges: [] } });
      doc.rebuild();
      assert.equal(doc.feature('Bad').state, 'error');
      assert.match(doc.feature('Bad').messages.join(' '), /full round/);
    } finally {
      doc.dispose();
    }
  });
});
