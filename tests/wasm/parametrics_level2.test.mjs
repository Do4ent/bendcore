// Node check of parametrics of level 2 (docs/modeling/EXPRESSIONS.md, PART_LEVEL2_PLAN C3):
// conditions in parameters, measure variables (mass against rho * V of the analytic box), the
// diagnosed measurement cycle, validation rules, project variables shared between parts,
// CSV and XLSX of the configuration table (also a file written by another program, which
// exercises the inflate of the WASM build) and a file written before level 2.
//
//   node tests/wasm/parametrics_level2.test.mjs --module <dir with bendcore_modeling.mjs>
//
// Registered in ctest as wasm_parametrics_level2 (cmake/wasm_modeling.cmake).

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

const moduleDir = argument('module', path.join(repo, 'build-wasm-modeling/wasm_modeling'));
const STEEL = 7850; // kg/m3
let modeling;

before(async () => {
  const glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_modeling.mjs')).href);
  const api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_modeling_api.mjs')).href);
  modeling = await api.loadModeling(glue.default);
});

after(() => {
  assert.equal(modeling.info().liveDocuments, 0, 'every document created by the tests is disposed');
});

// Box L x W x H: a rectangle sketch and an extrusion, variables L, W, H.
function box(values = { L: 40, W: 30, H: 20 }, density = STEEL) {
  const doc = modeling.createDocument();
  for (const [n, v] of Object.entries(values)) doc.setVariable(n, String(v));
  doc.setDocumentProperties({ density });
  doc.addFeature({
    type: 'Sketch',
    id: 'Outline',
    sketch: modeling.sketchTemplate({ profiles: [{ kind: 'rectangle', x: 0, y: 0, width: 'L', height: 'W' }] }),
  });
  doc.addFeature({ type: 'Extrude', id: 'Body', parameters: { distance: 'H' }, links: { sketch: 'Outline' } });
  return doc;
}

const withDoc = (doc, body) => {
  try {
    return body(doc);
  } finally {
    doc.dispose();
  }
};
const volume = (doc) => doc.properties('final').volume;
const variable = (doc, name) => doc.variables().find((v) => v.name === name);
const measure = (doc, name) => doc.measureVariables().find((m) => m.name === name);
const close = (a, b, tol, what) => assert.ok(Math.abs(a - b) <= tol, `${what}: ${a} vs ${b}`);

describe('expressions of level 2', () => {
  test('conditional and logical expressions drive a variable', () => {
    withDoc(box(), (doc) => {
      doc.setVariable('t', 'if(W > 25 and H >= 20, 3, 1)');
      doc.setVariable('n', 'not (L == 40) or min(2, 5) != 2');
      doc.setVariable('r', 'round(2.567, 2) + floor(2.9) + ceil(2.1) + abs(-4)');
      doc.rebuild();
      assert.equal(variable(doc, 't').value, 3);
      assert.equal(variable(doc, 'n').value, 0);
      close(variable(doc, 'r').value, 2.57 + 2 + 3 + 4, 1e-12, 'round/floor/ceil/abs');
      doc.setVariable('H', '18');
      doc.rebuild();
      assert.equal(variable(doc, 't').value, 1);
    });
  });

  test('a syntax error is reported with the variable', () => {
    withDoc(box(), (doc) => {
      assert.throws(() => doc.setVariable('bad', 'if(1, 2)'), /takes 3 argument/);
      assert.throws(() => doc.setVariable('bad', '1 < 2 < 3'), /chained comparison/);
      assert.equal(variable(doc, 'bad'), undefined);
    });
  });
});

describe('measure variables', () => {
  test('mass is rho * V of the analytic box and follows the dimensions', () => {
    withDoc(box(), (doc) => {
      doc.setMeasureVariable({ name: 'mass', quantity: 'mass' });
      doc.setMeasureVariable({ name: 'vol', quantity: 'volume' });
      doc.setMeasureVariable({ name: 'area', quantity: 'area' });
      const report = doc.rebuild();
      assert.equal(report.rulesOk, true);
      close(measure(doc, 'vol').value, 40 * 30 * 20, 1e-6, 'volume');
      close(measure(doc, 'mass').value, STEEL * 1e-9 * 40 * 30 * 20, 1e-9, 'mass');
      close(measure(doc, 'mass').value, 0.1884, 1e-9, 'mass 0.1884 kg');
      close(measure(doc, 'area').value, 2 * (40 * 30 + 40 * 20 + 30 * 20), 1e-6, 'area');
      assert.equal(measure(doc, 'mass').unit, 'kg');
      doc.setVariable('W', '50');
      doc.rebuild();
      close(measure(doc, 'mass').value, STEEL * 1e-9 * 40 * 50 * 20, 1e-9, 'mass after W = 50');
    });
  });

  test('a measured value is available to expressions and follows the density', () => {
    withDoc(box(), (doc) => {
      doc.setMeasureVariable({ name: 'm0', quantity: 'mass', after: 'Body' });
      doc.setVariable('t', 'if(m0 < 0.2, 1, 3)');
      doc.rebuild();
      assert.equal(variable(doc, 't').value, 1);
      doc.setDocumentProperties({ density: 10000 });
      doc.rebuild();
      assert.equal(variable(doc, 't').value, 3);
    });
  });

  test('a measurement that depends on the operation it controls is a diagnosed cycle', () => {
    withDoc(box(), (doc) => {
      doc.setMeasureVariable({ name: 'mass', quantity: 'mass', after: 'Body' });
      doc.setVariable('H', 'mass * 100');
      const report = doc.rebuild();
      assert.ok(report.failed.length > 0, 'the rebuild fails');
      const text = doc.features().flatMap((f) => f.messages).join('\n');
      assert.match(text, /cyclic dependency/);
      assert.match(text, /measurement 'mass'/);
      assert.match(text, /feature 'Body'/);
    });
  });

  test('errors: bad name and unknown quantity', () => {
    withDoc(box(), (doc) => {
      assert.throws(() => doc.setMeasureVariable({ name: '1x', quantity: 'mass' }), /invalid measure variable name/);
      assert.throws(() => doc.setMeasureVariable({ name: 'q', quantity: 'weight' }), /quantity/);
      assert.throws(() => doc.setMeasureVariable({ name: 'L', quantity: 'mass' }), /taken/);
    });
  });
});

