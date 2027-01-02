// Node check of the geometry analysis of the part WebAssembly module (docs/modeling/ANALYSIS_LEVEL2.md,
// PART_LEVEL2_PLAN B6). Bodies are built through the feature tree and every number is compared with a
// formula: the draft of a 3 degree prism, the thickness of a plate, the curvature of a cylinder (K = 0,
// H = 1/(2R)), the arc of a comb (1/R), the small edges of a block, the deviation of a block from its
// shifted copy, the undercut of a pocket; saved analyses follow the model, are written as version 19 and
// come back from the file; wrong input is refused with a diagnosis.
//
//   node tests/wasm/analysis_level2.test.mjs --module <dir with bendcore_modeling.mjs>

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

const moduleDir = argument('module', path.join(repo, 'build-wasm-all/wasm_modeling'));
const MESH = { linearDeflection: 0.05, angularDeflection: 0.2 };
const near = (a, b, tol = 1e-6) => Math.abs(a - b) <= tol;

let modeling;
before(async () => {
  const glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_modeling.mjs')).href);
  const api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_modeling_api.mjs')).href);
  modeling = await api.loadModeling(glue.default);
});
after(() => {
  assert.equal(modeling.info().liveDocuments, 0, 'every document created by the tests is disposed');
});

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

function withDocument(body) {
  const doc = modeling.createDocument();
  try {
    return body(doc);
  } finally {
    doc.dispose();
  }
}

function rebuildOk(doc) {
  doc.rebuild();
  const bad = doc.features().filter((f) => f.state !== 'ok');
  assert.deepEqual(bad.map((f) => `${f.id}: ${f.state} ${f.messages.join('; ')}`), [], 'all features ok');
}

function box(doc, l, w, h) {
  doc.addFeature({ type: 'Box', id: 'Block', parameters: { length: String(l), width: String(w), height: String(h) } });
  rebuildOk(doc);
}

// Square prism of side a and height h from a sketch, its four sides drafted by al degrees from the bottom.
function taperedPrism(doc, a, h, al) {
  doc.setVariable('al', String(al));
  doc.addFeature({ type: 'Sketch', id: 'Outline', options: { plane: 'XY' }, sketch: modeling.sketchTemplate({ profiles: [{ kind: 'rectangle', x: 0, y: 0, width: String(a), height: String(a) }] }) });
  doc.addFeature({ type: 'Extrude', id: 'Prism', parameters: { distance: String(h) }, links: { sketch: 'Outline' } });
  rebuildOk(doc);
  const mesh = doc.tessellate('final', MESH);
  const face = (pred, what) => doc.makeReference('final', 'face', faceWhere(mesh, pred, what));
  const sides = [face((x) => near(x, 0), 'x = 0'), face((x) => near(x, a), 'x = a'), face((x, y) => near(y, 0), 'y = 0'), face((x, y) => near(y, a), 'y = a')];
  const bottom = face((x, y, z) => near(z, 0), 'bottom');
  doc.addFeature({ type: 'Draft', id: 'Taper', parameters: { angle: 'al' }, options: { neutral: 'face' }, references: { faces: sides, neutralFace: [bottom] } });
  rebuildOk(doc);
}

describe('draft', () => {
  test('a 3 degree prism gives 3 degrees on every side, the top is a positive face of 90', () => {
    withDocument((doc) => {
      taperedPrism(doc, 40, 30, 3);
      const r = doc.runAnalysis({ kind: 'draft', texts: { direction: 'axis', axis: '+Z' }, numbers: { thresholdDeg: 1 } });
      assert.equal(r.kind, 'draft');
      assert.equal(r.vertexClass.length * 3, r.mesh.positions.length);
      const sides = r.faces.filter((f) => near(Math.abs(f.minAngle), 3, 1e-6) && near(Math.abs(f.maxAngle), 3, 1e-6));
      assert.equal(sides.length, 4, 'four drafted sides');
      for (const f of sides) assert.equal(f.class, 'positive');
      const top = r.faces.find((f) => near(f.minAngle, 90, 1e-6));
      assert.ok(top && top.class === 'positive', 'the top is a positive face of 90 degrees');
      assert.equal(r.faceCount.positive, 5);
      // a stricter threshold makes the same sides insufficient
      const strict = doc.runAnalysis({ kind: 'draft', texts: { direction: 'axis', axis: '+Z' }, numbers: { thresholdDeg: 5 } });
      assert.equal(strict.faces.filter((f) => f.class === 'insufficient').length, 4);
    });
  });

  test('the pull direction from a face and from a vector agree with the axis', () => {
    withDocument((doc) => {
      taperedPrism(doc, 40, 30, 3);
      const mesh = doc.tessellate('final', MESH);
      const top = faceWhere(mesh, (x, y, z) => z > 25, 'top');
      const byFace = doc.runAnalysis({ kind: 'draft', texts: { direction: 'face' }, numbers: { thresholdDeg: 1 }, elements: [{ kind: 'face', index: top }] });
      const byVector = doc.runAnalysis({ kind: 'draft', texts: { direction: 'vector' }, numbers: { vx: 0, vy: 0, vz: 2, thresholdDeg: 1 } });
      for (const r of [byFace, byVector]) {
        const sides = r.faces.filter((f) => near(Math.abs(f.maxAngle), 3, 1e-6));
        assert.equal(sides.length, 4);
      }
    });
  });
});

