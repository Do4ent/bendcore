/**
 * Panel "Part in context" (docs/assembly/IN_CONTEXT.md, docs/ui/ASSEMBLY_UI.md): a new part on a face of another
 * component, activation of a part for editing in the context of the assembly, its external links (freeze, lock,
 * break, remove), operations with them ("up to face", datum plane at an offset of a face, projected edges) and the
 * rebuild on demand. The panel holds only form state; every action is an assembly document call made by
 * AssemblyApp through the callbacks.
 */

import React, { useState } from 'react';
import type { AssemblyState, ContextState, NewPartInContextSpec, OccurrenceInfo } from '../../wasm/bendcore_assembly_api.mjs';
import { useI18n } from '../app/i18n';
import type { MessageKey } from '../app/i18n';
import { ADAPTIVE_ICON, LINK_ICONS } from './AssemblyTree';
import {
  DEFAULT_NEW_PART,
  adaptiveBounds,
  adaptiveParts,
  adaptiveText,
  cycleText,
  edgeLinks,
  faceLinks,
  linkActions,
  newPartSpec,
  sortedLinks,
  staleDefinitions,
} from './inContext';
import type { NewPartForm } from './inContext';

export type ContextTarget = 'base' | 'limit' | 'link';
export interface ContextPick {
  path: number[];
  index: number;
  label: string;
}
export type ContextPicks = Partial<Record<ContextTarget, ContextPick | null>>;

export interface ContextPanelProps {
  state: AssemblyState;
  occurrence: OccurrenceInfo | null;
  /** Which pick the next click in the viewport fills. */
  target: ContextTarget;
  onTarget: (t: ContextTarget) => void;
  picks: ContextPicks;
  /** Edges selected in the viewport (for a link by edges). */
  edges: readonly { path: number[]; index: number }[];
  onCreate: (spec: NewPartInContextSpec) => void;
  onOpen: (occurrence: number) => void;
  onClose: (commit: boolean) => void;
  onRebuild: () => void;
  /** Solves the mates with the adaptive parameters as unknowns. */
  onSolveAdaptive: () => void;
  /** Marks a variable of the part being edited as adaptive (or clears the mark) with the bounds of its value. */
  onAdaptive: (variable: string, adaptive: boolean, bounds: { min?: number; max?: number }) => void;
  /** Sets (expression) or removes (empty) a variable of the part being edited. */
  onVariable: (name: string, expression: string) => void;
  /** Binds the length of an extrusion of the part to a variable. */
  onBindLength: (extrude: string, variable: string) => void;
  onRefresh: () => void;
  onAddLink: (kind: 'face' | 'edges') => void;
  onLink: (reference: string, op: 'freeze' | 'unfreeze' | 'lock' | 'unlock' | 'break' | 'remove') => void;
  onUpTo: (extrude: string, reference: string) => void;
  onDatum: (reference: string, offset: number) => void;
  onProject: (sketch: string, reference: string) => void;
}

const Pick: React.FC<{
  id: ContextTarget;
  title: string;
  value: ContextPick | null | undefined;
  target: ContextTarget;
  onTarget: (t: ContextTarget) => void;
}> = ({ id, title, value, target, onTarget }) => {
  const { t } = useI18n();
  return (
    <div className="as-field">
      <button
        type="button"
        aria-pressed={target === id}
        data-testid={`context-pick-${id}`}
        onClick={() => onTarget(id)}
      >
        {title}
      </button>{' '}
      <span className="as-muted" data-testid={`context-pick-${id}-value`}>
        {value ? value.label : t('assembly.context.pickHint')}
      </span>
    </div>
  );
};

/** The cycle of the dependency graph with its chain (assembly -> part -> assembly). */
const CycleNotice: React.FC<{ state: AssemblyState }> = ({ state }) => {
  const { t } = useI18n();
  const cycle = state.dependencyCycle;
  if (!cycle) return null;
  return (
    <div className="as-error" role="alert" data-testid="context-cycle" data-chain={cycleText(cycle)}>
      <strong>{t('assembly.cycle.title', { chain: cycleText(cycle) })}</strong>
      <ol className="as-list">
        {cycle.chain.map((e, i) => (
          <li key={i} data-testid={`context-cycle-step-${i}`} data-kind={e.kind}>
            {t(`assembly.cycle.step.${e.kind}`, { from: e.providerName, to: e.dependentName, ref: e.reference })}
          </li>
        ))}
      </ol>
      <p className="as-muted">{t('assembly.cycle.hint')}</p>
    </div>
  );
};

