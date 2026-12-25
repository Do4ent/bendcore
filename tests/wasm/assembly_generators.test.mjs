// Node check of the engineering generators (stages D2a, D2b; docs/assembly/GENERATORS.md). Independent references: the
// deflection of a shaft under a force F a^2 b^2 / (3 E I L), the belt length 2a + pi (d1 + d2) / 2 + (d2 - d1)^2 / (4a),
// the number of chain links, the spring force G d^4 s / (8 D^3 n).
//
//   node tests/wasm/assembly_generators.test.mjs --module <dir with bendcore_assembly.mjs>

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
const value = (report, key) => report.sections.flatMap((s) => s.rows).find((r) => r.key === key).value;
const json = (params) => JSON.stringify(params);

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
  const doc = assembly.createDocument('Generators');
  try {
    return body(doc);
  } finally {
    doc.dispose();
  }
}

const calculate = (kind, params) => assembly.calculateGenerator({ kind, params: json(params) });

describe('engineering generators', () => {
  test('the catalogue lists eight generators with bilingual fields', () => {
    const catalog = assembly.generatorCatalog();
    assert.deepEqual(catalog.map((g) => g.kind), ['shaft', 'vbelt', 'chain', 'spring', 'boltedJoint', 'spurGear', 'bevelGear', 'wormGear']);
    for (const g of catalog)
      for (const f of g.fields) assert.ok(f.label.ru && f.label.en, `${g.kind}.${f.key}`);
  });

  test('calculations agree with the formulas and export to text and CSV', () => {
    const shaft = calculate('shaft', { steps: '40x400', supports: '0;400', forces: '150,-5000,0', keyways: '', torque: 0, chamfer: 0 });
    const I = (Math.PI * 40 ** 4) / 64;
    assert.ok(near(value(shaft, 'deflectionForce1'), (5000 * 150 ** 2 * 250 ** 2) / (3 * 210000 * I * 400), 1e-12));
    assert.equal(shaft.diagrams.length, 5);
    const belt = calculate('vbelt', { d1: 125, d2: 250, centerDistance: 400 });
    assert.ok(near(value(belt, 'lengthRequired'), 800 + (Math.PI * 375) / 2 + 125 ** 2 / 1600, 1e-9));
    const chain = calculate('chain', { z1: 19, z2: 57, centerDistance: 500 });
    assert.ok(near(value(chain, 'linksExact'), 1000 / 12.7 + 38 + ((38 / (2 * Math.PI)) ** 2 * 12.7) / 500, 1e-9));
    const spring = calculate('spring', { wire: 4, mean: 32, coils: 8, working: 30 });
    assert.ok(near(value(spring, 'f2'), (78500 * 4 ** 4 * 30) / (8 * 32 ** 3 * 8), 1e-9));
    assert.ok(spring.textExport.ru.includes('Расчёт пружины сжатия'));
    assert.ok(spring.csvExport.en.startsWith('Section;Key;Quantity;Value;Unit'));
    const spur = calculate('spurGear', { module: 3, z1: 20, z2: 60 });
    assert.ok(near(value(spur, 'd1'), 60) && near(value(spur, 'aw'), 120));
    const helical = calculate('spurGear', { module: 2, z1: 20, z2: 40, helix: 15 });
    assert.ok(near(value(helical, 'aw'), (2 * 60) / (2 * Math.cos((15 * Math.PI) / 180)), 1e-9));
    const bevel = calculate('bevelGear', { z1: 18, z2: 36 });
    assert.ok(near(Math.tan((value(bevel, 'delta1') * Math.PI) / 180), 0.5, 1e-9));
    // Shaft angle 60 with equal tooth numbers: both pitch cones 30 degrees; a spiral touches the circle rho = Rm sin(beta_m).
    const angled = calculate('bevelGear', { module: 4, z1: 18, z2: 18, shaftAngle: 60 });
    assert.ok(near(value(angled, 'delta1'), 30, 1e-9) && near(value(angled, 'delta2'), 30, 1e-9) && near(value(angled, 're'), 72, 1e-9));
    const spiral = calculate('bevelGear', { module: 4, z1: 18, z2: 36, helix: 35 });
    assert.ok(near(value(spiral, 'rho'), (value(spiral, 're') - 12) * Math.sin((35 * Math.PI) / 180), 1e-9));
    assert.throws(() => calculate('bevelGear', { z1: 18, z2: 36, shaftAngle: 120 }), /85 degrees/);
    const worm = calculate('wormGear', { module: 4, q: 10, z2: 30 });
    assert.ok(near(value(worm, 'aw'), 80) && worm.textExport.en.startsWith('Worm gear drive calculation'));
    assert.throws(() => calculate('vbelt', { d1: 20 }), /diameter/);
    assert.throws(() => calculate('gearbox', {}), /unknown generator kind/);
  });

  test('belt drive with a hub and a keyway; P0 from a loaded table (empty as delivered)', () => {
    const params = { d1: 125, d2: 250, bore1: 28, keyway1: 'key', hubDiameter1: 60, hubLength1: 30 };
    const estimate = calculate('vbelt', params);
    assert.equal(value(estimate, 'keyWidth1'), 8);
    assert.equal(value(estimate, 'keyDepth1'), 3.3);
    const source = (report) => report.sections.flatMap((s) => s.rows).find((r) => r.key === 'p0Source').text;
    assert.equal(source(estimate), 'estimate');
    const verification = { verified: false, verifiedBy: null, verifiedAt: null, clause: null };
    // Test numbers, not values of GOST 1284.3.
    const table = {
      format: 'bendcore-standard-table', formatVersion: 1, tableId: 'belt-power-gost1284', family: 'belt-power', kind: 'beltPower',
      standards: [{ designation: 'test', edition: null }], units: { length: 'mm' }, tableVersion: 1, source: 'test', verification,
      rows: [{ designation: 'A-125-1450', series: 'A', values: { d1: 125, n: 1450, p0: 1.5 }, verification }],
    };
    try {
      assert.ok(assembly.loadStandardTable('user', json(table)).ok);
      const loaded = calculate('vbelt', params);
      assert.equal(source(loaded), 'user');
      assert.equal(value(loaded, 'powerPerBelt'), 1.5);
    } finally {
      assembly.clearStandardTables('user');
    }
    withDoc((doc) => {
      const made = doc.createGenerator({ kind: 'vbelt', params: json(params) });
      const top = made.state.occurrences.find((o) => o.id === made.state.generators[0].occurrence);
      assert.ok(top.children.some((c) => c.name === 'Опора 1'), 'the pulleys turn on supports');
      const saved = JSON.parse(doc.save());
      assert.ok(saved.version >= 35);
      assert.ok(saved.generators[0].owned.parts['Шкив 1'].occurrence > 0);
      doc.updateGenerator({ generator: made.generator, params: json({ ...params, d2: 280 }) });
    });
  });

  test('the worm is built by operations of the tree and an update reports the notes of the rebuild', () => {
    withDoc((doc) => {
      const made = doc.createGenerator({ kind: 'wormGear', params: json({ module: 2, z2: 30 }) });
      const saved = JSON.parse(doc.save());
      const features = (name) => {
        const definition = saved.definitions.find((d) => d.name === name);
        return JSON.parse(definition.partDocument).features.map((f) => f.type);
      };
      const worm = features('worm');
      assert.ok(!worm.includes('ImportBody'), worm.join());
      for (const type of ['Revolve', 'Helix', 'Sweep']) assert.ok(worm.includes(type), `${type} in ${worm.join()}`);
      const updated = doc.updateGenerator({ generator: made.generator, params: json({ module: 2, z2: 30, bore1: 8 }) });
      assert.deepEqual(updated.notes, []);
      assert.equal(JSON.parse(updated.state.generators[0].params).bore1, 8);
    });
  });

  for (const [kind, parts, dofChange] of [
    ['shaft', (n) => n === 2, {}],
    ['vbelt', (n) => n >= 3, { power: 9 }],
    ['chain', (n) => n > 20, { centerDistance: 520 }],
    ['spring', (n) => n === 3, { state: 'free' }],
    ['boltedJoint', (n) => n === 6, { size: '16' }],
    ['spurGear', (n) => n === 4, { module: 2, bore1: 14, bore2: 30 }],
    ['bevelGear', (n) => n === 4, { z2: 40 }],
    ['wormGear', (n) => n === 4, { z2: 36 }],
  ]) {
    test(`${kind}: a subassembly of parts, rebuild on a change, undo and file`, () => {
      withDoc((doc) => {
        const made = doc.createGenerator({ kind, params: '{}' });
        const record = made.state.generators[0];
        assert.equal(record.id, made.generator);
        const top = made.state.occurrences.find((o) => o.id === record.occurrence);
        assert.equal(top.kind, 'assembly');
        assert.ok(parts(top.children.length), `${kind}: ${top.children.length} parts`);
        assert.ok(doc.generatorReport(made.generator).sections.length > 0);
        const updated = doc.updateGenerator({ generator: made.generator, params: json(dofChange) }).state;
        const after = JSON.parse(updated.generators[0].params);
        for (const [key, v] of Object.entries(dofChange)) assert.equal(after[key], v);
        const text = doc.save();
        assert.ok(JSON.parse(text).version >= 25, 'format version 25 or newer');
        doc.undo();
        const undone = doc.state();
        assert.equal(undone.generators[0].params, record.params);
        const reopened = assembly.loadDocument(text).document;
        try {
          // The B-rep text is not byte-stable across a load (OCCT flags), so the records and the tree are compared.
          const state = reopened.state();
          assert.deepEqual(state.generators, updated.generators);
          assert.equal(state.definitions.length, updated.definitions.length);
        } finally {
          reopened.dispose();
        }
      });
    });
  }
});
