// Node check of the assembly features, the hole series and the smart fasteners of bendcore_assembly_wasm (plan B3;
// docs/assembly/ASSEMBLY_FEATURES.md). Independent references: plates 60 x 40 x 6 (z 12..18) and 60 x 40 x 12
// (z 0..12); a cut 10 x 10 of depth 3 removes 300 mm^3; GOST 11284 row 2 for M8 is 9 mm; a bolt through 18 mm with two
// ISO 7089 M8 washers (1.6), an ISO 4032 M8 nut (6.8) and two pitches (2 x 1.25) needs 30.5 mm: ISO 4017 length 35.
//
//   node tests/wasm/assembly_features.test.mjs --module <dir with bendcore_assembly.mjs>
//
// Registered in ctest as wasm_assembly_features (cmake/wasm_assembly.cmake).

import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { after, before, describe, test } from 'node:test';
import { fileURLToPath, pathToFileURL } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const repo = path.resolve(here, '../..');

function argument(name, fallback) {
  const i = process.argv.indexOf(`--${name}`);
  return i >= 0 && i + 1 < process.argv.length ? path.resolve(process.argv[i + 1]) : fallback;
}

const moduleDir = argument('module', path.join(repo, 'build-wasm-all/wasm_assembly'));
const fixture = (name) => fs.readFileSync(path.join(repo, 'tests/assembly-fixtures', name), 'utf8');
const near = (a, b, tol = 1e-6) => Math.abs(a - b) <= tol;

let kernel;

before(async () => {
  const glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_assembly.mjs')).href);
  const api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_assembly_api.mjs')).href);
  kernel = await api.loadAssembly(glue.default);
});

after(() => {
  assert.equal(kernel.info().liveDocuments, 0, 'every document created by the tests is disposed');
});

function scene(body) {
  const doc = kernel.createDocument('Features');
  try {
    const base = doc.insertPart({ name: 'Base', format: 'part-json', data: fixture('series_base.json'), fixed: true });
    const cover = doc.insertPart({
      name: 'Cover',
      format: 'part-json',
      data: fixture('series_cover.json'),
      placement: { position: [0, 0, 12] },
      fixed: true,
    });
    return body(doc, base.occurrence, cover.occurrence);
  } finally {
    doc.dispose();
  }
}

const volume = (doc) => doc.bom('flat').totalVolume;
const plain = 60 * 40 * (6 + 12);

describe('assembly features', () => {
  test('a cut changes the BOM volume and the mesh of one component, not the part', () => {
    scene((doc, base, cover) => {
      assert.ok(near(volume(doc), plain, 1e-3));
      const before = doc.tessellate().occurrences.find((o) => o.path[0] === cover).mesh;
      const r = doc.addAssemblyFeature({
        kind: 'cut',
        targets: [[cover]],
        placement: { origin: [0, 0, 18], normal: [0, 0, 1] },
        width: 10,
        height: 10,
        depth: 3,
      });
      assert.equal(r.id, 'AsmFeature001');
      assert.equal(r.state.assemblyFeatures.length, 1);
      assert.equal(r.state.assemblyFeatures[0].machined, 1);
      assert.ok(near(volume(doc), plain - 300, 1e-3));
      const scene2 = doc.tessellate();
      const mesh = scene2.occurrences.find((o) => o.path[0] === cover).mesh;
      assert.notEqual(mesh, before);
      assert.ok(scene2.meshes[mesh].faceSpans.length > 6 * 3, 'the pocket adds faces');
      doc.suppressAssemblyFeature(r.id, true);
      assert.ok(near(volume(doc), plain, 1e-3));
      doc.suppressAssemblyFeature(r.id, false);
      doc.undo();
      assert.ok(near(volume(doc), plain, 1e-3));
      doc.redo();
      const text = doc.save();
      assert.ok(JSON.parse(text).version >= 24);
      assert.throws(() => doc.addAssemblyFeature({ kind: 'cut', targets: [[cover]], width: 0 }), /sizes of the cut/);
    });
  });

  test('a hole series and a smart fastener', () => {
    scene((doc, base, cover) => {
      const added = doc.addHoleSeries({
        thread: 8,
        row: 2,
        tappedLast: false,
        start: { origin: [10, 5, 18], normal: [0, 0, 1] },
        parts: [[cover], [base]],
      });
      const holes = Math.PI * 4.5 * 4.5 * 18;
      assert.ok(near(volume(doc), plain - holes, 1e-2), `${volume(doc)}`);
      assert.equal(added.state.holeSeries.length, 1);
      assert.equal(added.state.holeSeries[0].members.length, 2);
      assert.equal(added.state.holeSeries[0].stale, false);
      const r = doc.smartFastener(added.id, {
        screw: 'ISO 4017',
        nut: 'ISO 4032',
        headWasher: 'ISO 7089',
        nutWasher: 'ISO 7089',
        protrusionPitches: 2,
      });
      assert.ok(near(r.required, 18 + 1.6 + 1.6 + 6.8 + 2.5), `${r.required}`);
      assert.equal(r.length, 35);
      assert.equal(r.state.holeSeries[0].fastener.occurrences.length, 4);
      const removed = doc.removeHoleSeries(added.id);
      assert.equal(removed.holeSeries.length, 0);
      assert.ok(near(volume(doc), plain, 1e-2));
    });
  });
});

