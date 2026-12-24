// Writes tests/assembly-fixtures/chain_{frame,sleeve,gear}.json, the parts of the three-link dimension chain
// (docs/assembly/TOLERANCE_CHAINS.md): a frame with a pocket 100 mm long (x in [0, 100], a profile without
// dimensions), a sleeve 30 mm and a gear 60 mm long (boxes with the parameter "length"). Built with the
// single-threaded bendcore_modeling_wasm JS API.
//
//   node tests/wasm/fixtures/make_chain_parts.mjs --module <dir with bendcore_modeling.mjs>

import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const i = process.argv.indexOf('--module');
const moduleDir = path.resolve(i >= 0 ? process.argv[i + 1] : path.join(here, '../../../build-wasm-all/wasm_modeling'));
const glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_modeling.mjs')).href);
const api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_modeling_api.mjs')).href);
const modeling = await api.loadModeling(glue.default);

function write(name, build) {
  const doc = modeling.createDocument();
  build(doc);
  doc.rebuild();
  const bad = doc.features().filter((f) => f.state !== 'ok');
  if (bad.length) throw new Error(bad.map((f) => `${f.id}: ${f.messages.join('; ')}`).join(', '));
  fs.writeFileSync(path.join(here, '../../assembly-fixtures', name), `${doc.save()}\n`);
  doc.dispose();
  console.log(`${name} written`);
}

write('chain_frame.json', (doc) => {
  const points = [[-10, 0], [110, 0], [110, 40], [100, 40], [100, 10], [0, 10], [0, 40], [-10, 40]];
  doc.addFeature({
    type: 'Sketch',
    id: 'Profile',
    options: { plane: 'XY' },
    sketch: modeling.sketchTemplate({ profiles: [{ kind: 'polygon', points }] }),
  });
  doc.addFeature({ type: 'Extrude', id: 'Frame', parameters: { distance: '20' }, links: { sketch: 'Profile' } });
});
for (const [name, length] of [['chain_sleeve.json', '30'], ['chain_gear.json', '60']]) {
  write(name, (doc) => doc.addFeature({ type: 'Box', id: 'Body', parameters: { length, width: '20', height: '10' } }));
}
