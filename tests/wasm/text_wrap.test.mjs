// Node check of bendcore_modeling_wasm: text in the sketch, Wrap and Emboss (PART_LEVEL2_PLAN, C1;
// docs/modeling/TEXT_WRAP.md). The area of the letter I comes from the contour of the font file read here by hand
// (table glyf), the relief volume on a cylinder is S h (1 + h / 2R), the engraving on a plane S d.
// Then save -> open -> rebuild (format v22), a newer file is refused, a missing font and glyph are diagnosed.
//
//   node tests/wasm/text_wrap.test.mjs --module <dir with bendcore_modeling.mjs>
//
// Registered in ctest as wasm_text_wrap (cmake/wasm_modeling.cmake).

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

const moduleDir = argument('module', path.join(repo, 'build-wasm-modeling/wasm_modeling'));
const MESH = { linearDeflection: 0.05, angularDeflection: 0.2 };

function relClose(actual, expected, rel, what) {
  const err = Math.abs(actual - expected) / Math.abs(expected);
  assert.ok(err <= rel, `${what}: ${actual} vs ${expected} (relative error ${err.toExponential(2)} > ${rel})`);
}

// Rectangle of the glyph 'I' of a TrueType file: independent reading of the tables cmap, loca, glyf.
function rectangleOfI(bytes) {
  const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const tables = {};
  for (let i = 0; i < dv.getUint16(4); ++i) {
    const rec = 12 + 16 * i;
    tables[String.fromCharCode(...bytes.subarray(rec, rec + 4))] = dv.getUint32(rec + 8);
  }
  const unitsPerEm = dv.getUint16(tables.head + 18);
  const longLoca = dv.getInt16(tables.head + 50) !== 0;
  // cmap format 4
  const cmap = tables.cmap;
  let sub = -1;
  for (let i = 0; i < dv.getUint16(cmap + 2); ++i) {
    const plat = dv.getUint16(cmap + 4 + 8 * i);
    const enc = dv.getUint16(cmap + 6 + 8 * i);
    if ((plat === 3 && enc === 1) || plat === 0) sub = cmap + dv.getUint32(cmap + 8 + 8 * i);
    if (sub >= 0 && dv.getUint16(sub) === 4) break;
    sub = -1;
  }
  assert.ok(sub >= 0, 'cmap format 4');
  const segX2 = dv.getUint16(sub + 6);
  const ends = sub + 14, starts = ends + segX2 + 2, deltas = starts + segX2, ranges = deltas + segX2;
  const glyphOf = (ch) => {
    const code = ch.codePointAt(0);
    for (let s = 0; s < segX2; s += 2) {
      if (dv.getUint16(ends + s) >= code) {
        assert.ok(dv.getUint16(starts + s) <= code);
        const ro = dv.getUint16(ranges + s);
        return ro === 0 ? (code + dv.getInt16(deltas + s)) & 0xffff : dv.getUint16(ranges + s + ro + 2 * (code - dv.getUint16(starts + s)));
      }
    }
    return 0;
  };
  const header = (glyph) => {
    const off = longLoca ? dv.getUint32(tables.loca + 4 * glyph) : 2 * dv.getUint16(tables.loca + 2 * glyph);
    return tables.glyf + off;
  };
  const g = header(glyphOf('I'));
  // The header holds the bounding box of the glyph: for the rectangle I it is the contour.
  const w = dv.getInt16(g + 6) - dv.getInt16(g + 2);
  const h = dv.getInt16(g + 8) - dv.getInt16(g + 4);
  // Cap height: OS/2 sCapHeight (version >= 2), otherwise yMax of the glyph H.
  const os2 = tables['OS/2'];
  let capHeight = dv.getUint16(os2) >= 2 ? dv.getInt16(os2 + 88) : 0;
  if (capHeight <= 0) capHeight = dv.getInt16(header(glyphOf('H')) + 8);
  return { w, h, capHeight, unitsPerEm };
}

function areaOfI(bytes, height) {
  const { w, h, capHeight } = rectangleOfI(bytes);
  const k = height / capHeight;
  return w * k * h * k;
}

let modeling;
let fontBytes;

before(async () => {
  const glue = await import(pathToFileURL(path.join(moduleDir, 'bendcore_modeling.mjs')).href);
  const api = await import(pathToFileURL(path.join(moduleDir, 'bendcore_modeling_api.mjs')).href);
  modeling = await api.loadModeling(glue.default);
  const candidates = [path.join(moduleDir, 'DejaVuSans.ttf'), '/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf'];
  const file = candidates.find((c) => fs.existsSync(c));
  assert.ok(file, 'DejaVuSans.ttf next to the module');
  fontBytes = new Uint8Array(fs.readFileSync(file));
});

