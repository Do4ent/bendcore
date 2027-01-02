// Node check of editing a subassembly in place in bendcore_assembly_wasm
// (docs/assembly/ASSEMBLY_DOCUMENT.md, section 17).
//
// An external subassembly (housing + shaft, mate "shaft concentric with the bore") is opened for
// editing, changed, and written back:
//  - the file of the in-place edit is bit-identical to the same edit made in a separately
//    opened document of the subassembly;
//  - the edit is one history step of the parent document (undo/redo), the file is "pending" until
//    sourceSaved;
//  - a changed file registered by a second instance is found (externalChanges) and reloaded,
//    the occurrence ids are kept and the positions match the file to 1e-9;
//  - saving the parent while editing writes the edit.
//
//   node tests/wasm/assembly_subassembly_edit.test.mjs --module <dir with bendcore_assembly.mjs>
//
// Registered in ctest as wasm_assembly_subassembly_edit (cmake/wasm_assembly.cmake).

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

let assembly;

before(async () => {
  const glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_assembly.mjs')).href);
  const api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_assembly_api.mjs')).href);
  assembly = await api.loadAssembly(glue.default);
});

after(() => {
  assert.equal(assembly.info().liveDocuments, 0, 'every document created by the tests is disposed');
});

function withDoc(make, body) {
  const doc = make();
  try {
    return body(doc);
  } finally {
    doc.dispose();
  }
}

// Housing and shaft with the shaft concentric with the bore.
const unitText = () =>
  withDoc(
    () => assembly.createDocument('Unit'),
    (doc) => {
      doc.insertPart({ name: 'Housing', format: 'part-json', data: fixture('block.json'), fixed: true });
      doc.insertPart({ name: 'Shaft', format: 'part-json', data: fixture('shaft.json') });
      return doc.save();
    },
  );

const edit = (doc) => {
  const ids = doc.state().occurrences.map((o) => o.id);
  doc.setOccurrence(ids[1], { suppressed: true });
};

function parentOf(text, source = 'unit.json') {
  const doc = assembly.createDocument('Parent');
  assembly.registerSource(source, text);
  doc.insertSubassembly({ source, name: 'Unit', fixed: true });
  return doc;
}

const unitDefinition = (doc) => doc.state().definitions.find((d) => d.kind === 'assembly' && d.editable);

describe('editing a subassembly in place', () => {
  test('in-place edit equals the edit of a separately opened subassembly', () => {
    const text = unitText();
    const standalone = withDoc(
      () => assembly.loadDocument(text).document,
      (doc) => {
        edit(doc);
        return doc.save();
      },
    );
    withDoc(
      () => parentOf(text),
      (doc) => {
        const def = unitDefinition(doc);
        assert.equal(def.editable, true);
        const entered = doc.editSubassembly(def.id);
        assert.equal(entered.edit.depth, 1);
        edit(doc);
        doc.finishSubassembly(true);
        const pending = doc.pendingSources();
        assert.equal(pending.length, 1);
        assert.equal(pending[0].source, 'unit.json');
        assert.equal(pending[0].text, standalone, 'the file of the in-place edit is bit-identical');
        assert.equal(unitDefinition(doc).pending, true);
        assert.equal(doc.state().externalChanges[0].state, 'LocalEdits');
        // The edit is a step of the parent document.
        doc.undo();
        assert.equal(doc.pendingSources().length, 0);
        doc.redo();
        assert.equal(doc.pendingSources()[0].text, standalone);
        doc.sourceSaved('unit.json', standalone);
        assert.equal(doc.pendingSources().length, 0);
        assert.equal(unitDefinition(doc).pending, false);
        assert.equal(doc.state().externalChanges.length, 0);
      },
    );
  });

  test('discarded edit and saving the parent while editing', () => {
    withDoc(
      () => parentOf(unitText()),
      (doc) => {
        const def = unitDefinition(doc);
        doc.editSubassembly(def.id);
        edit(doc);
        const savedWhileEditing = doc.save();
        assert.ok(savedWhileEditing.includes('"Parent"'), 'the parent document is saved, not the subassembly');
        assert.equal(doc.pendingSources().length, 1, 'pending files are available without leaving');
        const back = doc.finishSubassembly(false);
        assert.equal(back.edit.depth, 0);
        assert.equal(doc.pendingSources().length, 0);
      },
    );
  });

  test('a file changed in a second instance is found and reloaded', () => {
    const text = unitText();
    const changed = withDoc(
      () => assembly.loadDocument(text).document,
      (doc) => {
        const ids = doc.state().occurrences.map((o) => o.id);
        doc.setOccurrence(ids[1], { placement: { position: [5, 6, 7] } });
        return doc.save();
      },
    );
    withDoc(
      () => parentOf(text),
      (doc) => {
        const def = unitDefinition(doc);
        assert.equal(doc.externalChanges().length, 0);
        assembly.registerSource('unit.json', changed);
        const found = doc.externalChanges();
        assert.equal(found.length, 1);
        assert.equal(found[0].state, 'Changed');
        const idsBefore = doc.state().occurrences[0].children.map((c) => c.id);
        doc.reloadSubassembly(def.id);
        assert.equal(doc.externalChanges().length, 0);
        const idsAfter = doc.state().occurrences[0].children.map((c) => c.id);
        assert.deepEqual(idsAfter, idsBefore, 'occurrence ids survive the reload');
        // Positions equal those of the file to 1e-9.
        const fileDoc = assembly.loadDocument(changed).document;
        try {
          const fileShaft = fileDoc.state().occurrences[1].placement.position;
          const own = doc.state().occurrences[0].children[1].placement.position;
          for (let i = 0; i < 3; ++i) assert.ok(Math.abs(own[i] - fileShaft[i]) <= 1e-9, `position[${i}]`);
        } finally {
          fileDoc.dispose();
        }
      },
    );
  });
});
