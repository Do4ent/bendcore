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

  test('the size of a skeleton: set, fit to the parts, undone; the planes follow it', () => {
    withDoc((doc) => {
      const skeleton = doc.addSkeleton({ name: 'Frame', document: fixture('skeleton.json') });
      const sizeOf = (state) => state.definitions.find((d) => d.id === skeleton.definition).skeletonSize;
      assert.equal(sizeOf(skeleton.state), 100, 'a file without a size shows the default');
      const set = doc.skeletonSize(skeleton.definition, 500);
      assert.equal(set.size, 500);
      assert.equal(sizeOf(set.state), 500);
      assert.equal(set.state.history.undoLabel, 'Skeleton size');
      doc.undo();
      assert.equal(sizeOf(doc.state()), 100, 'one undo step');
      doc.redo();
      assert.equal(sizeOf(doc.state()), 500);
      assert.throws(() => doc.skeletonSize(skeleton.definition, -1), /finite and positive/);
      assert.throws(() => doc.skeletonSize(skeleton.definition, { fit: 0.2 }), /no parts to fit/);
      assert.equal(sizeOf(doc.state()), 500, 'a refused size changes nothing');
      // The parts of the skeleton: the box 40 x 20 x 15 inside the frame; the fit is rounded up to 10 mm.
      const definition = skeleton.state.definitions.find((d) => d.id === skeleton.definition);
      const id = (name) => definition.publications.find((p) => p.name === name).id;
      doc.partFromSkeleton({ name: 'Box', skeleton: skeleton.occurrence, sketch: id('Outline'), upTo: id('Top') });
      const fitted = doc.skeletonSize(skeleton.definition, { fit: 0.2 });
      assert.ok(fitted.size >= 10 && fitted.size % 10 === 0, `the fit is a multiple of 10: ${fitted.size}`);
      assert.equal(sizeOf(fitted.state), fitted.size);
    });
  });

  test('a layout drawn in the browser: the sketch is read back, a drag moves the mechanism and the components', () => {
    withDoc((doc) => {
      const data = JSON.parse(fixture('slider_crank_layout.json'));
      data.constraints.find((c) => c.type === 'angle').driven = true;
      const state = doc.setLayout(JSON.stringify(data));
      assert.equal(state.layout.solution.dof, 1, 'the angle is released');
      const back = JSON.parse(doc.layoutSketch());
      assert.equal(back.constraints.length, data.constraints.length);
      assert.deepEqual(back.blocks.map((b) => b.name), ['Crank', 'Rod', 'Slider']);
      const parts = doc.layoutParts(4);
      assert.equal(parts.added.length, 3);
      const crank = parts.state.layout.bindings[0];
      const slider = parts.state.layout.bindings[2];
      assert.ok(crank.instance !== slider.instance);
      const startX = parts.state.occurrences.find((o) => o.id === slider.occurrence).placement.position[0];
      assert.equal(crank.outside, false);
      assert.deepEqual(crank.path, []);

      // The pin of the crank (20 mm from its origin) is pulled to (0, 20): the slider stands at sqrt(50^2 - 20^2).
      const preview = doc.layoutDragPreview(crank.instance, [20, 0], [0, 20]);
      assert.equal(preview.converged, true);
      assert.equal(preview.dof, 1);
      const pose = preview.poses.find((p) => p.instance === slider.instance);
      assert.ok(near(pose.x, Math.sqrt(2500 - 400), 1e-5), `slider pose ${pose.x}`);
      assert.equal(doc.state().history.undoLabel, 'Layout parts', 'the preview writes no step');

      const dragged = doc.layoutDrag(crank.instance, [20, 0], [0, 20]);
      assert.equal(dragged.history.undoLabel, 'Drag layout');
      const occurrence = dragged.occurrences.find((o) => o.id === slider.occurrence);
      assert.ok(near(occurrence.placement.position[0], Math.sqrt(2100), 1e-5), 'the slider component follows');
      doc.undo();
      const undone = doc.state().occurrences.find((o) => o.id === slider.occurrence);
      assert.ok(near(undone.placement.position[0], startX, 1e-9), 'one undo step returns the slider');

      assert.throws(() => doc.layoutDragPreview(9999, [0, 0], [1, 1]), /no block instance/);
      assert.throws(() => doc.layoutDragPreview(crank.instance, [0, 0], [Number.NaN, 1]), /finite/);
    });
  });

  test('parts of one block with levels leave the other blocks alone; the thickness is common', () => {
    withDoc((doc) => {
      doc.setLayout(fixture('slider_crank_layout.json'));
      const made = doc.layoutParts(null, null, 'Rod');
      assert.equal(made.added.length, 1);
      assert.equal(made.state.layout.bindings.length, 1);
      const rest = doc.layoutParts(null);
      assert.equal(rest.added.length, 2, 'the other two blocks come later');
      assert.equal(rest.state.layout.bindings.length, 3);
      assert.throws(() => doc.layoutParts(7, null, 'Rod'), /thickness is common/);
      assert.throws(() => doc.layoutParts(null, null, 'Nope'), /Nope/);
      assert.throws(() => doc.layoutParts(null, { x: 1 }), /levels/);
      const crank = rest.state.layout.bindings[0].instance;
      const leveled = doc.layoutParts(null, { [crank]: 2 });
      assert.ok(leveled.state.layout.bindings.length === 3);
    });
  });

  test('strict publications: violations are listed, a link to a source with nothing published is refused, rebind', () => {
    withDoc((doc) => {
      const housing = doc.insertPart({ name: 'Housing', format: 'part-json', data: fixture('block.json'), fixed: true });
      const plate = doc.insertPart({ name: 'Plate', format: 'part-json', data: fixture('plate.json'), placement: { position: [0, 0, 50] } });
      const face = (occurrence, pred, what) => {
        const state = doc.state();
        const def = state.definitions.find((d) => d.id === state.occurrences.find((o) => o.id === occurrence).definition);
        const found = [];
        for (let i = 0; i < def.faces; ++i) {
          const e = doc.element({ path: [occurrence], kind: 'face', index: i }).entity;
          if (e && e.type === 'plane' && pred(e)) found.push(i);
        }
        assert.equal(found.length, 1, what);
        return found[0];
      };
      const top = face(housing.occurrence, (e) => near(e.direction[2], 1) && near(e.point[2], 20), 'housing top');
      const underside = face(plate.occurrence, (e) => near(e.direction[2], -1) && near(e.point[2], 50), 'plate underside');
      const spec = (upToFace) => ({
        name: 'Block',
        face: { path: [housing.occurrence], kind: 'face', index: top },
        profile: 'rectangle',
        width: 12,
        height: 10,
        upTo: { path: [plate.occurrence], kind: 'face', index: upToFace },
      });
      const made = doc.createPartInContext(spec(underside));
      assert.equal(made.state.strictPublications, false);
      const loose = doc.publicationViolations();
      assert.ok(loose.length >= 2, 'the links of the new part go to sources without publications');
      assert.ok(loose.every((v) => v.category === 'noPublications' && v.suggested === ''));

      // Publish the underside of the plate: its link becomes a violation with a suggestion, and rebind clears it.
      doc.publish({ occurrence: plate.occurrence, name: 'Underside', element: { kind: 'face', index: underside } });
      const direct = doc.publicationViolations().filter((v) => v.category === 'direct');
      assert.equal(direct.length, 1);
      assert.equal(direct[0].suggestedName, 'Underside');
      const rebound = doc.rebindLink(direct[0].definition, direct[0].reference);
      assert.equal(rebound.violations.filter((v) => v.category === 'direct').length, 0);
      assert.ok(rebound.state.externalLinks.every((l) => l.state === 'current'));

      const strict = doc.strictPublications(true);
      assert.equal(strict.strictPublications, true);
      assert.equal(strict.publicationViolations, doc.publicationViolations().length);
      assert.throws(() => doc.createPartInContext({ ...spec(underside), name: 'Second' }), /strict publications/);
      assert.equal(doc.state().occurrences.filter((o) => o.name === 'Second').length, 0, 'a refused link changes nothing');
      assert.equal(doc.strictPublications(false).strictPublications, false);
    });
  });
});
