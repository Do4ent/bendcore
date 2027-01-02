// Node check of bendcore_modeling_wasm: loft of level 2 and the boundary operation through the part
// document API (PART_LEVEL2_PLAN, B3; docs/modeling/LOFT_BOUNDARY.md): guide curves (frustum of a cone),
// end conditions (cylinder from equal circles), the table of matched vertices (twisted prism), the
// boundary surface from four lines (area of the rectangle; the free face is in the mesh and has no
// volume) and the boundary solid (capped tube = cylinder). Volumes against formulas that do not use the
// kernel. Then dimension changes, save -> open -> rebuild (format v16), a file of an older format, a
// newer file and the errors of impossible input.
//
//   node tests/wasm/loft_boundary.test.mjs --module <dir with bendcore_modeling.mjs>
//
// Registered in ctest as wasm_loft_boundary (cmake/wasm_modeling.cmake).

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

const coneVolume = (r1, r2, h) => (Math.PI * h * (r1 * r1 + r1 * r2 + r2 * r2)) / 3;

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

function sketch(doc, id, plane, profile, offset = '0', open = false) {
  doc.addFeature({
    type: 'Sketch',
    id,
    options: { plane, contour: open ? 'open' : 'closed' },
    parameters: { offset },
    sketch: modeling.sketchTemplate({ profiles: [profile] }),
  });
}

const line = (x0, y0, x1, y1) => ({ kind: 'polyline', points: [[x0, y0], [x1, y1]] });