after(() => {
  assert.equal(modeling.info().liveDocuments, 0, 'every document created by the tests is disposed');
});

function withDocument(body) {
  const doc = modeling.createDocument();
  try {
    return body(doc);
  } finally {
    doc.dispose();
  }
}

function rebuildOk(doc) {
  doc.rebuild();
  const bad = doc.features().filter((f) => f.state !== 'ok' && f.state !== 'warning');
  assert.deepEqual(bad.map((f) => `${f.id}: ${f.state} ${f.messages.join('; ')}`), [], 'all features built');
}

const feature = (doc, id) => doc.features().find((f) => f.id === id);
const volume = (doc) => doc.properties('final').volume;

function faceWhere(mesh, pred, what, minSpanZ = 0) {
  const found = [];
  for (let s = 0; s < mesh.faceSpans.length; s += 3) {
    const first = mesh.faceSpans[s + 1];
    const count = mesh.faceSpans[s + 2];
    let all = true;
    let lo = Infinity, hi = -Infinity;
    for (let k = first; k < first + count && all; ++k) {
      const v = mesh.indices[k] * 3;
      all = pred(mesh.positions[v], mesh.positions[v + 1], mesh.positions[v + 2]);
      lo = Math.min(lo, mesh.positions[v + 2]);
      hi = Math.max(hi, mesh.positions[v + 2]);
    }
    if (all && hi - lo >= minSpanZ) found.push(mesh.faceSpans[s]);
  }
  assert.equal(found.length, 1, `${what}: ${found.length} faces match`);
  return found[0];
}

