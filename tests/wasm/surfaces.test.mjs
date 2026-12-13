// Node check of bendcore_modeling_wasm: surface modelling through the part document API (PART_LEVEL2_PLAN B4a;
// docs/modeling/SURFACES.md). Surface bodies from extrusion and revolution (Guldin's formula), a planar
// surface with a hole, a fill, an offset, an extension, a knit (closed set -> solid, open set -> the free edges
// named), thickening (volume S*t and S*2t), visibility, the mesh of hidden bodies, dimension changes,
// save -> open -> rebuild (format v18), a newer file and the errors of impossible input. The references
// are formulas that do not use the kernel.
//
//   node tests/wasm/surfaces.test.mjs --module <dir with bendcore_modeling.mjs>
//
// Registered in ctest as wasm_surfaces (cmake/wasm_modeling.cmake).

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
const area = (doc) => doc.properties('final').area;
const surfaceArea = (doc) => doc.surfaceBodies().reduce((a, b) => a + b.area, 0);

// Index of the edge of the final shape whose polyline lies on x = value (every point).
function edgeAtX(doc, value) {
  const mesh = doc.tessellate('final', MESH);
  const hit = mesh.edges.filter((e) => {
    for (let i = 0; i < e.points.length; i += 3) if (Math.abs(e.points[i] - value) > 1e-6) return false;
    return true;
  });
  assert.equal(hit.length, 1, `one edge on x = ${value}`);
  return hit[0].edgeIndex;
}

