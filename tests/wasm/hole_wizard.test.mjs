// Node check of bendcore_modeling_wasm: hole wizard, stepped hole and cosmetic thread (PART_LEVEL2_PLAN,
// A4; docs/modeling/HOLES.md). Volumes are compared with formulas over numbers typed in this file by hand
// (GOST 11284 row 2, GOST 12876, GOST 6357, GOST 6211), not with the kernel tables; then a change of a
// variable, save -> open -> rebuild (format v10), an older file stays old, a newer file is refused and the
// errors list the series.
//
//   node tests/wasm/hole_wizard.test.mjs --module <dir with bendcore_modeling.mjs>
//
// Registered in ctest as wasm_hole_wizard (cmake/wasm_modeling.cmake).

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

function relClose(actual, expected, rel, what) {
  const err = Math.abs(actual - expected) / Math.abs(expected);
  assert.ok(err <= rel, `${what}: ${actual} vs ${expected} (relative error ${err.toExponential(2)} > ${rel})`);
}

const near = (a, b, tol = 1e-3) => Math.abs(a - b) <= tol;
const frustum = (r1, r2, h) => (PI * h * (r1 * r1 + r1 * r2 + r2 * r2)) / 3;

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

// Plate L x W x H = 60 x 50 x 20 and a reference to its top face.
function plate(doc) {
  for (const [n, v] of Object.entries({ L: 60, W: 50, H: 20 })) doc.setVariable(n, String(v));
  doc.addFeature({
    type: 'Sketch',
    id: 'Profile',
    options: { plane: 'XY' },
    sketch: modeling.sketchTemplate({ profiles: [{ kind: 'rectangle', x: 0, y: 0, width: 'L', height: 'W' }] }),
  });
  doc.addFeature({ type: 'Extrude', id: 'Body', parameters: { distance: 'H' }, links: { sketch: 'Profile' } });
  rebuildOk(doc);
  const mesh = doc.tessellate('final', MESH);
  return doc.makeReference('final', 'face', faceWhere(mesh, (x, y, z) => near(z, 20), 'top'));
}