describe('text in the sketch, wrap and emboss through the WASM API', () => {
  test('the catalog lists the nodes and the font can be registered', () => {
    const catalog = modeling.catalog();
    for (const type of ['Wrap', 'Emboss']) assert.ok(catalog.some((c) => c.type === type), type);
    assert.deepEqual(catalog.find((c) => c.type === 'Emboss').options.find((o) => o.name === 'kind').allowed, ['emboss', 'engrave']);
    const reg = modeling.registerTextFont(fontBytes, 'DejaVuSans.ttf');
    assert.ok(/DejaVu/i.test(reg.name), reg.name);
    assert.throws(() => modeling.registerTextFont(new Uint8Array([1, 2, 3, 4]), 'broken.ttf'), /font/i);
    assert.ok(modeling.info().formatVersion >= 22);
  });

  test('a text extruded has the volume of the glyph area times the distance', () => {
    modeling.registerTextFont(fontBytes, 'DejaVuSans.ttf');
    withDocument((doc) => {
      doc.setVariable('h', '12');
      doc.addFeature({ type: 'Sketch', id: 'T', options: { plane: 'XY' }, sketch: modeling.sketchTemplate({ profiles: [{ kind: 'text', x: '0', y: '0', text: 'I', height: 'h' }] }) });
      doc.addFeature({ type: 'Extrude', id: 'E', parameters: { distance: '3' }, links: { sketch: 'T' } });
      rebuildOk(doc);
      relClose(volume(doc), areaOfI(fontBytes, 12) * 3, 1e-6, 'volume of the extruded I');
      doc.setVariable('h', '20');
      rebuildOk(doc);
      relClose(volume(doc), areaOfI(fontBytes, 20) * 3, 1e-6, 'after h = 20');
    });
  });

  test('a relief on a cylinder follows the radius and the engraving removes S d (1 - d / 2R)', () => {
    modeling.registerTextFont(fontBytes, 'DejaVuSans.ttf');
    withDocument((doc) => {
      doc.setVariable('R', '10');
      doc.setVariable('h', '1');
      doc.addFeature({ type: 'Sketch', id: 'Base', options: { plane: 'XY' }, sketch: modeling.sketchTemplate({ profiles: [{ kind: 'circle', cx: '0', cy: '0', radius: 'R' }] }) });
      doc.addFeature({ type: 'Extrude', id: 'Cyl', parameters: { distance: '40' }, links: { sketch: 'Base' } });
      rebuildOk(doc);
      const mesh = doc.tessellate('final', MESH);
      const side = faceWhere(mesh, (x, y) => Math.abs(Math.hypot(x, y) - 10) < 1e-3, 'side', 30);
      doc.addFeature({ type: 'Sketch', id: 'Label', options: { plane: 'XY' }, sketch: modeling.sketchTemplate({ profiles: [{ kind: 'text', x: '0', y: '0', text: 'I', height: '8' }] }) });
      doc.addFeature({ type: 'Wrap', id: 'W', references: { face: [doc.makeReference('final', 'face', side)] }, links: { sketch: 'Label' } });
      doc.addFeature({ type: 'Emboss', id: 'Em', parameters: { depth: 'h' }, links: { source: 'W' } });
      rebuildOk(doc);
      const S = areaOfI(fontBytes, 8);
      const cyl = (r) => Math.PI * r * r * 40;
      const w = feature(doc, 'W').curve;
      assert.equal(w.kind, 'wrap');
      assert.equal(w.surface, 'cylinder');
      relClose(w.area, S, 1e-5, 'wrapped area keeps the flat area');
      relClose(volume(doc) - cyl(10), S * 1 * (1 + 1 / 20), 2e-4, 'relief volume');
      doc.setVariable('R', '15');
      doc.setVariable('h', '2');
      rebuildOk(doc);
      relClose(volume(doc) - cyl(15), S * 2 * (1 + 2 / 30), 2e-4, 'relief volume after R = 15, h = 2');
      doc.editFeature('Em', { options: { kind: 'engrave' } });
      rebuildOk(doc);
      relClose(cyl(15) - volume(doc), S * 2 * (1 - 2 / 30), 2e-4, 'engraving volume');
    });
  });

  test('a flat text engraved into a top face removes S d; save -> open keeps v22; a newer file is refused', () => {
    modeling.registerTextFont(fontBytes, 'DejaVuSans.ttf');
    withDocument((doc) => {
      doc.addFeature({ type: 'Box', id: 'Block', parameters: { length: '60', width: '40', height: '10' } });
      rebuildOk(doc);
      const mesh = doc.tessellate('final', MESH);
      const top = faceWhere(mesh, (x, y, z) => Math.abs(z - 10) < 1e-6, 'top');
      doc.addFeature({
        type: 'Sketch',
        id: 'Label',
        options: { plane: 'face' },
        parameters: { originX: '30', originY: '20', originZ: '10' },
        references: { face: [doc.makeReference('final', 'face', top)] },
        sketch: modeling.sketchTemplate({ profiles: [{ kind: 'text', x: '0', y: '0', text: 'I', height: '12' }] }),
      });
      doc.addFeature({ type: 'Emboss', id: 'Em', parameters: { depth: '1.5' }, options: { kind: 'engrave' }, references: { face: [doc.makeReference('final', 'face', top)] }, links: { source: 'Label' } });
      rebuildOk(doc);
      relClose(volume(doc), 24000 - areaOfI(fontBytes, 12) * 1.5, 1e-6, 'engraved volume');
      const text = doc.save();
      const j = JSON.parse(text);
      assert.equal(j.version, 22);
      const doc2 = modeling.loadDocument(text).document;
      try {
        rebuildOk(doc2);
        relClose(volume(doc2), 24000 - areaOfI(fontBytes, 12) * 1.5, 1e-6, 'reopened');
      } finally {
        doc2.dispose();
      }
      j.version = 1000; // newer than any format of this build
      assert.throws(() => modeling.loadDocument(JSON.stringify(j)), /version|newer/i);
    });
  });

  test('a missing character and a missing font are diagnosed', () => {
    modeling.registerTextFont(fontBytes, 'DejaVuSans.ttf');
    withDocument((doc) => {
      doc.addFeature({ type: 'Sketch', id: 'T', options: { plane: 'XY' }, sketch: modeling.sketchTemplate({ profiles: [{ kind: 'text', x: '0', y: '0', text: '\u{10FFFD}', height: '10' }] }) });
      doc.rebuild();
      assert.equal(feature(doc, 'T').state, 'error');
      assert.ok(/U\+10FFFD/.test(feature(doc, 'T').messages.join(' ')), feature(doc, 'T').messages.join('; '));
      doc.editFeature('T', { sketch: modeling.sketchTemplate({ profiles: [{ kind: 'text', x: '0', y: '0', text: 'I', height: '10', font: 'Nope' }] }) });
      doc.rebuild();
      assert.equal(feature(doc, 'T').state, 'error');
      assert.ok(/Nope/.test(feature(doc, "T").messages.join(" ")), feature(doc, "T").messages.join("; "));
    });
  });
});
