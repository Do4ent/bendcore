/**
 * @jest-environment node
 */
// Logic of the export dialog and import inputs (docs/ui/DATA_EXCHANGE.md): formats, file names,
// option validation against the ranges of src/wasm/exchange_common.hpp, density parsing,
// inertia read-out, and PartExchange (one document per part JSON, calls in order).

import {
  DEFAULT_EXPORT_FORM,
  EXPORT_FORMATS,
  baseNameOf,
  exportFileName,
  exportOptions,
  importFormatOf,
  inertiaDiagonal,
  inertiaProducts,
  parseDensity,
  PRECISION_PRESETS,
  pmiRowsOf,
  pmiSpec,
  presetFields,
} from '../exchange';
import type { ExportForm, MassProperties } from '../exchange';
import { PartExchange } from '../partExchange';

describe('formats and names', () => {
  test('every export format has its extension', () => {
    expect(EXPORT_FORMATS.map((f) => exportFileName('Bracket.bcpart.json', f))).toEqual([
      'Bracket.step',
      'Bracket.igs',
      'Bracket.stl',
      'Bracket.3mf',
      'Bracket.glb',
      'Bracket.gltf',
      'Bracket.obj',
      'Bracket.zip',
    ]);
  });

  test('base names drop paths and bendcore or exchange extensions', () => {
    expect(baseNameOf('C:\\work\\Housing.json')).toBe('Housing');
    expect(baseNameOf('/tmp/drive.bcasm.json')).toBe('drive');
    expect(baseNameOf('plate.STEP')).toBe('plate');
    expect(baseNameOf('   ')).toBe('model');
  });

  test('import format from the extension, case-insensitive', () => {
    expect(importFormatOf('a.step')).toBe('step');
    expect(importFormatOf('a.STP')).toBe('step');
    expect(importFormatOf('a.igs')).toBe('iges');
    expect(importFormatOf('a.IGES')).toBe('iges');
    expect(importFormatOf('a.stl')).toBeNull();
    expect(importFormatOf('step')).toBeNull();
  });
});

describe('level 2 formats', () => {
  const form = (patch: Partial<ExportForm>): ExportForm => ({ ...DEFAULT_EXPORT_FORM, ...patch });

  test('glTF and OBJ take the mesh tolerances; colours and axes only where they apply', () => {
    expect(exportOptions(form({ format: 'glb' }), 'P')).toEqual({ options: { name: 'P', linearDeflection: 0.05, angularDeflectionDeg: 20 } });
    expect(exportOptions(form({ format: 'gltf', colors: false }), 'P')).toEqual({
      options: { name: 'P', linearDeflection: 0.05, angularDeflectionDeg: 20, colors: false },
    });
    expect(exportOptions(form({ format: 'obj', objUp: 'y', colors: false }), 'P')).toEqual({
      options: { name: 'P', linearDeflection: 0.05, angularDeflectionDeg: 20, objUp: 'y' },
    });
    expect(exportOptions(form({ format: 'obj-zip', colors: false }), 'P')).toMatchObject({ options: { colors: false, objUp: 'z' } });
  });

  test('precision presets are ordered and fill the fields', () => {
    const { draft, standard, fine } = PRECISION_PRESETS;
    expect(draft.linearDeflection).toBeGreaterThan(standard.linearDeflection);
    expect(standard.linearDeflection).toBeGreaterThan(fine.linearDeflection);
    expect(presetFields('fine')).toEqual({ linearDeflection: '0.01', angularDeflectionDeg: '10' });
    expect(exportOptions(form({ format: 'stl', ...presetFields('draft') }), 'P')).toMatchObject({
      options: { linearDeflection: 0.2, angularDeflectionDeg: 30 },
    });
  });

  const measurements = [
    { id: 'Measure001', label: 'Length', type: 'distance', value: 100, dangling: false },
    { id: 'Measure002', label: '', type: 'area', value: 6000, dangling: false },
    { id: 'Measure003', label: 'Hole', type: 'radius', value: 10, dangling: false },
    { id: 'Measure004', label: 'Gone', type: 'angle', value: 90, dangling: true },
  ];

  test('PMI rows are the saved dimensions without areas and dangling ones', () => {
    expect(pmiRowsOf(measurements).map((r) => r.id)).toEqual(['Measure001', 'Measure003']);
  });

  test('PMI spec: class, deviations, diameter; STEP with PMI is AP242', () => {
    const rows = pmiRowsOf(measurements);
    rows[0]!.upper = '0,1';
    rows[0]!.lower = '-0.2';
    rows[1]!.diameter = true;
    rows[1]!.toleranceClass = 'H7';
    expect(pmiSpec(rows)).toEqual({
      dimensions: [
        { id: 'Measure001', upper: 0.1, lower: -0.2 },
        { id: 'Measure003', diameter: true, class: 'H7' },
      ],
    });
    expect(exportOptions(form({ format: 'step', schema: 'AP214', pmi: true }), 'P', rows)).toMatchObject({
      options: { schema: 'AP242', pmi: { dimensions: [{ id: 'Measure001' }, { id: 'Measure003' }] } },
    });
    rows[1]!.include = false;
    expect(pmiSpec(rows)).toEqual({ dimensions: [{ id: 'Measure001', upper: 0.1, lower: -0.2 }] });
  });

  test('PMI spec names the row and field of a bad deviation', () => {
    const rows = pmiRowsOf(measurements);
    rows[0]!.upper = 'x';
    expect(exportOptions(form({ format: 'step', pmi: true }), 'P', rows)).toEqual({ error: { field: 'pmi', row: { id: 'Measure001', field: 'upper' } } });
    rows[0]!.upper = '-1';
    rows[0]!.lower = '1';
    expect(pmiSpec(rows)).toEqual({ error: { id: 'Measure001', field: 'order' } });
  });

  test('without PMI the STEP options are unchanged', () => {
    expect(exportOptions(form({ format: 'step', schema: 'AP214' }), 'P', pmiRowsOf(measurements))).toEqual({
      options: { name: 'P', schema: 'AP214', unit: 'mm' },
    });
  });
});

