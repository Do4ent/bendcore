/**
 * Data exchange in the interface (docs/ui/DATA_EXCHANGE.md): export formats and their options,
 * file names and media types, import format from a file name, and validation of the export
 * form. The files themselves are written by the kernel modules (exportFile of a part, an
 * assembly or an imported shape); nothing here produces geometry.
 */

import type { ExportFormat, ExportOptions, MassProperties, PmiDimensionSpec } from '../../wasm/bendcore_kernel_api.mjs';

export type { ExportFormat, ExportOptions, MassProperties, PmiDimensionSpec };

export type ImportFormat = 'step' | 'iges';

/** Every format is offered for parts, assemblies and imported models. */
export const EXPORT_FORMATS: ExportFormat[] = ['step', 'iges', 'stl', '3mf', 'glb', 'gltf', 'obj', 'obj-zip'];

export const EXTENSIONS: Record<ExportFormat, string> = {
  step: 'step',
  iges: 'igs',
  stl: 'stl',
  '3mf': '3mf',
  glb: 'glb',
  gltf: 'gltf',
  obj: 'obj',
  'obj-zip': 'zip',
};

export const MEDIA_TYPES: Record<ExportFormat, string> = {
  step: 'model/step',
  iges: 'model/iges',
  stl: 'model/stl',
  '3mf': 'model/3mf',
  glb: 'model/gltf-binary',
  gltf: 'model/gltf+json',
  obj: 'model/obj',
  'obj-zip': 'application/zip',
};

/** Extensions accepted by "Import STEP/IGES" inputs. */
export const IMPORT_ACCEPT = '.step,.stp,.igs,.iges,.STEP,.STP,.IGS,.IGES';

export function importFormatOf(fileName: string): ImportFormat | null {
  if (/\.(step|stp)$/i.test(fileName)) return 'step';
  if (/\.(iges|igs)$/i.test(fileName)) return 'iges';
  return null;
}

/** Name of a document without the bendcore extensions and the path. */
export function baseNameOf(fileName: string): string {
  const leaf = fileName.split(/[\\/]/).pop() ?? fileName;
  const stem = leaf.replace(/(\.bcpart|\.bcasm|\.bcdrw)?\.json$/i, '').replace(/\.(step|stp|iges|igs|stl|3mf|glb|gltf|obj)$/i, '');
  return stem.trim() || 'model';
}

export function exportFileName(baseName: string, format: ExportFormat): string {
  return `${baseNameOf(baseName)}.${EXTENSIONS[format]}`;
}

/** Values of the export form as typed (text fields stay strings until validated). */
export interface ExportForm {
  format: ExportFormat;
  schema: 'AP214' | 'AP242';
  unit: 'mm' | 'm' | 'inch';
  igesMode: 'brep' | 'faces';
  stlFormat: 'binary' | 'ascii';
  linearDeflection: string;
  angularDeflectionDeg: string;
  /** Precision preset of the mesh formats; 'custom' takes the two fields above. */
  precision: PrecisionPreset | 'custom';
  /** OBJ axes. */
  objUp: 'z' | 'y';
  /** The material colour of the part goes to glTF, OBJ (.mtl) and 3MF. */
  colors: boolean;
  /** STEP: write the dimensions and tolerances (PMI, AP242). */
  pmi: boolean;
}

export type PrecisionPreset = 'draft' | 'standard' | 'fine';

/** Deflections of the presets: chordal (mm) and angular (degrees). */
export const PRECISION_PRESETS: Record<PrecisionPreset, { linearDeflection: number; angularDeflectionDeg: number }> = {
  draft: { linearDeflection: 0.2, angularDeflectionDeg: 30 },
  standard: { linearDeflection: 0.05, angularDeflectionDeg: 20 },
  fine: { linearDeflection: 0.01, angularDeflectionDeg: 10 },
};

/** Form values of a preset (the text fields show its numbers). */
export function presetFields(preset: PrecisionPreset): Pick<ExportForm, 'linearDeflection' | 'angularDeflectionDeg'> {
  const p = PRECISION_PRESETS[preset];
  return { linearDeflection: String(p.linearDeflection), angularDeflectionDeg: String(p.angularDeflectionDeg) };
}

export const DEFAULT_EXPORT_FORM: ExportForm = {
  format: 'step',
  schema: 'AP214',
  unit: 'mm',
  igesMode: 'brep',
  stlFormat: 'binary',
  linearDeflection: '0.05',
  angularDeflectionDeg: '20',
  precision: 'standard',
  objUp: 'z',
  colors: true,
  pmi: false,
};

/** Ranges the kernel accepts (src/wasm/exchange_common.hpp, meshOptions). */
export const DEFLECTION_RANGE = { min: 0.0001, max: 100 };
export const ANGLE_RANGE = { min: 0.5, max: 90 };

export type ExportFormError =
  | { field: 'linearDeflection' | 'angularDeflectionDeg'; min: number; max: number }
  | { field: 'pmi'; row: PmiRowError };

export function isMeshFormat(format: ExportFormat): boolean {
  return format === 'stl' || format === '3mf' || format === 'glb' || format === 'gltf' || format === 'obj' || format === 'obj-zip';
}

/** Formats that carry the material colour of the part. */
export function isColorFormat(format: ExportFormat): boolean {
  return format === '3mf' || format === 'glb' || format === 'gltf' || format === 'obj-zip';
}

