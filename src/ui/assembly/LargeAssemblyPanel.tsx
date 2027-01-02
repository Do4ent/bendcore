/**
 * Panel "Большие сборки" of the assembly page (docs/ui/ASSEMBLY_UI.md,
 * docs/assembly/LARGE_ASSEMBLIES.md): lightweight mode, geometry cache with levels of detail,
 * representations with excluded parts, shrinkwrap envelope and the supplier STEP export.
 */

import React, { useState } from 'react';
import type { AssemblyState, Exclusion, SimplifyRules } from '../../wasm/bendcore_assembly_api.mjs';
import { useI18n } from '../app/i18n';

export interface LargeAssemblyPanelProps {
  state: AssemblyState;
  /** Top-level id of the selected component; null — none. */
  selected: number | null;
  disabled: boolean;
  /** Write and use the geometry cache with levels of detail. */
  cache: boolean;
  onCache(on: boolean): void;
  /** Parts hidden by the previewed rules; null — no preview. */
  excluded: Exclusion[] | null;
  onPreview(rules: SimplifyRules | null): void;
  onResolveAll(): void;
  onSaveRepresentation(name: string, rules: SimplifyRules): void;
  onRemoveRepresentation(id: number): void;
  onShrinkwrap(occurrence: number, rules: SimplifyRules, minFeature: number): void;
  onExportSupplier(rules: SimplifyRules, minFeature: number): void;
  /** Reads the file of a changed part again (renews its geometry cache). */
  onReloadPart(definition: number): void;
  /** Wraps the source of a stale envelope again. */
  onUpdateShell(definition: number): void;
}