/** One variable of the part: the flag "adaptive" and the bounds of the value found by the assembly. */
const VariableRow: React.FC<{
  variable: ContextState['variables'][number];
  extrude: string | undefined;
  onAdaptive: ContextPanelProps['onAdaptive'];
  onBindLength: ContextPanelProps['onBindLength'];
  onVariable: ContextPanelProps['onVariable'];
}> = ({ variable, extrude, onAdaptive, onBindLength, onVariable }) => {
  const { t } = useI18n();
  const [min, setMin] = useState(variable.min === null ? '' : String(variable.min));
  const [max, setMax] = useState(variable.max === null ? '' : String(variable.max));
  const bounds = adaptiveBounds(min, max);
  return (
    <li data-testid={`context-variable-${variable.name}`} data-adaptive={variable.adaptive ? 'true' : 'false'}>
      <label>
        <input
          type="checkbox"
          checked={variable.adaptive}
          disabled={!variable.adaptive && bounds === null}
          data-testid={`context-adaptive-${variable.name}`}
          onChange={(e) => bounds && onAdaptive(variable.name, e.target.checked, bounds)}
        />{' '}
        {variable.name} = {variable.expression} <span className="as-muted">{t('assembly.adaptive.flag')}</span>
      </label>
      {variable.adaptive && (
        <span className="as-actions">
          <input
            aria-label={t('assembly.adaptive.min')}
            placeholder={t('assembly.adaptive.min')}
            value={min}
            size={6}
            data-testid={`context-adaptive-min-${variable.name}`}
            onChange={(e) => setMin(e.target.value)}
            onBlur={() => bounds && onAdaptive(variable.name, true, bounds)}
          />
          <input
            aria-label={t('assembly.adaptive.max')}
            placeholder={t('assembly.adaptive.max')}
            value={max}
            size={6}
            data-testid={`context-adaptive-max-${variable.name}`}
            onChange={(e) => setMax(e.target.value)}
            onBlur={() => bounds && onAdaptive(variable.name, true, bounds)}
          />
        </span>
      )}
      <span className="as-actions">
        <button
          type="button"
          disabled={!extrude}
          title={t('assembly.adaptive.bindHint')}
          data-testid={`context-var-bind-${variable.name}`}
          onClick={() => extrude && onBindLength(extrude, variable.name)}
        >
          {t('assembly.adaptive.bind')}
        </button>
        <button type="button" data-testid={`context-var-remove-${variable.name}`} onClick={() => onVariable(variable.name, '')}>
          ✕
        </button>
      </span>
      {bounds === null && <span className="as-error"> {t('assembly.adaptive.badBounds')}</span>}
    </li>
  );
};