/** One saved measurement of the part as a candidate dimension of STEP PMI. */
export interface PmiRow {
  id: string;
  label: string;
  /** distance, angle, radius, length (areas are not dimensions and are not offered). */
  type: string;
  value: number;
  include: boolean;
  /** Radius measurement written as a diameter (DIMENSIONAL_SIZE of a hole or a shaft). */
  diameter: boolean;
  /** ISO 286 class ("H7", "k6"); when not empty it replaces upper/lower. */
  toleranceClass: string;
  upper: string;
  lower: string;
}

export type PmiRowError = { id: string; field: 'upper' | 'lower' | 'order' };

/** Rows for the saved measurements that can be dimensions (not dangling, not areas). */
export function pmiRowsOf(measurements: readonly { id: string; label: string; type: string; value: number; dangling: boolean }[]): PmiRow[] {
  return measurements
    .filter((m) => !m.dangling && m.type !== 'area')
    .map((m) => ({ id: m.id, label: m.label || m.id, type: m.type, value: m.value, include: true, diameter: false, toleranceClass: '', upper: '', lower: '' }));
}

function deviation(text: string): number | null {
  const trimmed = text.trim().replace(',', '.');
  if (trimmed === '') return 0;
  const v = Number(trimmed);
  return Number.isFinite(v) ? v : null;
}

/** options.pmi of the rows, or the first row and field that does not parse. */
export function pmiSpec(rows: readonly PmiRow[]): { dimensions: PmiDimensionSpec[] } | { error: PmiRowError } {
  const dimensions: PmiDimensionSpec[] = [];
  for (const row of rows) {
    if (!row.include) continue;
    const spec: PmiDimensionSpec = { id: row.id };
    if (row.type === 'radius' && row.diameter) spec.diameter = true;
    const cls = row.toleranceClass.trim();
    if (cls) {
      spec.class = cls;
    } else if (row.upper.trim() !== '' || row.lower.trim() !== '') {
      const upper = deviation(row.upper);
      const lower = deviation(row.lower);
      if (upper === null) return { error: { id: row.id, field: 'upper' } };
      if (lower === null) return { error: { id: row.id, field: 'lower' } };
      if (upper < lower) return { error: { id: row.id, field: 'order' } };
      spec.upper = upper;
      spec.lower = lower;
    }
    dimensions.push(spec);
  }
  return { dimensions };
}

/** Options for exportFile, or the field that is out of range. */
export function exportOptions(
  form: ExportForm,
  name: string,
  pmiRows: readonly PmiRow[] = [],
): { options: ExportOptions } | { error: ExportFormError } {
  const options: ExportOptions = { name: baseNameOf(name) };
  if (form.format === 'step') {
    // PMI exists in AP242 only: the schema follows the choice.
    options.schema = form.pmi ? 'AP242' : form.schema;
    options.unit = form.unit;
    if (form.pmi) {
      const spec = pmiSpec(pmiRows);
      if ('error' in spec) return { error: { field: 'pmi', row: spec.error } };
      options.pmi = spec;
    }
  } else if (form.format === 'iges') {
    options.igesMode = form.igesMode;
    options.unit = form.unit;
  } else {
    const deflection = Number(form.linearDeflection);
    if (!(deflection >= DEFLECTION_RANGE.min && deflection <= DEFLECTION_RANGE.max)) {
      return { error: { field: 'linearDeflection', ...DEFLECTION_RANGE } };
    }
    const angle = Number(form.angularDeflectionDeg);
    if (!(angle >= ANGLE_RANGE.min && angle <= ANGLE_RANGE.max)) {
      return { error: { field: 'angularDeflectionDeg', ...ANGLE_RANGE } };
    }
    options.linearDeflection = deflection;
    options.angularDeflectionDeg = angle;
    if (form.format === 'stl') options.stlFormat = form.stlFormat;
    if (form.format === 'obj' || form.format === 'obj-zip') options.objUp = form.objUp;
    if (isColorFormat(form.format) && !form.colors) options.colors = false;
  }
  return { options };
}

/** Density typed by the user, kg/m³, or null when it is not a usable number. */
export function parseDensity(text: string): number | null {
  const d = Number(text.replace(',', '.'));
  return Number.isFinite(d) && d > 0 && d <= 30000 ? d : null;
}

/** Diagonal of the inertia tensor at the centre of mass (Ixx, Iyy, Izz), kg·mm². */
export function inertiaDiagonal(p: MassProperties): [number, number, number] {
  return [p.inertiaAtCenter[0][0], p.inertiaAtCenter[1][1], p.inertiaAtCenter[2][2]];
}

/** Products of inertia (Ixy, Ixz, Iyz) in the tensor convention of the kernel (−∫xy dm). */
export function inertiaProducts(p: MassProperties): [number, number, number] {
  return [p.inertiaAtCenter[0][1], p.inertiaAtCenter[0][2], p.inertiaAtCenter[1][2]];
}

/**
 * Downloads the bytes as a file. The object URL is revoked a second later, not at once: Chromium
 * may start the download after click() returns and then names it "download" if the URL is gone.
 */
export function downloadBytes(fileName: string, bytes: Uint8Array, type: string): void {
  const url = URL.createObjectURL(new Blob([bytes as BlobPart], { type }));
  const a = document.createElement('a');
  a.href = url;
  a.download = fileName;
  document.body.appendChild(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}