export const LargeAssemblyPanel: React.FC<LargeAssemblyPanelProps> = (props) => {
  const { t } = useI18n();
  const { state, selected, disabled, cache, excluded } = props;
  const [name, setName] = useState('');
  const [minSize, setMinSize] = useState('0');
  const [fasteners, setFasteners] = useState(false);
  const [internal, setInternal] = useState(false);
  const [minFeature, setMinFeature] = useState('0');
  const size = Number(minSize);
  const feature = Number(minFeature);
  const valid = Number.isFinite(size) && size >= 0 && Number.isFinite(feature) && feature >= 0;
  const rules: SimplifyRules = { minSize: size, fasteners, internal };
  const apply = (r: SimplifyRules) => {
    setMinSize(String(r.minSize ?? 0));
    setFasteners(!!r.fasteners);
    setInternal(!!r.internal);
    props.onPreview(r);
  };
  const count = (reason: Exclusion['reason']) => excluded?.filter((e) => e.reason === reason).length ?? 0;
  // Part files that changed since the document was saved or opened (compared by the hash of the text, no B-rep parsed).
  const changedParts = state.externalChanges.filter((c) => c.kind === 'part' && (c.state === 'Changed' || c.state === 'Conflict'));
  return (
    <div className="as-panel" data-testid="large-panel">
      <h2>{t('assembly.large.title')}</h2>
      <p className="as-hint">{t('assembly.large.hint')}</p>
      <p data-testid="large-pending" data-count={state.pendingGeometry}>
        {state.pendingGeometry > 0 ? t('assembly.large.pending', { n: state.pendingGeometry }) : t('assembly.large.resolved')}
      </p>
      <button type="button" data-testid="large-resolve" disabled={disabled || state.pendingGeometry === 0} onClick={props.onResolveAll}>
        {t('assembly.large.resolve')}
      </button>
      <label className="as-row">
        <input type="checkbox" data-testid="large-cache" checked={cache} disabled={disabled} onChange={(e) => props.onCache(e.target.checked)} />
        {t('assembly.large.cache')}
      </label>

      <h3>{t('assembly.large.partFiles')}</h3>
      <ul className="as-list" data-testid="large-part-files" data-count={changedParts.length}>
        {changedParts.length === 0 && <li className="as-hint">{t('assembly.large.partFilesNone')}</li>}
        {changedParts.map((c) => (
          <li className="as-row" key={c.definition} data-testid={`large-part-change-${c.definition}`} data-state={c.state}>
            <span className="as-name">{t(c.state === 'Conflict' ? 'assembly.large.partConflict' : 'assembly.large.partChanged', { name: c.name, source: c.source })}</span>
            <button type="button" data-testid={`large-part-reload-${c.definition}`} disabled={disabled} onClick={() => props.onReloadPart(c.definition)}>
              {t('assembly.large.updateCache')}
            </button>
          </li>
        ))}
      </ul>

      <h3>{t('assembly.large.representation')}</h3>
      <label className="as-row">
        {t('assembly.large.minSize')}
        <input type="number" min="0" step="1" data-testid="large-min-size" value={minSize} onChange={(e) => setMinSize(e.target.value)} />
      </label>
      <label className="as-row">
        <input type="checkbox" data-testid="large-fasteners" checked={fasteners} onChange={(e) => setFasteners(e.target.checked)} />
        {t('assembly.large.fasteners')}
      </label>
      <label className="as-row">
        <input type="checkbox" data-testid="large-internal" checked={internal} onChange={(e) => setInternal(e.target.checked)} />
        {t('assembly.large.internal')}
      </label>
      <button type="button" data-testid="large-preview" disabled={disabled || !valid} onClick={() => props.onPreview(rules)}>
        {t('assembly.large.preview')}
      </button>
      <button type="button" data-testid="large-show-all" disabled={disabled || excluded === null} onClick={() => props.onPreview(null)}>
        {t('assembly.large.showAll')}
      </button>
      {excluded !== null && (
        <p data-testid="large-excluded" data-count={excluded.length}>
          {t('assembly.large.excluded', { n: excluded.length, small: count('small'), fasteners: count('fastener'), internal: count('internal') })}
        </p>
      )}
      <label className="as-row">
        {t('assembly.large.name')}
        <input type="text" data-testid="large-name" value={name} onChange={(e) => setName(e.target.value)} />
      </label>
      <button type="button" data-testid="large-save" disabled={disabled || !valid} onClick={() => props.onSaveRepresentation(name, rules)}>
        {t('assembly.large.save')}
      </button>
      <ul className="as-list">
        {state.representations.map((r) => (
          <li className="as-row" key={r.id} data-testid="large-representation">
            <span className="as-name">{r.name}</span>
            <button type="button" data-testid="large-apply" disabled={disabled} onClick={() => apply(r.rules)}>
              {t('assembly.large.apply')}
            </button>
            <button type="button" data-testid="large-remove" disabled={disabled} onClick={() => props.onRemoveRepresentation(r.id)}>
              {t('assembly.large.remove')}
            </button>
          </li>
        ))}
      </ul>

      <h3>{t('assembly.large.envelope')}</h3>
      <label className="as-row">
        {t('assembly.large.minFeature')}
        <input type="number" min="0" step="0.5" data-testid="large-min-feature" value={minFeature} onChange={(e) => setMinFeature(e.target.value)} />
      </label>
      <button
        type="button"
        data-testid="large-shrinkwrap"
        disabled={disabled || !valid || selected === null}
        onClick={() => selected !== null && props.onShrinkwrap(selected, rules, feature)}
      >
        {t('assembly.large.shrinkwrap')}
      </button>
      <button type="button" data-testid="large-supplier" disabled={disabled || !valid} onClick={() => props.onExportSupplier(rules, feature)}>
        {t('assembly.large.supplier')}
      </button>

      <h3>{t('assembly.large.shells')}</h3>
      <ul className="as-list" data-testid="large-shells" data-count={state.shrinkwraps.length}>
        {state.shrinkwraps.length === 0 && <li className="as-hint">{t('assembly.large.shellsNone')}</li>}
        {state.shrinkwraps.map((w) => (
          <li className="as-row" key={w.definition} data-testid={`large-shell-${w.definition}`} data-state={w.state}>
            <span className="as-name">
              {t(w.state === 'stale' ? 'assembly.large.shellStale' : w.state === 'sourceMissing' ? 'assembly.large.shellMissing' : 'assembly.large.shellCurrent', { name: w.name })}
            </span>
            <button type="button" data-testid={`large-shell-update-${w.definition}`} disabled={disabled || w.state !== 'stale'} onClick={() => props.onUpdateShell(w.definition)}>
              {t('assembly.large.shellUpdate')}
            </button>
          </li>
        ))}
      </ul>
    </div>
  );
};
