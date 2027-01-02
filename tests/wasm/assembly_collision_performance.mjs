// Time of a drag step with collision detection in bendcore_assembly_wasm on the reference grids of the native
// test test_assembly_document_collision_performance (docs/qa/PERFORMANCE.md, section 10): cols x rows blocks
// 10 x 10 x 10 with a pitch of 12, all movable, the mover is the last block of the bottom row. The references are
// by construction: a free step reaches its target, a move towards the neighbour stops at the gap of 2 mm, a push
// of 5 mm moves the neighbours by 3 and 1. Not part of ctest.
//
//   node tests/wasm/assembly_collision_performance.mjs --module <dir with bendcore_assembly.mjs>

import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const argument = (name) => {
  const i = process.argv.indexOf(`--${name}`);
  if (i < 0 || i + 1 >= process.argv.length) throw new Error(`--${name} is required`);
  return process.argv[i + 1];
};
const moduleDir = path.resolve(argument('module'));
const glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_assembly.mjs')).href);
const api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_assembly_api.mjs')).href);
const assembly = await api.loadAssembly(glue.default);

const PITCH = 12;
const SIZE = 10;

// A cube of SIZE as a part document: the rectangle of the block fixture without its holes, extruded by SIZE.
function cube() {
  const data = JSON.parse(fs.readFileSync(path.join(here, '../assembly-fixtures/block.json'), 'utf8'));
  const sketch = data.features[0].sketch;
  sketch.geometry = sketch.geometry.filter((g) => g.type === 'line');
  sketch.points = sketch.points.slice(0, 4);
  sketch.constraints = sketch.constraints.filter((c) => c.type !== 'radius').map((c) => (c.type === 'distance' ? { ...c, value: String(SIZE) } : c));
  data.features[1].parameters.distance = String(SIZE);
  return JSON.stringify(data);
}

// The grid as an assembly file: one definition, cols x rows occurrences.
function grid(cols, rows) {
  const doc = assembly.createDocument('Collision');
  doc.insertPart({ name: 'B', format: 'part-json', data: cube(), placement: { position: [0, 0, 0] } });
  const file = JSON.parse(doc.save());
  doc.dispose();
  const first = file.occurrences[0];
  file.occurrences = [];
  for (let n = 0; n < cols * rows; ++n) {
    const placement = structuredClone(first.placement);
    placement.position = [PITCH * (n % cols), PITCH * Math.floor(n / cols), 0];
    file.occurrences.push({ ...first, id: first.id + n, name: `B${n}`, placement });
  }
  file.next = { ...file.next, occurrence: first.id + cols * rows };
  return { text: JSON.stringify(file), first: first.id };
}

const ms = (body) => {
  const start = performance.now();
  body();
  return performance.now() - start;
};
const median = (v) => [...v].sort((a, b) => a - b)[Math.floor(v.length / 2)];
const near = (a, b, tol, what) => assert.ok(Math.abs(a - b) <= tol, `${what}: ${a} vs ${b}`);

for (const [cols, rows] of [
  [10, 10],
  [40, 25],
]) {
  const { text, first } = grid(cols, rows);
  const mover = first + cols - 1;
  const start = [PITCH * (cols - 1), 0, 0];
  const at = (dx) => [start[0] + dx, 0, 0];
  const load = () => assembly.loadDocument(text).document;
  const x = (doc, id) => doc.state().occurrences.find((o) => o.id === id).placement.position[0];
  const run = (settings, body) => {
    const doc = load();
    try {
      doc.setCollision(settings);
      const begin = ms(() => doc.dragBegin(mover, start));
      return { begin, ...body(doc) };
    } finally {
      doc.dispose();
    }
  };

  const free = run({ mode: 'stop' }, (doc) => {
    const steps = [];
    for (let k = 1; k <= 20; ++k)
      steps.push(
        ms(() => {
          const r = doc.dragMove(at(0.5 * k), { changedOnly: true });
          assert.equal(r.collision.blocked, false);
        }),
      );
    doc.dragEnd();
    near(x(doc, mover), start[0] + 10, 1e-6, 'free move');
    return { step: median(steps) };
  });
  const stop = run({ mode: 'stop' }, (doc) => {
    const time = ms(() => assert.equal(doc.dragMove(at(-6), { changedOnly: true }).collision.blocked, true));
    doc.dragEnd();
    near(x(doc, mover), start[0] - 2, 2e-5, 'stop at the gap');
    return { time };
  });
  const push = run({ mode: 'off', physical: true }, (doc) => {
    const time = ms(() => assert.equal(doc.dragMove(at(-5), { changedOnly: true }).collision.pushed.length, 2));
    doc.dragEnd();
    near(x(doc, mover - 1), PITCH * (cols - 2) - 3, 2e-5, 'first pushed');
    near(x(doc, mover - 2), PITCH * (cols - 3) - 1, 2e-5, 'second pushed');
    return { time };
  });

  console.log(
    `collision ${cols * rows} occurrences: drag begin ${free.begin.toFixed(1)} ms, free step ${free.step.toFixed(2)} ms (median of 20), ` +
      `stop ${stop.time.toFixed(1)} ms, push ${push.time.toFixed(1)} ms; rss ${(process.memoryUsage().rss / 1048576).toFixed(0)} MB`,
  );
}
