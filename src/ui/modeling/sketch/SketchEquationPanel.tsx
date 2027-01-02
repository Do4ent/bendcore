// Panel of the command "Кривая по уравнению" (docs/modeling/SKETCH_EQUATION_CURVE.md, E5a, E5b). It only collects the fields; SketchEditor
// runs the kernel tool equation-curve and shows what it wrote.

import React, { useState } from 'react';
import type { SketchEquationReport } from '../../../wasm/bendcore_modeling_api.mjs';
import type { MessageKey, Translate } from '../../app/i18n';
import { formatValue } from './dimensionLayout';
import { EQUATION_MODES, defaultEquationInput, equationReportKey, modeDefaults } from './sketchEquation';
import type { EquationInput, EquationMode } from './sketchEquation';

interface EquationPanelProps {
  t: Translate;
  /** what the last run wrote (null: nothing yet) */
  report: SketchEquationReport | null;
  onRun(input: EquationInput): void;
  onClose(): void;
}

export function reportText(t: Translate, r: SketchEquationReport): string {
  const base = t(equationReportKey(r), { n: r.segments, dev: formatValue(r.deviation), len: formatValue(r.length) });
  return r.linked ? `${base}. ${t('sketch.equation.done.linked', { vars: r.variables.join(', ') })}` : base;
}

export function EquationPanel({ t, report, onRun, onClose }: EquationPanelProps) {
  const [input, setInput] = useState<EquationInput>(defaultEquationInput());
  const set = (patch: Partial<EquationInput>) => setInput((prev) => ({ ...prev, ...patch }));
  const mode = input.mode;
  const field = (id: keyof EquationInput, label: string, testId: string) => (
    <label className="sk-param">
      <span>{label}</span>
      <input value={String(input[id])} data-testid={testId} onChange={(e) => set({ [id]: e.target.value } as Partial<EquationInput>)} />
    </label>
  );
  return (
    <fieldset className="pm-group sk-tools" data-testid="sketch-equation-panel" data-mode={mode}>
      <legend>{t('sketch.equation.title')}</legend>
      <p>{t('sketch.equation.hint')}</p>
      <div className="sk-param" role="radiogroup" aria-label={t('sketch.equation.mode')}>
        {EQUATION_MODES.map((m: EquationMode) => (
          <label key={m} className="sk-check">
            <input
              type="radio"
              name="sketch-equation-mode"
              checked={mode === m}
              data-testid={`sketch-equation-mode-${m}`}
              onChange={() => set({ mode: m, ...modeDefaults(m) })}
            />
            {t(`sketch.equation.mode.${m}` as MessageKey)}
          </label>
        ))}
      </div>
      {mode === 'parametric' && field('x', t('sketch.equation.x'), 'sketch-equation-x')}
      {mode === 'cartesian' && field('y', t('sketch.equation.y.cartesian'), 'sketch-equation-y')}
      {mode === 'parametric' && field('y', t('sketch.equation.y.parametric'), 'sketch-equation-y')}
      {mode === 'polar' && field('r', t('sketch.equation.r'), 'sketch-equation-r')}
      {field('t0', t(`sketch.equation.t0.${mode}` as MessageKey), 'sketch-equation-t0')}
      {field('t1', t(`sketch.equation.t1.${mode}` as MessageKey), 'sketch-equation-t1')}
      {field('tolerance', t('sketch.equation.tolerance'), 'sketch-equation-tolerance')}
      {field('segments', t('sketch.equation.segments'), 'sketch-equation-segments')}
      <label className="sk-check">
        <input type="checkbox" checked={input.closed} data-testid="sketch-equation-closed" onChange={(e) => set({ closed: e.target.checked })} />
        {t('sketch.equation.closed')}
      </label>
      <label className="sk-check">
        <input type="checkbox" checked={input.link} data-testid="sketch-equation-link" onChange={(e) => set({ link: e.target.checked })} />
        {t('sketch.equation.link')}
      </label>
      <button type="button" data-testid="sketch-equation-run" onClick={() => onRun(input)}>
        {t('sketch.equation.run')}
      </button>
      {report && (
        <p
          data-testid="sketch-equation-result"
          data-segments={report.segments}
          data-deviation={report.deviation}
          data-length={report.length}
          data-closed={report.closed}
          data-linked={report.linked}
          data-variables={report.variables.join(',')}
        >
          {reportText(t, report)}
        </p>
      )}
      <button type="button" data-testid="sketch-equation-close" onClick={onClose}>
        {t('sketch.equation.close')}
      </button>
    </fieldset>
  );
}
