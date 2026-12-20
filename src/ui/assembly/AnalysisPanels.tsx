/**
 * Analysis panels of the assembly page (docs/assembly/ANALYSIS.md, docs/ui/ASSEMBLY_UI.md): mass of
 * the assembly by subassemblies, clearance between components or groups, hole coaxiality. Panels hold
 * only form state; the checks and the thresholds (saved in the file, one undo step each) are
 * AssemblyDocumentHandle calls made by AssemblyApp through the callbacks.
 */

import React, { useEffect, useState } from 'react';
import type {
  AnalysisSettings,
  AssemblyMassProperties,
  ClearanceReport,
  CoaxialityReport,
} from '../../wasm/bendcore_assembly_api.mjs';
import { useI18n } from '../app/i18n';
import { massText } from './labels';

const num = (s: string, fallback: number) => {
  const v = Number(s.trim().replace(',', '.'));
  return Number.isFinite(v) && s.trim() !== '' ? v : fallback;
};

const fixed = (v: number, digits = 3) => (Number.isFinite(v) ? Number(v.toFixed(digits)).toString() : String(v));

/** A number field that commits on blur and Enter; the text follows `value` when it changes. */
export const NumberField: React.FC<{
  label: string;
  value: number;
  min?: number;
  testId: string;
  onCommit: (v: number) => void;
}> = ({ label, value, min = 0, testId, onCommit }) => {
  const [text, setText] = useState(String(value));
  useEffect(() => setText(String(value)), [value]);
  const commit = () => {
    const v = num(text, value);
    if (v < min) {
      setText(String(value));
      return;
    }
    if (v !== value) onCommit(v);
    else setText(String(value));
  };
  return (
    <label className="as-field">
      {label}
      <input
        value={text}
        data-testid={testId}
        onChange={(e) => setText(e.target.value)}
        onBlur={commit}
        onKeyDown={(e) => e.key === 'Enter' && commit()}
      />
    </label>
  );
};

// ------------------------------------------------------------------ mass

export interface MassPanelProps {
  /** Loads the report; called again when `version` changes. */
  load: () => Promise<AssemblyMassProperties>;
  version: unknown;
  /** The total, as in the properties panel (MassSection of the editor). */
  total: React.ReactNode;
  selectedPath: number[] | null;
  onSelect: (path: number[] | null) => void;
}

