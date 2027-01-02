// Writes plate_hole.step: a 40 x 30 x 10 plate with a through hole of diameter 10 at (20, 15), made by the part
// document of the modeling module (direct editing e2e test, docs/modeling/DIRECT_EDIT.md).
//
//   node tests/e2e-modeling/fixtures/make_plate_hole_step.mjs <dir with bendcore_modeling.mjs>
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const dir = path.resolve(process.argv[2] ?? 'build-wasm-all/wasm_modeling');
const glue = await import(pathToFileURL(path.join(dir, 'bendcore_modeling.mjs')).href);
const api = await import(pathToFileURL(path.join(dir, 'bendcore_modeling_api.mjs')).href);
const modeling = await api.loadModeling(glue.default);
const doc = modeling.createDocument();
doc.addFeature({
  type: 'Sketch',
  id: 'S',
  options: { plane: 'XY', contour: 'closed' },
  parameters: { offset: '0' },
  sketch: modeling.sketchTemplate({
    profiles: [{ kind: 'rectangle', x: 0, y: 0, width: 40, height: 30 }, { kind: 'circle', cx: 20, cy: 15, radius: 5 }],
  }),
});
doc.addFeature({ type: 'Extrude', id: 'Plate', parameters: { distance: '10' }, links: { sketch: 'S' } });
doc.rebuild();
const out = path.join(path.dirname(fileURLToPath(import.meta.url)), 'plate_hole.step');
fs.writeFileSync(out, doc.exportFile('step'));
doc.dispose();
console.log(out);
