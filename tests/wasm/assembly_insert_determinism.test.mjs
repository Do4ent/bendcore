// Node check that inserting a STEP or IGES part into an assembly is deterministic: the same file
// bytes give the same assembly document text, byte for byte (docs/assembly/ASSEMBLY_DOCUMENT.md,
// section 10, «Встроенный BRep»; docs/ui/APP_SHELL.md, «Восстановление после прерывания и сбоя»).
//
// After a crash of the assembly worker the editor replays its edit journal on a fresh module and
// accepts the replay only when the document text matches the snapshot of the last finished
// operation. The original session also made read-only calls between the edits (tessellation for
// the viewport, state, mass properties) that the journal does not hold, and those calls used to
// clear the OCCT Checked flag of the faces of a STEP/IGES part: the embedded BRep differed by one
// byte per face and the undo history was lost. Here, for every STEP and IGES file of the
// generated corpus:
//   - the original session: insertPart (bytes) -> state, tessellate, massProperties -> insertPart
//     of a part document beside it -> the same read-only calls -> save;
//   - the replay: loadDocument(base) in another, fresh module -> the same two insertPart -> save;
//   - the two texts are equal (string equality, not up to key order), also with a third module
//     instance in which the part is inserted into a document made by createDocument;
//   - the document loaded from that text saves the same text again;
//   - the volume of the inserted part (massProperties) matches the corpus manifest.
//
//   node tests/wasm/assembly_insert_determinism.test.mjs --module <dir> [--threads <n>]
//
// Run for the single-threaded module and for the -mt module (BENDCORE_WASM_THREADS=ON, OCCT with
// pthreads); registered in ctest as wasm_assembly_insert_determinism (cmake/wasm_assembly.cmake).

import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { after, before, describe, test } from 'node:test';
import { fileURLToPath, pathToFileURL } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const repo = path.resolve(here, '../..');

function argument(name, fallback) {
  const i = process.argv.indexOf(`--${name}`);
  return i >= 0 && i + 1 < process.argv.length ? process.argv[i + 1] : fallback;
}

const moduleDir = path.resolve(argument('module', path.join(repo, 'build-wasm-all/wasm_assembly')));
const threads = Number(argument('threads', '4'));
const corpusDir = path.join(repo, 'tests/corpus/generated');
const manifest = JSON.parse(fs.readFileSync(path.join(corpusDir, 'manifest.json'), 'utf8'));
const shaft = fs.readFileSync(path.join(repo, 'tests/assembly-fixtures/shaft.json'), 'utf8');
const MESH = { linearDeflection: 0.05, angularDeflection: 0.25 };

// Single solids of the corpus: STEP models and the IGES files that hold one of them.
const cases = [
  ...manifest.models.filter((m) => m.solids === 1).map((m) => ({ file: m.file, format: 'step', model: m })),
  ...manifest.iges
    .map((e) => ({ file: e.file, format: 'iges', model: manifest.models.find((m) => m.name === e.model) }))
    .filter((c) => c.model && c.model.solids === 1),
];

let glue;
let api;
const kernels = [];

async function freshKernel() {
  const k = await api.loadAssembly(glue.default, { bendcoreThreads: threads });
  kernels.push(k);
  return k;
}

before(async () => {
  glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_assembly.mjs')).href);
  api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_assembly_api.mjs')).href);
});

after(() => {
  for (const k of kernels) assert.equal(k.info().liveDocuments, 0, 'every document is disposed');
  // The -mt module keeps its worker pool alive; the tests are done.
  setTimeout(() => process.exit(process.exitCode ?? 0), 100).unref();
});

