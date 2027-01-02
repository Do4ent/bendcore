// Pure helpers of the command "Кривая по уравнению" (docs/modeling/SKETCH_EQUATION_CURVE.md, E5a): the panel collects the text of
// the fields; these functions check them and build the kernel tool equation-curve. The kernel parses and checks the expressions.

import type { SketchEquationReport, SketchTool } from '../../../wasm/bendcore_modeling_api.mjs';

export type EquationMode = 'cartesian' | 'parametric' | 'polar';

export const EQUATION_MODES: EquationMode[] = ['cartesian', 'parametric', 'polar'];

/** Limits of the kernel (include/bendcore/modeling/sketch_equation.hpp). */
export const EQUATION_MIN_TOLERANCE = 1e-6;
export const EQUATION_MIN_SEGMENTS = 4;
export const EQUATION_MAX_SEGMENTS = 256;
export const EQUATION_TEXT_LIMIT = 512;

export interface EquationInput {
  mode: EquationMode;
  x: string;
  y: string;
  r: string;
  t0: string;
  t1: string;
  /** empty: the kernel default (0.01 mm) */
  tolerance: string;
  /** empty: the kernel default (32) */
  segments: string;
  closed: boolean;
  /** true: points and end tangents are expressions of the document variables the equation uses (E5b); false: numbers */
  link: boolean;
}

export type EquationBuild = { tool: SketchTool } | { error: string; values?: Record<string, string> };

export const defaultEquationInput = (): EquationInput => ({
  mode: 'cartesian',
  x: '10*cos(t)',
  y: 'x^2/20',
  r: 't*pi/180',
  t0: '-10',
  t1: '10',
  tolerance: '0.01',
  segments: '',
  closed: false,
  link: true,
});

/** The range the fields get when the mode changes (a sensible example of the mode). */
export function modeDefaults(mode: EquationMode): Pick<EquationInput, 'x' | 'y' | 'r' | 't0' | 't1'> {
  switch (mode) {
    case 'cartesian':
      return { x: '10*cos(t)', y: 'x^2/20', r: 't*pi/180', t0: '-10', t1: '10' };
    case 'parametric':
      return { x: '10*cos(t)', y: '10*sin(t)', r: 't*pi/180', t0: '0', t1: '360' };
    case 'polar':
      return { x: '10*cos(t)', y: 'x^2/20', r: 't*pi/180', t0: '0', t1: '360' };
  }
}

/** A decimal number typed with a comma or a point; null when the text is not a finite number. */
export function parseNumber(text: string): number | null {
  const trimmed = text.trim().replace(',', '.');
  if (trimmed === '' || !/^[-+]?(\d+\.?\d*|\.\d+)(e[-+]?\d+)?$/i.test(trimmed)) return null;
  const v = Number(trimmed);
  return Number.isFinite(v) ? v : null;
}

/** The tool of the panel; what the kernel would refuse on sight (empty field, a range that is not a number, t1 <= t0, the limits of the tolerance and the segments) is refused here. */
export function buildEquationTool(input: EquationInput): EquationBuild {
  const fields: Record<EquationMode, ('x' | 'y' | 'r')[]> = { cartesian: ['y'], parametric: ['x', 'y'], polar: ['r'] };
  for (const f of fields[input.mode]) {
    const text = input[f].trim();
    if (text === '') return { error: 'sketch.equation.err.empty', values: { f: fieldLabel(input.mode, f) } };
    if (text.length > EQUATION_TEXT_LIMIT) return { error: 'sketch.equation.err.long', values: { f: fieldLabel(input.mode, f), n: String(EQUATION_TEXT_LIMIT) } };
  }
  const t0 = parseNumber(input.t0);
  const t1 = parseNumber(input.t1);
  if (t0 === null || t1 === null) return { error: 'sketch.equation.err.range' };
  if (!(t1 > t0)) return { error: 'sketch.equation.err.order' };
  if (input.mode === 'polar' && t1 - t0 > 3600) return { error: 'sketch.equation.err.angle' };
  const tool: Extract<SketchTool, { name: 'equation-curve' }> = { name: 'equation-curve', mode: input.mode, t0, t1, closed: input.closed };
  if (!input.link) tool.link = false;
  if (input.mode === 'cartesian') tool.y = input.y.trim();
  if (input.mode === 'parametric') {
    tool.x = input.x.trim();
    tool.y = input.y.trim();
  }
  if (input.mode === 'polar') tool.r = input.r.trim();
  if (input.tolerance.trim() !== '') {
    const tolerance = parseNumber(input.tolerance);
    if (tolerance === null || tolerance < EQUATION_MIN_TOLERANCE) return { error: 'sketch.equation.err.tolerance' };
    tool.tolerance = tolerance;
  }
  if (input.segments.trim() !== '') {
    const segments = parseNumber(input.segments);
    if (segments === null || !Number.isInteger(segments) || segments < EQUATION_MIN_SEGMENTS || segments > EQUATION_MAX_SEGMENTS) {
      return { error: 'sketch.equation.err.segments', values: { min: String(EQUATION_MIN_SEGMENTS), max: String(EQUATION_MAX_SEGMENTS) } };
    }
    tool.segments = segments;
  }
  return { tool };
}

/** Name of an expression field in messages: y(x), x(t), y(t), r(t). */
export function fieldLabel(mode: EquationMode, field: 'x' | 'y' | 'r'): string {
  if (field === 'y') return mode === 'cartesian' ? 'y(x)' : 'y(t)';
  return `${field}(t)`;
}

/** Key of the message that reports what was written. */
export function equationReportKey(r: SketchEquationReport): 'sketch.equation.done.curve' | 'sketch.equation.done.line' | 'sketch.equation.done.open' {
  return r.closed === 'curve' ? 'sketch.equation.done.curve' : r.closed === 'line' ? 'sketch.equation.done.line' : 'sketch.equation.done.open';
}
