// Node check of exploded views level 2, display states and level-2 configuration columns in
// bendcore_assembly_wasm (docs/assembly/EXPLODE.md).
//
// Reference mechanism: two housing blocks (80 x 60 x 20, tests/assembly-fixtures/block.json) in
// one plane, the base at the origin and the second one at (200, 0, 0); the box centre of the second is
// (240, 30, 10). Reference values are analytic:
//  - rotation about Z through the origin by 90 degrees: the position at the progress p is R(90 p) (200, 0, 0);
//  - the trajectory of the box centre is an arc of the radius hypot(240, 30) about the axis;
//  - the radial step moves the occurrence along the unit vector (240, 30, 0) / hypot(240, 30);
//  - the animation frames follow smoothstep(u) = u^2 (3 - 2u) of the easing.
// Also: the file keeps views and display states (version >= 20), the configuration table with the
// columns fixed, placement, colour and instance count round-trips CSV and XLSX.
//
//   node tests/wasm/assembly_explode.test.mjs --module <dir with bendcore_assembly.mjs>
//
// Registered in ctest as wasm_assembly_explode (cmake/wasm_assembly.cmake).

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

const moduleDir = argument('module', path.join(repo, 'build-wasm/wasm_assembly'));
const fixture = (name) => fs.readFileSync(path.join(repo, 'tests/assembly-fixtures', name), 'utf8');

function close(actual, expected, tol, what) {
  assert.ok(Math.abs(actual - expected) <= tol, `${what}: ${actual} vs ${expected} (tolerance ${tol})`);
}
function vecClose(a, b, tol, what) {
  for (let i = 0; i < 3; ++i) close(a[i], b[i], tol, `${what}[${i}]`);
}

let api;
let assembly;

before(async () => {
  const glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_assembly.mjs')).href);
  api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_assembly_api.mjs')).href);
  assembly = await api.loadAssembly(glue.default);
});

after(() => {
  assert.equal(assembly.info().liveDocuments, 0, 'every document created by the tests is disposed');
});

function withPair(body) {
  const doc = assembly.createDocument('Pair');
  try {
    const base = doc.insertPart({ name: 'Base', format: 'part-json', data: fixture('block.json'), fixed: true });
    const second = doc.insertPart({
      name: 'Second',
      format: 'part-json',
      data: fixture('block.json'),
      fixed: true,
      placement: { position: [200, 0, 0] },
    });
    return body(doc, base.occurrence, second.occurrence);
  } finally {
    doc.dispose();
  }
}

const worldOf = (doc, view, progress, id) => doc.placements({ view, progress }).find((x) => x.path[0] === id).world;
const R = 240;
const centre = [240, 30, 10];
const radius = Math.hypot(centre[0], centre[1]);

describe('rotation and radial steps', () => {
  test('rotation about Z by 90 degrees: placements at 0, 0.5 and 1 against the analytic values', () =>
    withPair((doc, base, second) => {
      const view = doc.addExplodedView({
        name: 'Turn',
        steps: [{ occurrences: [second], kind: 'rotate', pivot: [0, 0, 0], axis: [0, 0, 1], angle: 90, distance: 0 }],
      });
      for (const p of [0, 0.5, 1]) {
        const a = (Math.PI / 2) * p;
        const w = worldOf(doc, view, p, second);
        vecClose(w.position, [200 * Math.cos(a), 200 * Math.sin(a), 0], 1e-9, `position at ${p}`);
        // The rotated x axis of the occurrence: the first matrix column.
        const m = w.matrix;
        close(m[0], Math.cos(a), 1e-12, `x axis, x at ${p}`);
        close(m[1], Math.sin(a), 1e-12, `x axis, y at ${p}`);
      }
      vecClose(worldOf(doc, view, 1, base).position, [0, 0, 0], 0, 'the base stays');
    }));

  test('rotation with an offset along the axis moves the occurrence by the distance times the progress', () =>
    withPair((doc, base, second) => {
      const view = doc.addExplodedView({
        name: 'Screw',
        steps: [{ occurrences: [second], kind: 'rotate', pivot: [0, 0, 0], axis: [0, 0, 1], angle: 180, distance: 30 }],
      });
      vecClose(worldOf(doc, view, 0.5, second).position, [0, 200, 15], 1e-9, 'quarter turn and 15 mm up');
      vecClose(worldOf(doc, view, 1, second).position, [-200, 0, 30], 1e-9, 'half turn and 30 mm up');
    }));

  test('radial step moves along the perpendicular from the axis to the box centre', () =>
    withPair((doc, base, second) => {
      const view = doc.addExplodedView({
        name: 'Radial',
        steps: [{ occurrences: [second], kind: 'radial', pivot: [0, 0, 0], axis: [0, 0, 1], distance: 50 }],
      });
      const k = 50 / radius;
      for (const p of [0, 0.5, 1]) {
        vecClose(worldOf(doc, view, p, second).position, [200 + p * k * 240, p * k * 30, 0], 1e-9, `radial at ${p}`);
      }
    }));

  test('a step of the view is validated: a centre on the axis is refused for the radial kind', () =>
    withPair((doc, base, second) => {
      assert.throws(
        () =>
          doc.addExplodedView({
            name: 'Bad',
            steps: [{ occurrences: [base], kind: 'radial', pivot: [40, 30, 0], axis: [0, 0, 1], distance: 10 }],
          }),
        (e) => e.code === 'InvalidInput',
      );
      assert.throws(
        () => doc.addExplodedView({ name: 'Bad', steps: [{ occurrences: [second], kind: 'spin', direction: [0, 0, 1], distance: 1 }] }),
        (e) => e.code === 'InvalidInput',
      );
    }));
});

