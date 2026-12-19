// Writes tests/wasm/fixtures/measured_block.part.json: the block 60 × 40 × 20 (sketch on XY,
// extrusion 20) with four saved measurements (docs/modeling/PART_DOCUMENT.md, "Сохранённые сечения
// и измерения"): "Ширина" — distance between the faces x = 0 and x = 60 (60), "Высота" — between
// z = 0 and z = 20 (20), "Глубина" — between y = 0 and y = 40 (40), "Угол" — angle between the
// faces x = 60 and z = 20 (90°) and "Площадь" — area of the top face (2400 mm²). Built through the
// bendcore_modeling_wasm JS API; the drawing tests (tests/wasm/drawing_document.test.mjs,
// tests/e2e-drawing/reference_dimensions.spec.ts) turn them into reference dimensions.
//
//   node tests/wasm/fixtures/make_measured_block_part.mjs --module <dir with bendcore_modeling.mjs>

import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const i = process.argv.indexOf('--module');
const moduleDir = path.resolve(i >= 0 ? process.argv[i + 1] : path.join(here, '../../../build-wasm-modeling/wasm_modeling'));
const glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_modeling.mjs')).href);
const api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_modeling_api.mjs')).href);
const modeling = await api.loadModeling(glue.default);
const near = (a, b) => Math.abs(a - b) <= 1e-3;

// Face whose every tessellation vertex satisfies pred.
function faceWhere(mesh, pred) {
  const found = [];
  for (let s = 0; s < mesh.faceSpans.length; s += 3) {
    let all = true;
    for (let k = mesh.faceSpans[s + 1]; k < mesh.faceSpans[s + 1] + mesh.faceSpans[s + 2] && all; ++k) {
      const v = mesh.indices[k] * 3;
      all = pred(mesh.positions[v], mesh.positions[v + 1], mesh.positions[v + 2]);
    }
    if (all) found.push(mesh.faceSpans[s]);
  }
  if (found.length !== 1) throw new Error(`${found.length} faces match`);
  return found[0];
}

const doc = modeling.createDocument();
doc.addFeature({
  type: 'Sketch',
  id: 'Profile',
  options: { plane: 'XY' },
  sketch: modeling.sketchTemplate({ profiles: [{ kind: 'polygon', points: [[0, 0], [60, 0], [60, 40], [0, 40]] }] }),
});
doc.addFeature({ type: 'Extrude', id: 'Block', parameters: { distance: '20' }, links: { sketch: 'Profile' } });
doc.rebuild();
const bad = doc.features().filter((f) => f.state !== 'ok');
if (bad.length) throw new Error(bad.map((f) => `${f.id}: ${f.messages.join('; ')}`).join(', '));
const mesh = doc.tessellate('final', { linearDeflection: 0.05, angularDeflection: 0.2 });
const face = (pred) => ({ kind: 'face', index: faceWhere(mesh, pred) });
const x0 = face((x) => near(x, 0)), x60 = face((x) => near(x, 60));
const y0 = face((x, y) => near(y, 0)), y40 = face((x, y) => near(y, 40));
const z0 = face((x, y, z) => near(z, 0)), z20 = face((x, y, z) => near(z, 20));
doc.addMeasurement({ type: 'distance', a: x0, b: x60, label: 'Ширина' });
doc.addMeasurement({ type: 'distance', a: z0, b: z20, label: 'Высота' });
doc.addMeasurement({ type: 'distance', a: y0, b: y40, label: 'Глубина' });
doc.addMeasurement({ type: 'angle', a: x60, b: z20, label: 'Угол' });
doc.addMeasurement({ type: 'area', a: z20, label: 'Площадь' });
const expected = { Ширина: 60, Высота: 20, Глубина: 40, Угол: 90, Площадь: 2400 };
for (const m of doc.measurements()) {
  if (m.dangling || Math.abs(m.value - expected[m.label]) > 1e-6) throw new Error(`${m.label}: ${m.value} (${m.reason})`);
}
fs.writeFileSync(path.join(here, 'measured_block.part.json'), doc.save() + '\n');
doc.dispose();
console.log('measured_block.part.json written: 5 measurements');
