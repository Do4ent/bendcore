// Tools of the marks on a picked edge: roughness, form tolerance, datum.

import React from 'react';
import { CHARACTERISTICS } from '../labels';
import type { GeometricCharacteristic } from '../../../wasm/bendcore_drawing_api.mjs';
import type { ToolDef } from './toolTypes';

export const roughnessTool: ToolDef = {
  id: 'roughness',
  icon: 'roughness',
  createFromPicks: ({ t, run, sheetId, params }, state) => {
    const { rough } = params;
    run(t('drawing.done.roughness'), (d) =>
      d.addRoughness(sheetId, state.picks[0].view, state.picks[0].index, {
        method: rough.method as 'materialRemoval',
        parameter: rough.parameter,
        value: rough.value,
      }),
    );
  },
  options: ({ t, params, setParams }) => {
    const rough = params.rough;
    return (
      <>
        <select value={rough.method} onChange={(e) => setParams({ rough: { ...rough, method: e.target.value } })}>
          <option value="materialRemoval">{t('drawing.rough.materialRemoval')}</option>
          <option value="noMaterialRemoval">{t('drawing.rough.noMaterialRemoval')}</option>
          <option value="unspecified">{t('drawing.rough.unspecified')}</option>
        </select>
        <div className="dr-row">
          <input value={rough.parameter} onChange={(e) => setParams({ rough: { ...rough, parameter: e.target.value } })} size={4} />
          <input value={rough.value} onChange={(e) => setParams({ rough: { ...rough, value: e.target.value } })} size={6} />
        </div>
        <p className="dr-muted">{t('drawing.help.straight')}</p>
      </>
    );
  },
};

export const toleranceTool: ToolDef = {
  id: 'tolerance',
  icon: 'form-tolerance',
  createFromPicks: ({ t, run, sheetId, params }, state) => {
    const { tol } = params;
    const datums = tol.datums.split(/[\s,;]+/).filter(Boolean);
    run(t('drawing.done.tolerance'), (d) =>
      d.addTolerance(sheetId, state.picks[0].view, state.picks[0].index, { characteristic: tol.characteristic, tolerance: tol.tolerance, datums }),
    );
  },
  options: ({ t, params, setParams }) => {
    const tol = params.tol;
    return (
      <>
        <select value={tol.characteristic} onChange={(e) => setParams({ tol: { ...tol, characteristic: e.target.value as GeometricCharacteristic } })}>
          {CHARACTERISTICS.map(([c]) => (
            <option key={c} value={c}>{t(`drawing.char.${c}`)}</option>
          ))}
        </select>
        <label>
          {t('drawing.toleranceValue')} <input value={tol.tolerance} onChange={(e) => setParams({ tol: { ...tol, tolerance: e.target.value } })} size={6} />
        </label>
        <label>
          {t('drawing.datums')} <input value={tol.datums} onChange={(e) => setParams({ tol: { ...tol, datums: e.target.value } })} size={6} />
        </label>
        <p className="dr-muted">{t('drawing.help.straight')}</p>
      </>
    );
  },
};

export const datumTool: ToolDef = {
  id: 'datum',
  icon: 'datum',
  createFromPicks: ({ t, run, sheetId, params }, state) => {
    run(t('drawing.done.datum'), (d) => d.addDatum(sheetId, state.picks[0].view, state.picks[0].index, params.datumLetter));
  },
  options: ({ t, params, setParams }) => (
    <label>
      {t('drawing.datumLetter')} <input value={params.datumLetter} onChange={(e) => setParams({ datumLetter: e.target.value })} size={3} />
    </label>
  ),
};
