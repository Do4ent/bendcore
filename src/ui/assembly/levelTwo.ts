// Pure helpers of the comparison, visualization and sensor panels (docs/assembly/ANALYSIS.md,
// sections 8-10; docs/ui/ASSEMBLY_UI.md): viewport marks, colours, texts and the CSV of the report.
// Tested by src/ui/assembly/__tests__/levelTwo.test.ts.

import type {
  AssemblyComparison,
  ComponentChange,
  PlacedPart,
  SensorState,
  Vec3,
  VisualizationReport,
} from '../../wasm/bendcore_assembly_api.mjs';
import type { Translate } from '../app/i18n';

export type ChangeMark = 'added' | 'moved' | 'changed';

/** Colour 0..1 → 0xRRGGBB. */
export function rgbHex(c: readonly [number, number, number]): number {
  const b = (v: number) => Math.round(Math.min(1, Math.max(0, v)) * 255);
  return (b(c[0]) << 16) | (b(c[1]) << 8) | b(c[2]);
}

/** CSS colour "#rrggbb" of a 0..1 triple. */
export function rgbCss(c: readonly [number, number, number]): string {
  return `#${rgbHex(c).toString(16).padStart(6, '0')}`;
}

const startsWith = (path: readonly number[], prefix: readonly number[]) =>
  prefix.length > 0 && prefix.length <= path.length && prefix.every((id, k) => path[k] === id);

/** The mark of a change: added, moved (a shift or a rotation) or changed (anything else). */
export function changeMark(c: ComponentChange): ChangeMark | null {
  if (c.kind === 'removed') return null;
  if (c.kind === 'added') return 'added';
  return c.moved ? 'moved' : 'changed';
}

/**
 * Marks of the parts of the current assembly that differ from the base: a part belongs to the changed
 * occurrence when its path starts with the path of the occurrence in the current document (a nested
 * change, listed after its parent, overrides the mark of the parent).
 */
export function comparisonMarks(report: AssemblyComparison | null, parts: readonly PlacedPart[]): Record<string, ChangeMark> {
  const out: Record<string, ChangeMark> = {};
  if (!report) return out;
  for (const c of report.changes) {
    const mark = changeMark(c);
    if (!mark) continue;
    for (const p of parts) if (startsWith(p.path, c.pathB)) out[p.path.join('/')] = mark;
  }
  return out;
}

/** Colours of the parts by the visualization report: path key → 0xRRGGBB. */
export function visualizationColors(report: VisualizationReport | null): Record<string, number> {
  const out: Record<string, number> = {};
  if (!report) return out;
  for (const c of report.components) out[c.path.join('/')] = rgbHex(c.color);
  return out;
}

const fix = (v: number, digits = 3) => (Number.isFinite(v) ? Number(v.toFixed(digits)).toString() : String(v));
const vec = (v: Vec3, digits = 3) => v.map((x) => fix(x, digits)).join('; ');

/** One line per difference of a component: the texts of the report list. */
export function describeChange(c: ComponentChange, t: Translate): string[] {
  const out: string[] = [];
  if (c.kind === 'added') {
    out.push(c.definitionKind === 'assembly' ? t('assembly.compare.addedAssembly', { name: c.definitionB, parts: c.parts }) : t('assembly.compare.added', { name: c.definitionB }));
    return out;
  }
  if (c.kind === 'removed') {
    out.push(c.definitionKind === 'assembly' ? t('assembly.compare.removedAssembly', { name: c.definitionA, parts: c.parts }) : t('assembly.compare.removed', { name: c.definitionA }));
    return out;
  }
  if (c.replaced) out.push(t('assembly.compare.replaced', { a: c.definitionA, b: c.definitionB }));
  if (c.geometryChanged) out.push(t('assembly.compare.geometry'));
  if (c.configurationChanged)
    out.push(t('assembly.compare.configuration', { a: c.configurationA || t('assembly.compare.asSaved'), b: c.configurationB || t('assembly.compare.asSaved') }));
  if (c.suppressionChanged) out.push(c.suppressedB ? t('assembly.compare.suppressed') : t('assembly.compare.unsuppressed'));
  if (c.moved) {
    if (c.shiftDistance > 0) out.push(t('assembly.compare.shift', { shift: vec(c.shift), distance: fix(c.shiftDistance) }));
    if (c.angle > 0) out.push(t('assembly.compare.rotation', { angle: fix(c.angle, 4), axis: vec(c.axis, 4) }));
  }
  return out;
}

const csvCell = (s: string | number | boolean) => {
  const text = String(s);
  return /[";\r\n]/.test(text) ? `"${text.replace(/"/g, '""')}"` : text;
};

/** The report as CSV (";" separated, RFC 4180 quoting): one row per changed occurrence. */
export function comparisonCsv(report: AssemblyComparison): string {
  const head = [
    'kind', 'path', 'definition A', 'definition B', 'configuration A', 'configuration B', 'replaced',
    'geometry changed', 'configuration changed', 'suppression changed', 'moved', 'shift X', 'shift Y',
    'shift Z', 'shift distance, mm', 'rotation, deg', 'axis X', 'axis Y', 'axis Z', 'parts',
  ];
  const rows = report.changes.map((c) =>
    [
      c.kind, c.pathName, c.definitionA, c.definitionB, c.configurationA, c.configurationB, c.replaced,
      c.geometryChanged, c.configurationChanged, c.suppressionChanged, c.moved, c.shift[0], c.shift[1],
      c.shift[2], c.shiftDistance, c.angle, c.axis[0], c.axis[1], c.axis[2], c.parts,
    ]
      .map(csvCell)
      .join(';'),
  );
  return `${[head.join(';'), ...rows].join('\r\n')}\r\n`;
}

/** The text of a sensor value with its condition, for the list and the warning. */
export function sensorText(s: SensorState, t: Translate): string {
  const unit = s.unit === 'kg' ? t('assembly.sensors.unitKg') : t('assembly.sensors.unitMm');
  const value = `${fix(s.value, 4)} ${unit}`;
  const limit =
    s.condition === 'less'
      ? t('assembly.sensors.limitLess', { threshold: fix(s.threshold, 4), unit })
      : s.condition === 'greater'
        ? t('assembly.sensors.limitGreater', { threshold: fix(s.threshold, 4), unit })
        : t('assembly.sensors.limitOutside', { min: fix(s.threshold, 4), max: fix(s.thresholdMax, 4), unit });
  return `${value} (${limit})`;
}
