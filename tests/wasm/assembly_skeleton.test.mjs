// Node check of the skeleton, published geometry and layout sketch (stage B2; docs/assembly/SKELETON.md).
// Independent references: the parts built from a skeleton 40 x 20 x 15 have the volume 40 * 20 * 15 and the pin of
// radius 3 and length 10 has pi * 9 * 10; the slider of the slider-crank r = 20, l = 50 stands at
// x = r cos(t) + sqrt(l^2 - r^2 sin^2(t)).
//
//   node tests/wasm/assembly_skeleton.test.mjs --module <dir with bendcore_assembly.mjs>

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

const assemblyDir = argument('module', path.join(repo, 'build-wasm-all/wasm_assembly'));
const fixture = (name) => fs.readFileSync(path.join(repo, 'tests/assembly-fixtures', name), 'utf8');
const near = (a, b, tol = 1e-6) => Math.abs(a - b) <= tol;
const sliderX = (deg) => {
  const t = (deg * Math.PI) / 180;
  return 20 * Math.cos(t) + Math.sqrt(2500 - 400 * Math.sin(t) ** 2);
};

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
  const doc = assembly.createDocument('Skeleton');
  try {
    return body(doc);
  } finally {
    doc.dispose();
  }
}

const volume = (doc, occurrence) => {
  const value = doc.contextOpen(occurrence).context.volume;
  doc.contextClose(false);
  return value;
};

describe('skeleton and layout', () => {
  test('a part from the skeleton follows its published geometry', () => {
    withDoc((doc) => {
      const skeleton = doc.addSkeleton({ name: 'Frame', document: fixture('skeleton.json') });
      const definition = skeleton.state.definitions.find((d) => d.id === skeleton.definition);
      assert.equal(definition.skeleton, true);
      assert.deepEqual(definition.publications.map((p) => p.name), ['Outline', 'Bore', 'Top', 'Spine']);
      const id = (name) => definition.publications.find((p) => p.name === name).id;
      const box = doc.partFromSkeleton({ name: 'Box', skeleton: skeleton.occurrence, sketch: id('Outline'), upTo: id('Top') });
      const pin = doc.partFromSkeleton({ name: 'Pin', skeleton: skeleton.occurrence, sketch: id('Bore'), distance: 10 });
      assert.ok(near(volume(doc, box.occurrence), 40 * 20 * 15), 'box volume');
      assert.ok(near(volume(doc, pin.occurrence), Math.PI * 9 * 10), 'pin volume');
      assert.ok(pin.state.externalLinks.every((l) => l.state === 'current'));
      doc.publish({ occurrence: box.occurrence, name: 'Floor', element: { kind: 'face', index: 0 } });
      const listed = doc.publications(box.occurrence);
      assert.equal(listed.publications[0].name, 'Floor');
      const state = doc.editPublication(listed.definition, listed.publications[0].id, 'rename', 'Base');
      assert.equal(state.definitions.find((d) => d.id === listed.definition).publications[0].name, 'Base');
    });
  });

  test('the layout mechanism moves, locks are reported and blocks become parts', () => {
    withDoc((doc) => {
      const state = doc.setLayout(fixture('slider_crank_layout.json'));
      assert.equal(state.layout.solution.dof, 0);
      assert.deepEqual(state.layout.blocks, ['Crank', 'Rod', 'Slider']);
      const driver = state.layout.dimensions.find((d) => d.type === 'angle').constraint;
      const sweep = doc.sweepLayout(driver, 0, 360, 12);
      assert.equal(sweep.complete, true);
      assert.equal(sweep.steps.length, 13);
      const parts = doc.layoutParts(4);
      assert.equal(parts.added.length, 3);
      const moved = doc.driveLayout(driver, 120);
      const slider = moved.layout.bindings[2].occurrence;
      const occurrence = moved.occurrences.find((o) => o.id === slider);
      assert.ok(near(occurrence.placement.position[0], sliderX(120), 1e-6), 'slider position');
      assert.throws(() => doc.driveLayout(999, 1), /layout/);
      assert.equal(doc.removeLayout().layout, null);
    });
  });
});