describe('validation rules', () => {
  test('a violated rule is reported with the Russian and English message; fixing the model clears it', () => {
    withDoc(box(), (doc) => {
      doc.setMeasureVariable({ name: 'mass', quantity: 'mass' });
      doc.setRule({ id: 'light', condition: 'mass < 0.15', message: 'Масса больше 0,15 кг', messageEn: 'Mass exceeds 0.15 kg' });
      doc.setRule({ id: 'note', condition: 'H <= 10', message: 'Высота велика', messageEn: 'Tall part', severity: 'warning' });
      const report = doc.rebuild();
      assert.equal(report.rulesOk, false);
      const light = report.violations.find((v) => v.id === 'light');
      assert.equal(light.severity, 'error');
      assert.equal(light.message, 'Масса больше 0,15 кг');
      assert.equal(light.messageEn, 'Mass exceeds 0.15 kg');
      assert.match(light.text, /rule 'light' violated/);
      assert.equal(report.violations.find((v) => v.id === 'note').severity, 'warning');
      assert.equal(doc.rules().find((r) => r.id === 'light').satisfied, false);
      doc.setVariable('H', '10');
      const ok = doc.rebuild();
      assert.equal(ok.rulesOk, true);
      assert.deepEqual(ok.violations.map((v) => v.id), []);
      assert.equal(doc.rules().find((r) => r.id === 'light').satisfied, true);
    });
  });

  test('a rule with a broken condition is an error of the rule', () => {
    withDoc(box(), (doc) => {
      doc.setRule({ id: 'x', condition: 'missing > 1' });
      const report = doc.rebuild();
      assert.equal(report.rulesOk, false);
      assert.ok(doc.rules()[0].error.length > 0);
    });
  });

  test('rules and measure variables are saved and read back (format 10)', () => {
    const doc = box();
    let text;
    try {
      doc.setMeasureVariable({ name: 'mass', quantity: 'mass' });
      doc.setRule({ id: 'light', condition: 'mass < 1', message: 'м', messageEn: 'm' });
      doc.rebuild();
      text = doc.save();
      assert.equal(JSON.parse(text).version, 10);
    } finally {
      doc.dispose();
    }
    const loaded = modeling.loadDocument(text);
    try {
      assert.equal(loaded.report.rulesOk, true);
      assert.equal(loaded.document.save(), text);
      close(measure(loaded.document, 'mass').value, 0.1884, 1e-9, 'mass after load');
    } finally {
      loaded.document.dispose();
    }
  });

  test('a file of a newer format is refused', () => {
    const doc = box();
    let text;
    try {
      text = doc.save();
    } finally {
      doc.dispose();
    }
    const newer = JSON.parse(text);
    newer.version = 99;
    assert.throws(() => modeling.loadDocument(JSON.stringify(newer)), /newer|version/i);
  });
});

