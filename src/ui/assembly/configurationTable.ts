/**
 * Edits of the assembly configuration table (docs/ui/ASSEMBLY_UI.md, "Исполнения сборки"). The
 * page sends whole tables to the document (setConfigurationTable: one undo step, checked by the
 * kernel); these pure functions build the next table. Row and column edits are those of the part
 * configuration table (../modeling/configurationTable).
 */

import type {
  AssemblyConfigurationColumn,
  AssemblyFeatureInfo,
  AssemblyConfigurationTable,
  AssemblyConfigurationTableInfo,
  AssemblyState,
} from '../../wasm/bendcore_assembly_api.mjs';
import { editRow, removeColumn, removeRow } from '../modeling/configurationTable';
import type { RowTable } from '../modeling/configurationTable';

export { addRow, editRow, nextDesignation, removeColumn, removeRow } from '../modeling/configurationTable';

export type AssemblyTableInput = RowTable<AssemblyConfigurationColumn> & AssemblyConfigurationTable & { active: string };

const columnInput = (c: AssemblyConfigurationColumn): AssemblyConfigurationColumn =>
  c.kind === 'featureParameter' ? { kind: c.kind, target: c.target, parameter: c.parameter ?? '' } : { kind: c.kind, target: c.target };

/** Table as sent to setConfigurationTable (no derived fields). */
export function assemblyTableInput(t: AssemblyConfigurationTableInfo): AssemblyTableInput {
  return {
    columns: t.columns.map(columnInput),
    rows: t.rows.map((r) => ({ designation: r.designation, name: r.name, cells: [...r.cells] })),
    active: t.active,
  };
}

const COLUMN_KINDS = new Set(['suppression', 'configuration', 'mateValue', 'fixed', 'placement', 'color', 'patternCount', 'featureSuppression', 'featureParameter']);

/** Key of a column in a <select>: "suppression:3", "mateValue:7", "featureParameter:1:depth". */
export const assemblyColumnKey = (c: AssemblyConfigurationColumn): string =>
  c.kind === 'featureParameter' ? `${c.kind}:${c.target}:${c.parameter}` : `${c.kind}:${c.target}`;

export function assemblyColumnFromKey(key: string): AssemblyConfigurationColumn | null {
  const i = key.indexOf(':');
  if (i < 0) return null;
  const kind = key.slice(0, i);
  const rest = key.slice(i + 1).split(':');
  const target = Number(rest[0]);
  if (!COLUMN_KINDS.has(kind) || rest.length !== (kind === 'featureParameter' ? 2 : 1)) return null;
  if (!Number.isInteger(target) || target < 0) return null;
  return columnInput({ kind: kind as AssemblyConfigurationColumn['kind'], target, parameter: rest[1] });
}

/** Number of a feature id "AsmFeature007" (the target of its columns); null for another id. */
export function featureNumber(id: string): number | null {
  const m = /^AsmFeature(\d{1,9})$/.exec(id);
  return m ? Number(m[1]) : null;
}

/** Numeric parameters of a feature that a column can set (the list of the assembly module). */
export function featureParameters(f: AssemblyFeatureInfo): string[] {
  if (f.kind === 'fillet') return ['radius'];
  if (f.kind === 'chamfer') return ['distance'];
  const out = ['depth', 'u', 'v'];
  if (f.kind === 'cut') {
    if (f.profile === 'rectangle') return ['width', 'height', ...out];
    return f.profile === 'circle' ? ['width', ...out] : out;
  }
  const head = f.holeType === 'counterbore' ? ['headDiameter', 'headDepth'] : f.holeType === 'countersink' ? ['headDiameter', 'headAngle'] : [];
  return ['diameter', ...head, ...out];
}

/** Patterns that have an instance count a configuration can set. */
const COUNTED_PATTERNS = new Set(['Linear', 'Circular', 'Curve', 'Chain']);

/** Mate types with a value a configuration can set (distance mm, angle degrees, gear ratio). */
const VALUE_MATES = new Set(['distance', 'angle', 'gear']);

/**
 * Columns the user may still add: inclusion of every top-level component that is not a pattern
 * instance, the configuration of components whose part or subassembly document has
 * configurations, the value of distance/angle/gear mates.
 */
