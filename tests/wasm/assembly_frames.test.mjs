// Node check of the frames in an assembly (stage E4; docs/assembly/FRAMES_IN_ASSEMBLY.md). Fixtures: a mitred
// rectangle 1000 x 600 (and 1500 x 600) of square tube 40x40x3 GOST 30245, table mass 3.30 kg/m; the outer
// lengths of the members are a + 40 and b + 40.
//
//   node tests/wasm/assembly_frames.test.mjs --module <dir with bendcore_assembly.mjs>

import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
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
const fixture = (name) => readFileSync(path.join(here, 'fixtures', name), 'utf8');
const frame = fixture('frame_rect.part.json');
const longer = fixture('frame_rect_long.part.json');
const near = (a, b, tol = 1e-6) => Math.abs(a - b) <= tol;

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
  const doc = assembly.createDocument('Frames');
  try {
    return body(doc);
  } finally {
    doc.dispose();
  }
}

describe('frames in an assembly', () => {
  test('members as components: two identical pairs, linear mass, metres of profile', () => {
    withDoc((doc) => {
      const built = doc.insertFrame({ data: frame });
      assert.equal(built.members, 4);
      assert.equal(built.definitions, 2);
      const unit = built.state.definitions.find((d) => d.frame);
      assert.ok(unit, 'the frame is a subassembly');
      const bom = doc.bom('structured');
      const rows = bom.rows[0].children;
      assert.deepEqual(rows.map((r) => [Math.round(r.stock[0].length), r.quantity]).sort(), [[1040, 2], [640, 2]].sort());
      assert.ok(near(bom.totalMass, 3.3 * 3.36));
      assert.equal(bom.materials.length, 1);
      assert.equal(bom.materials[0].profile, 'Труба профильная 40x40x3 ГОСТ 30245');
      assert.equal(bom.materials[0].pieces, 4);
      assert.ok(near(bom.materials[0].length, 3360));
    });
  });

  test('one component keeps the pieces; update and undo keep the number of definitions', () => {
    withDoc((doc) => {
      const single = doc.insertFrame({ data: frame, components: false });
      assert.equal(single.members, 1);
      assert.ok(near(doc.bom('flat').materials[0].length, 3360));
      doc.undo();
      const { occurrence, state } = doc.insertFrame({ data: frame });
      const count = state.definitions.length;
      for (let i = 0; i < 3; i += 1) {
        const next = doc.updateFrame({ occurrence, data: i % 2 ? frame : longer }).state;
        assert.equal(next.definitions.length, count);
      }
      assert.ok(near(doc.bom('flat').materials[0].length, 2 * (1540 + 640)));
      doc.undo();
      assert.ok(near(doc.bom('flat').materials[0].length, 3360));
      assert.throws(() => doc.updateFrame({ occurrence: 999, data: frame }), /not a frame/);
    });
  });
});
