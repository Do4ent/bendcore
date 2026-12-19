/**
 * Operation panel (docs/ui/PART_MODELING_UI.md, "Панель операции"): fields of the feature type
 * from the kernel catalog — expression parameters, options, links to earlier nodes, reference
 * slots filled by picking in the viewport — plus the sketch profile (new sketch) or the sketch
 * dimensions (existing sketch). "Предпросмотр" applies the form inside the open transaction and
 * rebuilds; "ОК" applies and commits; "Отмена" aborts the transaction.
 */

import React from 'react';
import type { DerivedSourceView, FeatureTypeSpec, FeatureView, FrameProfileLibrary, HoleStandards } from '../../wasm/bendcore_modeling_api.mjs';
import { FeatureForm, eligibleLinks, missingInputs, withTemplateKind } from './featureForm';
import { visibleSpec } from './dressUpForm';
import { isHoleType, limitOption, optionValue, tableDimensions, withHoleOption } from './holeForm';
import { caption, useI18n } from '../app/i18n';
import { optionCaption, paramCaption, valueCaption } from './labels';
import type { MessageKey } from '../app/i18n';
import { SketchTemplateForm, sketchDimensions } from './sketchDimensions';
import { KernelMessageText } from '../app/KernelMessageText';
import TableEditor from './TableEditor';
import FrameFields from './FrameFields';
import type { FormTable } from './TableEditor';

export interface FeaturePanelProps {
  mode: 'add' | 'edit';
  spec: FeatureTypeSpec;
  form: FeatureForm;
  /** Current node (after a preview, or the edited node); null before the first preview. */
  view: FeatureView | null;
  features: FeatureView[];
  /** Index where the node is (edit) or will be inserted (add). */
  position: number;
  activeSlot: string | null;
  onChange: (form: FeatureForm) => void;
  onActivateSlot: (slot: string | null) => void;
  /** Fillet and chamfer: adds the edges that continue the picked edges smoothly (tangent chain). */
  onExpandChain?: () => void;
  /** Mid surface, manual pairs: fills the slots 'faces' and 'faces2' with the pairs the kernel finds. */
  onFindMidPairs?: () => void;
  onPreview: () => void;
  onOk: () => void;
  onCancel: () => void;
  /** Standards tables of the kernel (hole wizard): size series of the chosen thread standard, table dimensions. */
  holeStandards?: HoleStandards | null;
  /** CSV text to a table through the kernel parser (tables of the patterns of level 2). */
  onImportCsv?: (text: string, columns: string[] | null, maxRows: number) => Promise<FormTable>;
  /** Parts inserted with a link (derived part): the choice of the source and the names of its bodies. */
  derivedSources?: readonly DerivedSourceView[];
  /** Library of frame profiles (C2a): the choice of the standard and the size of a Frame node. */
  frameLibrary?: FrameProfileLibrary | null;
  /** Reference meshes of the part (D2): the choice of the mesh of a mesh node. */
  meshes?: readonly { id: string; label: string }[];
}

/** Options of a Frame node that FrameFields edits (the generic form skips them). */
const FRAME_OWN_OPTIONS: ReadonlySet<string> = new Set(['standard', 'designation', 'groups', 'joints']);

const fmt = (v: number) => (Number.isFinite(v) ? Number(v.toFixed(4)).toString() : String(v));

const PROFILE_KINDS: SketchTemplateForm['kind'][] = ['rectangle', 'circle', 'polygon', 'path'];

const TEMPLATE_FIELDS: Record<'rectangle' | 'circle', (keyof SketchTemplateForm & ('x' | 'y' | 'width' | 'height' | 'cx' | 'cy' | 'radius'))[]> = {
  rectangle: ['x', 'y', 'width', 'height'],
  circle: ['cx', 'cy', 'radius'],
};

const KIND_KEYS: Record<string, MessageKey> = {
  edge: 'part.panel.kind.edge',
  face: 'part.panel.kind.face',
  vertex: 'part.panel.kind.vertex',
};