export function availableAssemblyColumns(t: AssemblyTableInput, state: AssemblyState): AssemblyConfigurationColumn[] {
  const has = (c: AssemblyConfigurationColumn) => t.columns.some((x) => assemblyColumnKey(x) === assemblyColumnKey(c));
  const out: AssemblyConfigurationColumn[] = [];
  for (const o of state.occurrences) {
    if (o.pattern !== null) continue;
    const c: AssemblyConfigurationColumn = { kind: 'suppression', target: o.id };
    if (!has(c)) out.push(c);
  }
  for (const o of state.occurrences) {
    if (o.pattern !== null) continue;
    const d = state.definitions.find((x) => x.id === o.definition);
    if (!d || d.configurations.length === 0) continue;
    const c: AssemblyConfigurationColumn = { kind: 'configuration', target: o.id };
    if (!has(c)) out.push(c);
  }
  for (const m of state.mates) {
    if (!VALUE_MATES.has(m.type)) continue;
    const c: AssemblyConfigurationColumn = { kind: 'mateValue', target: m.id };
    if (!has(c)) out.push(c);
  }
  // Level 2: fixation and position of the top-level components, colour of any component (formats v20).
  for (const o of state.occurrences) {
    if (o.pattern !== null) continue;
    for (const kind of ['fixed', 'placement', 'color'] as const) {
      const c: AssemblyConfigurationColumn = { kind, target: o.id };
      if (!has(c)) out.push(c);
    }
  }
  for (const p of state.patterns ?? []) {
    if (!COUNTED_PATTERNS.has(p.kind)) continue;
    const c: AssemblyConfigurationColumn = { kind: 'patternCount', target: p.id };
    if (!has(c)) out.push(c);
  }
  for (const f of state.assemblyFeatures ?? []) {
    const target = featureNumber(f.id);
    if (target === null) continue;
    const columns: AssemblyConfigurationColumn[] = [
      { kind: 'featureSuppression', target },
      ...featureParameters(f).map((parameter) => ({ kind: 'featureParameter' as const, target, parameter })),
    ];
    for (const c of columns) if (!has(c)) out.push(c);
  }
  return out;
}

/** Adds a column; its cells are empty (base value) in every row. */
export function addColumn(t: AssemblyTableInput, column: AssemblyConfigurationColumn): AssemblyTableInput {
  return {
    ...t,
    columns: [...t.columns, columnInput(column)],
    rows: t.rows.map((r) => ({ ...r, cells: [...r.cells, ''] })),
  };
}

/** Sets one cell. */
export function setCell(t: AssemblyTableInput, row: number, column: number, value: string): AssemblyTableInput {
  return {
    ...t,
    rows: t.rows.map((r, i) => (i === row ? { ...r, cells: r.cells.map((c, k) => (k === column ? value : c)) } : { ...r, cells: [...r.cells] })),
  };
}

/**
 * An edit of the table. The page applies it to the table of the document at the moment the change
 * runs, not to the one it was made from, so two quick edits keep each other: rows are addressed by
 * designation and columns by key, an edit of a row or column that no longer exists changes nothing.
 */
export type AssemblyTableEdit = (t: AssemblyTableInput) => AssemblyTableInput;

const rowOf = (t: AssemblyTableInput, designation: string): number => t.rows.findIndex((r) => r.designation === designation);
const columnOf = (t: AssemblyTableInput, key: string): number => t.columns.findIndex((c) => assemblyColumnKey(c) === key);

export function editRowOf(t: AssemblyTableInput, designation: string, field: 'designation' | 'name', value: string): AssemblyTableInput {
  const i = rowOf(t, designation);
  return i < 0 ? t : editRow(t, i, field, value);
}

export function removeRowOf(t: AssemblyTableInput, designation: string): AssemblyTableInput {
  const i = rowOf(t, designation);
  return i < 0 ? t : removeRow(t, i);
}

export function removeColumnOf(t: AssemblyTableInput, key: string): AssemblyTableInput {
  const k = columnOf(t, key);
  return k < 0 ? t : removeColumn(t, k);
}

export function setCellOf(t: AssemblyTableInput, designation: string, key: string, value: string): AssemblyTableInput {
  const i = rowOf(t, designation);
  const k = columnOf(t, key);
  return i < 0 || k < 0 ? t : setCell(t, i, k, value);
}

/** addColumn that leaves the table unchanged when the column is already there. */
export function addColumnOnce(t: AssemblyTableInput, column: AssemblyConfigurationColumn): AssemblyTableInput {
  return columnOf(t, assemblyColumnKey(column)) < 0 ? addColumn(t, column) : t;
}
