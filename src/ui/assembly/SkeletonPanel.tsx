/**
 * Panel "Skeleton and layout" (docs/assembly/SKELETON.md): the skeleton part, published geometry of the selected
 * component, a new part from the skeleton, copy of geometry into the part edited in context and the layout sketch
 * with its mechanism check. The panel holds only form state; every action is an assembly document call made by
 * AssemblyApp through the callbacks.
 */

import React, { useEffect, useState } from 'react';
import type { SketchData } from '../../wasm/bendcore_modeling_api.mjs';
import type {
  AssemblyState,
  LayoutSolutionInfo,
  LayoutSweepResult,
  OccurrenceInfo,
  PartFromSkeletonSpec,
  PublicationViolationInfo,
  PublicationsInfo,
} from '../../wasm/bendcore_assembly_api.mjs';
import { LayoutCanvas } from './LayoutCanvas';
import { useI18n } from '../app/i18n';
import type { MessageKey } from '../app/i18n';
import {
  DEFAULT_SKELETON_PART,
  levelsFromText,
  outsideBindings,
  partFromSkeletonSpec,
  rebindable,
  skeletonSizeOf,
  publicationsOfKind,
  publishingSources,
  sweepArgs,
  sweepSummary,
} from './skeleton';

export interface SkeletonPanelProps {
  state: AssemblyState;
  occurrence: OccurrenceInfo | null;
  /** Publications and publishable features of the selected component (null: not a part). */
  published: PublicationsInfo | null;
  /** The face or edge picked in the viewport on the selected component. */
  pick: { kind: 'face' | 'edge'; index: number; label: string } | null;
  sweep: LayoutSweepResult | null;
  onInsertSkeleton: (file: File) => void;
  onPublishFeature: (name: string, feature: string) => void;
  onPublishElement: (name: string, element: { kind: 'face' | 'edge'; index: number }) => void;
  onRename: (publication: string, name: string) => void;
  onRemove: (publication: string) => void;
  onNewPart: (spec: PartFromSkeletonSpec) => void;
  onCopy: (source: number, publications: string[], linked: boolean) => void;
  onRebuild: () => void;
  onLoadLayout: (file: File) => void;
  onDrive: (constraint: number, value: number) => void;
  onSweep: (constraint: number, from: number, to: number, steps: number) => void;
  onLayoutParts: (thickness: number, options?: { block?: string; levels?: Record<number, number> }) => void;
  onRemoveLayout: () => void;
  /** The layout sketch as data (asmLayoutGet), for the canvas; null without a layout. */
  layoutSketch: SketchData | null;
  /** Opens the sketch editor on the layout (a new one when there is none). */
  onEditLayout: () => void;
  onLayoutDragPreview: (instance: number, local: [number, number], target: [number, number]) => Promise<LayoutSolutionInfo>;
  onLayoutDrag: (instance: number, local: [number, number], target: [number, number]) => Promise<void>;
  /** A message of the canvas (a refusal of the drag), null: none. */
  layoutMessage: string | null;
  onLayoutMessage: (message: string | null) => void;
  /** Size of a skeleton in mm, or { fit: margin } for the size of the parts. */
  onSkeletonSize: (definition: number, size: number | { fit: number }) => void;
  onStrictPublications: (on: boolean) => void;
  /** Violations of the last check (null: not checked). */
  violations: PublicationViolationInfo[] | null;
  onCheckViolations: () => void;
  onRebind: (definition: number, reference: string, publication?: string) => void;
}