const ContextEditor: React.FC<ContextPanelProps & { context: ContextState }> = (p) => {
  const { t } = useI18n();
  const { context } = p;
  const links = sortedLinks(context.links);
  const faces = faceLinks(context.links);
  const edges = edgeLinks(context.links);
  const extrudes = context.features.filter((f) => f.type === 'Extrude');
  const sketches = context.features.filter((f) => f.type === 'Sketch');
  const [link, setLink] = useState('');
  const [extrude, setExtrude] = useState('');
  const [sketch, setSketch] = useState('');
  const [offset, setOffset] = useState('0');
  const [varName, setVarName] = useState('');
  const [varValue, setVarValue] = useState('');
  const chosenFace = faces.find((l) => l.reference === link) ?? faces[0];
  const chosenEdges = edges.find((l) => l.reference === link) ?? edges[0];
  return (
    <div className="as-panel" data-testid="context-editor" data-occurrence={context.occurrence}>
      <h2>{t('assembly.context.editing', { name: context.name })}</h2>
      <p className="as-muted" data-testid="context-volume" data-volume={context.volume}>
        {t('assembly.context.volume', { volume: context.volume.toFixed(1) })}
      </p>
      <h3>{t('assembly.context.features')}</h3>
      <ul className="as-list" data-testid="context-features">
        {context.features.map((f) => (
          <li key={f.id} data-testid={`context-feature-${f.id}`} data-state={f.state}>
            {f.label || f.id} <span className="as-muted">{f.type}</span>
            {f.messages.length > 0 && <span className="as-error"> {f.messages[0]}</span>}
          </li>
        ))}
      </ul>
      <h3>{t('assembly.adaptive.title')}</h3>
      <p className="pm-hint">{t('assembly.adaptive.hint')}</p>
      {context.variables.length === 0 ? (
        <p className="pm-hint">{t('assembly.adaptive.noVariables')}</p>
      ) : (
        <ul className="as-list" data-testid="context-variables">
          {context.variables.map((v) => (
            <VariableRow
              key={`${v.name}:${v.adaptive}:${v.min}:${v.max}`}
              variable={v}
              extrude={extrudes[0]?.id}
              onAdaptive={p.onAdaptive}
              onBindLength={p.onBindLength}
              onVariable={p.onVariable}
            />
          ))}
        </ul>
      )}
      <div className="as-field">
        <input
          aria-label={t('assembly.adaptive.varName')}
          placeholder={t('assembly.adaptive.varName')}
          value={varName}
          size={8}
          data-testid="context-var-name"
          onChange={(e) => setVarName(e.target.value)}
        />{' '}
        <input
          aria-label={t('assembly.adaptive.varValue')}
          placeholder={t('assembly.adaptive.varValue')}
          value={varValue}
          size={8}
          data-testid="context-var-value"
          onChange={(e) => setVarValue(e.target.value)}
        />{' '}
        <button
          type="button"
          disabled={!/^[A-Za-z_][A-Za-z0-9_]*$/.test(varName) || varValue.trim() === ''}
          data-testid="context-var-add"
          onClick={() => {
            p.onVariable(varName, varValue.trim());
            setVarName('');
            setVarValue('');
          }}
        >
          {t('assembly.adaptive.addVariable')}
        </button>
      </div>
      <CycleNotice state={p.state} />
      <h3>{t('assembly.context.links')}</h3>
      {links.length === 0 && <p className="pm-hint">{t('assembly.context.noLinks')}</p>}
      <ul className="as-list" data-testid="context-links">
        {links.map((l) => {
          const a = linkActions(l);
          return (
            <li key={l.reference} data-testid={`context-link-${l.reference}`} data-link-state={l.state}>
              <span className={`as-link as-link-${l.state}`} title={t(`assembly.link.state.${l.state}`)}>
                {LINK_ICONS[l.state]}
              </span>{' '}
              {l.name || l.reference} <span className="as-muted">{t(`assembly.link.kind.${l.kind}`)}, {l.sourceName}</span>
              {l.locked && <span className="as-muted"> {t('assembly.link.lockedMark')}</span>}
              <span className="as-actions">
                <button type="button" disabled={!(l.frozen ? a.unfreeze : a.freeze)} data-testid={`link-freeze-${l.reference}`} onClick={() => p.onLink(l.reference, l.frozen ? 'unfreeze' : 'freeze')}>
                  {l.frozen ? t('assembly.link.unfreeze') : t('assembly.link.freeze')}
                </button>
                <button type="button" data-testid={`link-lock-${l.reference}`} onClick={() => p.onLink(l.reference, l.locked ? 'unlock' : 'lock')}>
                  {l.locked ? t('assembly.link.unlock') : t('assembly.link.lock')}
                </button>
                <button type="button" disabled={!a.break} data-testid={`link-break-${l.reference}`} onClick={() => p.onLink(l.reference, 'break')}>
                  {t('assembly.link.break')}
                </button>
                <button type="button" disabled={!a.remove || l.usedBy.length > 0} title={l.usedBy.length > 0 ? t('assembly.link.used', { by: l.usedBy.join(', ') }) : undefined} data-testid={`link-remove-${l.reference}`} onClick={() => p.onLink(l.reference, 'remove')}>
                  ✕
                </button>
              </span>
            </li>
          );
        })}
      </ul>
      <h3>{t('assembly.context.addLink')}</h3>
      <Pick id="link" title={t('assembly.context.pickSource')} value={p.picks.link} target={p.target} onTarget={p.onTarget} />
      <button type="button" disabled={!p.picks.link} data-testid="context-add-face" onClick={() => p.onAddLink('face')}>
        {t('assembly.context.addFace')}
      </button>{' '}
      <button type="button" disabled={p.edges.length === 0} data-testid="context-add-edges" onClick={() => p.onAddLink('edges')}>
        {t('assembly.context.addEdges', { n: p.edges.length })}
      </button>
      <h3>{t('assembly.context.operations')}</h3>
      {faces.length > 0 && (
        <>
          <label className="as-field">
            {t('assembly.context.faceLink')}
            <select value={chosenFace?.reference ?? ''} onChange={(e) => setLink(e.target.value)} data-testid="context-face-link">
              {faces.map((l) => (
                <option key={l.reference} value={l.reference}>{l.name || l.reference}</option>
              ))}
            </select>
          </label>
          <label className="as-field">
            {t('assembly.context.extrude')}
            <select value={extrude || extrudes[0]?.id || ''} onChange={(e) => setExtrude(e.target.value)} data-testid="context-extrude">
              {extrudes.map((f) => (
                <option key={f.id} value={f.id}>{f.label || f.id}</option>
              ))}
            </select>
          </label>
          <button
            type="button"
            disabled={!chosenFace || extrudes.length === 0}
            data-testid="context-up-to"
            onClick={() => chosenFace && p.onUpTo(extrude || extrudes[0]!.id, chosenFace.reference)}
          >
            {t('assembly.context.upTo')}
          </button>
          <label className="as-field">
            {t('assembly.context.offset')}
            <input value={offset} onChange={(e) => setOffset(e.target.value)} data-testid="context-offset" />
          </label>
          <button
            type="button"
            disabled={!chosenFace || !Number.isFinite(Number(offset.replace(',', '.')))}
            data-testid="context-datum"
            onClick={() => chosenFace && p.onDatum(chosenFace.reference, Number(offset.replace(',', '.')))}
          >
            {t('assembly.context.datum')}
          </button>
        </>
      )}
      {edges.length > 0 && sketches.length > 0 && (
        <>
          <label className="as-field">
            {t('assembly.context.sketch')}
            <select value={sketch || sketches[0]?.id || ''} onChange={(e) => setSketch(e.target.value)} data-testid="context-sketch">
              {sketches.map((f) => (
                <option key={f.id} value={f.id}>{f.label || f.id}</option>
              ))}
            </select>
          </label>
          <button
            type="button"
            data-testid="context-project"
            onClick={() => chosenEdges && p.onProject(sketch || sketches[0]!.id, chosenEdges.reference)}
          >
            {t('assembly.context.project')}
          </button>
        </>
      )}
      <div className="as-actions">
        <button type="button" data-testid="context-refresh" onClick={p.onRefresh}>
          {t('assembly.context.refresh')}
        </button>
        <button type="button" className="as-primary" data-testid="context-finish" onClick={() => p.onClose(true)}>
          {t('assembly.context.finish')}
        </button>
      </div>
    </div>
  );
};