describe('export options', () => {
  const form = (patch: Partial<ExportForm>): ExportForm => ({ ...DEFAULT_EXPORT_FORM, ...patch });

  test('STEP carries the schema and the unit only', () => {
    expect(exportOptions(form({ format: 'step', schema: 'AP242', unit: 'inch' }), 'Part.json')).toEqual({
      options: { name: 'Part', schema: 'AP242', unit: 'inch' },
    });
  });

  test('IGES carries the entity mode and the unit', () => {
    expect(exportOptions(form({ format: 'iges', igesMode: 'faces' }), 'Part')).toEqual({
      options: { name: 'Part', igesMode: 'faces', unit: 'mm' },
    });
  });

  test('STL: encoding and mesh tolerances; 3MF: tolerances without encoding', () => {
    expect(exportOptions(form({ format: 'stl', stlFormat: 'ascii', linearDeflection: '0.01', angularDeflectionDeg: '10' }), 'P')).toEqual({
      options: { name: 'P', stlFormat: 'ascii', linearDeflection: 0.01, angularDeflectionDeg: 10 },
    });
    expect(exportOptions(form({ format: '3mf' }), 'P')).toEqual({
      options: { name: 'P', linearDeflection: 0.05, angularDeflectionDeg: 20 },
    });
  });

  test('tolerances outside the kernel ranges name the field', () => {
    expect(exportOptions(form({ format: 'stl', linearDeflection: '0' }), 'P')).toEqual({
      error: { field: 'linearDeflection', min: 0.0001, max: 100 },
    });
    expect(exportOptions(form({ format: '3mf', linearDeflection: 'abc' }), 'P')).toMatchObject({ error: { field: 'linearDeflection' } });
    expect(exportOptions(form({ format: 'stl', angularDeflectionDeg: '91' }), 'P')).toEqual({
      error: { field: 'angularDeflectionDeg', min: 0.5, max: 90 },
    });
    // Mesh tolerances are not checked for B-rep formats.
    expect(exportOptions(form({ format: 'step', linearDeflection: '0' }), 'P')).toHaveProperty('options');
  });
});

describe('mass read-out', () => {
  test('density: decimal comma accepted, out of range rejected', () => {
    expect(parseDensity('7850')).toBe(7850);
    expect(parseDensity('2,7e3')).toBe(2700);
    expect(parseDensity('0')).toBeNull();
    expect(parseDensity('-1')).toBeNull();
    expect(parseDensity('40000')).toBeNull();
    expect(parseDensity('')).toBeNull();
  });

  test('diagonal and products of the tensor', () => {
    const p: MassProperties = {
      mass: 1,
      volume: 1,
      area: 1,
      centerOfMass: [0, 0, 0],
      inertiaAtCenter: [
        [1, -2, -3],
        [-2, 4, -5],
        [-3, -5, 6],
      ],
      principalMoments: [0, 0, 0],
      principalAxes: [
        [1, 0, 0],
        [0, 1, 0],
        [0, 0, 1],
      ],
      bodies: 1,
    };
    expect(inertiaDiagonal(p)).toEqual([1, 4, 6]);
    expect(inertiaProducts(p)).toEqual([-2, -3, -5]);
  });
});

describe('PartExchange', () => {
  // A modeling client double that records the calls the exchange makes; documents answer with
  // the JSON they were loaded from so that the test sees which document served a call.
  function fakeModeling() {
    const log: string[] = [];
    let starts = 0;
    const start = async () => {
      starts += 1;
      return {
        dispose: () => log.push('client.dispose'),
        root: {
          loadDocument: async (text: string) => {
            log.push(`load ${text}`);
            return {
              document: {
                exportFile: async (format: string) => {
                  log.push(`export ${text} ${format}`);
                  return new TextEncoder().encode(`${format}:${text}`);
                },
                properties: async () => ({ volume: text === 'empty' ? null : 1000 }),
                massProperties: async (rho: number) => ({ mass: rho * 1e-6 }),
                dispose: async () => log.push(`dispose ${text}`),
              },
              report: {},
            };
          },
        },
      };
    };
    return { log, start, starts: () => starts };
  }

  test('one worker, a document per JSON, reloaded when the JSON changes', async () => {
    const m = fakeModeling();
    const ex = new PartExchange(m.start as never);
    expect(new TextDecoder().decode(await ex.exportFile('A', 'step', {}))).toBe('step:A');
    expect(new TextDecoder().decode(await ex.exportFile('A', 'stl', {}))).toBe('stl:A');
    expect((await ex.massProperties('A', 7850))?.mass).toBeCloseTo(7850e-6);
    await ex.exportFile('B', 'iges', {});
    await new Promise((r) => setTimeout(r, 0));
    expect(m.starts()).toBe(1);
    expect(m.log).toEqual(['load A', 'export A step', 'export A stl', 'load B', 'dispose A', 'export B iges']);
    ex.dispose();
    await new Promise((r) => setTimeout(r, 0));
    expect(m.log[m.log.length - 1]).toBe('client.dispose');
  });

  test('a part without a solid has no mass properties', async () => {
    const m = fakeModeling();
    const ex = new PartExchange(m.start as never);
    expect(await ex.massProperties('empty', 7850)).toBeNull();
    ex.dispose();
  });
});