describe('thickness', () => {
  test('a plate: the faces picked give min = max = t', () => {
    withDocument((doc) => {
      box(doc, 80, 50, 6);
      const mesh = doc.tessellate('final', MESH);
      const top = faceWhere(mesh, (x, y, z) => near(z, 6), 'top');
      const bottom = faceWhere(mesh, (x, y, z) => near(z, 0), 'bottom');
      const r = doc.runAnalysis({ kind: 'thickness', elements: [{ kind: 'face', index: top }, { kind: 'face', index: bottom }] });
      assert.ok(near(r.min, 6, 1e-6) && near(r.max, 6, 1e-6), `${r.min} ${r.max}`);
      assert.ok(near(r.mean, 6, 1e-6));
      assert.ok(r.analysed > 0);
      // the thin limit above t marks every vertex analysed as thin
      const thin = doc.runAnalysis({ kind: 'thickness', numbers: { thinBelow: 7 }, elements: [{ kind: 'face', index: top }] });
      assert.equal(thin.thin, thin.analysed);
      assert.deepEqual(Array.from(thin.thinFaces), [top]);
      // all faces: the least is the thickness of the plate
      const all = doc.runAnalysis({ kind: 'thickness' });
      assert.ok(near(all.min, 6, 1e-6));
      assert.ok(near(all.max, 80, 1e-6), 'the long sides see the opposite side across the plate');
    });
  });
});

describe('curvature', () => {
  test('a cylinder: K = 0 and H = 1/(2R) on the lateral face, the plane is 0', () => {
    withDocument((doc) => {
      doc.addFeature({ type: 'Cylinder', id: 'Rod', parameters: { radius: '12.5', height: '30' } });
      rebuildOk(doc);
      const g = doc.runAnalysis({ kind: 'curvature', texts: { quantity: 'gaussian' } });
      assert.ok(near(g.minGaussian, 0, 1e-9) && near(g.maxGaussian, 0, 1e-9), `${g.minGaussian} ${g.maxGaussian}`);
      assert.ok(near(g.minMean, 0, 1e-9) || near(g.minMean, 1 / 25, 1e-9), `${g.minMean}`);
      assert.ok(near(g.maxMean, 1 / 25, 1e-9), `H = 1/(2R) = ${1 / 25}, got ${g.maxMean}`);
      assert.equal(g.gaussian.length * 3, g.mesh.positions.length);
    });
  });

  test('the comb of a circular edge of radius R has the curvature 1/R and the teeth of the scale', () => {
    withDocument((doc) => {
      doc.addFeature({ type: 'Cylinder', id: 'Rod', parameters: { radius: '8', height: '20' } });
      rebuildOk(doc);
      const r = doc.runAnalysis({ kind: 'comb', numbers: { scale: 10, density: 24 } });
      assert.ok(near(r.maxCurvature, 1 / 8, 1e-9));
      assert.ok(r.edges.some((e) => e.minRadius !== null && near(e.minRadius, 8, 1e-9)));
      const circle = r.edges.find((e) => e.minRadius !== null);
      assert.equal(circle.hairs.length, circle.curvature.length * 6);
      // a tooth is as long as scale * curvature
      const h = circle.hairs;
      assert.ok(near(Math.hypot(h[3] - h[0], h[4] - h[1], h[5] - h[2]), (10 * 1) / 8, 1e-9));
    });
  });
});