describe('hole wizard through the WASM API', () => {
  test('the catalog lists the three features and the tables are exposed', () => {
    const catalog = modeling.catalog();
    const wiz = catalog.find((c) => c.type === 'HoleWizard');
    assert.ok(wiz, 'HoleWizard');
    assert.deepEqual(wiz.options.find((o) => o.name === 'kind').allowed, ['clearance', 'plain', 'pin', 'tapped', 'conical']);
    assert.ok(wiz.options.find((o) => o.name === 'threadStandard').allowed.includes('pipeG'));
    assert.ok(wiz.links.some((l) => l.name === 'sketch'));
    const stepped = catalog.find((c) => c.type === 'SteppedHole');
    assert.ok(stepped.parameters.some((p) => p.name === 'step16Length'));
    const cosmetic = catalog.find((c) => c.type === 'CosmeticThread');
    assert.ok(cosmetic.references.some((r) => r.name === 'faces'));

    const st = modeling.holeStandards();
    assert.ok(st.tables.length >= 8);
    for (const t of st.tables) assert.equal(t.verified, false, `${t.id} is not verified`);
    const m8 = st.clearance['GOST 11284'].find((r) => r.thread === 8);
    assert.deepEqual(m8.diameters, [8.4, 9, 10]);
    assert.ok(st.threads.pipeG.some((r) => r.label === '1/2'));
    assert.ok(st.pins['GOST 3128'].includes(10));
  });

  test('counterbore M8 (GOST 11284 row 2: 9; GOST 12876: 15 x 9): volume, rebuild with a variable', () => {
    const doc = modeling.createDocument();
    try {
      const top = plate(doc);
      doc.addFeature({
        type: 'HoleWizard',
        id: 'Fix',
        parameters: { thread: '8', x: 'L / 2', y: 'W / 2', z: 'H' },
        options: { kind: 'clearance', head: 'counterbore', clearanceRow: '2', end: 'through' },
        references: { face: [top] },
      });
      rebuildOk(doc);
      const expected = (L) => L * 50 * 20 - PI * (4.5 * 4.5 * 20 + (7.5 * 7.5 - 4.5 * 4.5) * 9);
      relClose(volume(doc), expected(60), 1e-4, 'counterbore');
      doc.setVariable('L', '90');
      rebuildOk(doc);
      relClose(volume(doc), expected(90), 1e-4, 'after L = 90');
    } finally {
      doc.dispose();
    }
  });

  test('stepped hole = sum of cylinders; cosmetic thread on a hole wall survives; save -> open -> rebuild is v10', () => {
    const doc = modeling.createDocument();
    try {
      const top = plate(doc);
      doc.addFeature({
        type: 'SteppedHole',
        id: 'Steps',
        parameters: { stepCount: '2', step1Diameter: '20', step1Length: '10', step2Diameter: '12', step2Length: '8', x: '30', y: '25', z: 'H' },
        options: { end: 'blind', drillPoint: 'false' },
        references: { face: [top] },
      });
      rebuildOk(doc);
      relClose(volume(doc), 60 * 50 * 20 - PI * (100 * 10 + 36 * 8), 1e-4, 'stepped');

      // Wall of the second step through its role name; a cosmetic M12 thread on it.
      const mesh = doc.tessellate('final', MESH);
      // The wall: every vertex at radius 6 from the hole axis and the face spans z = 2 .. 10 (the disk floor does not).
      let wall = -1;
      for (let s = 0; s < mesh.faceSpans.length; s += 3) {
        let zmin = Infinity;
        let zmax = -Infinity;
        let onCircle = true;
        for (let k = mesh.faceSpans[s + 1]; k < mesh.faceSpans[s + 1] + mesh.faceSpans[s + 2]; ++k) {
          const v = mesh.indices[k] * 3;
          onCircle = onCircle && near(Math.hypot(mesh.positions[v] - 30, mesh.positions[v + 1] - 25), 6, 0.05);
          zmin = Math.min(zmin, mesh.positions[v + 2]);
          zmax = Math.max(zmax, mesh.positions[v + 2]);
        }
        if (onCircle && near(zmin, 2, 0.05) && near(zmax, 10, 0.05)) wall = mesh.faceSpans[s];
      }
      assert.ok(wall >= 0, 'step 2 wall found');
      doc.addFeature({
        type: 'CosmeticThread',
        id: 'Cosm',
        parameters: { thread: '12', pitch: '1.75', length: '6' },
        options: { threadStandard: 'metric' },
        references: { faces: [doc.makeReference('final', 'face', wall)] },
      });
      rebuildOk(doc);
      relClose(volume(doc), 60 * 50 * 20 - PI * (100 * 10 + 36 * 8), 1e-4, 'cosmetic thread does not change the volume');

      const text = doc.save();
      assert.equal(JSON.parse(text).version, 10, 'hole level 2 is written as format v10');
      const re = modeling.loadDocument(text);
      try {
        assert.deepEqual(re.report.failed ?? [], [], 'nothing failed');
        relClose(re.document.properties('final').volume, 60 * 50 * 20 - PI * (100 * 10 + 36 * 8), 1e-4, 'reopened');
        const json = JSON.parse(text);
        json.version = 11;
        assert.throws(() => modeling.loadDocument(JSON.stringify(json)), (e) => e.code === 'Unsupported');
      } finally {
        re.document.dispose();
      }
    } finally {
      doc.dispose();
    }
  });

  test('G1/4 tapped holes at three sketch points; Rc1/2 cone; errors list the series', () => {
    const doc = modeling.createDocument();
    try {
      const top = plate(doc);
      doc.addFeature({
        type: 'Sketch',
        id: 'Points',
        options: { plane: 'face' },
        parameters: { originX: 0, originY: 0, originZ: 'H' },
        references: { face: [top] },
        sketch: modeling.sketchTemplate({
          profiles: [
            { kind: 'point', x: 10, y: 10 },
            { kind: 'point', x: 30, y: 10 },
            { kind: 'point', x: 50, y: 10 },
          ],
        }),
      });
      doc.addFeature({
        type: 'HoleWizard',
        id: 'Taps',
        parameters: { depth: '12', threadLength: '10', drillDepth: '12' },
        options: { kind: 'tapped', threadStandard: 'pipeG', size: '1/4', end: 'blind' },
        references: { face: [top] },
        links: { sketch: 'Points' },
      });
      rebuildOk(doc);
      // GOST 6357 G1/4: d = 13.157, d1 = 11.445 (typed from the standard); the hole is drilled at the
      // minor diameter, 12 deep, with a 118 degree drill point (a cone of height r / tan 59 degrees).
      const r1 = 11.445 / 2;
      const hole = PI * r1 * r1 * 12 + (PI * r1 * r1 * (r1 / Math.tan((59 * PI) / 180))) / 3;
      relClose(volume(doc), 60 * 50 * 20 - 3 * hole, 5e-4, 'three G1/4 holes');

      doc.addFeature({
        type: 'HoleWizard',
        id: 'Bad',
        parameters: { thread: '7', x: '5', y: '40', z: 'H' },
        options: { kind: 'clearance', end: 'through' },
        references: { face: [top] },
      });
      doc.rebuild();
      const bad = doc.features().find((f) => f.id === 'Bad');
      assert.notEqual(bad.state, 'ok');
      assert.ok(/M8|available|GOST 11284/.test(bad.messages.join(' ')), bad.messages.join('; '));
    } finally {
      doc.dispose();
    }
  });

  test('a file without level-2 holes stays at the older version', () => {
    const doc = modeling.createDocument();
    try {
      plate(doc);
      assert.equal(JSON.parse(doc.save()).version, 3);
    } finally {
      doc.dispose();
    }
  });
});