describe('explode lines', () => {
  test('the arc of the rotation and the straight line of a translation', () =>
    withPair((doc, base, second) => {
      const turn = doc.addExplodedView({
        name: 'Turn',
        steps: [{ occurrences: [second], kind: 'rotate', pivot: [0, 0, 0], axis: [0, 0, 1], angle: 90, distance: 0 }],
      });
      const lines = doc.explodeLines({ view: turn, progress: 1, arcSegments: 64 });
      assert.equal(lines.length, 1);
      assert.equal(lines[0].lineType, 'dashDotThin');
      const pts = lines[0].points;
      vecClose(pts[0], centre, 1e-9, 'start at the centre of the box');
      const end = [-30, 240, 10];
      vecClose(pts[pts.length - 1], end, 1e-9, 'end after a quarter turn');
      // A quarter of 64 segments per full turn: 17 points on the circle of the radius hypot(240, 30).
      assert.equal(pts.length, 17);
      for (const p of pts) close(Math.hypot(p[0], p[1]), radius, 1e-9, 'point on the circle');

      const up = doc.addExplodedView({ name: 'Up', steps: [{ occurrences: [second], direction: [0, 0, 1], distance: 40 }] });
      const half = doc.explodeLines({ view: up, progress: 0.5 })[0].points;
      vecClose(half[0], centre, 1e-9, 'straight line, start');
      vecClose(half[half.length - 1], [240, 30, 30], 1e-9, 'straight line at the progress 0.5');
      assert.deepEqual(doc.explodeLines({ view: up, progress: 0 }), [], 'nothing moved: no line');

      doc.setExplodedView(up, { ...doc.state().explodedViews[up], showLines: false });
      assert.deepEqual(doc.explodeLines({ view: up, progress: 1 }), [], 'lines off in the view');
    }));
});

describe('animation', () => {
  test('frames follow the easing and the assembly is the explode backwards', () =>
    withPair((doc, base, second) => {
      const view = doc.addExplodedView({
        name: 'Up',
        steps: [
          { occurrences: [second], direction: [0, 0, 1], distance: 40 },
          { occurrences: [second], direction: [1, 0, 0], distance: 10 },
        ],
        animation: { duration: 2, easing: 'easeInOut' },
      });
      const a = doc.explodeAnimation({ view, fps: 10 });
      assert.equal(a.duration, 2);
      assert.equal(a.easing, 'easeInOut');
      assert.equal(a.fullProgress, 2);
      assert.equal(a.frames.length, 21);
      close(a.frames[0], 0, 1e-15, 'first frame');
      close(a.frames[20], 2, 1e-15, 'last frame');
      close(a.frames[10], 1, 1e-12, 'the middle of the smoothstep');
      for (let k = 0; k <= 20; ++k) {
        const u = k / 20;
        close(a.frames[k], 2 * u * u * (3 - 2 * u), 1e-12, `frame ${k}`);
      }
      const back = doc.explodeAnimation({ view, fps: 10, assemble: true });
      back.frames.forEach((f, k) => close(f, a.frames[20 - k], 1e-12, `assemble frame ${k}`));
    }));
});