// F7 (format v32): the triangle base 12, height 9, depth 2 removes 12 * 9 * 2 / 2 = 108 mm^3.
const triangle = JSON.stringify({
  points: [
    { x: '0', y: '0', fixed: true },
    { x: '12', y: '0', fixed: true },
    { x: '4', y: '9', fixed: true },
  ],
  geometry: [
    { type: 'line', start: 0, end: 1 },
    { type: 'line', start: 1, end: 2 },
    { type: 'line', start: 2, end: 0 },
  ],
  constraints: [],
  regions: [],
});

describe('assembly features: sketch cut, editing, configurations, automatic update', () => {
  test('cut by a sketch, edit of a suppressed operation, configuration columns', () => {
    scene((doc, base, cover) => {
      const spec = {
        kind: 'cut',
        name: 'Triangle',
        profile: 'sketch',
        sketch: triangle,
        targets: [[cover]],
        placement: { origin: [0, 0, 18], normal: [0, 0, 1] },
        depth: 2,
      };
      const { id, state } = doc.addAssemblyFeature(spec);
      assert.equal(state.assemblyFeatures[0].profile, 'sketch');
      assert.equal(JSON.parse(state.assemblyFeatures[0].sketch).geometry.length, 3);
      assert.ok(near(volume(doc), plain - 108, 1e-3), `${volume(doc)}`);
      const open = JSON.parse(triangle);
      open.geometry.pop();
      assert.throws(() => doc.addAssemblyFeature({ ...spec, sketch: JSON.stringify(open) }), /closed contour/);

      // Editing a suppressed operation (no name and suppression in the spec) keeps both.
      doc.suppressAssemblyFeature(id, true);
      const { name, ...unnamed } = spec;
      const edited = doc.editAssemblyFeature(id, { ...unnamed, depth: 4 });
      assert.equal(edited.assemblyFeatures[0].suppressed, true);
      assert.equal(edited.assemblyFeatures[0].name, name);
      assert.ok(near(volume(doc), plain, 1e-3));
      doc.suppressAssemblyFeature(id, false);
      assert.ok(near(volume(doc), plain - 216, 1e-3));

      doc.setConfigurationTable({
        columns: [
          { kind: 'featureSuppression', target: 1 },
          { kind: 'featureParameter', target: 1, parameter: 'depth' },
        ],
        rows: [
          { designation: '-01', name: 'off', cells: ['1', ''] },
          { designation: '-02', name: 'deep', cells: ['', '5'] },
        ],
        active: '',
      });
      const table = doc.configurationTable();
      assert.equal(table.columns[1].parameter, 'depth');
      assert.equal(table.columns[1].title, 'featureValue:Triangle:depth');
      doc.activateConfiguration('-01');
      assert.ok(near(volume(doc), plain, 1e-3));
      doc.activateConfiguration('-02');
      assert.ok(near(volume(doc), plain - 270, 1e-3));
      doc.activateConfiguration('');
      assert.ok(near(volume(doc), plain - 216, 1e-3));
      assert.ok(JSON.parse(doc.save()).version >= 32);
      doc.removeAssemblyFeature(id);
      assert.equal(doc.configurationTable().columns.length, 0);
    });
  });

  test('a hole series follows a moved plate', () => {
    scene((doc, base, cover) => {
      const added = doc.addHoleSeries({
        thread: 8,
        row: 2,
        tappedLast: false,
        start: { origin: [10, 5, 18], normal: [0, 0, 1] },
        parts: [[cover], [base]],
      });
      assert.equal(added.state.holeSeries[0].autoUpdate, true);
      const holes = Math.PI * 4.5 * 4.5 * 18;
      doc.setOccurrence(base, { fixed: false });
      doc.setOccurrence(base, { placement: { position: [3, 0, 0] } });
      const moved = doc.state();
      assert.equal(moved.holeSeries[0].stale, false, moved.holeSeries[0].updateError);
      assert.ok(near(volume(doc), plain - holes, 1e-2), `${volume(doc)}`);
      doc.undo();
      doc.setHoleSeriesAutoUpdate(added.id, false);
      doc.setOccurrence(base, { placement: { position: [3, 0, 0] } });
      const off = doc.state();
      assert.equal(off.holeSeries[0].autoUpdate, false);
      assert.equal(off.holeSeries[0].stale, true);
    });
  });
});