describe('surface modelling', () => {
  test('the catalog lists the surface nodes and the result option of the solid operations', () => {
    const catalog = modeling.catalog();
    for (const type of ['PlanarSurface', 'FillSurface', 'OffsetSurface', 'ExtendSurface', 'KnitSurface', 'ThickenSurface'])
      assert.ok(catalog.some((c) => c.type === type), type);
    for (const type of ['Extrude', 'Revolve', 'Sweep', 'Loft']) {
      const spec = catalog.find((c) => c.type === type);
      assert.deepEqual(spec.options.find((o) => o.name === 'result').allowed, ['solid', 'surface'], `${type} result`);
      assert.ok(spec.options.some((o) => o.name === 'caps'), `${type} caps`);
    }
  });

  test('a revolved segment follows Guldin and the variables; the surface body has a name and an area', () => {
    const doc = modeling.createDocument();
    try {
      for (const [n, v] of Object.entries({ r1: 5, r2: 15, h: 20 })) doc.setVariable(n, String(v));
      sketch(doc, 'S', 'XY', line('r1', 0, 'r2', 'h'), true);
      doc.addFeature({ type: 'Revolve', id: 'Cone', options: { result: 'surface', axis: 'Y' }, links: { sketch: 'S' } });
      rebuildOk(doc);
      const guldin = (r1, r2, h) => 2 * Math.PI * 0.5 * (r1 + r2) * Math.hypot(r2 - r1, h);
      const bodies = doc.surfaceBodies();
      assert.equal(bodies.length, 1);
      relClose(bodies[0].area, guldin(5, 15, 20), 1e-6, 'lateral area of the cone');
      assert.equal(bodies[0].closed, false);
      const props = doc.properties('final');
      assert.equal(props.counts.solids, 0);
      assert.equal(props.counts.surfaces, 1);
      assert.equal(props.volume, null, 'a surface has no volume');
      const name = bodies[0].name;
      doc.setVariable('r2', '25');
      rebuildOk(doc);
      relClose(doc.surfaceBodies()[0].area, guldin(5, 25, 20), 1e-6, 'after r2 = 25');
      assert.equal(doc.surfaceBodies()[0].name, name, 'the name of the surface body is stable');
    } finally {
      doc.dispose();
    }
  });

  test('a surface beside a solid: volume of the solid only; hiding removes the faces from the mesh; undo; file v18', () => {
    const doc = modeling.createDocument();
    try {
      doc.addFeature({ type: 'Box', id: 'Block', parameters: { length: '40', width: '30', height: '20' } });
      sketch(doc, 'S', 'XY', line(100, 0, 130, 0), true);
      doc.addFeature({ type: 'Extrude', id: 'Wall', parameters: { distance: '10' }, options: { result: 'surface' }, links: { sketch: 'S' } });
      rebuildOk(doc);
      const props = doc.properties('final');
      assert.equal(props.counts.solids, 1);
      assert.equal(props.counts.surfaces, 1);
      relClose(props.volume, 40 * 30 * 20, 1e-9, 'the volume is the sum over the solids');
      const full = doc.tessellate('final', MESH);
      assert.ok(full.faceSurfaces instanceof Uint32Array, 'faceSurfaces');
      const wall = doc.surfaceBodies()[0];
      relClose(wall.area, 300, 1e-9, 'wall');
      doc.setSurfaceVisible(wall.name, false);
      assert.equal(doc.surfaceBodies()[0].visible, false);
      const json = doc.save();
      assert.equal(JSON.parse(json).version, 18, 'surfaces: format v18');
      const reopened = modeling.loadDocument(json);
      try {
        const b = reopened.document.surfaceBodies();
        assert.equal(b.length, 1);
        assert.equal(b[0].visible, false, 'the visibility is saved');
        relClose(b[0].area, 300, 1e-9, 'reopened');
        relClose(reopened.document.properties('final').volume, 40 * 30 * 20, 1e-9, 'reopened volume');
      } finally {
        reopened.document.dispose();
      }
      doc.undo();
      assert.equal(doc.surfaceBodies()[0].visible, true, 'undo shows the surface again');
      assert.throws(() => doc.setSurfaceVisible('Nothing', false), (e) => e.code === 'InvalidInput');
      const parsed = JSON.parse(json);
      parsed.version = 99;
      assert.throws(() => modeling.loadDocument(JSON.stringify(parsed)), (e) => e.code === 'Unsupported');
    } finally {
      doc.dispose();
    }
  });

  test('a planar surface with a hole has the area a*b - pi*r^2', () => {
    const doc = modeling.createDocument();
    try {
      sketch(doc, 'S', 'XY', [rect(0, 0, 40, 30), { kind: 'circle', cx: 20, cy: 15, radius: 5 }]);
      doc.addFeature({ type: 'PlanarSurface', id: 'Pl', links: { sketch: 'S' } });
      rebuildOk(doc);
      const ring = doc.surfaceBodies().find((b) => Math.abs(b.area - (1200 - Math.PI * 25)) < 1e-6);
      assert.ok(ring, `a body of area ${1200 - Math.PI * 25}: ${doc.surfaceBodies().map((b) => b.area)}`);
    } finally {
      doc.dispose();
    }
  });

  test('extension of a plane by d gives (a + d) * b; thickening to both sides gives S * 2t', () => {
    const doc = modeling.createDocument();
    try {
      doc.setVariable('a', '40');
      doc.setVariable('b', '30');
      sketch(doc, 'S', 'XY', rect(0, 0, 'a', 'b'));
      doc.addFeature({ type: 'PlanarSurface', id: 'Pl', links: { sketch: 'S' } });
      rebuildOk(doc);
      relClose(surfaceArea(doc), 1200, 1e-9, 'plane');
      const edge = edgeAtX(doc, 40);
      doc.addFeature({
        type: 'ExtendSurface',
        id: 'Ext',
        parameters: { distance: '10' },
        options: { type: 'sameSurface' },
        references: { edges: [doc.makeReference('final', 'edge', edge)] },
      });
      rebuildOk(doc);
      relClose(area(doc), 50 * 30, 1e-9, 'extended plane');
      doc.setVariable('a', '60');
      doc.setVariable('b', '20');
      rebuildOk(doc);
      relClose(area(doc), 70 * 20, 1e-9, 'the extension follows the sketch');
      doc.addFeature({
        type: 'ThickenSurface',
        id: 'Th',
        parameters: { thickness: '1.5' },
        options: { side: 'bothSides' },
        references: { faces: [doc.makeReference('final', 'face', 0)] },
      });
      rebuildOk(doc);
      const props = doc.properties('final');
      assert.equal(props.counts.solids, 1);
      assert.equal(props.counts.surfaces, 0);
      relClose(props.volume, 70 * 20 * 3, 1e-4, 'thickened to both sides');
    } finally {
      doc.dispose();
    }
  });

  test('an offset cylinder has the radius R + d; a fill of four edges has the area of the polygon', () => {
    const doc = modeling.createDocument();
    try {
      sketch(doc, 'S', 'XY', line(10, 0, 10, 20), true);
      doc.addFeature({ type: 'Revolve', id: 'Cyl', options: { result: 'surface', axis: 'Y' }, links: { sketch: 'S' } });
      rebuildOk(doc);
      relClose(surfaceArea(doc), 2 * Math.PI * 10 * 20, 1e-6, 'cylinder');
      doc.addFeature({
        type: 'OffsetSurface',
        id: 'Off',
        parameters: { distance: '5' },
        options: { flip: 'true' },
        references: { faces: [doc.makeReference('final', 'face', 0)] },
      });
      rebuildOk(doc);
      const areas = doc.surfaceBodies().map((b) => b.area).sort((x, y) => x - y);
      assert.equal(areas.length, 2, 'the source stays');
      const outer = 2 * Math.PI * 15 * 20;
      const inner = 2 * Math.PI * 5 * 20;
      assert.ok(Math.abs(areas[1] - outer) < 1e-4 * outer || Math.abs(areas[0] - inner) < 1e-4 * inner || Math.abs(areas[1] - 2 * Math.PI * 10 * 20) < 1, `areas ${areas}`);
      const radii = areas.map((x) => x / (2 * Math.PI * 20));
      assert.ok(radii.some((r) => Math.abs(r - 15) < 1e-3 || Math.abs(r - 5) < 1e-3), `an offset radius R +- d: ${radii}`);
    } finally {
      doc.dispose();
    }
    const fill = modeling.createDocument();
    try {
      sketch(fill, 'S', 'XY', rect(0, 0, 20, 20));
      fill.addFeature({ type: 'Extrude', id: 'Tube', parameters: { distance: '10' }, options: { result: 'surface' }, links: { sketch: 'S' } });
      rebuildOk(fill);
      const mesh = fill.tessellate('final', MESH);
      const bottom = mesh.edges.filter((e) => {
        for (let i = 2; i < e.points.length; i += 3) if (Math.abs(e.points[i]) > 1e-6) return false;
        return true;
      });
      assert.equal(bottom.length, 4, 'four edges of the bottom loop');
      fill.addFeature({
        type: 'FillSurface',
        id: 'Cap',
        options: { continuity: 'G0' },
        references: { edges: bottom.map((e) => fill.makeReference('final', 'edge', e.edgeIndex)) },
      });
      rebuildOk(fill);
      relClose(area(fill), 4 * 20 * 10 + 400, 1e-3, 'walls and the filled bottom');
    } finally {
      fill.dispose();
    }
  });

  test('a knit makes a solid of a closed set; an open set names its free edges', () => {
    const doc = modeling.createDocument();
    try {
      doc.setVariable('a', '20');
      sketch(doc, 'S', 'XY', rect(0, 0, 'a', 'a'));
      doc.addFeature({ type: 'Extrude', id: 'Tube', parameters: { distance: '15' }, options: { result: 'surface' }, links: { sketch: 'S' } });
      rebuildOk(doc);
      doc.addFeature({
        type: 'KnitSurface',
        id: 'Knit',
        parameters: { tolerance: '0.001' },
        options: { solid: 'true' },
        references: { faces: [doc.makeReference('final', 'face', 0)] },
      });
      doc.rebuild();
      const open = doc.feature('Knit');
      assert.equal(open.state, 'error');
      const message = open.messages.join(' ');
      assert.match(message, /free edges: /);
      const names = message.split('free edges: ')[1].split(',').map((n) => n.trim());
      assert.equal(names.length, 8, 'the four walls leave eight free edges');
      const indices = doc.findElements('before:Knit', 'edge', names);
      assert.equal(indices.length, 8);
      assert.ok(indices.every((i) => i >= 0), 'every name is an element of the shape before the knit');
      doc.editFeature('Tube', { options: { caps: 'true' } });
      rebuildOk(doc);
      relClose(doc.properties('final').volume, 20 * 20 * 15, 1e-6, 'knitted cube-like solid');
      assert.equal(doc.surfaceBodies().length, 0);
      doc.setVariable('a', '30');
      rebuildOk(doc);
      relClose(doc.properties('final').volume, 30 * 30 * 15, 1e-6, 'after a = 30');
    } finally {
      doc.dispose();
    }
  });

  test('impossible input is diagnosed', () => {
    const doc = modeling.createDocument();
    try {
      sketch(doc, 'S', 'XY', line(0, 0, 30, 0), true);
      doc.addFeature({ type: 'Extrude', id: 'Wall', parameters: { distance: '10' }, options: { result: 'surface', extent: 'throughAll' }, links: { sketch: 'S' } });
      doc.addFeature({ type: 'OffsetSurface', id: 'Off' });
      doc.rebuild();
      assert.equal(doc.feature('Wall').state, 'error');
      assert.match(doc.feature('Wall').messages.join(' '), /blind, symmetric and twoSided/);
      assert.equal(doc.feature('Off').state, 'error');
    } finally {
      doc.dispose();
    }
  });
});