describe('automatic explode', () => {
  test('radial: every occurrence away from the axis; an empty result is an error', () =>
    withPair((doc, base, second) => {
      const view = doc.autoExplodedView({ mode: 'radial', pivot: [100, 0, 0], distance: 20 });
      assert.equal(view.steps.length, 1);
      assert.equal(view.steps[0].kind, 'radial');
      assert.deepEqual([...view.steps[0].occurrences].sort(), [base, second].sort());
      const index = doc.addExplodedView(view);
      // The centre of the base (40, 30, 10) relative to the axis (100, 0, *): (-60, 30) of the length hypot(60, 30).
      const d = Math.hypot(60, 30);
      vecClose(worldOf(doc, index, 1, base).position, [(-60 / d) * 20, (30 / d) * 20, 0], 1e-9, 'base at the full course');
      assert.throws(() => doc.autoExplodedView({ mode: 'bogus' }), (e) => e.code === 'InvalidInput');
    }));
});

describe('format v34: step frame, radial reference, automatic explode', () => {
  test('nested step in the parent frame; new radial steps use the centre of mass; an edit keeps both keys', () =>
    withPair((doc, base, second) => {
      // The second block turned by 90 degrees about Z goes into a subassembly: its local X is the world Y.
      doc.moveComponents({ components: [[second]], kind: 'rotate', axis: 'z', point: [200, 0, 0], angle: 90, solve: false });
      doc.setOccurrence(second, { fixed: false });
      const formed = doc.formSubassembly({ components: [[second]], name: 'Node', flexible: false });
      doc.moveComponents({ components: [[formed.occurrence]], kind: 'rotate', axis: 'z', point: [0, 0, 0], angle: 90, solve: false });
      const nested = [formed.occurrence, second];
      const index = doc.addExplodedView({ name: 'V', steps: [{ occurrences: [], nested: [nested], direction: [1, 0, 0], distance: 5 }] });
      const at = (progress) => doc.placements({ view: index, progress }).find((p) => p.path.join() === nested.join()).world.position;
      const [x0, y0] = at(0);
      vecClose(at(1), [x0, y0 + 5, 0], 1e-9, 'along the local X of the subassembly');
      const view = doc.state().explodedViews[index];
      assert.equal(view.steps[0].frame, 'parent');
      doc.setExplodedView(index, { ...view, showLines: false });
      assert.equal(doc.state().explodedViews[index].steps[0].frame, 'parent');
      doc.setExplodedView(index, { ...view, steps: [{ ...view.steps[0], frame: 'world' }] });
      vecClose(at(1), [x0 + 5, y0, 0], 1e-9, 'world frame');
      const radial = doc.addExplodedView({ name: 'R', steps: [{ occurrences: [base], kind: 'radial', pivot: [100, 0, 0], axis: [0, 0, 1], distance: 1 }] });
      assert.equal(doc.state().explodedViews[radial].steps[0].reference, 'massCenter');
      const auto = doc.autoExplodedView({ mode: 'radial', pivot: [100, 0, 0], distance: 20, avoidCollisions: true });
      assert.deepEqual(auto.pathCollisions, []);
    }));
});

describe('display states', () => {
  test('saved by name, resolved per part, independent of configurations, kept by the file', () =>
    withPair((doc, base, second) => {
      doc.addDisplayState({
        name: 'Ghost',
        entries: [
          { path: [], opacity: 0.4, style: 'wireframe' },
          { path: [second], visible: false },
          { path: [base], color: [1, 0.5, 0, 1] },
        ],
      });
      assert.throws(() => doc.addDisplayState({ name: 'Ghost', entries: [] }), (e) => e.code === 'InvalidInput');
      assert.equal(doc.state().activeDisplayState, '');
      doc.activateDisplayState('Ghost');
      assert.equal(doc.state().activeDisplayState, 'Ghost');
      const resolved = doc.resolveDisplay('Ghost');
      const of = (id) => resolved.find((r) => r.path[0] === id);
      assert.equal(of(base).visible, true);
      close(of(base).opacity, 0.4, 1e-12, 'opacity of the whole assembly');
      assert.equal(of(base).style, 'wireframe');
      assert.deepEqual(of(base).color.map((c) => Math.round(c * 100) / 100), [1, 0.5, 0, 1]);
      assert.equal(of(second).visible, false);

      // A display state does not depend on the configurations: switching does not change it.
      doc.setConfigurationTable({
        columns: [{ kind: 'suppression', target: second }],
        rows: [
          { designation: '-00', name: 'All', cells: ['0'] },
          { designation: '-01', name: 'Alone', cells: ['1'] },
        ],
        active: '-00',
      });
      doc.activateConfiguration('-01');
      assert.equal(doc.state().activeDisplayState, 'Ghost');
      assert.deepEqual(doc.state().displayStates[0].entries.length, 3);
      doc.activateConfiguration('-00');

      const text = doc.save();
      assert.ok(JSON.parse(text).version >= 20, 'format version 20 or later');
      const { document: copy } = assembly.loadDocument(text);
      try {
        assert.equal(copy.state().activeDisplayState, 'Ghost');
        const e = copy.state().displayStates[0].entries;
        assert.equal(e.length, 3);
        assert.equal(e[0].style, 'wireframe');
        assert.equal(copy.resolveDisplay('Ghost').find((r) => r.path[0] === second).visible, false);
      } finally {
        copy.dispose();
      }

      doc.setDisplayState('Ghost', { name: 'Ghost', entries: [{ path: [], style: 'shadedWithEdges' }] });
      assert.equal(doc.resolveDisplay('Ghost')[0].style, 'shadedWithEdges');
      doc.removeDisplayState('Ghost');
      assert.deepEqual(doc.state().displayStates, []);
      assert.equal(doc.state().activeDisplayState, '');
    }));
});