describe('check', () => {
  test('a block with edges shorter than the threshold: every edge is a small edge with its length', () => {
    withDocument((doc) => {
      box(doc, 10, 10, 10);
      const ok = doc.runAnalysis({ kind: 'check', numbers: { smallEdge: 1, smallFaceArea: 1, gapTolerance: 0 } });
      assert.equal(ok.valid, true);
      assert.equal(ok.items.length, 0);
      const r = doc.runAnalysis({ kind: 'check', numbers: { smallEdge: 11, smallFaceArea: 0, gapTolerance: 0 } });
      assert.equal(r.counts.smallEdge, 12);
      for (const i of r.items.filter((x) => x.category === 'smallEdge')) {
        assert.ok(near(i.value, 10, 1e-9));
        assert.equal(i.edges.length, 1);
      }
      const faces = doc.runAnalysis({ kind: 'check', numbers: { smallEdge: 0, smallFaceArea: 101, gapTolerance: 0 } });
      assert.equal(faces.counts.smallFace, 6);
    });
  });
});

describe('comparison', () => {
  test('a block against its shifted copy: the largest deviation is the shift, the signed map has both signs', () => {
    withDocument((doc) => {
      doc.setVariable('L', '100');
      doc.addFeature({ type: 'Box', id: 'Block', parameters: { length: 'L', width: '40', height: '20' } });
      rebuildOk(doc);
      const reference = new TextDecoder().decode(doc.exportFile('step'));
      doc.setVariable('L', '103');
      rebuildOk(doc);
      const r = doc.runAnalysis({ kind: 'compare', texts: { against: 'file' }, numbers: { bins: 8 } }, { referenceStep: reference });
      assert.ok(near(r.max, 3, 1e-6), `max ${r.max}`);
      assert.ok(near(r.maxSigned, 3, 1e-6));
      assert.equal(r.signed, true);
      assert.equal(r.histogram.length, 8);
      assert.equal(Array.from(r.histogram).reduce((a, b) => a + b, 0), r.deviation.length);
      assert.ok(r.mean > 0 && r.mean < 3);
    });
  });

  test('against a step of the tree: the shape before a feature', () => {
    withDocument((doc) => {
      box(doc, 60, 40, 20);
      doc.addFeature({ type: 'Cylinder', id: 'Pin', parameters: { radius: '5', height: '40', x: '60', y: '20', z: '0' } });
      rebuildOk(doc);
      const r = doc.runAnalysis({ kind: 'compare', texts: { against: 'after:Block' } });
      assert.equal(r.kind, 'compare');
      assert.ok(r.max >= 0);
      assert.throws(() => doc.runAnalysis({ kind: 'compare', texts: { against: 'after:Nope' } }), /Nope|step|feature/i);
    });
  });
});

describe('undercut', () => {
  test('a smooth prism has none; a block with a side pocket has the faces of the pocket', () => {
    withDocument((doc) => {
      box(doc, 60, 40, 20);
      const r = doc.runAnalysis({ kind: 'undercut', texts: { direction: 'axis', axis: '+Z' } });
      assert.equal(r.faces.length, 0);
      assert.ok(near(r.blockedArea, 0, 1e-9));
    });
    withDocument((doc) => {
      box(doc, 60, 40, 20);
      const mesh = doc.tessellate('final', MESH);
      const side = doc.makeReference('final', 'face', faceWhere(mesh, (x) => near(x, 60), 'x = 60'));
      doc.addFeature({
        type: 'Sketch',
        id: 'PocketSketch',
        options: { plane: 'face' },
        parameters: { originX: 60, originY: 20, originZ: 10 },
        references: { face: [side] },
        sketch: modeling.sketchTemplate({ profiles: [{ kind: 'rectangle', x: -8, y: -4, width: 16, height: 8 }] }),
      });
      doc.addFeature({ type: 'Extrude', id: 'Pocket', parameters: { distance: '12' }, options: { mode: 'cut', reversed: 'true' }, links: { sketch: 'PocketSketch' } });
      rebuildOk(doc);
      assert.ok(doc.properties('final').volume < 60 * 40 * 20 - 1, 'the pocket removed material');
      const r = doc.runAnalysis({ kind: 'undercut', texts: { direction: 'axis', axis: '+Z' } });
      assert.ok(r.faces.length >= 1, 'the roof of the pocket cannot be released along Z');
      assert.ok(r.blockedArea > 0);
      // the pocket is open along X: no undercut for that pull
      const x = doc.runAnalysis({ kind: 'undercut', texts: { direction: 'axis', axis: '+X' } });
      assert.equal(x.faces.length, 0);
    });
  });
});

