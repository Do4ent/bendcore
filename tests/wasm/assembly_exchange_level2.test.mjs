// Node check of the exchange of level 2 (stage D3; docs/assembly/EXCHANGE.md): pack and unpack of a
// project, references, instanced glTF (parsed here independently), STEP file set and STEP by
// display state. Independent references: masses V * rho of the fixtures, placements by construction.
//
//   node tests/wasm/assembly_exchange_level2.test.mjs --module <dir with bendcore_assembly.mjs>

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

let assembly;

before(async () => {
  const glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_assembly.mjs')).href);
  const api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_assembly_api.mjs')).href);
  assembly = await api.loadAssembly(glue.default);
});

after(() => {
  assert.equal(assembly.info().liveDocuments, 0, 'every document created by the tests is disposed');
});

/** A subassembly of two shafts and a top assembly of a block and that subassembly twice. */
function project() {
  const sub = assembly.createDocument('Pair');
  const shaft = sub.insertPart({ name: 'Shaft', format: 'part-json', data: fixture('shaft.json'), fixed: true });
  sub.insertOccurrence({ definition: shaft.definition, placement: { position: [40, 0, 0] } });
  const subText = sub.save();
  sub.dispose();
  assembly.registerSource('pair.bcasm.json', subText);

  const doc = assembly.createDocument('Unit');
  const block = doc.insertPart({ name: 'Block', format: 'part-json', data: fixture('block.json'), fixed: true });
  doc.insertSubassembly({ source: 'pair.bcasm.json', name: 'Pair', placement: { position: [0, 100, 0] } });
  const second = doc.state().definitions.find((d) => d.kind === 'assembly' && d.source === 'pair.bcasm.json').id;
  doc.insertOccurrence({ definition: second, placement: { position: [0, 200, 0] } });
  const files = [
    { path: 'Unit.bcasm.json', data: doc.save() },
    { path: 'pair.bcasm.json', data: subText },
    { path: 'block.bcpart.json', data: fixture('block.json') },
  ];
  return { doc, files, blockDefinition: block.definition };
}

const positions = (doc) =>
  doc
    .massProperties()
    .components.map((c) => c.pathName)
    .sort();