/** The editor's calls of one insertion; `readOnly` adds the calls the edit journal does not hold. */
function insertBoth(doc, c, bytes, readOnly) {
  const viewport = () => {
    doc.state();
    doc.tessellate(MESH);
    doc.massProperties();
  };
  const r = doc.insertPart({ name: path.basename(c.file), format: c.format, data: bytes.slice(), fixed: true, beside: false });
  if (readOnly) viewport();
  doc.insertPart({ name: 'shaft.json', format: 'part-json', data: shaft, fixed: false, beside: true });
  if (readOnly) viewport();
  return r;
}

describe(`STEP/IGES insertion is deterministic (${path.basename(path.dirname(moduleDir))}, ${threads} threads)`, () => {
  test('the corpus has STEP and IGES single solids', () => {
    assert.ok(cases.filter((c) => c.format === 'step').length >= 5);
    assert.ok(cases.filter((c) => c.format === 'iges').length >= 3);
  });

  for (const c of cases) {
    test(`${c.file}: the replay in a fresh module gives the snapshot text`, async () => {
      const bytes = new Uint8Array(fs.readFileSync(path.join(corpusDir, c.file)));

      // Original session: created document, viewport calls between the edits.
      const first = await freshKernel();
      const doc = first.createDocument('Assembly');
      const base = doc.save();
      const inserted = insertBoth(doc, c, bytes, true);
      const snapshot = doc.save();
      // Volume of the inserted part against the formula of the corpus.
      const part = doc.massProperties().components.find((p) => p.definition === inserted.definition);
      assert.ok(part, 'mass properties list the inserted part');
      const rel = Math.abs(part.volume - c.model.volume) / c.model.volume;
      assert.ok(rel <= Math.max(c.model.volume_rel_tol ?? 1e-6, 1e-6),
        `${c.file}: volume ${part.volume} vs ${c.model.volume} (${c.model.formula})`);
      doc.dispose();

      // Replay of the journal: the base loaded in a fresh module, only the edits.
      const second = await freshKernel();
      const replayed = second.loadDocument(base).document;
      insertBoth(replayed, c, bytes, false);
      const replay = replayed.save();
      replayed.dispose();
      assert.equal(replay.length, snapshot.length, `${c.file}: replayed text length`);
      assert.ok(replay === snapshot, `${c.file}: replayed text equals the snapshot byte for byte`);

      // Another fresh module, created document without viewport calls: the same text.
      const third = await freshKernel();
      const again = third.createDocument('Assembly');
      insertBoth(again, c, bytes, false);
      assert.ok(again.save() === snapshot, `${c.file}: a third insertion gives the same text`);
      again.dispose();

      // Loading the snapshot and saving it again keeps the text.
      const loaded = third.loadDocument(snapshot).document;
      loaded.tessellate(MESH);
      assert.ok(loaded.save() === snapshot, `${c.file}: load -> tessellate -> save keeps the text`);
      loaded.dispose();
    });
  }

  // An imported assembly is the base of the edit journal (its first snapshot): the import in two
  // fresh modules and the base loaded and saved again give one text.
  for (const file of ['assembly_bracket_pins_ap214.step', 'assembly_bracket_pins_ap242.step', 'assembly_bracket_pins.igs']) {
    test(`${file}: import is deterministic and its saved text is a fixed point`, async () => {
      const bytes = new Uint8Array(fs.readFileSync(path.join(corpusDir, file)));
      const imported = async () => {
        const k = await freshKernel();
        const doc = file.endsWith('.igs') ? k.importIges(bytes.slice()) : k.importStep(bytes.slice());
        doc.tessellate(MESH);
        const text = doc.save();
        doc.dispose();
        return { k, text };
      };
      const a = await imported();
      const b = await imported();
      assert.ok(a.text === b.text, `${file}: two imports give the same text`);
      const loaded = b.k.loadDocument(a.text).document;
      assert.equal(loaded.state().occurrences.length, 4, `${file}: 4 components`);
      loaded.tessellate(MESH);
      assert.ok(loaded.save() === a.text, `${file}: load -> tessellate -> save keeps the text`);
      loaded.dispose();
    });
  }
});
