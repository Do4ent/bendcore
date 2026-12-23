/** Pure logic of the panel "Generators" (docs/assembly/GENERATORS.md): the form of the parameters and the diagrams. */

import type { GeneratorField } from '../../wasm/bendcore_assembly_api.mjs';

export type GeneratorForm = Record<string, string>;

export function defaultForm(fields: readonly GeneratorField[]): GeneratorForm {
  return Object.fromEntries(fields.map((f) => [f.key, String(f.default)]));
}

/** Form of the stored parameters (JSON text); missing fields keep the defaults. */
export function formFromParams(fields: readonly GeneratorField[], params: string): GeneratorForm {
  const stored = JSON.parse(params) as Record<string, unknown>;
  const form = defaultForm(fields);
  for (const f of fields) if (f.key in stored) form[f.key] = String(stored[f.key]);
  return form;
}

/** JSON text of the parameters, or the field whose number cannot be read. A decimal comma is accepted. */
export function paramsFromForm(fields: readonly GeneratorField[], form: GeneratorForm): { params: string } | { invalid: GeneratorField } {
  const out: Record<string, number | string> = {};
  for (const f of fields) {
    const text = form[f.key] ?? String(f.default);
    if (f.type !== 'number') {
      out[f.key] = text;
      continue;
    }
    const value = Number(text.trim().replace(',', '.'));
    if (text.trim() === '' || !Number.isFinite(value)) return { invalid: f };
    out[f.key] = value;
  }
  return { params: JSON.stringify(out) };
}

export function formatReportValue(value: number | null, text: string): string {
  if (value === null) return text || '—';
  return String(Number(value.toPrecision(6)));
}

/** SVG polyline points of a diagram in a width x height box; the zero line is at `zero`. */
export function diagramPoints(x: readonly number[], y: readonly number[], width: number, height: number): { points: string; zero: number; max: number } {
  const x0 = x[0] ?? 0;
  const span = (x[x.length - 1] ?? 0) - x0 || 1;
  const low = Math.min(0, ...y);
  const high = Math.max(0, ...y);
  const range = high - low || 1;
  const py = (v: number) => height - ((v - low) / range) * height;
  const points = x.map((v, i) => `${(((v - x0) / span) * width).toFixed(1)},${py(y[i] ?? 0).toFixed(1)}`).join(' ');
  return { points, zero: py(0), max: Math.max(Math.abs(low), Math.abs(high)) };
}
