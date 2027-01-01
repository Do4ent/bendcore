// Tool of the manual hatching of a section figure (format v9; GOST 2.306): a click inside a figure of a section view sets the angle,
// pitch, shift and material of that figure (it follows the model); "whole view" applies to all figures of the view, "part" to the
// figures of one part, and "no hatching" leaves the figure without hatching (the outline stays).

import React from 'react';
import type { HatchMaterial, ViewInfo } from '../../../wasm/bendcore_drawing_api.mjs';
import { HATCH_MATERIALS } from '../documentSettings';
import type { ToolContext, ToolDef } from './toolTypes';
import type { MessageKey } from '../../app/i18n';

/** Values typed in the panel as the fields of the kernel call (empty field - automatic). */
function sectionHatchOptions(ctx: ToolContext) {
  const { params } = ctx;
  const num = (text: string) => Number(text.replace(',', '.'));
  const options: { angle?: number; spacing?: number; shift?: number; material?: HatchMaterial; hatched?: boolean } = {};
  const angle = num(params.sectionHatchAngle);
  if (params.sectionHatchAngle.trim() !== '' && Number.isFinite(angle)) options.angle = angle;
  const spacing = num(params.sectionHatchSpacing);
  if (params.sectionHatchSpacing.trim() !== '' && Number.isFinite(spacing)) options.spacing = spacing;
  const shift = num(params.sectionHatchShift);
  if (params.sectionHatchShift.trim() !== '' && Number.isFinite(shift)) options.shift = shift;
  if (params.sectionHatchMaterial) options.material = params.sectionHatchMaterial;
  if (params.sectionHatchOff) options.hatched = false;
  return options;
}

// W2-4: a figure of a section belongs to a section view, a half section, a cutaway and a view with local sections.
export function hasSectionFigure(view: Pick<ViewInfo, 'kind' | 'halfSection' | 'cutaway' | 'localSections'>): boolean {
  return view.kind === 'section' || Boolean(view.halfSection) || Boolean(view.cutaway) || (view.localSections?.length ?? 0) > 0;
}

export const sectionHatchTool: ToolDef = {
  id: 'sectionHatch',
  icon: 'section-hatch',
  onSheetClick: (ctx, p, view) => {
    const { t, run, sheetId, params, setMessage } = ctx;
    if (!view) {
      setMessage(t('drawing.pick.clickView'));
      return;
    }
    if (!hasSectionFigure(view)) {
      setMessage(t('drawing.sectionHatch.notSection'));
      return;
    }
    const options = sectionHatchOptions(ctx);
    if (params.sectionHatchTarget === 'view') {
      run(t('drawing.done.sectionHatch'), (d) => d.addSectionHatch(sheetId, view.id, { target: 'view', ...options }));
    } else {
      run(t('drawing.done.sectionHatch'), (d) => d.addSectionHatch(sheetId, view.id, { target: 'seed', at: p, ...options }));
    }
  },
  options: (ctx) => {
    const { t, params, setParams } = ctx;
    return (
      <>
        <label>
          {t('drawing.sectionHatch.target')}{' '}
          <select
            data-testid="section-hatch-target"
            value={params.sectionHatchTarget}
            onChange={(e) => setParams({ sectionHatchTarget: e.target.value as 'seed' | 'view' })}
          >
            <option value="seed">{t('drawing.sectionHatch.target.seed')}</option>
            <option value="view">{t('drawing.sectionHatch.target.view')}</option>
          </select>
        </label>
        <p className="dr-muted">{t(`drawing.help.sectionHatch.${params.sectionHatchTarget}` as MessageKey)}</p>
        <label>
          {t('drawing.hatch.angle')}{' '}
          <input data-testid="section-hatch-angle" value={params.sectionHatchAngle} onChange={(e) => setParams({ sectionHatchAngle: e.target.value })} size={4} />
        </label>
        <label>
          {t('drawing.hatch.spacing')}{' '}
          <input data-testid="section-hatch-spacing" value={params.sectionHatchSpacing} onChange={(e) => setParams({ sectionHatchSpacing: e.target.value })} size={4} />
        </label>
        <label>
          {t('drawing.sectionHatch.shift')}{' '}
          <input data-testid="section-hatch-shift" value={params.sectionHatchShift} onChange={(e) => setParams({ sectionHatchShift: e.target.value })} size={4} />
        </label>
        <label>
          {t('drawing.hatch.material')}{' '}
          <select
            data-testid="section-hatch-material"
            value={params.sectionHatchMaterial}
            onChange={(e) => setParams({ sectionHatchMaterial: e.target.value as typeof params.sectionHatchMaterial })}
          >
            <option value="">{t('drawing.hatchMaterial.auto')}</option>
            {HATCH_MATERIALS.map((m) => (
              <option key={m} value={m}>
                {t(`drawing.hatchMaterial.${m}` as MessageKey)}
              </option>
            ))}
          </select>
        </label>
        <label className="dr-check">
          <input
            type="checkbox"
            data-testid="section-hatch-off"
            checked={params.sectionHatchOff}
            onChange={(e) => setParams({ sectionHatchOff: e.target.checked })}
          />{' '}
          {t('drawing.sectionHatch.off')}
        </label>
      </>
    );
  },
};