describe('file format v20', () => {
  test('views with the kind, pivot, axis, angle, the sequence flag and the animation survive save and load', () =>
    withPair((doc, base, second) => {
      doc.addExplodedView({
        name: 'Mixed',
        sequential: false,
        showLines: false,
        animation: { duration: 3.5, easing: 'linear' },
        steps: [
          { occurrences: [second], kind: 'rotate', pivot: [1, 2, 3], axis: [0, 1, 0], angle: 45, distance: 4 },
          { occurrences: [base], kind: 'radial', pivot: [100, 0, 0], axis: [0, 0, 1], distance: 7 },
        ],
      });
      const { document: copy } = assembly.loadDocument(doc.save());
      try {
        const v = copy.state().explodedViews[0];
        assert.equal(v.sequential, false);
        assert.equal(v.showLines, false);
        assert.deepEqual(v.animation, { duration: 3.5, easing: 'linear' });
        assert.equal(v.steps[0].kind, 'rotate');
        vecClose(v.steps[0].pivot, [1, 2, 3], 1e-12, 'pivot');
        vecClose(v.steps[0].axis, [0, 1, 0], 1e-12, 'axis');
        close(v.steps[0].angle, 45, 1e-9, 'angle in degrees');
        assert.equal(v.steps[1].kind, 'radial');
        close(v.steps[1].distance, 7, 1e-12, 'radial distance');
      } finally {
        copy.dispose();
      }
    }));
});

describe('configuration columns of level 2', () => {
  test('fixation, position, colour: CSV and XLSX round trip and application', () =>
    withPair((doc, base, second) => {
      doc.setConfigurationTable({
        columns: [
          { kind: 'fixed', target: second },
          { kind: 'placement', target: second },
          { kind: 'color', target: second },
        ],
        rows: [
          { designation: '-00', name: 'Far', cells: ['1', '200 0 0 0 0 0', '#ff8000'] },
          { designation: '-01', name: 'Near', cells: ['0', '100 50 0 0 0 90', 'none'] },
        ],
        active: '-00',
      });
      const table = doc.configurationTable();
      assert.deepEqual(table.columns.map((c) => c.kind), ['fixed', 'placement', 'color']);
      doc.activateConfiguration('-01');
      let o = doc.state().occurrences.find((x) => x.id === second);
      assert.equal(o.fixed, false);
      vecClose(o.placement.position, [100, 50, 0], 1e-9, 'placement column');
      doc.activateConfiguration('-00');
      o = doc.state().occurrences.find((x) => x.id === second);
      assert.equal(o.fixed, true);
      vecClose(o.placement.position, [200, 0, 0], 1e-9, 'placement of the first row');
      assert.ok(o.color, 'colour of the first row');
      close(o.color[0], 1, 1e-6, 'red');
      close(o.color[1], 128 / 255, 1e-6, 'green');

      const csv = doc.configurationsToCsv({ decimal: '.' });
      assert.match(csv, /fixed:Second/);
      assert.match(csv, /placement:Second/);
      assert.match(csv, /color:Second/);
      const fromCsv = doc.configurationsFromCsv(csv);
      assert.deepEqual(fromCsv.rows.map((r) => r.cells), table.rows.map((r) => r.cells));

      const xlsx = doc.configurationsToXlsx();
      assert.ok(xlsx instanceof Uint8Array);
      assert.equal(String.fromCharCode(xlsx[0], xlsx[1]), 'PK', 'a ZIP container');
      const fromXlsx = doc.configurationsFromXlsx(xlsx);
      assert.deepEqual(fromXlsx.columns.map((c) => c.kind), ['fixed', 'placement', 'color']);
      assert.deepEqual(fromXlsx.rows.map((r) => r.cells), table.rows.map((r) => r.cells));
      assert.throws(() => doc.configurationsFromXlsx(new Uint8Array([1, 2, 3])), (e) => e.code === 'ParseError' || e.code === 'InvalidInput');
    }));
});