describe('loft of level 2 and the boundary operation', () => {
  test('the catalog lists Boundary and the new Loft slots', () => {
    const catalog = modeling.catalog();
    const boundary = catalog.find((c) => c.type === 'Boundary');
    assert.ok(boundary, 'Boundary');
    const loft = catalog.find((c) => c.type === 'Loft');
    assert.ok(loft.tables.some((t) => t.name === 'sync'), 'the sync table');
    assert.ok(loft.options.some((o) => o.name === 'startCondition'), 'end conditions');
  });

  test('guide curves give the frustum of a cone and follow the variables', () => {
    const doc = modeling.createDocument();
    try {
      for (const [n, v] of Object.entries({ r1: 20, r2: 10, h: 30 })) doc.setVariable(n, String(v));
      sketch(doc, 'S1', 'XY', { kind: 'circle', cx: 0, cy: 0, radius: 'r1' });
      sketch(doc, 'S2', 'XY', { kind: 'circle', cx: 0, cy: 0, radius: 'r2' }, 'h');
      sketch(doc, 'G1', 'XZ', line('r1', 0, 'r2', 'h'), '0', true);
      sketch(doc, 'G2', 'XZ', line('-r1', 0, '-r2', 'h'), '0', true);
      doc.addFeature({
        type: 'Loft',
        id: 'Cone',
        options: { guides: 'sketch' },
        links: { section1: 'S1', section2: 'S2', guide1: 'G1', guide2: 'G2' },
      });
      rebuildOk(doc);
      relClose(volume(doc), coneVolume(20, 10, 30), 1e-5, 'cone');
      doc.setVariable('r2', '14');
      doc.setVariable('h', '36');
      rebuildOk(doc);
      relClose(volume(doc), coneVolume(20, 14, 36), 1e-5, 'after r2 = 14, h = 36');
      const json = doc.save();
      assert.equal(JSON.parse(json).version, 16, 'guides: format v16');
      const loaded = modeling.loadDocument(json);
      try {
        relClose(volume(loaded.document), coneVolume(20, 14, 36), 1e-5, 'reopened');
      } finally {
        loaded.document.dispose();
      }
    } finally {
      doc.dispose();
    }
  });

  test('normal end conditions on equal circles give the cylinder; a tangent condition needs a face', () => {
    const doc = modeling.createDocument();
    try {
      sketch(doc, 'S1', 'XY', { kind: 'circle', cx: 0, cy: 0, radius: 10 });
      sketch(doc, 'S2', 'XY', { kind: 'circle', cx: 0, cy: 0, radius: 10 }, '25');
      doc.addFeature({
        type: 'Loft',
        id: 'L',
        options: { startCondition: 'normal', endCondition: 'normal' },
        links: { section1: 'S1', section2: 'S2' },
      });
      rebuildOk(doc);
      relClose(volume(doc), Math.PI * 100 * 25, 1e-4, 'cylinder');
      doc.editFeature('L', { options: { startCondition: 'tangentFace' } });
      doc.rebuild();
      const f = doc.feature('L');
      assert.equal(f.state, 'error');
      assert.match(f.messages.join(' '), /startSupport/);
    } finally {
      doc.dispose();
    }
  });

  test('the table of matched vertices twists the prism by a quarter turn', () => {
    const doc = modeling.createDocument();
    try {
      doc.setVariable('a', '30');
      doc.setVariable('h', '40');
      sketch(doc, 'S1', 'XY', { kind: 'rectangle', x: '-a / 2', y: '-a / 2', width: 'a', height: 'a' });
      sketch(doc, 'S2', 'XY', { kind: 'rectangle', x: '-a / 2', y: '-a / 2', width: 'a', height: 'a' }, 'h');
      doc.addFeature({
        type: 'Loft',
        id: 'L',
        options: { surface: 'ruled' },
        links: { section1: 'S1', section2: 'S2' },
        tables: {
          sync: {
            columns: ['section', 'vertex'],
            rows: [['1', '1'], ['1', '2'], ['1', '3'], ['1', '4'], ['2', '2'], ['2', '3'], ['2', '4'], ['2', '1']],
          },
        },
      });
      rebuildOk(doc);
      relClose(volume(doc), (30 * 30 * 40 * 2) / 3, 1e-5, 'twisted prism');
      doc.setVariable('a', '20');
      rebuildOk(doc);
      relClose(volume(doc), (20 * 20 * 40 * 2) / 3, 1e-5, 'after a = 20');
    } finally {
      doc.dispose();
    }
  });

  test('the boundary surface is a free face: area, mesh, no volume; a solid needs a closed surface', () => {
    const doc = modeling.createDocument();
    try {
      doc.setVariable('w', '30');
      doc.setVariable('d', '20');
      sketch(doc, 'A', 'XY', line(0, 0, 'w', 0), '0', true);
      sketch(doc, 'B', 'XY', line(0, 'd', 'w', 'd'), '0', true);
      sketch(doc, 'C', 'XY', line(0, 0, 0, 'd'), '0', true);
      sketch(doc, 'D', 'XY', line('w', 0, 'w', 'd'), '0', true);
      doc.addFeature({
        type: 'Boundary',
        id: 'Skin',
        options: { curve3Direction: '2', curve4Direction: '2' },
        links: { curve1: 'A', curve2: 'B', curve3: 'C', curve4: 'D' },
      });
      rebuildOk(doc);
      const props = doc.properties('final');
      assert.equal(props.volume, null, 'a surface has no volume');
      assert.equal(props.counts.solids, 0);
      assert.equal(props.counts.faces, 1);
      relClose(props.area, 600, 1e-9, 'area of the rectangle');
      const mesh = doc.tessellate('final', MESH);
      assert.ok(mesh.indices.length >= 6, 'the free face is tessellated');
      doc.setVariable('w', '50');
      rebuildOk(doc);
      relClose(doc.properties('final').area, 1000, 1e-9, 'area after w = 50');
      doc.editFeature('Skin', { options: { result: 'solid' } });
      doc.rebuild();
      const f = doc.feature('Skin');
      assert.equal(f.state, 'error');
      assert.match(f.messages.join(' '), /not closed/);
    } finally {
      doc.dispose();
    }
  });

  test('the boundary solid of a tube is capped into a cylinder; the file is v16 and a newer file is refused', () => {
    const doc = modeling.createDocument();
    try {
      doc.setVariable('R', '8');
      doc.setVariable('H', '20');
      sketch(doc, 'C0', 'XY', { kind: 'circle', cx: 0, cy: 0, radius: 'R' });
      sketch(doc, 'C1', 'XY', { kind: 'circle', cx: 0, cy: 0, radius: 'R' }, 'H');
      sketch(doc, 'L1', 'XZ', line('R', 0, 'R', 'H'), '0', true);
      sketch(doc, 'L2', 'XZ', line('-R', 0, '-R', 'H'), '0', true);
      doc.addFeature({
        type: 'Boundary',
        id: 'Tube',
        options: { result: 'solid', curve3Direction: '2', curve4Direction: '2' },
        links: { curve1: 'C0', curve2: 'C1', curve3: 'L1', curve4: 'L2' },
      });
      rebuildOk(doc);
      relClose(volume(doc), Math.PI * 64 * 20, 1e-4, 'cylinder');
      doc.setVariable('R', '6');
      doc.setVariable('H', '30');
      rebuildOk(doc);
      relClose(volume(doc), Math.PI * 36 * 30, 1e-4, 'after R = 6, H = 30');
      const json = JSON.parse(doc.save());
      assert.equal(json.version, 16);
      const reopened = modeling.loadDocument(JSON.stringify(json));
      try {
        relClose(volume(reopened.document), Math.PI * 36 * 30, 1e-4, 'reopened');
      } finally {
        reopened.document.dispose();
      }
      json.version = 99;
      assert.throws(() => modeling.loadDocument(JSON.stringify(json)), (e) => e.code === 'Unsupported');
    } finally {
      doc.dispose();
    }
  });

  test('a plain loft keeps the older version; impossible input is diagnosed', () => {
    const doc = modeling.createDocument();
    try {
      sketch(doc, 'S1', 'XY', { kind: 'rectangle', x: -10, y: -10, width: 20, height: 20 });
      sketch(doc, 'S2', 'XY', { kind: 'rectangle', x: -5, y: -5, width: 10, height: 10 }, '15');
      doc.addFeature({ type: 'Loft', id: 'L', options: { surface: 'ruled' }, links: { section1: 'S1', section2: 'S2' } });
      rebuildOk(doc);
      assert.equal(JSON.parse(doc.save()).version, 3);
      relClose(volume(doc), (15 / 3) * (400 + 100 + 200), 1e-9, 'frustum');
      // One guide curve that does not meet the contours of the sections.
      sketch(doc, 'G', 'XZ', line(40, 0, 40, 15), '0', true);
      doc.addFeature({ type: 'Loft', id: 'Bad', options: { mode: 'newBody' }, links: { section1: 'S1', section2: 'S2', guide1: 'G' } });
      doc.rebuild();
      const f = doc.feature('Bad');
      assert.equal(f.state, 'error');
      assert.ok(f.messages.length > 0);
      doc.addFeature({ type: 'Boundary', id: 'Empty' });
      doc.rebuild();
      assert.match(doc.feature('Empty').messages.join(' '), /no curves/);
    } finally {
      doc.dispose();
    }
  });
});