describe('exchange of level 2', () => {
  test('pack with a prefix, unpack and open: the same structure and mass', () => {
    const { doc, files, blockDefinition } = project();
    try {
      const before = doc.massProperties();
      const bound = assembly.projectBind(files, [{ assembly: 'Unit.bcasm.json', definition: blockDefinition, file: 'block.bcpart.json' }]);
      const inspection = assembly.projectInspect(bound.files);
      assert.deepEqual(
        inspection.references.map((r) => `${r.from} ${r.kind} ${r.target}`).sort(),
        ['Unit.bcasm.json part block.bcpart.json', 'Unit.bcasm.json subassembly pair.bcasm.json'],
      );
      const zip = assembly.projectPack(bound.files, 'Unit.bcasm.json', { prefix: 'N7_', suffix: '-b' });
      assert.ok(zip instanceof Uint8Array && zip[0] === 0x50 && zip[1] === 0x4b);
      const { root, files: unpacked } = assembly.projectUnpack(zip);
      assert.equal(root, 'N7_Unit-b.bcasm.json');
      assert.deepEqual(unpacked.map((f) => f.path).sort(), ['N7_Unit-b.bcasm.json', 'N7_block-b.bcpart.json', 'N7_pair-b.bcasm.json']);

      assembly.registerPartSource('N7_block-b.bcpart.json', unpacked.find((f) => f.path === 'N7_block-b.bcpart.json').data);
      assembly.registerSource('N7_pair-b.bcasm.json', unpacked.find((f) => f.path === 'N7_pair-b.bcasm.json').data);
      const loaded = assembly.loadDocument(unpacked.find((f) => f.path === root).data);
      try {
        for (const s of loaded.report.sources) assert.ok(['Loaded', 'AssemblyLoaded'].includes(s.status), `${s.source}: ${s.status}`);
        const after = loaded.document.massProperties();
        assert.ok(Math.abs(after.volume - before.volume) < 1e-6 * before.volume);
        assert.equal(after.parts, before.parts);
        assert.deepEqual(positions(loaded.document), positions(doc));
        for (const [i, c] of after.components.entries()) {
          const b = before.components[i];
          if (!c.mass) continue;
          for (let k = 0; k < 3; ++k) assert.ok(Math.abs(c.mass.centerOfMass[k] - b.mass.centerOfMass[k]) < 1e-9);
        }
      } finally {
        loaded.document.dispose();
      }
      const renamed = assembly.projectRename(bound.files, 'block.bcpart.json', 'lib/housing.bcpart.json');
      assert.deepEqual(renamed.changed.sort(), ['Unit.bcasm.json', 'lib/housing.bcpart.json']);
      assert.ok(renamed.files[0].data.includes('lib/housing.bcpart.json'));
      assert.throws(() => assembly.projectPack(bound.files.slice(0, 2), 'Unit.bcasm.json'), /block\.bcpart\.json/);
    } finally {
      doc.dispose();
    }
  });

  test('glTF keeps the tree and shares the meshes of instances', () => {
    const { doc } = project();
    try {
      const gltf = JSON.parse(new TextDecoder().decode(doc.exportFile('gltf')));
      // Unit; Block; two Pair nodes with two shafts each.
      assert.equal(gltf.nodes.length, 8);
      assert.equal(gltf.meshes.length, 2);
      const uses = new Map();
      for (const n of gltf.nodes) if (n.mesh !== undefined) uses.set(n.mesh, (uses.get(n.mesh) ?? 0) + 1);
      assert.deepEqual([...uses.values()].sort(), [1, 4]);
      // Pair at y = 100 mm is z = -0.1 m in the Y-up frame of glTF.
      const zs = gltf.nodes.filter((n) => n.children && n.translation).map((n) => n.translation[2]).sort((a, b) => a - b);
      assert.ok(Math.abs(zs[0] + 0.2) < 1e-9 && Math.abs(zs[1] + 0.1) < 1e-9);
      const glb = doc.exportFile('glb');
      const view = new DataView(glb.buffer, glb.byteOffset);
      assert.equal(view.getUint32(8, true), glb.byteLength);
      const json = JSON.parse(new TextDecoder().decode(glb.subarray(20, 20 + view.getUint32(12, true))));
      assert.equal(json.meshes.length, 2);
    } finally {
      doc.dispose();
    }
  });

  test('STEP file set with PMI: nominal dimensions of the saved measurements, read back, nothing without the option', () => {
    // plate_pmi.json: 80 x 60 x 20 plate with a bore of diameter 12 and two saved measurements
    // (the distance between the end faces, the radius of the bore wall).
    const doc = assembly.createDocument('Unit');
    try {
      doc.insertPart({ name: 'Plate', format: 'part-json', data: fixture('plate_pmi.json'), fixed: true });
      const expectedVolume = 80 * 60 * 20 - Math.PI * 36 * 20;
      assert.ok(Math.abs(doc.massProperties().volume - expectedVolume) < 1e-6 * expectedVolume);

      const report = doc.exportStepSetReport({ stem: 'unit', pmi: true });
      assert.deepEqual(report.warnings, []);
      assert.equal(report.files[0].name, 'unit.stp');
      const partFile = report.files.find((f) => f.name !== 'unit.stp');
      assert.ok(/DIMENSIONAL_(LOCATION|SIZE)/.test(partFile.data), 'the part file carries the dimensions');
      assert.ok(partFile.data.includes("PRODUCT('Plate'"), 'the product name is kept');

      const back = assembly.importStepSet(report.files.map((f) => ({ path: f.name, data: f.data })), 'unit.stp');
      try {
        const part = back.state().definitions.find((d) => d.kind === 'part');
        const byType = Object.fromEntries(part.importedDimensions.map((d) => [d.type, d.value]));
        assert.equal(part.importedDimensions.length, 2);
        assert.ok(Math.abs(byType.distance - 80) < 1e-6, `distance ${byType.distance}`);
        assert.ok(Math.abs(byType.diameter - 12) < 1e-6, `diameter ${byType.diameter}`);
        const after = back.massProperties();
        assert.ok(Math.abs(after.volume - expectedVolume) < 1e-6 * expectedVolume);
        assert.deepEqual(back.state().occurrences.map((o) => o.placement.position), [[0, 0, 0]]);
      } finally {
        back.dispose();
      }

      // Without the option the result is what it was: no dimension in the files and none read back.
      const plain = doc.exportStepSet({ stem: 'unit' });
      assert.ok(plain.every((f) => !f.data.includes('DIMENSIONAL_')));
      const again = assembly.importStepSet(plain.map((f) => ({ path: f.name, data: f.data })), 'unit.stp');
      try {
        assert.ok(again.state().definitions.every((d) => !d.importedDimensions || d.importedDimensions.length === 0));
        // And the import may leave the dimensions out.
        const skipped = assembly.importStepSet(report.files.map((f) => ({ path: f.name, data: f.data })), 'unit.stp', { pmi: false });
        try {
          assert.ok(skipped.state().definitions.every((d) => !d.importedDimensions));
        } finally {
          skipped.dispose();
        }
      } finally {
        again.dispose();
      }
      assert.throws(() => doc.exportStepSet({ stem: 'unit', schema: 'AP214', pmi: true }), /AP242/);
    } finally {
      doc.dispose();
    }
  });

  test('STEP file set with external references and STEP by display state', () => {
    const { doc } = project();
    try {
      const before = doc.massProperties();
      const set = doc.exportStepSet({ stem: 'unit' });
      assert.equal(set[0].name, 'unit.stp');
      assert.ok(set.length >= 3);
      assert.ok(set[0].data.includes('DOCUMENT_FILE'));
      const back = assembly.importStepSet(set.map((f) => ({ path: f.name, data: f.data })), 'unit.stp');
      try {
        const after = back.massProperties();
        assert.equal(after.parts, before.parts);
        assert.ok(Math.abs(after.volume - before.volume) < 1e-6 * before.volume);
      } finally {
        back.dispose();
      }
      assert.throws(() => assembly.importStepSet([{ path: 'unit.stp', data: set[0].data }], 'unit.stp'), /not in the set/);

      const block = doc.state().occurrences[0].id;
      doc.addDisplayState({ name: 'Open', entries: [{ path: [block], visible: false }] });
      const text = doc.exportStep({ schema: 'AP242', displayState: 'Open', stateLayers: true });
      assert.ok(text.includes("PRESENTATION_LAYER_ASSIGNMENT('Open'"));
      const without = assembly.importStep(text);
      try {
        assert.equal(without.massProperties().parts, before.parts - 1);
      } finally {
        without.dispose();
      }
    } finally {
      doc.dispose();
    }
  });
});
