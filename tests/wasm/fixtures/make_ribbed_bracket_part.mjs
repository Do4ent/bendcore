// Writes tests/wasm/fixtures/ribbed_bracket.part.json: the bracket of the A1b tests (docs/drawing/SECTIONS_LEVEL2.md,
// "Ribs and thin walls"): base 100 x 60 x 10, wall 10 x 60 x 80 at x = 0 and a rib of thickness 6 made by the operation "Rib" from
// the line (x = 10, z = 60) - (x = 80, z = 10) in the plane y = 30. It is the model of P1 and of the C++ test
// tests/drawing_v2/test_drawing_document_sections_level2.cpp (bracket()); the drawing tests open it as the model of the drawing.
//
//   node tests/wasm/fixtures/make_ribbed_bracket_part.mjs --module <dir with bendcore_modeling.mjs>

import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const i = process.argv.indexOf('--module');
const moduleDir = path.resolve(i >= 0 ? process.argv[i + 1] : path.join(here, '../../../build-wasm-modeling/wasm_modeling'));
const glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_modeling.mjs')).href);
const api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_modeling_api.mjs')).href);
const modeling = await api.loadModeling(glue.default);

const doc = modeling.createDocument();
doc.setVariable('t', '6');
doc.addFeature({ type: 'Box', id: 'Base', parameters: { length: '100', width: '60', height: '10' } });
doc.addFeature({ type: 'Box', id: 'Wall', parameters: { length: '10', width: '60', height: '80' } });
doc.addFeature({
  type: 'Sketch',
  id: 'RibLine',
  options: { plane: 'XZ', contour: 'open' },
  parameters: { offset: '-30' },
  sketch: modeling.sketchTemplate({ profiles: [{ kind: 'polyline', points: [[10, 60], [80, 10]] }] }),
});
doc.addFeature({ type: 'Rib', id: 'Rib', parameters: { thickness: 't' }, links: { sketch: 'RibLine' } });
doc.rebuild();
const bad = doc.features().filter((f) => f.state !== 'ok');
if (bad.length) throw new Error(bad.map((f) => `${f.id}: ${f.messages.join('; ')}`).join(', '));
const v = doc.properties('final').volume;
// Analytic volume: base 100 x 60 x 10 + wall 10 x 60 x 80 - their overlap 10 x 60 x 10 + the rib (triangle 70 x 50 / 2) x 6.
const expected = 60000 + 48000 - 6000 + (70 * 50 / 2) * 6;
if (Math.abs(v - expected) / expected > 1e-6) throw new Error(`bracket volume ${v} vs ${expected}`);
fs.writeFileSync(path.join(here, 'ribbed_bracket.part.json'), doc.save() + '\n');
doc.dispose();
console.log(`ribbed_bracket.part.json written, volume ${v.toFixed(3)} mm3`);