export const ContextPanel: React.FC<ContextPanelProps> = (p) => {
  const { t } = useI18n();
  const [form, setForm] = useState<NewPartForm>(DEFAULT_NEW_PART);
  const context = p.state.context;
  if (context) return <ContextEditor {...p} context={context} />;
  const set = <K extends keyof NewPartForm>(k: K, v: NewPartForm[K]) => setForm((f) => ({ ...f, [k]: v }));
  const built = newPartSpec(form, p.picks.base ?? null, p.picks.limit ?? null);
  const stale = staleDefinitions(p.state);
  const adaptive = adaptiveParts(p.state);
  const all = sortedLinks(p.state.externalLinks ?? []);
  const editable = p.occurrence && p.occurrence.kind === 'part' && p.state.definitions.find((d) => d.id === p.occurrence!.definition)?.hasPartDocument;
  return (
    <div className="as-panel" data-testid="context-panel">
      <h2>{t('assembly.context.newPart')}</h2>
      <Pick id="base" title={t('assembly.context.pickBase')} value={p.picks.base} target={p.target} onTarget={p.onTarget} />
      <label className="as-field">
        {t('assembly.context.name')}
        <input value={form.name} onChange={(e) => set('name', e.target.value)} data-testid="context-name" />
      </label>
      <label className="as-field">
        {t('assembly.context.profile')}
        <select value={form.profile} onChange={(e) => set('profile', e.target.value as NewPartForm['profile'])} data-testid="context-profile">
          <option value="rectangle">{t('assembly.context.rectangle')}</option>
          <option value="circle">{t('assembly.context.circle')}</option>
        </select>
      </label>
      <label className="as-field">
        {form.profile === 'circle' ? t('assembly.context.diameter') : t('assembly.context.width')}
        <input value={form.width} onChange={(e) => set('width', e.target.value)} data-testid="context-width" />
      </label>
      {form.profile === 'rectangle' && (
        <label className="as-field">
          {t('assembly.context.height')}
          <input value={form.height} onChange={(e) => set('height', e.target.value)} data-testid="context-height" />
        </label>
      )}
      <label className="as-field">
        <input type="checkbox" checked={form.outward} onChange={(e) => set('outward', e.target.checked)} data-testid="context-outward" />{' '}
        {t('assembly.context.outward')}
      </label>
      <label className="as-field">
        <input type="checkbox" checked={form.upTo} onChange={(e) => set('upTo', e.target.checked)} data-testid="context-upto-check" />{' '}
        {t('assembly.context.upToFace')}
      </label>
      {form.upTo ? (
        <Pick id="limit" title={t('assembly.context.pickLimit')} value={p.picks.limit} target={p.target} onTarget={p.onTarget} />
      ) : (
        <label className="as-field">
          {t('assembly.context.distance')}
          <input value={form.distance} onChange={(e) => set('distance', e.target.value)} data-testid="context-distance" />
        </label>
      )}
      {'missing' in built && <p className="pm-hint" data-testid="context-missing">{t(built.missing as MessageKey)}</p>}
      <button
        type="button"
        className="as-primary"
        disabled={'missing' in built}
        data-testid="context-create"
        onClick={() => 'spec' in built && p.onCreate(built.spec)}
      >
        {t('assembly.context.create')}
      </button>
      <h2>{t('assembly.context.editTitle')}</h2>
      <p>
        {p.occurrence ? p.occurrence.name : <span className="as-muted">{t('assembly.pattern.pickSeed')}</span>}
      </p>
      <button type="button" disabled={!editable} data-testid="context-open" onClick={() => p.occurrence && p.onOpen(p.occurrence.id)}>
        {t('assembly.context.open')}
      </button>
      <h2>{t('assembly.context.allLinks')}</h2>
      {all.length === 0 && <p className="pm-hint">{t('assembly.context.noLinks')}</p>}
      <ul className="as-list" data-testid="context-all-links">
        {all.map((l) => (
          <li key={`${l.definition}:${l.reference}`} data-link-state={l.state} data-testid={`all-link-${l.definition}-${l.reference}`}>
            <span className={`as-link as-link-${l.state}`}>{LINK_ICONS[l.state]}</span> {l.definitionName}: {l.name || l.reference}{' '}
            <span className="as-muted">{t(`assembly.link.state.${l.state}`)}</span>
          </li>
        ))}
      </ul>
      <h2>{t('assembly.adaptive.parts')}</h2>
      {adaptive.length === 0 && <p className="pm-hint">{t('assembly.adaptive.none')}</p>}
      <ul className="as-list" data-testid="context-adaptive-parts">
        {adaptive.map((a) => (
          <li key={a.definition} data-testid={`adaptive-part-${a.definition}`}>
            <span className="as-link as-link-adaptive">{ADAPTIVE_ICON}</span> {a.name}{' '}
            <span className="as-muted">{adaptiveText(a.parameters)}</span>
          </li>
        ))}
      </ul>
      <CycleNotice state={p.state} />
      <div className="as-actions">
        <button type="button" disabled={adaptive.length === 0} data-testid="context-solve-adaptive" onClick={p.onSolveAdaptive}>
          {t('assembly.adaptive.solve')}
        </button>
        <button
          type="button"
          disabled={stale.length === 0 && adaptive.length === 0}
          data-testid="context-rebuild"
          onClick={p.onRebuild}
        >
          {t('assembly.context.rebuild', { n: stale.length + adaptive.length })}
        </button>
      </div>
    </div>
  );
};
