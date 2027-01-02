import { changeMark, comparisonCsv, comparisonMarks, describeChange, rgbCss, rgbHex, sensorText, visualizationColors } from '../levelTwo';
import { translate } from '../../app/i18n';
import type { AssemblyComparison, ComponentChange, PlacedPart, SensorState, VisualizationReport } from '../../../wasm/bendcore_assembly_api.mjs';

const t = (key: string, params?: Record<string, string | number>) => translate('ru', key, params);

const base: ComponentChange = {
  kind: 'changed', pathName: 'P3', pathA: [3], pathB: [3], definitionKind: 'part', definitionA: 'Rod', definitionB: 'Rod',
  configurationA: '', configurationB: '', replaced: false, configurationChanged: false, suppressionChanged: false,
  suppressedA: false, suppressedB: false, geometryChanged: false, moved: false, shift: [0, 0, 0], shiftDistance: 0,
  axis: [0, 0, 1], angle: 0, parts: 0,
};
const part = (path: number[]): PlacedPart => ({ path, pathName: path.join('/'), definition: 1, mesh: null, world: {} as never, color: null });

describe('level-2 helpers', () => {
  it('converts colours', () => {
    expect(rgbHex([1, 0, 0])).toBe(0xff0000);
    expect(rgbHex([0, 0.5, 1])).toBe(0x0080ff);
    expect(rgbHex([2, -1, 0])).toBe(0xff0000);
    expect(rgbCss([0, 0, 1])).toBe('#0000ff');
  });

  it('marks added, moved and changed parts; a nested change overrides its parent', () => {
    const report = {
      changes: [
        { ...base, kind: 'added', pathName: 'P4', pathB: [4], pathA: [] },
        { ...base, kind: 'removed', pathName: 'P2', pathA: [2], pathB: [] },
        { ...base, pathName: 'U', pathB: [5], moved: true },
        { ...base, pathName: 'U/In2', pathB: [5, 7], replaced: true },
        { ...base, pathName: 'P6', pathB: [6], suppressionChanged: true },
      ],
    } as unknown as AssemblyComparison;
    const marks = comparisonMarks(report, [part([4]), part([5, 6]), part([5, 7]), part([6]), part([8])]);
    expect(marks).toEqual({ '4': 'added', '5/6': 'moved', '5/7': 'changed', '6': 'changed' });
    expect(changeMark(report.changes[1])).toBeNull();
    expect(comparisonMarks(null, [part([1])])).toEqual({});
  });

  it('describes the differences of a component', () => {
    const moved = { ...base, moved: true, shift: [3, -4, 12], shiftDistance: 13, axis: [0.333333, 0.666667, 0.666667], angle: 37 } as ComponentChange;
    const lines = describeChange(moved, t);
    expect(lines).toEqual(['сдвиг (3; -4; 12) мм, 13 мм', 'поворот 37° вокруг (0.3333; 0.6667; 0.6667)']);
    expect(describeChange({ ...base, replaced: true, definitionA: 'A', definitionB: 'B' }, t)).toEqual(['заменено: A → B']);
    expect(describeChange({ ...base, kind: 'added', definitionB: 'Brick' }, t)).toEqual(['добавлено: Brick']);
    expect(describeChange({ ...base, kind: 'removed', definitionKind: 'assembly', definitionA: 'Unit', parts: 2 }, t)).toEqual([
      'удалена подсборка Unit, деталей 2',
    ]);
    expect(describeChange({ ...base, suppressionChanged: true, suppressedB: true }, t)).toEqual(['подавлено']);
    expect(describeChange({ ...base, configurationChanged: true, configurationB: '-01' }, t)).toEqual(['исполнение: как в файле → -01']);
  });

  it('writes the CSV report with quoting', () => {
    const report = { changes: [{ ...base, pathName: 'A;"B"', moved: true, shift: [1, 2, 3], shiftDistance: 3.74, angle: 10 }] } as unknown as AssemblyComparison;
    const lines = comparisonCsv(report).split('\r\n');
    expect(lines[0].startsWith('kind;path;')).toBe(true);
    expect(lines[1].startsWith('changed;"A;""B""";')).toBe(true);
    expect(lines[1].split(';').length).toBeGreaterThan(18);
    expect(lines[2]).toBe('');
  });

  it('colours the parts by the visualization report', () => {
    const report = { components: [{ path: [1, 2], color: [1, 0, 0] }, { path: [3], color: [0, 1, 0] }] } as unknown as VisualizationReport;
    expect(visualizationColors(report)).toEqual({ '1/2': 0xff0000, '3': 0x00ff00 });
    expect(visualizationColors(null)).toEqual({});
  });

  it('writes the value of a sensor with its limit', () => {
    const s = { value: 3.5, unit: 'mm', condition: 'less', threshold: 4, thresholdMax: 0 } as SensorState;
    expect(sensorText(s, t)).toBe('3.5 мм (предупреждение при значении меньше 4 мм)');
    expect(sensorText({ ...s, unit: 'kg', condition: 'outside', threshold: 1, thresholdMax: 2 }, t)).toBe('3.5 кг (допустимо от 1 до 2 кг)');
  });
});
