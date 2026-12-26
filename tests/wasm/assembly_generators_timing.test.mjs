// Timing and volume check of the gear generators (stage F6c, docs/assembly/GENERATORS.md "Measurements").
// The time is printed, never asserted (it depends on the machine); the volumes and the number of
// components are asserted against closed formulas, so that a speed-up cannot change the geometry.
//
//   node tests/wasm/assembly_generators_timing.test.mjs --module <dir with bendcore_assembly.mjs>
//        [--baseline <dir of a second build>] [--runs 3] [--dump <file.json>] [--only <part of a case name>] [--update]
//
// With --baseline the two modules are measured alternately in one run (same machine, same load).

import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { test } from 'node:test';
import { fileURLToPath, pathToFileURL } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const repo = path.resolve(here, '../..');

function argument(name, fallback) {
  const i = process.argv.indexOf(`--${name}`);
  return i >= 0 && i + 1 < process.argv.length ? process.argv[i + 1] : fallback;
}

const moduleDir = path.resolve(argument('module', path.join(repo, 'build-wasm-all/wasm_assembly')));
const baselineArg = argument('baseline', '');
const baselineDir = baselineArg ? path.resolve(baselineArg) : '';
const runs = Number(argument('runs', '3'));
const dumpFile = argument('dump', '');

async function load(dir) {
  const glue = await import(pathToFileURL(path.join(dir, 'bendcore_assembly.mjs')).href);
  const api = await import(pathToFileURL(path.join(dir, 'bendcore_assembly_api.mjs')).href);
  return api.loadAssembly(glue.default);
}

const median = (xs) => [...xs].sort((a, b) => a - b)[Math.floor(xs.length / 2)];

// Cases of the task: the default pair, m = 2 z = 20/40, a helical pair, the worm pair.
// `gears`: module, helix angle (deg), tooth numbers, bore diameters and width of the pair (the defaults of
// params.cpp: m 3, z 20/60, b 30, bores 20 and 40): the references of the volumes below.
const cases = [
  { name: 'spur default (m3 z20/60)', kind: 'spurGear', params: {}, update: { bore1: 22 }, parts: 4, gears: { m: 3, beta: 0, z: [20, 60], bore: [20, 40], b: 30 } },
  { name: 'spur m2 z20/40', kind: 'spurGear', params: { module: 2, z1: 20, z2: 40 }, update: { bore1: 22 }, parts: 4, gears: { m: 2, beta: 0, z: [20, 40], bore: [20, 40], b: 30 } },
  { name: 'helical b15 z17/33', kind: 'spurGear', params: { helix: 15, z1: 17, z2: 33 }, update: { bore1: 22 }, parts: 4, gears: { m: 3, beta: 15, z: [17, 33], bore: [20, 40], b: 30 } },
  { name: 'worm default', kind: 'wormGear', params: {}, update: { bore1: 8 }, parts: 4 },
];

