// Node check of the pipelines (stage E1; docs/assembly/PIPING.md). Independent references: the axis length
// (straight runs + R * alpha), the mass of a pipe rho * pi (D^2 - d^2) / 4 * L, the LRA straights of a route
// with two right bends.
//
//   node tests/wasm/assembly_piping.test.mjs --module <dir with bendcore_assembly.mjs>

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

const assemblyDir = argument('module', path.join(repo, 'build-wasm-all/wasm_assembly'));
const near = (a, b, tol = 1e-6) => Math.abs(a - b) <= tol;
const mass = (L) => (7850 * Math.PI * (57 ** 2 - 50 ** 2) * L) / 4 / 1e9;
const points = [[0, 0, 0], [1000, 0, 0], [1000, 500, 0], [1000, 500, 800]];
const route = (extra = {}) =>
  JSON.stringify({ pipe: { standard: 'gost10704', size: '57x3.5' }, source: { type: 'points', points }, ...extra });

let assembly;

before(async () => {
  const glue = await import(pathToFileURL(path.join(assemblyDir, 'bendcore_assembly.mjs')).href);
  const api = await import(pathToFileURL(path.join(assemblyDir, 'bendcore_assembly_api.mjs')).href);
  assembly = await api.loadAssembly(glue.default);
});

after(() => {
  assert.equal(assembly.info().liveDocuments, 0, 'every assembly document created by the tests is disposed');
});

function withDoc(body) {
  const doc = assembly.createDocument('Piping');
  try {
    return body(doc);
  } finally {
    doc.dispose();
  }
}

describe('pipelines', () => {
  test('the catalogue has three pipe standards, not verified', () => {
    const { standards } = assembly.pipeCatalog();
    assert.deepEqual(standards.map((s) => s.id), ['gost3262', 'gost8732', 'gost10704']);
    const size = standards[2].sizes.find((s) => s.key === '57x3.5');
    assert.ok(near(size.massPerMetre, mass(1000), 1e-9));
    assert.equal(size.elbowRadius, 75);
    for (const s of standards) assert.equal(s.verified, false);
  });

  test('welded route: straights, elbows, specification, update and undo', () => {
    withDoc((doc) => {
      const { route: id, state } = doc.createPipeRoute({ params: route() });
      assert.equal(state.pipeRoutes.length, 1);
      const report = doc.pipeReport(id);
      // GOST 17375 elbow of 57: R = 75.
      assert.ok(near(report.axisLength, 925 + 350 + 725 + 2 * 75 * Math.PI / 2));
      assert.ok(near(report.pipeLength, 2000));
      assert.ok(near(report.mass, mass(2000 + 2 * 75 * Math.PI / 2)));
      assert.equal(report.rows.filter((r) => r.name.startsWith('Отвод'))[0].quantity, 2);
      assert.ok(report.csvExport.ru.includes('ГОСТ 10704-91'));
      const bom = doc.bom('flat');
      assert.ok(near(bom.totalMass, report.mass));
      assert.throws(() => doc.updatePipeRoute({ route: id, params: route({ branches: [{ segment: 9, at: 1, direction: [0, 0, 1], length: 1 }] }) }), /segment/);
      doc.updatePipeRoute({ route: id, params: route({ start: 'flange', end: 'cap' }) });
      assert.equal(doc.pipeReport(id).rows.some((r) => r.name.startsWith('Фланец')), true);
      doc.undo();
      assert.equal(doc.pipeReport(id).rows.some((r) => r.name.startsWith('Фланец')), false);
    });
  });

  test('bent tube: LRA table and file format', () => {
    withDoc((doc) => {
      const { route: id } = doc.createPipeRoute({ params: route({ mode: 'bent', bendRadius: 150 }) });
      const report = doc.pipeReport(id);
      assert.deepEqual(report.lra.map((r) => Math.round(r.L)), [850, 200, 650]);
      assert.ok(near(report.axisLength, 1700 + 150 * Math.PI));
      assert.ok(near(report.mass, mass(1700 + 150 * Math.PI), 1e-3));
      assert.ok(report.lraExport.en.includes('850'));
      const file = JSON.parse(doc.save());
      assert.ok(file.version >= 28);
      assert.equal(file.pipeRoutes.length, 1);
    });
  });

  test('a turn over 90 degrees, a set-on branch and supports', () => {
    withDoc((doc) => {
      const c = Math.SQRT1_2;
      const params = route({
        source: { type: 'points', points: [[0, 0, 0], [2000, 0, 0], [2000 - 600 * c, 600 * c, 0]] },
        branches: [{ segment: 0, at: 800, direction: [0.5, 0, Math.sqrt(3) / 2], length: 500, size: '38x2' }],
        supports: { spacing: 1000, endOffset: 200 },
        slope: 0,
      });
      const { route: id } = doc.createPipeRoute({ params });
      const report = doc.pipeReport(id);
      const tangent = 75 * Math.tan((135 * Math.PI) / 360);
      const exit = 28.5 / Math.sin(Math.PI / 3);
      assert.ok(near(report.axisLength, 2600 - 2 * tangent + (75 * 3 * Math.PI) / 4 + 500 - exit));
      assert.ok(report.rows.some((r) => r.name.startsWith('Врезка') && r.quantity === 1));
      assert.ok(report.supports > 0);
      assert.equal(report.rows.find((r) => r.name.startsWith('Опора')).quantity, report.supports);
    });
  });

  test('avoidance of a route by ports finds a path', () => {
    withDoc((doc) => {
      const source = {
        type: 'ports',
        from: { point: [0, 0, 0], direction: [1, 0, 0] },
        to: { point: [1000, 500, 0], direction: [-1, 0, 0] },
        lead: 150,
        avoid: { clearance: 10, step: 50 },
      };
      const { route: id } = doc.createPipeRoute({ params: route({ source }) });
      const length = doc.pipeReport(id).trace.reduce((s, p, i, t) => (i ? s + Math.hypot(...p.map((v, k) => v - t[i - 1][k])) : 0), 0);
      assert.ok(near(length, 1500));
    });
  });

  test('a route follows the port of another one in the same undo step', () => {
    withDoc((doc) => {
      const first = (length) => route({ source: { type: 'points', points: [[0, 0, 0], [length, 0, 0]] } });
      const { route: a, state } = doc.createPipeRoute({ params: first(1000) });
      const pipe = [state.occurrences[0].id, state.occurrences[0].children[0].id];
      const second = (face) =>
        route({
          source: { type: 'ports', from: { component: pipe, face }, to: { point: [2000, 0, 0], direction: [-1, 0, 0] }, lead: 100 },
        });
      let b;
      for (let face = 0; face < 6 && b === undefined; face++) {
        try {
          const made = doc.createPipeRoute({ params: second(face) });
          if (near(doc.pipeReport(made.route).trace[0][0], 1000)) b = made.route;
          else doc.undo();
        } catch {
          // not an end face of the pipe
        }
      }
      assert.ok(b !== undefined);
      assert.ok(near(doc.pipeReport(b).pipeLength, 1000));
      doc.updatePipeRoute({ route: a, params: first(800) });
      assert.ok(near(doc.pipeReport(b).pipeLength, 1200));
      const record = doc.state().pipeRoutes.find((r) => r.id === b);
      assert.equal(record.stale, false);
      assert.equal(record.updateError, '');
      doc.undo();
      assert.ok(near(doc.pipeReport(b).pipeLength, 1000));
    });
  });
});