describe('saved analyses', () => {
  test('are listed, follow the model, go through undo and the file as version 19', () => {
    withDocument((doc) => {
      doc.setVariable('H', '20');
      doc.addFeature({ type: 'Box', id: 'Block', parameters: { length: '50', width: '30', height: 'H' } });
      rebuildOk(doc);
      assert.equal(JSON.parse(doc.save()).version < 19, true, 'a document without analyses keeps the older version');
      const id = doc.addAnalysis({ kind: 'thickness', name: 'Wall', numbers: { thinBelow: 5 } });
      const list = doc.analyses();
      assert.equal(list.length, 1);
      assert.equal(list[0].name, 'Wall');
      assert.equal(list[0].kind, 'thickness');
      assert.equal(list[0].numbers.thinBelow, 5);
      const file = JSON.parse(doc.save());
      assert.equal(file.version, 19);
      assert.equal(file.analyses.length, 1);
      // the saved analysis is run by id and follows the variable
      const first = doc.runAnalysis(id);
      assert.ok(near(first.min, 20, 1e-6));
      doc.setVariable('H', '4');
      rebuildOk(doc);
      const second = doc.runAnalysis(id);
      assert.ok(near(second.min, 4, 1e-6));
      assert.ok(second.thin > 0);
      doc.editAnalysis(id, { name: 'Thin wall' });
      assert.equal(doc.analyses()[0].name, 'Thin wall');
      // the file opens again with the analysis
      const loaded = modeling.loadDocument(doc.save());
      try {
        assert.equal(loaded.document.analyses()[0].name, 'Thin wall');
        assert.ok(near(loaded.document.runAnalysis(id).min, 4, 1e-6));
      } finally {
        loaded.document.dispose();
      }
      doc.undo();
      assert.equal(doc.analyses()[0].name, 'Wall');
      doc.removeAnalysis(id);
      assert.equal(doc.analyses().length, 0);
      doc.undo();
      assert.equal(doc.analyses().length, 1);
      doc.redo();
      assert.equal(doc.analyses().length, 0);
    });
  });

  test('a saved face of a direction survives a change of the model; a removed one is dangling with the reason', () => {
    withDocument((doc) => {
      box(doc, 50, 30, 20);
      const mesh = doc.tessellate('final', MESH);
      const top = faceWhere(mesh, (x, y, z) => near(z, 20), 'top');
      const id = doc.addAnalysis({ kind: 'draft', texts: { direction: 'face' }, numbers: { thresholdDeg: 2 }, elements: [{ kind: 'face', index: top }] });
      assert.equal(doc.analyses()[0].dangling, false);
      assert.equal(doc.analyses()[0].elements[0].index, top);
      doc.runAnalysis(id);
      doc.removeFeature('Block');
      doc.rebuild();
      const info = doc.analyses()[0];
      assert.equal(info.dangling, true);
      assert.ok(info.reason.length > 0);
    });
  });
});

describe('errors', () => {
  test('wrong input is refused with a diagnosis', () => {
    withDocument((doc) => {
      box(doc, 10, 10, 10);
      assert.throws(() => doc.addAnalysis({ kind: 'draft', numbers: { nonsense: 1 } }), /nonsense/);
      assert.throws(() => doc.addAnalysis({ kind: 'compare' }), /compare|step/i);
      assert.throws(() => doc.addAnalysis({ kind: 'draft', texts: { direction: 'sideways' } }), /direction/);
      assert.throws(() => doc.addAnalysis({ kind: 'comb', elements: [{ kind: 'face', index: 0 }] }), /edges/);
      assert.throws(() => doc.runAnalysis('Analysis999'), /Analysis999/);
      assert.throws(() => doc.runAnalysis({ kind: 'draft', numbers: { thresholdDeg: -1 }, texts: { direction: 'axis', axis: '+Z' } }), /threshold|angle/i);
      assert.throws(() => doc.runAnalysis({ kind: 'draft', texts: { direction: 'vector' }, numbers: { vx: 0, vy: 0, vz: 0 } }), /direction|vector|zero/i);
    });
  });

  test('an analysis of a part without a body is refused', () => {
    withDocument((doc) => {
      assert.throws(() => doc.runAnalysis({ kind: 'check' }), /body|shape|empty/i);
    });
  });
});
