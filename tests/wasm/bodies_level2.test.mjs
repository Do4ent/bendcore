// Node check of bendcore_modeling_wasm: bodies of level 2 through the part document API
// (PART_LEVEL2_PLAN, A6; docs/modeling/BODIES_LEVEL2.md): split of a body by a plane, move and copy,
// scale (uniform and non-uniform), the mirror part (orientation sign), the derived part with a link
// and "save bodies as a part", format v14. References: the sum of the volumes of the parts equals the
// volume of the body, the volume of a mirror part equals the original one, a scale multiplies the
// volume by kx*ky*kz; sizes come from formulas, not from the kernel.
//
//   node tests/wasm/bodies_level2.test.mjs --module <dir with bendcore_modeling.mjs>
//
// Registered in ctest as wasm_bodies_level2 (cmake/wasm_modeling.cmake).

import assert from 'node:assert/strict';
import path from 'node:path';
import { after, before, describe, test } from 'node:test';
import { fileURLToPath, pathToFileURL } from 'node:url';

let faceOfTriangle;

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
  faceOfTriangle = api.faceOfTriangle;
  modeling = await api.loadModeling(glue.default);
});

after(() => {
  assert.equal(modeling.info().liveDocuments, 0, 'every document created by the tests is disposed');
});

function rebuildOk(doc) {
  doc.rebuild();
  const bad = doc.features().filter((f) => f.state !== 'ok' && f.state !== 'warning' && f.state !== 'suppressed');
  assert.deepEqual(
    bad.map((f) => `${f.id}: ${f.state} ${f.messages.join('; ')}`),
    [],
    'all features built',
  );
}

const volume = (doc) => doc.properties('final').volume;

// Reference to a face of the body that holds the point (x, y, z): the face whose triangle centre is nearest.
function bodyRef(doc, x, y, z) {
  const m = doc.tessellate('final', MESH);
  let best = -1;
  let bestD = Infinity;
  for (let t = 0; t < m.indices.length; t += 3) {
    let cx = 0;
    let cy = 0;
    let cz = 0;
    for (let k = 0; k < 3; k++) {
      cx += m.vertices[3 * m.indices[t + k]] / 3;
      cy += m.vertices[3 * m.indices[t + k] + 1] / 3;
      cz += m.vertices[3 * m.indices[t + k] + 2] / 3;
    }
    const d = Math.hypot(cx - x, cy - y, cz - z);
    if (d < bestD) {
      bestD = d;
      best = faceOfTriangle(m.faceSpans, t / 3);
    }
  }
  assert.ok(best >= 0, 'triangle -> face map');
  return doc.makeReference('final', 'face', best);
}

function bodyCount(doc) {
  const m = doc.tessellate('final', MESH);
  return new Set(m.faceBodies).size;
}

function plate(doc) {
  doc.setVariable('L', '80');
  doc.setVariable('X', '30');
  doc.addFeature({ type: 'Box', id: 'Plate', parameters: { length: 'L', width: '50', height: '30' } });
  rebuildOk(doc);
}

