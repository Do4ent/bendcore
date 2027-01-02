// Panels of the ribbon group "Эскиз целиком" (docs/modeling/SKETCH_EDIT_TOOLS.md, E4.5 and E4.6): the repair of the sketch and
// the modification of the whole sketch by numbers. The panels only collect the input; SketchEditor runs the kernel tools.

import React, { useState } from 'react';
import type { SketchRepairReport } from '../../../wasm/bendcore_modeling_api.mjs';
import type { Translate } from '../../app/i18n';
import { formatValue } from './dimensionLayout';
import { checkIssueOfKind } from './sketchCheck';
import type { CheckIssue } from './sketchCheck';
import { DEFAULT_MODIFY_FIELDS } from './sketchWhole';
import type { ModifyFields, RepairInput } from './sketchWhole';

interface RepairPanelProps {
  t: Translate;
  /** the report of the last repair (null: none yet) */
  report: SketchRepairReport | null;
  onRun(input: RepairInput): void;
  onShow(issue: CheckIssue): void;
  onClose(): void;
}

export function RepairPanel({ t, report, onRun, onShow, onClose }: RepairPanelProps) {
  const [tolerance, setTolerance] = useState('');
  const [dropDegenerate, setDropDegenerate] = useState(true);
  const [mergeDuplicates, setMergeDuplicates] = useState(true);
  const [closeGaps, setCloseGaps] = useState(true);
  return (
    <fieldset className="pm-group sk-tools" data-testid="sketch-repair-panel">
      <legend>{t('sketch.repair.title')}</legend>
      <p>{t('sketch.repair.hint')}</p>
      <label className="sk-check">
        <input type="checkbox" checked={dropDegenerate} data-testid="sketch-repair-degenerate" onChange={(e) => setDropDegenerate(e.target.checked)} />
        {t('sketch.repair.degenerate')}
      </label>
      <label className="sk-check">
        <input type="checkbox" checked={mergeDuplicates} data-testid="sketch-repair-duplicates" onChange={(e) => setMergeDuplicates(e.target.checked)} />
        {t('sketch.repair.duplicates')}
      </label>
      <label className="sk-check">
        <input type="checkbox" checked={closeGaps} data-testid="sketch-repair-gaps" onChange={(e) => setCloseGaps(e.target.checked)} />
        {t('sketch.repair.gaps')}
      </label>
      <label className="sk-param">
        <span>{t('sketch.repair.tolerance')}</span>
        <input value={tolerance} data-testid="sketch-repair-tolerance" onChange={(e) => setTolerance(e.target.value)} />
      </label>
      <button type="button" data-testid="sketch-repair-run" onClick={() => onRun({ tolerance, dropDegenerate, mergeDuplicates, closeGaps })}>
        {t('sketch.repair.run')}
      </button>
      {report && (
        <div
          data-testid="sketch-repair-result"
          data-degenerate={report.degenerate}
          data-merged={report.merged}
          data-closed={report.closed}
          data-remaining={report.remaining.length}
        >
          <p>
            {t(report.degenerate + report.merged + report.closed === 0 ? 'sketch.repair.clean' : 'sketch.repair.done', {
              d: report.degenerate,
              m: report.merged,
              c: report.closed,
              tol: formatValue(report.tolerance),
              r: report.remaining.length,
            })}
          </p>
          {report.remaining.length > 0 && (
            <>
              <p>{t('sketch.repair.remaining', { count: report.remaining.length })}</p>
              <ul className="sk-constraints" data-testid="sketch-repair-remaining">
                {report.remaining.map((r, k) => {
                  const issue = checkIssueOfKind(r.kind, r.entities, r.x, r.y);
                  return (
                    <li key={`${r.kind}-${k}`} className="sk-c-conflict" data-testid={`sketch-repair-issue-${k + 1}`} data-code={issue.code}>
                      <span>
                        {t(`sketch.check.issue.${issue.code}`, {
                          entities: issue.entities.join(', '),
                          detail: issue.detail,
                          at: `(${formatValue(r.x)}; ${formatValue(r.y)})`,
                        })}
                      </span>
                      <button type="button" data-testid={`sketch-repair-show-${k + 1}`} onClick={() => onShow(issue)}>
                        {t('sketch.check.show')}
                      </button>
                    </li>
                  );
                })}
              </ul>
            </>
          )}
          {report.notes.length > 0 && (
            <>
              <p>{t('sketch.repair.notes')}</p>
              <ul data-testid="sketch-repair-notes">
                {report.notes.map((n, k) => (
                  <li key={k}>{n}</li>
                ))}
              </ul>
            </>
          )}
        </div>
      )}
      <button type="button" data-testid="sketch-repair-close" onClick={onClose}>
        {t('sketch.repair.close')}
      </button>
    </fieldset>
  );
}

interface ModifyPanelProps {
  t: Translate;
  onApply(fields: ModifyFields): void;
  onClose(): void;
}

export function ModifyPanel({ t, onApply, onClose }: ModifyPanelProps) {
  const [f, setF] = useState<ModifyFields>(DEFAULT_MODIFY_FIELDS);
  const field = (key: 'dx' | 'dy' | 'angle' | 'factor' | 'cx' | 'cy') => (
    <label className="sk-param">
      <span>{t(`sketch.modify.${key}`)}</span>
      <input value={f[key]} data-testid={`sketch-modify-${key}`} onChange={(e) => setF({ ...f, [key]: e.target.value })} />
    </label>
  );
  return (
    <fieldset className="pm-group sk-tools" data-testid="sketch-modify-panel">
      <legend>{t('sketch.modify.title')}</legend>
      <p>{t('sketch.modify.hint')}</p>
      {field('factor')}
      {field('angle')}
      <label className="sk-param">
        <span>{t('sketch.modify.center')}</span>
        <select value={f.center} data-testid="sketch-modify-center" onChange={(e) => setF({ ...f, center: e.target.value as ModifyFields['center'] })}>
          {(['origin', 'point', 'values'] as const).map((c) => (
            <option key={c} value={c}>
              {t(`sketch.modify.center.${c}`)}
            </option>
          ))}
        </select>
      </label>
      {f.center === 'values' && (
        <>
          {field('cx')}
          {field('cy')}
        </>
      )}
      {field('dx')}
      {field('dy')}
      <label className="sk-check">
        <input type="checkbox" checked={f.keep} data-testid="sketch-modify-keep" onChange={(e) => setF({ ...f, keep: e.target.checked })} />
        {t('sketch.modify.keep')}
      </label>
      <button type="button" data-testid="sketch-modify-apply" onClick={() => onApply(f)}>
        {t('sketch.modify.apply')}
      </button>
      <button type="button" data-testid="sketch-modify-close" onClick={onClose}>
        {t('sketch.modify.close')}
      </button>
    </fieldset>
  );
}