const FeaturePanel: React.FC<FeaturePanelProps> = ({
  mode,
  spec,
  form,
  view,
  features,
  position,
  activeSlot,
  onChange,
  onActivateSlot,
  onExpandChain,
  onFindMidPairs,
  onPreview,
  onOk,
  onCancel,
  holeStandards = null,
  onImportCsv,
  derivedSources = [],
  frameLibrary = null,
  meshes = [],
}) => {
  const { t } = useI18n();
  // Fillet, chamfer and shell show the fields of the chosen mode only (dressUpForm.ts).
  const shown0 = visibleSpec(spec, form);
  const shown = spec.type === 'Frame' ? { ...shown0, options: shown0.options.filter((o) => !FRAME_OWN_OPTIONS.has(o.name)) } : shown0;
  const slot = (s: string) => caption(t, 'part.slot.', s);
  const dimsOfTable = tableDimensions(form, holeStandards);
  const tableHint = dimsOfTable
    ? t('part.hole.tableHint', {
        diameter: fmt(dimsOfTable.diameter),
        head: dimsOfTable.head ? (dimsOfTable.head.depth > 0 ? `${fmt(dimsOfTable.head.diameter)} x ${fmt(dimsOfTable.head.depth)}` : fmt(dimsOfTable.head.diameter)) : '-',
      })
    : null;
  const missing = missingInputs(spec, form, slot, t);
  const setTemplate = (patch: Partial<SketchTemplateForm>) =>
    form.template && onChange({ ...form, template: { ...form.template, ...patch } });
  const dims = view?.sketch && form.dimensions ? sketchDimensions(view.sketch, t) : [];

  return (
    <section className="pm-panel" data-testid="feature-panel" data-type={spec.type}>
      <h2>
        {mode === 'add' ? t('part.panel.new') : t('part.panel.edit')}: {caption(t, 'part.feature.', spec.type)}
        {view ? ` (${view.id})` : ''}
      </h2>
      <label className="pm-field">
        <span>{t('part.panel.name')}</span>
        <input
          value={form.label}
          placeholder={view?.id ?? t('part.panel.defaultName')}
          data-testid="panel-label"
          onChange={(e) => onChange({ ...form, label: e.target.value })}
        />
      </label>

      {form.template && (
        <fieldset className="pm-group">
          <legend>{t('part.panel.profile')}</legend>
          <label className="pm-field">
            <span>{t('part.panel.shape')}</span>
            <select
              value={form.template.kind}
              data-testid="sketch-kind"
              onChange={(e) => onChange(withTemplateKind(form, e.target.value as SketchTemplateForm['kind']))}
            >
              {PROFILE_KINDS.map((k) => (
                <option key={k} value={k}>
                  {t(`part.shape.${k}`)}
                </option>
              ))}
            </select>
          </label>
          {form.template.kind === 'path' ? (
            <label className="pm-field pm-field-wide">
              <span>{t('part.panel.pathVertices')}</span>
              <textarea
                rows={5}
                value={form.template.path}
                data-testid="sketch-path"
                onChange={(e) => setTemplate({ path: e.target.value })}
              />
            </label>
          ) : form.template.kind === 'polygon' ? (
            <label className="pm-field pm-field-wide">
              <span>{t('part.panel.vertices')}</span>
              <textarea
                rows={5}
                value={form.template.polygon}
                data-testid="sketch-polygon"
                onChange={(e) => setTemplate({ polygon: e.target.value })}
              />
            </label>
          ) : (
            TEMPLATE_FIELDS[form.template.kind].map((f) => (
              <label className="pm-field" key={f}>
                <span>{t(`part.shape.${f}`)}</span>
                <input
                  value={form.template![f]}
                  data-testid={`sketch-${f}`}
                  onChange={(e) => setTemplate({ [f]: e.target.value })}
                />
              </label>
            ))
          )}
        </fieldset>
      )}

      {dims.length > 0 && form.dimensions && (
        <fieldset className="pm-group">
          <legend>{t('part.panel.sketchDimensions')}</legend>
          {dims.map((d) => (
            <label className="pm-field" key={d.key}>
              <span>{d.label}</span>
              <input
                value={form.dimensions![d.key]}
                data-testid={`dim-${d.key}`}
                onChange={(e) => onChange({ ...form, dimensions: { ...form.dimensions!, [d.key]: e.target.value } })}
              />
            </label>
          ))}
        </fieldset>
      )}

      {shown.parameters.length > 0 && (
        <fieldset className="pm-group">
          <legend>{t('part.panel.parameters')}</legend>
          {shown.parameters.map((p) => (
            <label className="pm-field" key={p.name}>
              <span>{paramCaption(t, spec.type, p.name)}</span>
              <input
                value={form.parameters[p.name] ?? ''}
                data-testid={`param-${p.name}`}
                onChange={(e) => onChange({ ...form, parameters: { ...form.parameters, [p.name]: e.target.value } })}
              />
              {view && view.values[p.name] !== undefined && (
                <em className="pm-value" data-testid={`value-${p.name}`}>
                  = {fmt(view.values[p.name])}
                </em>
              )}
            </label>
          ))}
        </fieldset>
      )}

      {spec.type === 'Frame' && <FrameFields form={form} library={frameLibrary} anchors={frameLibrary?.anchors ?? []} onChange={onChange} />}

      {shown.options.length > 0 && (
        <fieldset className="pm-group">
          <legend>{t('part.panel.options')}</legend>
          {shown.options.map((raw) => {
            const o = isHoleType(spec.type) ? limitOption(raw, form, holeStandards) : raw;
            if (o.freeText) {
              const value = form.options[o.name] ?? o.allowed[0] ?? '';
              const chosen = derivedSources.find((d) => d.id === form.options.sourcePart);
              return (
                <label className="pm-field" key={o.name}>
                  <span>{optionCaption(t, spec.type, o.name)}</span>
                  {o.name === 'mesh' ? (
                    <select
                      value={value}
                      data-testid="option-mesh"
                      onChange={(e) => onChange({ ...form, options: { ...form.options, [o.name]: e.target.value } })}
                    >
                      <option value="">{t('mesh.clip.mesh')}</option>
                      {meshes.map((m) => (
                        <option key={m.id} value={m.id}>
                          {m.id}: {m.label}
                        </option>
                      ))}
                    </select>
                  ) : o.name === 'sourcePart' ? (
                    <select
                      value={value}
                      data-testid={`option-${o.name}`}
                      onChange={(e) => onChange({ ...form, options: { ...form.options, [o.name]: e.target.value } })}
                    >
                      <option value="">{t('part.derived.noSource')}</option>
                      {derivedSources.map((d) => (
                        <option key={d.id} value={d.id}>
                          {d.id}: {d.name}
                        </option>
                      ))}
                    </select>
                  ) : (
                    <>
                      <input
                        value={value}
                        list={`bodies-${spec.type}`}
                        data-testid={`option-${o.name}`}
                        onChange={(e) => onChange({ ...form, options: { ...form.options, [o.name]: e.target.value } })}
                      />
                      <datalist id={`bodies-${spec.type}`}>
                        {(chosen?.bodies ?? []).map((b) => (
                          <option key={b.name} value={b.name} />
                        ))}
                      </datalist>
                    </>
                  )}
                  {o.name === 'bodies' && chosen && (
                    <em className="pm-value" data-testid="derived-bodies">
                      {t('part.derived.sourceBodies', { bodies: chosen.bodies.map((b) => b.name).join(', ') })}
                    </em>
                  )}
                </label>
              );
            }
            return (
              <label className="pm-field" key={o.name}>
                <span>{optionCaption(t, spec.type, o.name)}</span>
                <select
                  value={isHoleType(spec.type) ? optionValue(o, form) : (form.options[o.name] ?? o.allowed[0])}
                  data-testid={`option-${o.name}`}
                  onChange={(e) =>
                    onChange(
                      isHoleType(spec.type)
                        ? withHoleOption(form, o.name, e.target.value, holeStandards)
                        : { ...form, options: { ...form.options, [o.name]: e.target.value } },
                    )
                  }
                >
                  {o.allowed.map((v) => (
                    <option key={v} value={v}>
                      {valueCaption(t, spec.type, v)}
                    </option>
                  ))}
                </select>
              </label>
            );
          })}
          {tableHint && (
            <p className="pm-hint" data-testid="hole-table-hint">
              {tableHint}
            </p>
          )}
        </fieldset>
      )}

      {shown.links.length > 0 && (
        <fieldset className="pm-group">
          <legend>{t('part.panel.links')}</legend>
          {shown.links.map((l) => (
            <label className="pm-field" key={l.name}>
              <span>{slot(l.name)}</span>
              <select
                value={form.links[l.name] ?? ''}
                data-testid={`link-${l.name}`}
                onChange={(e) => onChange({ ...form, links: { ...form.links, [l.name]: e.target.value } })}
              >
                <option value="">{l.optional ? t('part.panel.noLink') : t('part.panel.chooseLink')}</option>
                {eligibleLinks(l, features, position).map((f) => (
                  <option key={f.id} value={f.id}>
                    {f.label} ({caption(t, 'part.feature.', f.type)})
                  </option>
                ))}
              </select>
            </label>
          ))}
        </fieldset>
      )}

      {shown.references.length > 0 && (
        <fieldset className="pm-group">
          <legend>{t('part.panel.references')}</legend>
          {shown.references.map((r) => {
            const picks = form.references[r.name] ?? [];
            const active = activeSlot === r.name;
            return (
              <div className={`pm-slot${active ? ' pm-slot-active' : ''}`} key={r.name} data-testid={`slot-${r.name}`}>
                <div className="pm-slot-head">
                  <span>
                    {slot(r.name)} ({KIND_KEYS[r.kind] ? t(KIND_KEYS[r.kind]) : r.kind}
                    {r.multiple ? t('part.panel.multiple') : ''}
                    {r.optional ? t('part.panel.optional') : ''})
                  </span>
                  <button
                    type="button"
                    data-testid={`slot-pick-${r.name}`}
                    onClick={() => onActivateSlot(active ? null : r.name)}
                  >
                    {active ? t('part.panel.pickDone') : t('part.panel.pick')}
                  </button>
                </div>
                <ul className="pm-picks" data-testid={`picks-${r.name}`}>
                  {picks.map((p, i) => (
                    <li key={`${p.ref.name}-${i}`}>
                      <code>{p.ref.name}</code>
                      <button
                        type="button"
                        aria-label={t('part.panel.unpick')}
                        onClick={() =>
                          onChange({
                            ...form,
                            references: { ...form.references, [r.name]: picks.filter((_, k) => k !== i) },
                          })
                        }
                      >
                        ×
                      </button>
                    </li>
                  ))}
                </ul>
                {onFindMidPairs && r.name === 'faces2' && (
                  <button type="button" data-testid="slot-mid-pairs" onClick={onFindMidPairs}>
                    {t('part.panel.midPairs')}
                  </button>
                )}
                {onExpandChain && r.name === 'edges' && picks.some((p) => p.index !== null) && (
                  <button type="button" data-testid="slot-chain-edges" onClick={onExpandChain}>
                    {t('part.panel.tangentChain')}
                  </button>
                )}
                {active && (
                  <p className="pm-hint">
                    {r.kind === 'edge'
                      ? t('part.panel.pickEdgeHint')
                      : r.kind === 'vertex'
                        ? t('part.panel.pickVertexHint')
                        : t('part.panel.pickFaceHint')}
                  </p>
                )}
              </div>
            );
          })}
        </fieldset>
      )}

      {(shown.tables ?? []).map((ts) => (
        <TableEditor
          key={ts.name}
          spec={ts}
          table={form.tables?.[ts.name] ?? { columns: ts.freeColumns ? [] : ts.columns, rows: [] }}
          onChange={(tb) => onChange({ ...form, tables: { ...(form.tables ?? {}), [ts.name]: tb } })}
          onImportCsv={onImportCsv}
        />
      ))}

      {view && (
        <div className={`pm-preview-state pm-state-${view.state}`} data-testid="panel-state" data-state={view.state}>
          {t('part.panel.state', { state: caption(t, 'part.state.', view.state) })}
          {view.messages.length > 0 && (
            <div>
              {view.messages.map((m, i) => (
                <div key={i}>
                  <KernelMessageText code="message" message={m} />
                </div>
              ))}
            </div>
          )}
          {view.referenceReports
            .filter((r) => r.method !== 'exact')
            .map((r, i) => (
              <div key={i}>
                {t('part.panel.reference', { name: r.name, method: r.method, detail: r.detail })}
              </div>
            ))}
        </div>
      )}
      {missing.length > 0 && (
        <ul className="pm-missing" data-testid="panel-missing">
          {missing.map((m) => (
            <li key={m}>{m}</li>
          ))}
        </ul>
      )}
      <div className="pm-panel-buttons">
        <button type="button" data-testid="panel-preview" onClick={onPreview}>
          {t('part.panel.preview')}
        </button>
        <button type="button" className="pm-primary" data-testid="panel-ok" onClick={onOk}>
          {t('part.panel.ok')}
        </button>
        <button type="button" data-testid="panel-cancel" onClick={onCancel}>
          {t('part.panel.cancel')}
        </button>
      </div>
    </section>
  );
};

export default FeaturePanel;