describe('bodies of level 2', () => {
  test('split by a plane: the sum of the parts equals the body, follows the variable', () => {
    const doc = modeling.createDocument();
    try {
      plate(doc);
      doc.addFeature({
        type: 'SplitBody',
        id: 'Cut',
        parameters: { offset: 'X' },
        options: { tool: 'YZ' },
        references: { bodies: [bodyRef(doc, 40, 25, 30)] },
      });
      rebuildOk(doc);
      assert.equal(bodyCount(doc), 2);
      relClose(volume(doc), 80 * 50 * 30, 1e-9, 'sum of the parts');
      doc.setVariable('X', '55');
      doc.setVariable('L', '100');
      rebuildOk(doc);
      relClose(volume(doc), 100 * 50 * 30, 1e-9, 'sum after the change');
      doc.editFeature('Cut', { options: { keep: 'positive' } });
      rebuildOk(doc);
      assert.equal(bodyCount(doc), 1);
      relClose(volume(doc), 45 * 50 * 30, 1e-9, 'positive side');
    } finally {
      doc.dispose();
    }
  });

  test('move, copy, uniform and non-uniform scale', () => {
    const doc = modeling.createDocument();
    try {
      plate(doc);
      const body = () => [bodyRef(doc, 40, 25, 30)];
      doc.addFeature({ type: 'MoveBody', id: 'Copy', parameters: { dx: 0, dy: 100, dz: 0 }, options: { mode: 'translate', copy: 'true' }, references: { bodies: body() } });
      rebuildOk(doc);
      assert.equal(bodyCount(doc), 2);
      relClose(volume(doc), 2 * 80 * 50 * 30, 1e-9, 'copy');
      doc.removeFeature('Copy');
      doc.addFeature({ type: 'ScaleBody', id: 'Grow', parameters: { factor: 2 }, options: { center: 'origin' }, references: { bodies: body() } });
      rebuildOk(doc);
      relClose(volume(doc), 8 * 80 * 50 * 30, 1e-6, 'scale 2: volume x 8');
      doc.editFeature('Grow', { options: { mode: 'nonUniform' }, parameters: { kx: 2, ky: 0.5, kz: 3 } });
      rebuildOk(doc);
      relClose(volume(doc), 3 * 80 * 50 * 30, 1e-6, 'non-uniform: volume x kx*ky*kz');
      doc.editFeature('Grow', { parameters: { kx: 0, ky: 1, kz: 1 } });
      doc.rebuild();
      assert.equal(doc.feature('Grow').state, 'error');
    } finally {
      doc.dispose();
    }
  });

  test('mirror part: the volume stays, the orientation sign changes, a configuration switches it', () => {
    const doc = modeling.createDocument();
    try {
      plate(doc);
      assert.equal(doc.state().orientation, 1);
      doc.addFeature({ type: 'MirrorPart', id: 'Left', options: { plane: 'YZ' } });
      rebuildOk(doc);
      relClose(volume(doc), 80 * 50 * 30, 1e-9, 'mirror volume');
      assert.equal(doc.state().orientation, -1);
      assert.equal(doc.feature('Left').orientation, -1);
      doc.setSuppressed('Left', true);
      rebuildOk(doc);
      assert.equal(doc.state().orientation, 1);
    } finally {
      doc.dispose();
    }
  });

  test('derived part: save bodies as a part, link update, scale, mirror, v14, newer file refused', () => {
    const src = modeling.createDocument();
    let derived;
    try {
      plate(src);
      assert.equal(JSON.parse(src.save()).version, 3);
      derived = src.saveBodiesAsPart(['Plate'], 'Plate part');
      const sources = derived.derivedSources();
      assert.equal(sources.length, 1);
      assert.deepEqual(sources[0].usedBy, ['DerivedPart001']);
      assert.equal(sources[0].error, '');
      relClose(volume(derived), 80 * 50 * 30, 1e-9, 'derived volume');
      // the link: a new length of the source
      src.setVariable('L', '120');
      rebuildOk(src);
      assert.equal(derived.updateDerivedSource('Source001', src.save()), true);
      assert.equal(derived.updateDerivedSource('Source001', src.save()), false);
      rebuildOk(derived);
      relClose(volume(derived), 120 * 50 * 30, 1e-9, 'after the update of the link');
      derived.editFeature('DerivedPart001', { parameters: { scale: 2 } });
      rebuildOk(derived);
      relClose(volume(derived), 8 * 120 * 50 * 30, 1e-6, 'scale 2');
      derived.editFeature('DerivedPart001', { parameters: { scale: 1 }, options: { mirror: 'YZ' } });
      rebuildOk(derived);
      assert.equal(derived.state().orientation, -1);
      relClose(volume(derived), 120 * 50 * 30, 1e-9, 'mirrored derived part');
      for (const cache of [false, true]) {
        const text = derived.save({ includeCache: cache });
        const json = JSON.parse(text);
        assert.equal(json.version, 14);
        const re = modeling.loadDocument(text);
        try {
          relClose(volume(re.document), 120 * 50 * 30, 1e-9, 'reopened');
          assert.equal(re.document.state().orientation, -1);
        } finally {
          re.document.dispose();
        }
        json.version = 99;
        assert.throws(() => modeling.loadDocument(JSON.stringify(json)), (e) => e.code === 'Unsupported');
      }
      assert.throws(() => derived.removeDerivedSource('Source001'), (e) => e.code === 'InvalidInput');
      assert.throws(() => derived.updateDerivedSource('Nope', src.save()));
      assert.throws(() => src.saveBodiesAsPart(['Ghost'], 'x'));
    } finally {
      derived?.dispose();
      src.dispose();
    }
  });

  test('derived part errors are diagnosed on the feature', () => {
    const host = modeling.createDocument();
    try {
      plate(host);
      host.addFeature({ type: 'DerivedPart', id: 'Ins', options: { sourcePart: 'Nowhere' } });
      host.rebuild();
      assert.equal(host.feature('Ins').state, 'error');
      assert.match(host.feature('Ins').messages.join(' '), /no source part/);
      const spec = modeling.catalog().find((f) => f.type === 'DerivedPart');
      assert.ok(spec.options.find((o) => o.name === 'sourcePart').freeText);
    } finally {
      host.dispose();
    }
  });
});