export const MassPanel: React.FC<MassPanelProps> = ({ load, version, total, selectedPath, onSelect }) => {
  const { t } = useI18n();
  const [report, setReport] = useState<AssemblyMassProperties | null>(null);
  const [error, setError] = useState<string | null>(null);
  useEffect(() => {
    let live = true;
    load().then(
      (r) => {
        if (!live) return;
        setReport(r);
        setError(null);
      },
      (e: unknown) => live && setError(String((e as { message?: string }).message ?? e)),
    );
    return () => {
      live = false;
    };
    // `load` closes over the editor's document; `version` says when to call it again.
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [version]);
  const key = (p: number[]) => p.join('/');
  return (
    <div className="as-panel as-wide" data-testid="mass-panel">
      <h2>{t('assembly.mass.title')}</h2>
      {total}
      {error && (
        <p className="as-error" role="alert" data-testid="mass-panel-error">
          {error}
        </p>
      )}
      {report && !report.complete && (
        <p className="as-hint" data-testid="mass-incomplete">
          {t('assembly.mass.incomplete', { list: report.partsWithoutDensity.join(', ') })}
        </p>
      )}
      {report && report.nodes.length > 0 && (
        <>
          <h3>{t('assembly.mass.nodes')}</h3>
          <table className="as-bom" data-testid="mass-nodes">
            <thead>
              <tr>
                <th>{t('assembly.mass.colName')}</th>
                <th>{t('assembly.mass.colParts')}</th>
                <th>{t('assembly.mass.colMass')}</th>
                <th>{t('assembly.mass.colCenter')}</th>
              </tr>
            </thead>
            <tbody>
              {report.nodes.map((n, i) => (
                <tr
                  key={key(n.path)}
                  className={`${n.kind === 'assembly' ? 'as-assembly-row' : ''} ${selectedPath && key(selectedPath) === key(n.path) ? 'as-selected' : ''}`}
                  data-testid={`mass-node-${i}`}
                  data-path={key(n.path)}
                  data-mass={n.mass ? n.mass.mass : ''}
                  onClick={() => onSelect(selectedPath && key(selectedPath) === key(n.path) ? null : n.path)}
                >
                  <td style={{ paddingLeft: `${0.5 + n.level * 1.1}em` }}>
                    {n.pathName.split('/').pop()}
                    {n.overridden && <span className="as-badge"> {t('assembly.mass.purchased')}</span>}
                  </td>
                  <td>{n.parts}</td>
                  <td>{n.mass ? massText(n.mass.mass) : '—'}</td>
                  <td>{n.mass ? n.mass.centerOfMass.map((x) => fixed(x, 2)).join('; ') : '—'}</td>
                </tr>
              ))}
            </tbody>
          </table>
        </>
      )}
      {report && report.nodes.length === 0 && <p className="as-hint">{t('assembly.mass.empty')}</p>}
    </div>
  );
};

// ------------------------------------------------------------------ clearance

export interface ClearancePanelProps {
  settings: AnalysisSettings;
  report: ClearanceReport | null;
  /** 'parts': every part is a body; 'groups': every top-level occurrence is a group. */
  bodies: 'parts' | 'groups';
  showContacts: boolean;
  selectedPair: number | null;
  onBodies: (mode: 'parts' | 'groups') => void;
  onShowContacts: (show: boolean) => void;
  onThreshold: (mm: number) => void;
  onCheck: () => void;
  onSelectPair: (index: number | null) => void;
}

export const ClearancePanel: React.FC<ClearancePanelProps> = ({
  settings,
  report,
  bodies,
  showContacts,
  selectedPair,
  onBodies,
  onShowContacts,
  onThreshold,
  onCheck,
  onSelectPair,
}) => {
  const { t } = useI18n();
  const pairs = report ? report.pairs.map((p, i) => ({ ...p, i })).filter((p) => showContacts || p.kind === 'violation') : [];
  return (
    <div className="as-panel" data-testid="clearance-panel">
      <h2>{t('assembly.clearance.title')}</h2>
      <NumberField label={t('assembly.clearance.threshold')} value={settings.clearanceThreshold} testId="clearance-threshold" onCommit={onThreshold} />
      <div className="as-types">
        <label>
          <input type="radio" checked={bodies === 'parts'} onChange={() => onBodies('parts')} data-testid="clearance-bodies-parts" />
          {t('assembly.clearance.bodiesParts')}
        </label>
        <label>
          <input type="radio" checked={bodies === 'groups'} onChange={() => onBodies('groups')} data-testid="clearance-bodies-groups" />
          {t('assembly.clearance.bodiesGroups')}
        </label>
      </div>
      <label className="as-field">
        <input type="checkbox" checked={showContacts} onChange={(e) => onShowContacts(e.target.checked)} data-testid="clearance-contacts" />
        {t('assembly.clearance.contacts')}
      </label>
      <button type="button" className="as-primary" onClick={onCheck} data-testid="clearance-check">
        {t('assembly.clearance.check')}
      </button>
      {report && (
        <p data-testid="clearance-summary">
          {t('assembly.clearance.summary', {
            violations: report.violations,
            contacts: report.contacts,
            pairs: report.totalPairs,
            candidates: report.candidatePairs,
            minimum: report.minimum === null ? '—' : fixed(report.minimum, 4),
          })}
        </p>
      )}
      <ul className="as-list">
        {pairs.map((p) => (
          <li
            key={p.i}
            className={`as-row ${p.kind === 'violation' ? 'as-interference' : 'as-touching'} ${selectedPair === p.i ? 'as-selected' : ''}`}
            onClick={() => onSelectPair(selectedPair === p.i ? null : p.i)}
            data-testid={`clearance-pair-${p.i}`}
            data-distance={p.distance}
          >
            <span className="as-name">
              {report!.bodies[p.a].name} ↔ {report!.bodies[p.b].name}
            </span>
            <span className="as-status">{p.kind === 'violation' ? t('assembly.clearance.distance', { distance: fixed(p.distance, 4) }) : t('assembly.clearance.contact')}</span>
          </li>
        ))}
      </ul>
    </div>
  );
};

// ------------------------------------------------------------------ coaxiality

export interface CoaxialityPanelProps {
  settings: AnalysisSettings;
  report: CoaxialityReport | null;
  onlyDeviations: boolean;
  selectedPair: number | null;
  onOnlyDeviations: (only: boolean) => void;
  onSettings: (changes: Partial<AnalysisSettings>) => void;
  onCheck: () => void;
  onSelectPair: (index: number | null) => void;
}

export const CoaxialityPanel: React.FC<CoaxialityPanelProps> = ({
  settings,
  report,
  onlyDeviations,
  selectedPair,
  onOnlyDeviations,
  onSettings,
  onCheck,
  onSelectPair,
}) => {
  const { t } = useI18n();
  const pairs = report ? report.pairs.map((p, i) => ({ ...p, i })).filter((p) => !onlyDeviations || !p.ok) : [];
  return (
    <div className="as-panel" data-testid="coaxiality-panel">
      <h2>{t('assembly.coaxiality.title')}</h2>
      <NumberField label={t('assembly.coaxiality.tolerance')} value={settings.coaxialityTolerance} testId="coaxiality-tolerance" onCommit={(v) => onSettings({ coaxialityTolerance: v })} />
      <NumberField label={t('assembly.coaxiality.angle')} value={settings.coaxialityAngle} testId="coaxiality-angle" onCommit={(v) => onSettings({ coaxialityAngle: v })} />
      <NumberField label={t('assembly.coaxiality.diameter')} value={settings.diameterTolerance} testId="coaxiality-diameter" onCommit={(v) => onSettings({ diameterTolerance: v })} />
      <label className="as-field">
        <input type="checkbox" checked={onlyDeviations} onChange={(e) => onOnlyDeviations(e.target.checked)} data-testid="coaxiality-only" />
        {t('assembly.coaxiality.only')}
      </label>
      <button type="button" className="as-primary" onClick={onCheck} data-testid="coaxiality-check">
        {t('assembly.coaxiality.check')}
      </button>
      {report && (
        <p data-testid="coaxiality-summary">{t('assembly.coaxiality.summary', { deviations: report.deviations, pairs: report.pairs.length })}</p>
      )}
      <ul className="as-list">
        {pairs.map((p) => {
          const flags: string[] = [];
          if (p.offsetExceeded) flags.push(t('assembly.coaxiality.offset', { offset: fixed(p.offset, 4) }));
          if (p.angleExceeded) flags.push(t('assembly.coaxiality.tilt', { angle: fixed(p.angle, 3) }));
          if (p.diameterDiffers) flags.push(t('assembly.coaxiality.diameters', { a: fixed(p.diameterA, 3), b: fixed(p.diameterB, 3) }));
          return (
            <li
              key={p.i}
              className={`as-row ${p.ok ? 'as-touching' : 'as-interference'} ${selectedPair === p.i ? 'as-selected' : ''}`}
              onClick={() => onSelectPair(selectedPair === p.i ? null : p.i)}
              data-testid={`coaxiality-pair-${p.i}`}
              data-offset={p.offset}
              data-ok={p.ok}
            >
              <span className="as-name">
                {report!.holes[p.a].pathName} ↔ {report!.holes[p.b].pathName}
              </span>
              <span className="as-status">{p.ok ? t('assembly.coaxiality.ok', { offset: fixed(p.offset, 4) }) : flags.join('; ')}</span>
            </li>
          );
        })}
      </ul>
    </div>
  );
};