describe('project variables', () => {
  function part(length) {
    const doc = modeling.createDocument();
    doc.setDocumentProperties({ density: STEEL });
    doc.addFeature({
      type: 'Box',
      id: 'Box',
      parameters: { length: String(length), width: 'T', height: 'Hh' },
    });
    return doc;
  }

  test('a set shared by two parts follows the published change', () => {
    const set = { name: 'Standard', variables: [{ name: 'T', expression: '3', comment: 'wall' }, { name: 'Hh', expression: '2 * T' }] };
    const published = modeling.publishProjectVariables(set);
    assert.equal(published.revision, 1);
    const a = part(40);
    const b = part(25);
    try {
      a.attachProjectVariables('Standard');
      b.attachProjectVariables('Standard');
      a.rebuild();
      b.rebuild();
      close(volume(a), 40 * 3 * 6, 1e-6, 'part A');
      close(volume(b), 25 * 3 * 6, 1e-6, 'part B');
      assert.equal(a.projectVariables().variables.length, 2);
      const update = modeling.publishProjectVariables({ ...set, variables: [{ name: 'T', expression: '5' }, { name: 'Hh', expression: '2 * T + 1' }] });
      assert.equal(update.revision, 2);
      assert.deepEqual(update.failed, []);
      assert.equal(update.updated.length, 2, 'both open parts are updated and rebuilt');
      close(volume(a), 40 * 5 * 11, 1e-6, 'part A after the change');
      close(volume(b), 25 * 5 * 11, 1e-6, 'part B after the change');
      // A local variable of the same name overrides the project one.
      a.setVariable('T', '4');
      a.rebuild();
      close(volume(a), 40 * 4 * 9, 1e-6, 'local override');
      assert.equal(a.projectVariables().variables.find((v) => v.name === 'T').overridden, true);
    } finally {
      a.dispose();
      b.dispose();
      modeling.removeProjectVariables('Standard');
    }
  });

  test('the file of a set round-trips; a set with a cycle is refused', () => {
    const text = modeling.projectVariablesToFile({ name: 'S', variables: [{ name: 'a', expression: '1' }, { name: 'b', expression: 'a + 1' }] });
    assert.equal(JSON.parse(text).format, 'bendcore-variables');
    const view = modeling.projectVariablesFromFile(text);
    assert.deepEqual(view.variables.map((v) => [v.name, v.value]), [['a', 1], ['b', 2]]);
    assert.throws(
      () => modeling.publishProjectVariables({ name: 'Cyc', variables: [{ name: 'a', expression: 'b + 1' }, { name: 'b', expression: 'a + 1' }] }),
      /cyclic dependency/,
    );
  });
});

describe('configuration table: CSV and XLSX', () => {
  function configured() {
    const doc = box();
    doc.setConfigurations({
      columns: [{ kind: 'variable', target: 'L' }, { kind: 'variable', target: 'H' }],
      rows: [
        { designation: 'A', name: 'Short', cells: ['30', '10'] },
        { designation: 'B', name: 'Тонкая «да»', cells: ['50.5', '5'] },
      ],
    });
    return doc;
  }

  test('XLSX export then import gives the same table as CSV', () => {
    const doc = configured();
    const other = box();
    const third = box();
    try {
      const bytes = doc.exportConfigurationsXlsx();
      assert.equal(bytes[0], 0x50);
      assert.equal(bytes[1], 0x4b);
      other.importConfigurationsXlsx(bytes);
      assert.deepEqual(other.configurations().rows.map((r) => [r.designation, r.name, r.cells]), doc.configurations().rows.map((r) => [r.designation, r.name, r.cells]));
      third.importConfigurationsCsv(doc.exportConfigurationsCsv({ decimal: '.' }));
      assert.deepEqual(third.configurations().rows.map((r) => r.cells), other.configurations().rows.map((r) => r.cells));
    } finally {
      doc.dispose();
      other.dispose();
      third.dispose();
    }
  });

  test('a file written by another program (deflated, shared strings) is read', () => {
    const bytes = new Uint8Array(readFileSync(path.join(repo, 'tests/modeling/fixtures/foreign_table.xlsx')));
    const doc = box();
    try {
      doc.addFeature({ type: 'Box', id: 'Hole', parameters: { length: '5', width: '5', height: '5' } });
      // The whole file is decoded (deflate, shared strings, second sheet ignored): the table is
      // checked up to its last row, whose material 'aluminium_6061' is not in the library.
      assert.throws(() => doc.importConfigurationsXlsx(bytes), /configuration '-03', column 'material': unknown material 'aluminium_6061'/);
      assert.equal(modeling.materials().some((m) => m.id === 'aluminium_6061'), false);
    } finally {
      doc.dispose();
    }
  });

  test('a damaged file is an error', () => {
    const doc = box();
    try {
      assert.throws(() => doc.importConfigurationsXlsx(new Uint8Array([1, 2, 3])), /XLSX|zip/i);
    } finally {
      doc.dispose();
    }
  });
});

describe('files written before level 2', () => {
  test('expressions of version 3 read and evaluate as before', () => {
    const old = JSON.stringify({
      format: 'bendcore-part',
      version: 3,
      variables: [
        { name: 'a', expression: '16' },
        { name: 'b', expression: 'sqrt($a) + max(2, 3) * 2' },
        { name: 'c', expression: '-(a - 20) + 2^3' },
      ],
      rollback: null,
      features: [
        {
          id: 'Box',
          type: 'Box',
          label: '',
          suppressed: false,
          parameters: { length: 'b*5', width: 'a', height: 'min(a, 10) + floor(c / 5)' },
          options: {},
          references: {},
          links: {},
        },
      ],
    });
    const { document: doc, report } = modeling.loadDocument(old);
    try {
      assert.deepEqual(report.failed, []);
      assert.equal(report.rulesOk, true);
      assert.equal(variable(doc, 'b').value, 10);
      assert.equal(variable(doc, 'c').value, 12);
      close(volume(doc), 50 * 16 * 12, 1e-6, 'volume');
      assert.equal(JSON.parse(doc.save()).version, 3, 'saved in the smallest version that holds the content');
    } finally {
      doc.dispose();
    }
  });
});