// A toothed rim lies between the root and the tip cylinders and, with the standard rack, close to the pitch
// cylinder: the volume of each gear is checked against those closed formulas (a bounding check, not a
// result of the code under test).
function checkGearVolumes(mass, g, label) {
  const wheels = mass.components.filter((x) => /Шестерня|Колесо/.test(x.pathName ?? ''));
  assert.equal(wheels.length, 2, `${label}: the pinion and the wheel`);
  wheels.forEach((w, i) => {
    const z = g.z[i];
    const cb = Math.cos((g.beta * Math.PI) / 180);
    const d = (g.m * z) / cb;
    const hole = (Math.PI / 4) * g.bore[i] ** 2 * g.b;
    const cyl = (dia) => (Math.PI / 4) * dia * dia * g.b;
    const v = w.volume;
    assert.ok(v > cyl(d - 2.5 * g.m) - hole && v < cyl(d + 2 * g.m) - hole, `${label} gear ${i + 1}: ${v}`);
    if (g.beta === 0) {
      // Independent integral over the involute tooth (x = 0, below the base circle the flank is radial, fillets ignored): tooth thickness along the arc
      // s(r) = r (s_p / r_p + 2 (inv a - inv a_r)), cos a_r = r_b / r, from the root to the tip circle.
      const inv = (a) => Math.tan(a) - a;
      const a0 = (20 * Math.PI) / 180;
      const rp = d / 2, rb = rp * Math.cos(a0), rf = rp - 1.25 * g.m, ra = rp + g.m;
      const n = 4000;
      let sum = 0;
      for (let k = 0; k <= n; k += 1) {
        const r = rf + ((ra - rf) * k) / n;
        const s = r * ((Math.PI * g.m) / 2 / rp + 2 * (inv(a0) - (r <= rb ? 0 : inv(Math.acos(rb / r)))));
        sum += (k === 0 || k === n ? 1 : k % 2 ? 4 : 2) * s;
      }
      const area = Math.PI * rf * rf + (z * sum * (ra - rf)) / n / 3;
      const expected = area * g.b - hole;
      assert.ok(Math.abs(v - expected) < 0.015 * expected, `${label} gear ${i + 1}: ${v} vs the tooth integral ${expected}`);
    }
    const pitch = cyl(d) - hole;
    assert.ok(Math.abs(v - pitch) < 0.03 * pitch, `${label} gear ${i + 1}: ${v} vs the pitch cylinder ${pitch}`);
  });
}
const only = argument('only', '');
const withUpdate = process.argv.includes('--update');

function measure(assembly, c) {
  const doc = assembly.createDocument('Timing');
  try {
    const t0 = performance.now();
    const made = doc.createGenerator({ kind: c.kind, params: JSON.stringify(c.params) });
    const create = performance.now() - t0;
    let update = 0;
    if (withUpdate) {
      const t1 = performance.now();
      doc.updateGenerator({ generator: made.generator, params: JSON.stringify({ ...c.params, ...c.update }) });
      update = performance.now() - t1;
    }
    const mass = doc.massProperties();
    return { create, update, mass };
  } finally {
    doc.dispose();
  }
}

function volumes(mass) {
  return mass.components.map((x) => ({ path: x.path ?? x.name ?? '', volume: x.mass ? x.mass.volume : null }));
}

test('gear generators: time and volume', async () => {
  const modules = [{ label: 'current', assembly: await load(moduleDir) }];
  if (baselineDir) modules.unshift({ label: 'baseline', assembly: await load(baselineDir) });
  const dump = {};
  const rows = [];
  for (const c of cases.filter((x) => !only || x.name.includes(only))) {
    const times = Object.fromEntries(modules.map((m) => [m.label, { create: [], update: [] }]));
    let last;
    for (let i = 0; i < runs; i += 1) {
      for (const m of modules) {
        const r = measure(m.assembly, c);
        times[m.label].create.push(r.create);
        times[m.label].update.push(r.update);
        last = r;
        if (i === 0) dump[`${c.name}|${m.label}`] = { volume: r.mass.volume, area: r.mass.area, parts: r.mass.parts, components: volumes(r.mass) };
      }
    }
    assert.equal(last.mass.parts, c.parts, `${c.name}: parts`);
    if (c.gears && !withUpdate) checkGearVolumes(last.mass, c.gears, c.name);
    assert.ok(last.mass.volume > 0, `${c.name}: volume`);
    if (baselineDir) {
      const a = dump[`${c.name}|baseline`];
      const b = dump[`${c.name}|current`];
      assert.ok(Math.abs(a.volume - b.volume) <= 1e-6 * a.volume, `${c.name}: volume differs from the baseline`);
    }
    for (const m of modules)
      rows.push({
        case: c.name, module: m.label,
        'create s (median)': (median(times[m.label].create) / 1000).toFixed(2),
        'create all runs': times[m.label].create.map((t) => (t / 1000).toFixed(2)).join(' '),
        'update s (median)': (median(times[m.label].update) / 1000).toFixed(2),
        'volume mm3': last.mass.volume.toFixed(2),
      });
  }
  console.log(`# load average ${os.loadavg().map((x) => x.toFixed(2)).join(' ')}, runs ${runs}`);
  console.table(rows);
  if (dumpFile) fs.writeFileSync(dumpFile, JSON.stringify({ rows, dump }, null, 1));
});
