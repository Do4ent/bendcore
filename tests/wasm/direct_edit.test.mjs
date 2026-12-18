// Node check of bendcore_modeling_wasm: direct editing (PART_LEVEL2_PLAN B5; docs/modeling/DIRECT_EDIT.md).
// A plate with a hole is exported to STEP and imported as a body (ImportBody); the hole is recognised and
// converted to an editable node, the face offset, the face move and the dimension between faces are checked.
// The references are formulas that do not use the kernel: a^2 (a + d), pi r^2 h, trapezoid volume.
//
//   node tests/wasm/direct_edit.test.mjs --module <dir with bendcore_modeling.mjs>
//
// Registered in ctest as wasm_direct_edit (cmake/wasm_modeling.cmake).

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
  assert.deepEqual(bad.map((f) => `${f.id}: ${f.state} ${f.messages.join('; ')}`), [], 'all features built');
}

const volume = (doc) => doc.properties('final').volume;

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

// A 40 x 30 x 10 plate with a through hole of diameter 10 at (20, 15), as STEP bytes.
function plateStep() {
  const doc = modeling.createDocument();
  try {
    doc.addFeature({
      type: 'Sketch',
      id: 'S',
      options: { plane: 'XY', contour: 'closed' },
      parameters: { offset: '0' },
      sketch: modeling.sketchTemplate({
        profiles: [{ kind: 'rectangle', x: 0, y: 0, width: 40, height: 30 }, { kind: 'circle', cx: 20, cy: 15, radius: 5 }],
      }),
    });
    doc.addFeature({ type: 'Extrude', id: 'Plate', parameters: { distance: '10' }, links: { sketch: 'S' } });
    rebuildOk(doc);
    relClose(volume(doc), 12000 - Math.PI * 25 * 10, 1e-9, 'source plate');
    return doc.exportFile('step');
  } finally {
    doc.dispose();
  }
}

describe('direct editing through the part document API', () => {
  test('the hole of an imported body is recognised, converted and edited (pi r^2 h)', () => {
    const doc = modeling.createDocument();
    try {
      doc.importBody(plateStep(), 'step', 'Import');
      rebuildOk(doc);
      relClose(volume(doc), 12000 - Math.PI * 250, 1e-6, 'imported plate');
      const found = doc.recognizedElements();
      const holes = found.filter((e) => e.kind === 'hole');
      assert.equal(holes.length, 1, `one hole: ${JSON.stringify(found)}`);
      relClose(holes[0].diameter, 10, 1e-6, 'recognised diameter');
      assert.equal(holes[0].through, true);
      assert.equal(holes[0].editType, 'EditHole');
      const id = doc.convertRecognized(holes[0].id);
      doc.editFeature(id, { parameters: { diameter: '8' } });
      rebuildOk(doc);
      relClose(volume(doc), 12000 - Math.PI * 16 * 10, 1e-6, 'hole of diameter 8');
      assert.throws(() => doc.convertRecognized('hole:nothing'), (e) => e.code === 'InvalidInput');
    } finally {
      doc.dispose();
    }
  });

  test('offset of the top face by d gives the volume of the layer; the file is v21', () => {
    const doc = modeling.createDocument();
    try {
      doc.importBody(plateStep(), 'step', 'Import');
      rebuildOk(doc);
      const mesh = doc.tessellate('final', MESH);
      const top = faceWhere(mesh, (x, y, z) => Math.abs(z - 10) < 1e-6, 'top face');
      doc.addFeature({
        type: 'OffsetFaces',
        id: 'Grow',
        parameters: { distance: '3' },
        references: { faces: [doc.makeReference('final', 'face', top)] },
      });
      rebuildOk(doc);
      relClose(volume(doc), (12000 - Math.PI * 250) + (1200 - Math.PI * 25) * 3, 1e-6, 'offset +3');
      const json = doc.save();
      assert.equal(JSON.parse(json).version, 21, 'direct editing: format v21');
      const again = modeling.loadDocument(json).document;
      try {
        rebuildOk(again);
        relClose(volume(again), volume(doc), 1e-9, 'reloaded volume');
      } finally {
        again.dispose();
      }
      const newer = JSON.parse(json);
      newer.version = 99;
      assert.throws(() => modeling.loadDocument(JSON.stringify(newer)), (e) => e.code === 'Unsupported');
    } finally {
      doc.dispose();
    }
  });

  test('move of the top face along the normal and a dimension between faces change the volume by the layer', () => {
    const doc = modeling.createDocument();
    try {
      doc.importBody(plateStep(), 'step', 'Import');
      rebuildOk(doc);
      const mesh = doc.tessellate('final', MESH);
      const top = faceWhere(mesh, (x, y, z) => Math.abs(z - 10) < 1e-6, 'top face');
      const bottom = faceWhere(mesh, (x, y, z) => Math.abs(z) < 1e-6, 'bottom face');
      const topRef = doc.makeReference('final', 'face', top);
      const layer = 1200 - Math.PI * 25;
      doc.addFeature({
        type: 'MoveFace',
        id: 'Lift',
        parameters: { distance: '4' },
        options: { kind: 'translate', direction: 'normal' },
        references: { faces: [topRef] },
      });
      rebuildOk(doc);
      relClose(volume(doc), 12000 - Math.PI * 250 + layer * 4, 1e-6, 'move +4');
      // The plate is now 14 thick; the dimension between the bottom and the top face is set to 9.
      const mesh2 = doc.tessellate('final', MESH);
      const top2 = faceWhere(mesh2, (x, y, z) => Math.abs(z - 14) < 1e-6, 'moved top face');
      const bottom2 = faceWhere(mesh2, (x, y, z) => Math.abs(z) < 1e-6, 'bottom face');
      assert.ok(bottom >= 0 && bottom2 >= 0);
      doc.addFeature({
        type: 'FaceDimension',
        id: 'Thick',
        parameters: { value: '9' },
        options: { kind: 'distance' },
        references: { fixed: [doc.makeReference('final', 'face', bottom2)], moved: [doc.makeReference('final', 'face', top2)] },
      });
      rebuildOk(doc);
      relClose(volume(doc), 12000 - Math.PI * 250 - layer * 1, 1e-6, 'dimension 9');
      // Changing the size of the move changes the dependent dimension node, not the references.
      doc.editFeature('Lift', { parameters: { distance: '2' } });
      rebuildOk(doc);
      relClose(volume(doc), 12000 - Math.PI * 250 - layer * 1, 1e-6, 'dimension 9 after the move 2');
    } finally {
      doc.dispose();
    }
  });
});