export const SkeletonPanel: React.FC<SkeletonPanelProps> = (props) => {
  const { state, occurrence, published, pick, sweep } = props;
  const { t } = useI18n();
  const [name, setName] = useState('');
  const [feature, setFeature] = useState('');
  const [part, setPart] = useState(DEFAULT_SKELETON_PART);
  const [copy, setCopy] = useState<{ source: number | null; publications: string[]; linked: boolean }>({ source: null, publications: [], linked: true });
  const [constraint, setConstraint] = useState<number | null>(null);
  const [value, setValue] = useState('');
  const [sweepForm, setSweepForm] = useState({ from: '0', to: '360', steps: '36' });
  const [thickness, setThickness] = useState('5');
  const [partBlock, setPartBlock] = useState('');
  const [levelsText, setLevelsText] = useState('');
  const skeletons = state.definitions.filter((d) => d.skeleton);
  const chosenSkeleton = skeletons.find((d) => d.id === (occurrence ? occurrence.definition : -1)) ?? skeletons[0];
  const currentSize = chosenSkeleton ? skeletonSizeOf(chosenSkeleton) : null;
  const [sizeText, setSizeText] = useState(String(currentSize ?? 100));
  useEffect(() => {
    if (currentSize !== null) setSizeText(String(currentSize));
  }, [currentSize, chosenSkeleton?.id]);
  const sizeValue = Number(sizeText.replace(',', '.'));
  const levels = levelsFromText(levelsText);

  const sources = publishingSources(state);
  const source = sources.find((s) => s.occurrence === part.source);
  const spec = partFromSkeletonSpec(part);
  const copySource = sources.find((s) => s.occurrence === copy.source);
  const layout = state.layout;
  const dimension = layout?.dimensions.find((d) => d.constraint === constraint) ?? layout?.dimensions[0];
  const args = sweepArgs(sweepForm);
  const kind = (k: string) => t(`assembly.skeleton.kind.${k}` as MessageKey);
  const summary = sweep ? sweepSummary(sweep) : null;

  return (
    <div className="as-panel" data-testid="skeleton-panel">
      <h3>{t('assembly.skeleton.title')}</h3>
      <label className="as-field">
        {t('assembly.skeleton.insert')}
        <input
          type="file"
          accept=".json"
          data-testid="skeleton-input"
          onChange={(e) => {
            const file = e.target.files?.[0];
            if (file) props.onInsertSkeleton(file);
            e.target.value = '';
          }}
        />
      </label>

      {chosenSkeleton && currentSize !== null && (
        <section data-testid="skeleton-size-section">
          <h4>{t('assembly.skeleton.size')}</h4>
          <p>{t('assembly.skeleton.sizeSkeleton', { name: chosenSkeleton.name })}</p>
          <input data-testid="skeleton-size" value={sizeText} onChange={(e) => setSizeText(e.target.value)} />
          <button
            type="button"
            data-testid="skeleton-size-apply"
            disabled={!(sizeValue > 0) || !Number.isFinite(sizeValue)}
            onClick={() => props.onSkeletonSize(chosenSkeleton.id, sizeValue)}
          >
            {t('assembly.skeleton.sizeApply')}
          </button>
          <button type="button" data-testid="skeleton-size-fit" title={t('assembly.skeleton.sizeFitHint')} onClick={() => props.onSkeletonSize(chosenSkeleton.id, { fit: 0.2 })}>
            {t('assembly.skeleton.sizeFit')}
          </button>
        </section>
      )}

      <section data-testid="strict-section">
        <label className="as-field">
          <input type="checkbox" data-testid="strict-publications" checked={state.strictPublications} onChange={(e) => props.onStrictPublications(e.target.checked)} />
          {t('assembly.skeleton.strict')}
        </label>
        {state.strictPublications && state.publicationViolations !== null && (
          <p data-testid="violations-count" data-count={state.publicationViolations}>
            {t('assembly.skeleton.violationsCount', { count: state.publicationViolations })}
          </p>
        )}
        <button type="button" data-testid="violations-check" onClick={props.onCheckViolations}>
          {t('assembly.skeleton.check')}
        </button>
        {props.violations && props.violations.length === 0 && <p data-testid="violations-none">{t('assembly.skeleton.noViolations')}</p>}
        {props.violations && props.violations.length > 0 && (
          <div data-testid="violations">
            {(['direct', 'noPublications'] as const).map((category) => {
              const rows = props.violations!.filter((v) => v.category === category);
              if (rows.length === 0) return null;
              return (
                <div key={category} data-testid={`violations-${category}`}>
                  <h5>{t(category === 'direct' ? 'assembly.skeleton.violationDirect' : 'assembly.skeleton.violationNone')}</h5>
                  <ul>
                    {rows.map((v) => (
                      <li key={`${v.definition}-${v.reference}`} data-testid={`violation-${v.definition}-${v.reference}`}>
                        <span>{t('assembly.skeleton.violationRow', { part: v.definitionName, link: v.referenceName || v.reference, source: v.sourceName })}</span>
                        {v.suggested && <span>{` — ${t('assembly.skeleton.violationSuggest', { name: v.suggestedName })}`}</span>}
                        <button
                          type="button"
                          data-testid={`rebind-${v.definition}-${v.reference}`}
                          disabled={!v.suggested}
                          onClick={() => props.onRebind(v.definition, v.reference, v.suggested || undefined)}
                        >
                          {t('assembly.skeleton.rebind')}
                        </button>
                      </li>
                    ))}
                  </ul>
                </div>
              );
            })}
            <button
              type="button"
              data-testid="rebind-all"
              disabled={rebindable(props.violations).length === 0}
              onClick={() => rebindable(props.violations!).forEach((v) => props.onRebind(v.definition, v.reference, v.suggested))}
            >
              {t('assembly.skeleton.rebindAll')}
            </button>
          </div>
        )}
      </section>

      <h4>{t('assembly.skeleton.publications')}</h4>
      {!occurrence && <p>{t('assembly.skeleton.selectComponent')}</p>}
      {occurrence && published && (
        <>
          <ul data-testid="publication-list">
            {published.publications.map((p) => (
              <li key={p.id} data-testid={`publication-${p.id}`}>
                <span>{`${p.name} (${kind(p.kind)})${p.dangling ? ` — ${p.reason}` : ''}`}</span>
                <button type="button" data-testid={`publication-rename-${p.id}`} disabled={!name.trim()} onClick={() => props.onRename(p.id, name.trim())}>
                  {t('assembly.skeleton.rename')}
                </button>
                <button type="button" data-testid={`publication-remove-${p.id}`} onClick={() => props.onRemove(p.id)}>
                  {t('assembly.skeleton.remove')}
                </button>
              </li>
            ))}
          </ul>
          <label className="as-field">
            {t('assembly.skeleton.name')}
            <input data-testid="publication-name" value={name} onChange={(e) => setName(e.target.value)} />
          </label>
          <label className="as-field">
            {t('assembly.skeleton.feature')}
            <select data-testid="publication-feature" value={feature} onChange={(e) => setFeature(e.target.value)}>
              <option value="">—</option>
              {published.features.map((f) => (
                <option key={f.id} value={f.id}>
                  {f.label || f.id}
                </option>
              ))}
            </select>
          </label>
          <button type="button" data-testid="publish-feature" disabled={!name.trim() || !feature} onClick={() => props.onPublishFeature(name.trim(), feature)}>
            {t('assembly.skeleton.publishFeature')}
          </button>
          <button type="button" data-testid="publish-element" disabled={!name.trim() || !pick} onClick={() => pick && props.onPublishElement(name.trim(), pick)}>
            {t('assembly.skeleton.publishElement', { element: pick?.label ?? '—' })}
          </button>
        </>
      )}

      <h4>{t('assembly.skeleton.newPart')}</h4>
      <label className="as-field">
        {t('assembly.skeleton.name')}
        <input data-testid="skeleton-part-name" value={part.name} onChange={(e) => setPart({ ...part, name: e.target.value })} />
      </label>
      <label className="as-field">
        {t('assembly.skeleton.source')}
        <select
          data-testid="skeleton-source"
          value={part.source ?? ''}
          onChange={(e) => setPart({ ...part, source: e.target.value ? Number(e.target.value) : null, sketch: '', upTo: '' })}
        >
          <option value="">—</option>
          {sources.map((s) => (
            <option key={s.occurrence} value={s.occurrence}>
              {s.name}
            </option>
          ))}
        </select>
      </label>
      <label className="as-field">
        {t('assembly.skeleton.sketch')}
        <select data-testid="skeleton-sketch" value={part.sketch} onChange={(e) => setPart({ ...part, sketch: e.target.value })}>
          <option value="">—</option>
          {publicationsOfKind(source, ['sketch']).map((p) => (
            <option key={p.id} value={p.id}>
              {p.name}
            </option>
          ))}
        </select>
      </label>
      <label className="as-field">
        {t('assembly.skeleton.upTo')}
        <select data-testid="skeleton-upto" value={part.upTo} onChange={(e) => setPart({ ...part, upTo: e.target.value })}>
          <option value="">{t('assembly.skeleton.byDistance')}</option>
          {publicationsOfKind(source, ['plane', 'face']).map((p) => (
            <option key={p.id} value={p.id}>
              {p.name}
            </option>
          ))}
        </select>
      </label>
      {!part.upTo && (
        <label className="as-field">
          {t('assembly.skeleton.distance')}
          <input data-testid="skeleton-distance" value={part.distance} onChange={(e) => setPart({ ...part, distance: e.target.value })} />
        </label>
      )}
      <label className="as-field">
        <input type="checkbox" data-testid="skeleton-linked" checked={part.linked} onChange={(e) => setPart({ ...part, linked: e.target.checked })} />
        {t('assembly.skeleton.linked')}
      </label>
      <button type="button" data-testid="skeleton-create" disabled={!spec} onClick={() => spec && props.onNewPart(spec)}>
        {t('assembly.skeleton.create')}
      </button>
      <button type="button" data-testid="skeleton-rebuild" onClick={props.onRebuild}>
        {t('assembly.skeleton.rebuild')}
      </button>

      {state.context && (
        <>
          <h4>{t('assembly.skeleton.copy', { name: state.context.name })}</h4>
          <select
            data-testid="copy-source"
            value={copy.source ?? ''}
            onChange={(e) => setCopy({ ...copy, source: e.target.value ? Number(e.target.value) : null, publications: [] })}
          >
            <option value="">—</option>
            {sources
              .filter((s) => s.occurrence !== state.context!.occurrence)
              .map((s) => (
                <option key={s.occurrence} value={s.occurrence}>
                  {s.name}
                </option>
              ))}
          </select>
          {copySource?.publications.map((p) => (
            <label key={p.id} className="as-field">
              <input
                type="checkbox"
                data-testid={`copy-pub-${p.id}`}
                checked={copy.publications.includes(p.id)}
                onChange={(e) =>
                  setCopy({ ...copy, publications: e.target.checked ? [...copy.publications, p.id] : copy.publications.filter((id) => id !== p.id) })
                }
              />
              {`${p.name} (${kind(p.kind)})`}
            </label>
          ))}
          <label className="as-field">
            <input type="checkbox" data-testid="copy-linked" checked={copy.linked} onChange={(e) => setCopy({ ...copy, linked: e.target.checked })} />
            {t('assembly.skeleton.linked')}
          </label>
          <button
            type="button"
            data-testid="copy-apply"
            disabled={copy.source === null || copy.publications.length === 0}
            onClick={() => props.onCopy(copy.source!, copy.publications, copy.linked)}
          >
            {t('assembly.skeleton.copyApply')}
          </button>
        </>
      )}

      <h4>{t('assembly.layout.title')}</h4>
      <button type="button" data-testid={layout ? 'layout-edit' : 'layout-draw'} onClick={props.onEditLayout}>
        {t(layout ? 'assembly.layout.edit' : 'assembly.layout.draw')}
      </button>
      <label className="as-field">
        {t('assembly.layout.load')}
        <input
          type="file"
          accept=".json"
          data-testid="layout-input"
          onChange={(e) => {
            const file = e.target.files?.[0];
            if (file) props.onLoadLayout(file);
            e.target.value = '';
          }}
        />
      </label>
      {layout && (
        <>
          <p data-testid="layout-info" data-dof={layout.solution?.dof ?? ''}>
            {layout.solution
              ? t('assembly.layout.info', { blocks: layout.blocks.join(', '), dof: layout.solution.dof })
              : layout.error}
          </p>
          <p className="as-hint">{t('assembly.layout.canvasHint')}</p>
          <LayoutCanvas
            sketch={props.layoutSketch}
            solution={layout.solution}
            onPreview={props.onLayoutDragPreview}
            onCommit={props.onLayoutDrag}
            onMessage={props.onLayoutMessage}
          />
          {props.layoutMessage && (
            <p className="as-bad" role="alert" data-testid="layout-message">
              {t('assembly.layout.dragFailed', { message: props.layoutMessage })}
            </p>
          )}
          {outsideBindings(layout).length > 0 && (
            <p className="as-bad" role="status" data-testid="layout-outside">
              {t('assembly.layout.outside', { list: outsideBindings(layout).map((b) => `#${b.instance}`).join(', ') })}
            </p>
          )}
          {dimension && (
            <>
              <label className="as-field">
                {t('assembly.layout.dimension')}
                <select data-testid="layout-dimension" value={dimension.constraint} onChange={(e) => setConstraint(Number(e.target.value))}>
                  {layout.dimensions.map((d) => (
                    <option key={d.constraint} value={d.constraint}>
                      {`${d.constraint + 1}: ${t(`assembly.layout.type.${d.type}` as MessageKey)} = ${d.value}`}
                    </option>
                  ))}
                </select>
              </label>
              <input data-testid="layout-value" value={value} onChange={(e) => setValue(e.target.value)} />
              <button
                type="button"
                data-testid="layout-drive"
                disabled={!Number.isFinite(Number(value)) || value === ''}
                onClick={() => props.onDrive(dimension.constraint, Number(value))}
              >
                {t('assembly.layout.drive')}
              </button>
              <div className="as-field">
                {(['from', 'to', 'steps'] as const).map((k) => (
                  <input
                    key={k}
                    aria-label={t(`assembly.layout.${k}` as MessageKey)}
                    data-testid={`layout-${k}`}
                    value={sweepForm[k]}
                    onChange={(e) => setSweepForm({ ...sweepForm, [k]: e.target.value })}
                  />
                ))}
                <button type="button" data-testid="layout-sweep" disabled={!args} onClick={() => args && props.onSweep(dimension.constraint, args.from, args.to, args.steps)}>
                  {t('assembly.layout.check')}
                </button>
              </div>
              {summary && (
                <p data-testid="layout-sweep-result" data-complete={summary.key === 'complete'}>
                  {t(`assembly.layout.${summary.key}` as MessageKey, { steps: summary.steps, at: summary.at })}
                </p>
              )}
            </>
          )}
          <label className="as-field">
            {t('assembly.layout.thickness')}
            <input data-testid="layout-thickness" value={thickness} onChange={(e) => setThickness(e.target.value)} />
          </label>
          <label className="as-field">
            {t('assembly.layout.levels')}
            <input data-testid="layout-levels" value={levelsText} onChange={(e) => setLevelsText(e.target.value)} />
          </label>
          <button
            type="button"
            data-testid="layout-parts"
            disabled={!(Number(thickness) > 0) || levels === null}
            onClick={() => (levels && Object.keys(levels).length > 0 ? props.onLayoutParts(Number(thickness), { levels }) : props.onLayoutParts(Number(thickness)))}
          >
            {t('assembly.layout.parts')}
          </button>
          <label className="as-field">
            {t('assembly.layout.blockPart')}
            <select data-testid="layout-part-block" value={partBlock} onChange={(e) => setPartBlock(e.target.value)}>
              <option value="">—</option>
              {layout.blocks.map((b) => (
                <option key={b} value={b}>
                  {b}
                </option>
              ))}
            </select>
          </label>
          <button
            type="button"
            data-testid="layout-part-one"
            disabled={!partBlock || levels === null}
            onClick={() => props.onLayoutParts(layout.thickness, { block: partBlock, ...(levels && Object.keys(levels).length > 0 ? { levels } : {}) })}
          >
            {t('assembly.layout.partOne')}
          </button>
          <button type="button" data-testid="layout-remove" onClick={props.onRemoveLayout}>
            {t('assembly.layout.remove')}
          </button>
        </>
      )}
    </div>
  );
};
