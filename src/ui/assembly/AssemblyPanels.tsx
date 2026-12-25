/**
 * Side panels of the assembly page (docs/ui/ASSEMBLY_UI.md): mate, fasteners, interference,
 * BOM, exploded view, pattern and component properties. Panels hold only form state; every
 * action is an AssemblyDocumentHandle call made by AssemblyApp through the callbacks.
 */

import React, { useEffect, useLayoutEffect, useMemo, useState } from 'react';
import { LibraryMaterialSelect } from '../app/LibraryMaterialSelect';
import { clearUserTables, storeUserTable } from '../app/dataLibrary';
import type { LibraryMaterial } from '../app/LibraryMaterialSelect';
import type { Remote } from '../worker/wasmClient';
import type {
  MateInfo,
  MatePreview,
  MateSuggestion,
  Alignment,
  AssemblyKernel,
  AssemblyState,
  Bom,
  DefinitionInfo,
  FastenerDescription,
  FastenerSpec,
  FastenerStandardInfo,
  StandardFamilyInfo,
  StandardTableLoadReport,
  StandardPartDescription,
  StandardPartSpec,
  InterferenceReport,
  MateSpec,
  MateType,
  OccurrenceInfo,
  PartProperties,
} from '../../wasm/bendcore_assembly_api.mjs';
import type { PartSource } from '../app/editorHost';
import type { LibraryImportReport, LibraryItem } from './userLibrary';
import { kernelMessageLine, localizeKernelError } from '../app/kernelMessages';
import { bomTableRows, circleCurve, parseNumberRows } from './assemblyMath';
import type { V3 } from './assemblyMath';
import { massText } from './labels';
import { amountText } from '../drawing/groupDocuments';
import { caption, useI18n } from '../app/i18n';
import {
  MATE_SLOT_TOTAL,
  MATE_TYPES,
  MECHANICAL_MATES,
  allowedMateTypes,
  isGuideMate,
  mateRouteCount,
  mateSlotCount,
  mateValueUnit,
  mechanicalValueUnit,
  suggestMateType,
} from './mateRules';
import { Icon } from '../icons';
import { MATE_ICONS } from './assemblyRibbon';
import type { PickedElement } from './mateRules';

const num = (s: string, fallback = 0) => {
  const v = Number(s.replace(',', '.'));
  return Number.isFinite(v) ? v : fallback;
};

function PickSlot({ title, pick, onClear, testId }: { title: string; pick: PickedElement | null; onClear: () => void; testId: string }) {
  const { t } = useI18n();
  return (
    <div className={`as-slot ${pick ? 'as-slot-filled' : ''}`} data-testid={testId}>
      <span className="as-slot-title">{title}</span>
      {pick ? (
        <>
          <span className="as-slot-label">
            {pick.label} — {caption(t, 'assembly.geometry.', pick.geometry)}
            {pick.entity?.radius !== undefined ? ` R${+pick.entity.radius.toFixed(4)}` : ''}
          </span>
          <button type="button" onClick={onClear} title={t('assembly.slot.clear')}>
            ✕
          </button>
        </>
      ) : (
        <span className="as-muted">{t('assembly.slot.pick')}</span>
      )}
    </div>
  );
}

// ------------------------------------------------------------------ mate

export interface MatePanelProps {
  /** A, B, then the extra elements (symmetry plane / width faces / reference direction). */
  slots: (PickedElement | null)[];
  onClearSlot: (slot: number) => void;
  /** Number of slots the chosen type needs; the page routes the next picks accordingly. */
  onNeed?: (count: number) => void;
  onAdd: (spec: MateSpec) => void;
  /** Type chosen on the ribbon (taken when the picked pair allows it). */
  requestedType?: { type: MateType; serial: number } | null;
  /** The existing mate opened from the tree: the slots hold its references and can be re-picked. */
  editing?: MateInfo | null;
  /** New references of the editing mate: the same mate with the picked A and B (one undo step). */
  onUpdateRefs?: (id: number, spec: MateSpec) => void;
  /** Recognised mate of the picked pair (docs/assembly/ASSEMBLY_DOCUMENT.md, section 18). */
  suggestion?: MateSuggestion | null;
  suggestionError?: string | null;
  previewing?: MatePreview | null;
  onPreview?: () => void;
  onApplySuggestion?: () => void;
  onCancelPreview?: () => void;
}

export const MatePanel: React.FC<MatePanelProps> = ({ slots, onClearSlot, onAdd, onNeed, requestedType = null, editing = null, onUpdateRefs, suggestion = null, suggestionError = null, previewing = null, onPreview, onApplySuggestion, onCancelPreview }) => {
  const { t } = useI18n();
  const [a, b] = slots;
  const allowed = useMemo(() => allowedMateTypes(a, b), [a, b]);
  const [type, setType] = useState<MateType | null>(null);
  const [value, setValue] = useState('0');
  const [alignment, setAlignment] = useState<Alignment>('closest');
  const [internal, setInternal] = useState(false);
  const [valueMax, setValueMax] = useState('0');
  const [fraction, setFraction] = useState('50');
  const [lockRotation, setLockRotation] = useState(false);
  const [oriented, setOriented] = useState(false);
  const [leftHanded, setLeftHanded] = useState(false);
  const [followTangent, setFollowTangent] = useState(false);
  const [limited, setLimited] = useState(false);
  const [mechValue, setMechValue] = useState('0');
  const [yaw, setYaw] = useState('0');
  const [pitchAngle, setPitchAngle] = useState('0');
  const need = mateSlotCount(type, oriented);
  const route = mateRouteCount(type, oriented);
  useEffect(() => {
    onNeed?.(route);
  }, [route, onNeed]);
  useEffect(() => {
    setType((t) => (t && allowed.includes(t) ? t : suggestMateType(a, b)));
  }, [a, b, allowed]);
  useEffect(() => {
    if (requestedType && (!(a && b) || allowed.includes(requestedType.type))) setType(requestedType.type);
  }, [requestedType]);
  const unit = type ? mateValueUnit(type) : null;
  const isLimit = type === 'limit-distance' || type === 'limit-angle';
  const mechUnit = type ? mechanicalValueUnit(type) : null;
  const guide = isGuideMate(type);
  // Guide chains take any number of further elements; the others need all of their slots.
  const complete = !!a && !!b && !!type && (guide || slots.slice(2, need).every(Boolean));
  const add = () => {
    if (!a || !b || !type || !complete) return;
    const spec: MateSpec = {
      type,
      a: a.ref,
      b: b.ref,
      value: type === 'width' ? num(fraction) / 100 : unit ? num(value) : 0,
      alignment,
      internal: type === 'tangent' ? internal : false,
    };
    if (isLimit) spec.max = num(valueMax);
    if (type === 'concentric' && lockRotation) spec.lockRotation = true;
    if (mechUnit) spec.value = num(mechValue);
    if (type === 'hinge') {
      spec.value = limited ? num(value) : 0;
      spec.max = limited ? num(valueMax) : 0;
    }
    if (type === 'screw') spec.leftHanded = leftHanded;
    if (type === 'path') {
      spec.followTangent = followTangent;
      if (followTangent) {
        spec.value = num(yaw);
        spec.max = num(pitchAngle);
      }
    }
    if (guide) {
      const chain = slots.slice(2, MATE_SLOT_TOTAL).filter((s): s is PickedElement => !!s);
      if (chain.length > 0) spec.extra = chain.map((s) => s.ref);
    } else if (need > 2) spec.extra = slots.slice(2, need).map((s) => s!.ref);
    onAdd(spec);
  };
  const extraTitles: Record<string, string[]> = {
    symmetric: [t('assembly.mate.symmetryPlane')],
    width: [t('assembly.mate.widthA2'), t('assembly.mate.widthB2')],
    angle: [t('assembly.mate.reference')],
    hinge: [t('assembly.mate.hingePlaneA'), t('assembly.mate.hingePlaneB')],
  };
  const chainTitle = (i: number) => `${t('assembly.mate.chain')} ${i + 2}`;
  const shownExtra = guide
    ? Math.min(MATE_SLOT_TOTAL - 2, Math.max(1, slots.slice(2).filter(Boolean).length + 1))
    : 0;
  return (
    <div className="as-panel" data-testid="mate-panel">
      <h2>{t('assembly.mate.title')}</h2>
      <PickSlot title="A" pick={a} onClear={() => onClearSlot(0)} testId="mate-slot-a" />
      <PickSlot title="B" pick={b} onClear={() => onClearSlot(1)} testId="mate-slot-b" />
      {Array.from({ length: shownExtra }, (_, i) => (
        <PickSlot
          key={`chain-${i}`}
          title={chainTitle(i)}
          pick={slots[i + 2] ?? null}
          onClear={() => onClearSlot(i + 2)}
          testId={`mate-slot-${i + 3}`}
        />
      ))}
      {(type ? (extraTitles[type] ?? []) : []).slice(0, need - 2).map((title, i) => (
        <PickSlot
          key={title}
          title={title}
          pick={slots[i + 2] ?? null}
          onClear={() => onClearSlot(i + 2)}
          testId={`mate-slot-${i + 3}`}
        />
      ))}
      {suggestion && (
        <div className="as-suggest" data-testid="mate-suggestion" data-kind={suggestion.kind}>
          <strong>{t('assembly.auto.suggested', { kind: caption(t, 'assembly.auto.kind.', suggestion.kind.replace('+', '-')) })}</strong>
          {suggestion.radiusA > 0 && <span className="as-muted"> {t('assembly.auto.radius', { value: Number(suggestion.radiusA.toFixed(3)) })}</span>}
          {previewing && (
            <p className={previewing.success ? 'as-muted' : 'as-warn'} data-testid="mate-preview-state">
              {previewing.success ? t('assembly.auto.previewOk', { dof: previewing.dof }) : t('assembly.auto.previewFail')}
            </p>
          )}
          <div className="as-actions">
            <button type="button" data-testid="mate-preview" onClick={onPreview}>
              {t('assembly.auto.preview')}
            </button>
            <button type="button" className="as-primary" data-testid="mate-apply-suggestion" onClick={onApplySuggestion}>
              {t('assembly.auto.apply')}
            </button>
            {previewing && (
              <button type="button" data-testid="mate-preview-cancel" onClick={onCancelPreview}>
                {t('assembly.auto.cancel')}
              </button>
            )}
          </div>
        </div>
      )}
      {suggestionError && <p className="as-warn" data-testid="mate-suggestion-error">{suggestionError}</p>}
      {a && b && allowed.length === 0 && <p className="as-warn">{t('assembly.mate.sameComponent')}</p>}
      <div className="as-types" role="radiogroup">
        {MATE_TYPES.map((m) => (
          <label key={m} className={allowed.includes(m) ? '' : 'as-disabled'}>
            <input
              type="radio"
              name="mate-type"
              value={m}
              disabled={!allowed.includes(m)}
              checked={type === m}
              onChange={() => setType(m)}
              data-testid={`mate-type-${m}`}
            />
            <Icon name={MATE_ICONS[m]} size={16} />
            {caption(t, 'assembly.mateType.', m)}
          </label>
        ))}
      </div>
      {unit && (
        <label className="as-field">
          {isLimit
            ? unit === 'mm'
              ? t('assembly.mate.minDistance')
              : t('assembly.mate.minAngle')
            : unit === 'mm'
              ? t('assembly.mate.distance')
              : t('assembly.mate.angle')}
          <input data-testid="mate-value" value={value} onChange={(e) => setValue(e.target.value)} />
        </label>
      )}
      {isLimit && (
        <label className="as-field">
          {unit === 'mm' ? t('assembly.mate.maxDistance') : t('assembly.mate.maxAngle')}
          <input data-testid="mate-max" value={valueMax} onChange={(e) => setValueMax(e.target.value)} />
        </label>
      )}
      {mechUnit && (
        <label className="as-field">
          {caption(t, 'assembly.mate.mech.', type!)}
          <input data-testid="mate-mech-value" value={mechValue} onChange={(e) => setMechValue(e.target.value)} />
        </label>
      )}
      {type === 'screw' && (
        <label className="as-field">
          <input
            type="checkbox"
            checked={leftHanded}
            onChange={(e) => setLeftHanded(e.target.checked)}
            data-testid="mate-left-handed"
          />
          {t('assembly.mate.leftHanded')}
        </label>
      )}
      {type === 'path' && (
        <label className="as-field">
          <input
            type="checkbox"
            checked={followTangent}
            onChange={(e) => setFollowTangent(e.target.checked)}
            data-testid="mate-follow-tangent"
          />
          {t('assembly.mate.followTangent')}
        </label>
      )}
      {type === 'path' && followTangent && (
        <>
          <label className="as-field">
            {t('assembly.mate.yaw')}
            <input data-testid="mate-yaw" value={yaw} onChange={(e) => setYaw(e.target.value)} />
          </label>
          <label className="as-field">
            {t('assembly.mate.pitchAngle')}
            <input data-testid="mate-pitch" value={pitchAngle} onChange={(e) => setPitchAngle(e.target.value)} />
          </label>
        </>
      )}
      {type === 'hinge' && (
        <label className="as-field">
          <input
            type="checkbox"
            checked={limited}
            onChange={(e) => setLimited(e.target.checked)}
            data-testid="mate-hinge-limited"
          />
          {t('assembly.mate.hingeLimits')}
        </label>
      )}
      {type === 'hinge' && limited && (
        <>
          <label className="as-field">
            {t('assembly.mate.minAngle')}
            <input data-testid="mate-value" value={value} onChange={(e) => setValue(e.target.value)} />
          </label>
          <label className="as-field">
            {t('assembly.mate.maxAngle')}
            <input data-testid="mate-max" value={valueMax} onChange={(e) => setValueMax(e.target.value)} />
          </label>
        </>
      )}
      {type === 'width' && (
        <label className="as-field">
          {t('assembly.mate.fraction')}
          <input data-testid="mate-fraction" value={fraction} onChange={(e) => setFraction(e.target.value)} />
        </label>
      )}
      {type === 'concentric' && (
        <label className="as-field">
          <input
            type="checkbox"
            checked={lockRotation}
            onChange={(e) => setLockRotation(e.target.checked)}
            data-testid="mate-lock-rotation"
          />
          {t('assembly.mate.lockRotation')}
        </label>
      )}
      {type === 'angle' && (
        <label className="as-field">
          <input
            type="checkbox"
            checked={oriented}
            onChange={(e) => setOriented(e.target.checked)}
            data-testid="mate-oriented"
          />
          {t('assembly.mate.oriented')}
        </label>
      )}
      {type && type !== 'rigid' && type !== 'perpendicular' && (type !== 'angle' || oriented) && !isLimit && type !== 'symmetric' && type !== 'width' && (!MECHANICAL_MATES.includes(type) || type === 'rack-pinion') && (
        <label className="as-field">
          {type === 'tangent' ? t('assembly.mate.side') : t('assembly.mate.alignment')}
          <select value={alignment} onChange={(e) => setAlignment(e.target.value as Alignment)} data-testid="mate-alignment">
            <option value="closest">{t('assembly.mate.closest')}</option>
            <option value="aligned">{t('assembly.mate.aligned')}</option>
            <option value="anti-aligned">{t('assembly.mate.antiAligned')}</option>
          </select>
        </label>
      )}
      {type === 'tangent' && (
        <label className="as-field">
          <input type="checkbox" checked={internal} onChange={(e) => setInternal(e.target.checked)} />
          {t('assembly.mate.internal')}
        </label>
      )}
      <button type="button" className="as-primary" disabled={!complete} onClick={add} data-testid="mate-add">
        {t('assembly.mate.add')}
      </button>
      {editing && onUpdateRefs && (
        <button
          type="button"
          data-testid="mate-update-refs"
          disabled={!a || !b}
          title={t('assembly.mate.updateRefsHint', { name: editing.name || caption(t, 'assembly.mateType.', editing.type) })}
          onClick={() => {
            if (!a || !b) return;
            const spec: MateSpec = {
              type: editing.type,
              name: editing.name,
              a: a.ref,
              b: b.ref,
              value: editing.value,
              max: editing.max,
              alignment: editing.alignment,
              internal: editing.internal,
              lockRotation: editing.lockRotation,
              extra: editing.extra,
            };
            onUpdateRefs(editing.id, spec);
          }}
        >
          {t('assembly.mate.updateRefs')}
        </button>
      )}
    </div>
  );
};

// ------------------------------------------------------------------ fasteners

export interface FastenerPanelProps {
  /** Assembly module in the WASM worker. */
  kernel: Remote<AssemblyKernel>;
  hole: PickedElement | null;
  onClearHole: () => void;
  onInsert: (spec: {
    screw: FastenerSpec;
    headWashers: FastenerSpec[];
    nutWashers: FastenerSpec[];
    nut: FastenerSpec | null;
    allHoles: boolean;
  }) => void;
}

export const FastenerPanel: React.FC<FastenerPanelProps> = ({ kernel, hole, onClearHole, onInsert }) => {
  const { t } = useI18n();
  const [catalog, setCatalog] = useState<FastenerStandardInfo[]>([]);
  useEffect(() => {
    let live = true;
    kernel.fastenerCatalog().then((c) => live && setCatalog(c), () => undefined);
    return () => {
      live = false;
    };
  }, [kernel]);
  const [system, setSystem] = useState<'gost' | 'iso'>('gost');
  const inSystem = catalog.filter((c) => c.gost === (system === 'gost'));
  const screws = inSystem.filter((c) => c.kind === 'hex-bolt' || c.kind === 'socket-head-screw');
  const [screwId, setScrewId] = useState('gost-7798');
  const screw = catalog.find((c) => c.id === screwId) ?? screws[0];
  const [size, setSize] = useState(10);
  const [length, setLength] = useState('40');
  const [headWasher, setHeadWasher] = useState('gost-11371');
  const [nutWasher, setNutWasher] = useState('gost-11371');
  const [nut, setNut] = useState('gost-5915');
  const [allHoles, setAllHoles] = useState(true);
  useEffect(() => {
    // Switching the standard system keeps the same construction through the counterpart.
    const swap = (id: string) => {
      const c = catalog.find((x) => x.id === id);
      if (!c || c.gost === (system === 'gost')) return id;
      return c.counterpart ?? '';
    };
    setScrewId((id) => {
      const s = swap(id);
      return s && screws.some((x) => x.id === s) ? s : screws[0]?.id ?? '';
    });
    setHeadWasher((id) => (id ? swap(id) : id));
    setNutWasher((id) => (id ? swap(id) : id));
    setNut((id) => (id ? swap(id) : id));
    // screws is derived from system.
  }, [system, catalog]);
  const sizes = screw?.sizes ?? [];
  const withSize = (kinds: string[]) => inSystem.filter((c) => kinds.includes(c.kind) && c.sizes.includes(size));
  const washers = withSize(['plain-washer', 'spring-washer']);
  const nuts = withSize(['hex-nut']);
  const screwSpec: FastenerSpec | null = screw ? { standard: screw.id, size, length: num(length) } : null;
  const [described, setDescribed] = useState<{ key: string; description: FastenerDescription | null; error: string }>({
    key: '',
    description: null,
    error: '',
  });
  const specKey = screwSpec && sizes.includes(size) ? JSON.stringify(screwSpec) : '';
  useEffect(() => {
    if (!specKey) return undefined;
    let live = true;
    kernel.describeFastener(JSON.parse(specKey) as FastenerSpec).then(
      (d) => live && setDescribed({ key: specKey, description: d, error: '' }),
      (e: unknown) => live && setDescribed({ key: specKey, description: null, error: (e as Error).message }),
    );
    return () => {
      live = false;
    };
  }, [kernel, specKey]);
  const description = specKey && described.key === specKey ? described.description : null;
  const descriptionError = specKey && described.key === specKey ? described.error : '';
  const valid = (id: string, list: FastenerStandardInfo[]) => (id && list.some((c) => c.id === id) ? id : '');
  const hw = valid(headWasher, washers);
  const nw = valid(nutWasher, washers);
  const nt = valid(nut, nuts);
  const isHole = hole?.entity?.type === 'cylinder';
  const insert = () => {
    if (!screwSpec) return;
    onInsert({
      screw: screwSpec,
      headWashers: hw ? [{ standard: hw, size }] : [],
      nutWashers: nw ? [{ standard: nw, size }] : [],
      nut: nt ? { standard: nt, size } : null,
      allHoles,
    });
  };
  const select = (labelText: string, value: string, set: (v: string) => void, list: FastenerStandardInfo[], testId: string, none = true) => (
    <label className="as-field">
      {labelText}
      <select value={value} onChange={(e) => set(e.target.value)} data-testid={testId}>
        {none && <option value="">{t('assembly.fasteners.none')}</option>}
        {list.map((c) => (
          <option key={c.id} value={c.id}>
            {caption(t, 'assembly.fastenerKind.', c.kind)} {c.designation}
          </option>
        ))}
      </select>
    </label>
  );
  return (
    <div className="as-panel" data-testid="fastener-panel">
      <h2>{t('assembly.fasteners.title')}</h2>
      <div className="as-types">
        <label>
          <input type="radio" checked={system === 'gost'} onChange={() => setSystem('gost')} data-testid="fastener-gost" />
          {t('assembly.fasteners.gost')}
        </label>
        <label>
          <input type="radio" checked={system === 'iso'} onChange={() => setSystem('iso')} data-testid="fastener-iso" />
          ISO
        </label>
      </div>
      {select(t('assembly.fasteners.screw'), screw?.id ?? '', setScrewId, screws, 'fastener-screw', false)}
      <label className="as-field">
        {t('assembly.fasteners.size')}
        <select value={size} onChange={(e) => setSize(Number(e.target.value))} data-testid="fastener-size">
          {sizes.map((d) => (
            <option key={d} value={d}>
              M{d}
            </option>
          ))}
        </select>
      </label>
      <label className="as-field">
        {t('assembly.fasteners.length')}
        <input value={length} onChange={(e) => setLength(e.target.value)} data-testid="fastener-length" />
      </label>
      {select(t('assembly.fasteners.headWasher'), hw, setHeadWasher, washers, 'fastener-head-washer')}
      {select(t('assembly.fasteners.nutWasher'), nw, setNutWasher, washers, 'fastener-nut-washer')}
      {select(t('assembly.fasteners.nut'), nt, setNut, nuts, 'fastener-nut')}
      {description && (
        <p className="as-muted" data-testid="fastener-description">
          {t('assembly.fasteners.mass', { designation: description.designation, mass: massText(description.mass) })}
          {screw && !screw.verified ? t('assembly.fasteners.unverified') : ''}
        </p>
      )}
      {descriptionError && <p className="as-warn">{descriptionError}</p>}
      <PickSlot title={t('assembly.fasteners.hole')} pick={hole} onClear={onClearHole} testId="fastener-hole" />
      {hole && !isHole && <p className="as-warn">{t('assembly.fasteners.pickHole')}</p>}
      <label className="as-field">
        <input type="checkbox" checked={allHoles} onChange={(e) => setAllHoles(e.target.checked)} data-testid="fastener-all" />
        {t('assembly.fasteners.allHoles')}
      </label>
      <p className="as-hint">{t('assembly.fasteners.hint')}</p>
      <button type="button" className="as-primary" disabled={!isHole || !screwSpec} onClick={insert} data-testid="fastener-insert">
        {t('assembly.fasteners.insert')}
      </button>
    </div>
  );
};

// ------------------------------------------------------------------ standard parts

export interface StandardPartPanelProps {
  /** Assembly module in the WASM worker. */
  kernel: Remote<AssemblyKernel>;
  onInsert: (spec: StandardPartSpec) => void;
  /** Inserted parts whose table rows have changed, and the command that rebuilds them. */
  outdated: number;
  onUpdate: () => void;
  /** The tables of the user have changed. */
  onTablesChanged: () => void;
}

export const StandardPartPanel: React.FC<StandardPartPanelProps> = ({ kernel, onInsert, outdated, onUpdate, onTablesChanged }) => {
  const { t } = useI18n();
  const [catalog, setCatalog] = useState<StandardFamilyInfo[]>([]);
  const [tables, setTables] = useState(0);
  const [report, setReport] = useState<StandardTableLoadReport | null>(null);
  useEffect(() => {
    let live = true;
    kernel.standardPartCatalog().then((c) => live && setCatalog(c), () => undefined);
    return () => {
      live = false;
    };
  }, [kernel, tables]);
  const changed = () => {
    setTables((n) => n + 1);
    onTablesChanged();
  };
  const loadTable = async (file: File) => {
    const text = await file.text();
    const result = await kernel.loadStandardTable('user', text);
    setReport(result);
    if (!result.ok) return;
    storeUserTable(text);
    changed();
  };
  const removeTables = async () => {
    clearUserTables();
    await kernel.clearStandardTables('user');
    setReport(null);
    changed();
  };
  const [familyId, setFamilyId] = useState('ball-radial');
  const [chosen, setChosen] = useState('');
  const family = catalog.find((f) => f.id === familyId) ?? catalog[0];
  const designation = family?.designations.includes(chosen) ? chosen : family?.designations[0] ?? '';
  const lengths = family?.lengths[designation] ?? [];
  const [chosenLength, setChosenLength] = useState(0);
  const length = lengths.includes(chosenLength) ? chosenLength : family?.defaultLengths[designation] ?? 0;
  const specKey =
    family && designation ? JSON.stringify({ family: family.id, designation, ...(lengths.length ? { length } : {}) }) : '';
  const [described, setDescribed] = useState<{ key: string; description: StandardPartDescription | null; error: string }>({
    key: '',
    description: null,
    error: '',
  });
  useEffect(() => {
    if (!specKey) return undefined;
    let live = true;
    kernel.describeStandardPart(JSON.parse(specKey) as StandardPartSpec).then(
      (d) => live && setDescribed({ key: specKey, description: d, error: '' }),
      (e: unknown) => live && setDescribed({ key: specKey, description: null, error: (e as Error).message }),
    );
    return () => {
      live = false;
    };
  }, [kernel, specKey]);
  const description = specKey && described.key === specKey ? described.description : null;
  const error = specKey && described.key === specKey ? described.error : '';
  return (
    <div className="as-panel" data-testid="standard-panel">
      <h2>{t('assembly.standard.title')}</h2>
      <label className="as-field">
        {t('assembly.standard.family')}
        <select value={family?.id ?? ''} onChange={(e) => setFamilyId(e.target.value)} data-testid="standard-family">
          {catalog.map((f) => (
            <option key={f.id} value={f.id}>
              {caption(t, 'assembly.standardFamily.', f.id)} — {f.standard}
            </option>
          ))}
        </select>
      </label>
      <label className="as-field">
        {t('assembly.standard.size')}
        <select value={designation} onChange={(e) => setChosen(e.target.value)} data-testid="standard-size">
          {family?.designations.map((d) => (
            <option key={d} value={d}>
              {d}
            </option>
          ))}
        </select>
      </label>
      {lengths.length > 0 && (
        <label className="as-field">
          {t('assembly.standard.length')}
          <select value={String(length)} onChange={(e) => setChosenLength(Number(e.target.value))} data-testid="standard-length">
            {lengths.map((l) => (
              <option key={l} value={String(l)}>
                {l}
              </option>
            ))}
          </select>
        </label>
      )}
      {description && (
        <p className="as-muted" data-testid="standard-description">
          {t('assembly.fasteners.mass', { designation: description.designation, mass: massText(description.mass) })}
          {family && !family.verified ? t('assembly.fasteners.unverified') : ''}
        </p>
      )}
      {error && <p className="as-warn">{error}</p>}
      {family?.rows?.[designation] && (
        <p className="as-muted" data-testid="standard-status">
          {t(family.rows[designation].verified ? 'assembly.standard.verified' : 'assembly.standard.notVerified')}{' '}
          {t('assembly.standard.level', { level: t(`assembly.standard.level.${family.rows[designation].level}`) })}{' '}
          {t('assembly.standard.familyVerified', {
            verified: Object.values(family.rows).filter((r) => r.verified).length,
            total: Object.keys(family.rows).length,
          })}
        </p>
      )}
      <p className="as-hint">{t('assembly.standard.hint')}</p>
      <button
        type="button"
        className="as-primary"
        disabled={!description}
        onClick={() => onInsert(JSON.parse(specKey) as StandardPartSpec)}
        data-testid="standard-insert"
      >
        {t('assembly.standard.insert')}
      </button>
      <label className="as-field">
        {t('assembly.standard.loadTable')}
        <input
          type="file"
          accept=".json"
          data-testid="standard-table-file"
          onChange={(e) => {
            const file = e.target.files?.[0];
            e.target.value = '';
            if (file) void loadTable(file);
          }}
        />
      </label>
      {report && (
        <div className={report.ok ? 'as-muted' : 'as-warn'} data-testid="standard-table-report">
          {report.ok
            ? t('assembly.standard.tableLoaded', { table: report.tableId, replaced: report.replaced, added: report.added })
            : t('assembly.standard.tableErrors')}
          {report.errors.length > 0 && (
            <ul>
              {report.errors.slice(0, 20).map((e) => (
                <li key={e}>{e}</li>
              ))}
            </ul>
          )}
        </div>
      )}
      <button type="button" onClick={() => void removeTables()} data-testid="standard-table-clear">
        {t('assembly.standard.clearTables')}
      </button>
      <button type="button" disabled={outdated === 0} onClick={onUpdate} data-testid="standard-update">
        {t('assembly.standard.update', { count: outdated })}
      </button>
      {outdated === 0 && <p className="as-muted">{t('assembly.standard.upToDate')}</p>}
    </div>
  );
};

// ------------------------------------------------------------------ user part library

export interface LibraryPanelProps {
  items: LibraryItem[];
  /** Part tabs and recent part files that can be added. */
  openParts: PartSource[];
  /** Resolves when the part passed the check and was stored; rejects with the reason. */
  onAdd: (fileName: string, text: string) => Promise<void>;
  onRemove: (source: string) => void;
  onInsert: (item: LibraryItem, configuration: string) => void;
  /** The text of a library file: every item is checked, the report lists the conflicts of the names. */
  onImport: (text: string, replace: boolean) => Promise<LibraryImportReport>;
  /** Saves the library as a library file. */
  onExport: () => void;
}

export const LibraryPanel: React.FC<LibraryPanelProps> = ({ items, openParts, onAdd, onRemove, onInsert, onImport, onExport }) => {
  const { t } = useI18n();
  const [source, setSource] = useState('');
  const [size, setSize] = useState('');
  const [open, setOpen] = useState('');
  const [error, setError] = useState('');
  const [replace, setReplace] = useState(false);
  const [report, setReport] = useState<LibraryImportReport | null>(null);
  const item = items.find((i) => i.source === source) ?? items[0];
  const configuration = item?.sizes.some((c) => c.designation === size) ? size : item?.sizes[0]?.designation ?? '';
  const add = (fileName: string, text: string) =>
    onAdd(fileName, text).then(
      () => setError(''),
      (e: unknown) => setError(kernelMessageLine(localizeKernelError(t, e))),
    );
  return (
    <div className="as-panel" data-testid="library-panel">
      <h2>{t('assembly.library.title')}</h2>
      <p className="as-hint">{t('assembly.library.hint')}</p>
      <label className="as-field">
        {t('assembly.library.file')}
        <input
          type="file"
          accept=".json"
          data-testid="library-file"
          onChange={(e) => {
            const file = e.target.files?.[0];
            e.target.value = '';
            if (file) void file.text().then((text) => add(file.name, text));
          }}
        />
      </label>
      <label className="as-field">
        {t('assembly.library.import')}
        <input
          type="file"
          accept=".json"
          data-testid="library-import"
          onChange={(e) => {
            const file = e.target.files?.[0];
            e.target.value = '';
            if (!file) return;
            void file
              .text()
              .then((text) => onImport(text, replace))
              .then(
                (r) => {
                  setError('');
                  setReport(r);
                },
                (err: unknown) => {
                  setReport(null);
                  setError(kernelMessageLine(localizeKernelError(t, err)));
                },
              );
          }}
        />
      </label>
      <label className="as-field">
        <input type="checkbox" checked={replace} onChange={(e) => setReplace(e.target.checked)} data-testid="library-replace" />{' '}
        {t('assembly.library.replaceConflicts')}
      </label>
      {report && (
        <div className="as-muted" data-testid="library-import-report">
          <p>
            {t('assembly.library.importReport', {
              added: report.added.length,
              replaced: report.replaced.length,
              conflicts: report.conflicts.length,
              failed: report.failed.length,
            })}
          </p>
          {report.conflicts.length > 0 && <p>{t('assembly.library.importConflicts', { names: report.conflicts.join(', ') })}</p>}
          {report.failed.map((f) => (
            <p key={f.source} className="as-warn">
              {t('assembly.library.importFailed', { source: f.source, message: kernelMessageLine(localizeKernelError(t, { code: f.code ?? 'other', message: f.message })) })}
            </p>
          ))}
        </div>
      )}
      <button type="button" disabled={items.length === 0} onClick={onExport} data-testid="library-export">
        {t('assembly.library.export')}
      </button>
      {openParts.length > 0 && (
        <div className="as-field">
          <select value={open} onChange={(e) => setOpen(e.target.value)} data-testid="library-open-part">
            <option value="">{t('assembly.library.fromOpen')}</option>
            {openParts.map((p, i) => (
              <option key={p.name} value={String(i)}>
                {p.name}
              </option>
            ))}
          </select>
          <button
            type="button"
            disabled={open === ''}
            data-testid="library-add-open"
            onClick={() => {
              const p = openParts[Number(open)];
              if (p) void add(p.name, p.text);
            }}
          >
            {t('assembly.library.add')}
          </button>
        </div>
      )}
      {error && (
        <p className="as-warn" data-testid="library-error">
          {error}
        </p>
      )}
      {!item && <p className="as-muted">{t('assembly.library.empty')}</p>}
      {item && (
        <>
          <label className="as-field">
            {t('assembly.library.part')}
            <select value={item.source} onChange={(e) => setSource(e.target.value)} data-testid="library-item">
              {items.map((i) => (
                <option key={i.source} value={i.source}>
                  {i.title}
                </option>
              ))}
            </select>
          </label>
          <label className="as-field">
            {t('assembly.standard.size')}
            <select value={configuration} onChange={(e) => setSize(e.target.value)} data-testid="library-size">
              {item.sizes.map((c) => (
                <option key={c.designation} value={c.designation}>
                  {c.fullDesignation || c.designation}
                  {c.name ? ` — ${c.name}` : ''}
                </option>
              ))}
            </select>
          </label>
          <p className="as-muted">{t('assembly.library.references', { names: item.mateReferences.join(', ') })}</p>
          <button type="button" className="as-primary" onClick={() => onInsert(item, configuration)} data-testid="library-insert">
            {t('assembly.library.insert')}
          </button>
          <button type="button" onClick={() => onRemove(item.source)} data-testid="library-remove">
            {t('assembly.library.remove')}
          </button>
        </>
      )}
    </div>
  );
};

// ------------------------------------------------------------------ interference

export interface InterferencePanelProps {
  report: InterferenceReport | null;
  /** Touching and coincident-face contacts are listed. */
  showTouching: boolean;
  /** Overlaps of fasteners in threaded holes are listed. */
  showThreads: boolean;
  /** Level 2 options of the document (docs/assembly/ANALYSIS.md, section 4). */
  fastenerFilter: boolean;
  separateCoincidentFaces: boolean;
  selectedPair: number | null;
  onCheck: () => void;
  onShowTouching: (show: boolean) => void;
  onShowThreads: (show: boolean) => void;
  onFastenerFilter: (on: boolean) => void;
  onSeparateCoincidentFaces: (on: boolean) => void;
  onSelectPair: (index: number | null) => void;
}

/** Interference kinds of a report row: the ones that are errors and the ones that are not. */
const isContactKind = (kind: string) => kind === 'touching' || kind === 'coincidentFaces';

export const InterferencePanel: React.FC<InterferencePanelProps> = ({
  report,
  showTouching,
  showThreads,
  fastenerFilter,
  separateCoincidentFaces,
  selectedPair,
  onCheck,
  onShowTouching,
  onShowThreads,
  onFastenerFilter,
  onSeparateCoincidentFaces,
  onSelectPair,
}) => {
  const { t } = useI18n();
  const pairs = report
    ? report.pairs
        .map((p, i) => ({ ...p, i }))
        .filter((p) => p.kind === 'interference' || (isContactKind(p.kind) ? showTouching : showThreads))
    : [];
  const count = (pred: (kind: string) => boolean) => (report ? report.pairs.filter((p) => pred(p.kind)).length : 0);
  const rowClass = (kind: string) => (kind === 'interference' ? 'as-interference' : kind === 'fastenerThread' ? 'as-thread' : 'as-touching');
  return (
    <div className="as-panel" data-testid="interference-panel">
      <h2>{t('assembly.interference.title')}</h2>
      <button type="button" className="as-primary" onClick={onCheck} data-testid="interference-check">
        {t('assembly.interference.check')}
      </button>
      <label className="as-field">
        <input type="checkbox" checked={fastenerFilter} onChange={(e) => onFastenerFilter(e.target.checked)} data-testid="interference-fastener-filter" />
        {t('assembly.interference.fastenerFilter')}
      </label>
      <label className="as-field">
        <input type="checkbox" checked={separateCoincidentFaces} onChange={(e) => onSeparateCoincidentFaces(e.target.checked)} data-testid="interference-coincident" />
        {t('assembly.interference.coincidentFaces')}
      </label>
      <label className="as-field">
        <input type="checkbox" checked={showTouching} onChange={(e) => onShowTouching(e.target.checked)} data-testid="interference-show-touching" />
        {t('assembly.interference.touching')}
      </label>
      <label className="as-field">
        <input type="checkbox" checked={showThreads} onChange={(e) => onShowThreads(e.target.checked)} data-testid="interference-show-threads" />
        {t('assembly.interference.threads')}
      </label>
      {report && (
        <p data-testid="interference-summary">
          {t('assembly.interference.summary', {
            interfering: count((k) => k === 'interference'),
            threads: count((k) => k === 'fastenerThread'),
            coincident: count((k) => k === 'coincidentFaces'),
            touching: count((k) => k === 'touching'),
            pairs: report.totalPairs,
            candidates: report.candidatePairs,
            volume: report.totalVolume.toFixed(3),
          })}
        </p>
      )}
      <ul className="as-list">
        {pairs.map((p) => (
          <li
            key={p.i}
            className={`as-row ${rowClass(p.kind)} ${selectedPair === p.i ? 'as-selected' : ''}`}
            onClick={() => onSelectPair(selectedPair === p.i ? null : p.i)}
            data-testid={`interference-pair-${p.i}`}
            data-kind={p.kind}
            data-volume={p.volume}
          >
            <span className="as-name">
              {report!.parts[p.a].pathName} ↔ {report!.parts[p.b].pathName}
            </span>
            <span className="as-status">
              {p.kind === 'interference'
                ? t('assembly.interference.volume', { volume: p.volume.toFixed(3) })
                : p.kind === 'fastenerThread'
                  ? t('assembly.interference.thread', { volume: p.volume.toFixed(3) })
                  : p.kind === 'coincidentFaces'
                    ? t('assembly.interference.coincident', { area: p.coincidentArea.toFixed(3) })
                    : t('assembly.interference.touch')}
            </span>
          </li>
        ))}
      </ul>
    </div>
  );
};

// ------------------------------------------------------------------ BOM

export const BomPanel: React.FC<{ bom: Bom | null; mode: 'flat' | 'structured'; onMode: (m: 'flat' | 'structured') => void }> = ({
  bom,
  mode,
  onMode,
}) => {
  const { t } = useI18n();
  return (
  <div className="as-panel as-wide" data-testid="bom-panel">
    <h2>{t('assembly.bom.title')}</h2>
    <div className="as-types">
      <label>
        <input type="radio" checked={mode === 'flat'} onChange={() => onMode('flat')} data-testid="bom-flat" />
        {t('assembly.bom.flat')}
      </label>
      <label>
        <input type="radio" checked={mode === 'structured'} onChange={() => onMode('structured')} data-testid="bom-structured" />
        {t('assembly.bom.structured')}
      </label>
    </div>
    {bom && (
      <table className="as-bom" data-testid="bom-table">
        <thead>
          <tr>
            <th>{t('assembly.bom.position')}</th>
            <th>{t('assembly.bom.designation')}</th>
            <th>{t('assembly.bom.name')}</th>
            <th>{t('assembly.bom.material')}</th>
            <th>{t('assembly.bom.quantity')}</th>
            <th>{t('assembly.bom.unitMass')}</th>
            <th>{t('assembly.bom.mass')}</th>
          </tr>
        </thead>
        <tbody>
          {bomTableRows(bom.rows).map((r) => (
            <React.Fragment key={`${r.positionPath}-${r.definition}`}>
            <tr className={r.kind === 'assembly' ? 'as-bom-assembly' : ''}>
              <td>{r.positionPath}</td>
              <td>{r.designation}</td>
              <td style={{ paddingLeft: 4 + r.level * 12 }} data-testid="bom-name">
                {r.name}
              </td>
              <td>{r.material}</td>
              <td data-testid="bom-quantity">{r.quantity}</td>
              <td>{massText(r.unitMass)}</td>
              <td>{massText(r.totalMass)}</td>
            </tr>
            {/* A part with lengthwise stock that is not one piece of itself (a frame as one component). */}
            {r.stock.length > 1 &&
              r.stock.map((s, i) => (
                <tr key={i} className="as-bom-stock" data-testid="bom-stock">
                  <td />
                  <td />
                  <td style={{ paddingLeft: 16 + r.level * 12 }}>{`${s.profile}, L = ${amountText(s.length)}`}</td>
                  <td />
                  <td>{s.quantity * r.quantity}</td>
                  <td>{massText(s.mass)}</td>
                  <td>{massText(s.mass * s.quantity * r.quantity)}</td>
                </tr>
              ))}
            </React.Fragment>
          ))}
        </tbody>
        <tfoot>
          <tr>
            <td colSpan={4}>{t('assembly.bom.total')}</td>
            <td data-testid="bom-total-parts">{bom.totalParts}</td>
            <td />
            <td data-testid="bom-total-mass">{massText(bom.totalMass)}</td>
          </tr>
        </tfoot>
      </table>
    )}
    {bom && bom.materials.length > 0 && (
      <table className="as-bom" data-testid="bom-materials">
        <caption>{t('assembly.bom.materials')}</caption>
        <thead>
          <tr>
            <th>{t('assembly.bom.name')}</th>
            <th>{t('assembly.bom.material')}</th>
            <th>{t('assembly.bom.pieces')}</th>
            <th>{t('assembly.bom.length')}</th>
            <th>{t('assembly.bom.mass')}</th>
          </tr>
        </thead>
        <tbody>
          {bom.materials.map((m) => (
            <tr key={`${m.profile}|${m.material}`}>
              <td data-testid="bom-material-profile">{m.profile}</td>
              <td>{m.material}</td>
              <td data-testid="bom-material-pieces">{m.pieces}</td>
              <td data-testid="bom-material-length">{amountText(m.length / 1000)}</td>
              <td>{massText(m.mass)}</td>
            </tr>
          ))}
        </tbody>
      </table>
    )}
    <p className="as-hint">{t('assembly.bom.hint')}</p>
  </div>
  );
};

// ------------------------------------------------------------------ exploded view

/** A step of a new exploded view as the panel builds it (angles in degrees). */
export interface ExplodeStepDraft {
  occurrences: number[];
  nested?: number[][];
  kind?: 'linear' | 'rotate' | 'radial';
  direction?: V3;
  pivot?: V3;
  axis?: V3;
  angle?: number;
  distance: number;
  frame?: 'world' | 'parent';
  reference?: 'boxCenter' | 'massCenter';
}

export interface ExplodePanelProps {
  state: AssemblyState;
  view: number | null;
  progress: number;
  selectedComponent: number | null;
  /** Nested occurrence picked in the tree (path of two or more ids). */
  selectedNested?: number[] | null;
  /** The animation runs: 'explode' or 'assemble'. */
  playing?: 'explode' | 'assemble' | null;
  onSelectView: (index: number | null) => void;
  onProgress: (p: number) => void;
  onAddView: (view: { name: string; sequential: boolean; steps: ExplodeStepDraft[] }) => void;
  onRemoveView: (index: number) => void;
  /** Explode by the mates or radially from the Z axis through the pivot. */
  onAutoView?: (options: {
    mode: 'mates' | 'radial';
    gap: number;
    distance: number;
    pivot: V3;
    axis: V3;
    avoidCollisions: boolean;
  }) => void;
  onPlay?: (mode: 'explode' | 'assemble' | null) => void;
  onShowLines?: (index: number, show: boolean) => void;
  onAnimation?: (index: number, animation: { duration: number; easing: 'linear' | 'easeInOut' }) => void;
}

const DIRECTIONS: Record<string, V3> = {
  '+X': [1, 0, 0],
  '−X': [-1, 0, 0],
  '+Y': [0, 1, 0],
  '−Y': [0, -1, 0],
  '+Z': [0, 0, 1],
  '−Z': [0, 0, -1],
};

export const ExplodePanel: React.FC<ExplodePanelProps> = ({
  state,
  view,
  progress,
  selectedComponent,
  selectedNested = null,
  playing = null,
  onSelectView,
  onProgress,
  onAddView,
  onRemoveView,
  onAutoView,
  onPlay,
  onShowLines,
  onAnimation,
}) => {
  const { t } = useI18n();
  const [steps, setSteps] = useState<ExplodeStepDraft[]>([]);
  const [kind, setKind] = useState<'linear' | 'rotate' | 'radial'>('linear');
  const [direction, setDirection] = useState('+Z');
  const [distance, setDistance] = useState('50');
  const [angle, setAngle] = useState('90');
  const [pivot, setPivot] = useState<[string, string, string]>(['0', '0', '0']);
  const [sequential, setSequential] = useState(true);
  const [gap, setGap] = useState('10');
  const [duration, setDuration] = useState('4');
  const [frame, setFrame] = useState<'world' | 'parent'>('parent');
  const [reference, setReference] = useState<'boxCenter' | 'massCenter'>('massCenter');
  const [avoid, setAvoid] = useState(true);
  const [name, setName] = useState(() => t('assembly.explode.defaultName'));
  const current = view !== null ? state.explodedViews[view] : null;
  const full = current ? current.fullProgress ?? current.steps.length : 0;
  const nameOf = (id: number) => state.occurrences.find((o) => o.id === id)?.name ?? String(id);
  // Name of a nested occurrence by its path (parent / ... / occurrence).
  const nestedName = (path: number[]) => {
    const names: string[] = [];
    let list = state.occurrences;
    for (const id of path) {
      const o = list.find((x) => x.id === id);
      if (!o) return path.join('/');
      names.push(o.name);
      list = o.children ?? [];
    }
    return names.join(' / ');
  };
  const pivotV3 = (): V3 => [num(pivot[0]), num(pivot[1]), num(pivot[2])];
  const draft = (extra: { occurrences: number[]; nested?: number[][] }): ExplodeStepDraft => {
    const own = extra.nested ? { ...extra, frame } : extra;
    return kind === 'linear'
      ? { ...own, kind, direction: DIRECTIONS[direction], distance: num(distance) }
      : kind === 'rotate'
        ? { ...own, kind, pivot: pivotV3(), axis: DIRECTIONS[direction], angle: num(angle), distance: num(distance) }
        : { ...own, kind, pivot: pivotV3(), axis: DIRECTIONS[direction], distance: num(distance), reference };
  };
  const describe = (s: ExplodeStepDraft) => {
    const names = [...s.occurrences.map(nameOf), ...(s.nested ?? []).map(nestedName)].join(', ');
    if (s.kind === 'rotate')
      return t('assembly.explode.stepRotate', { names, angle: s.angle ?? 0, distance: s.distance, axis: (s.axis ?? []).join(', ') });
    if (s.kind === 'radial') return t('assembly.explode.stepRadial', { names, distance: s.distance, axis: (s.axis ?? []).join(', ') });
    return t('assembly.explode.step', { names, distance: s.distance, direction: (s.direction ?? []).join(', ') });
  };
  return (
    <div className="as-panel" data-testid="explode-panel">
      <h2>{t('assembly.explode.title')}</h2>
      <ul className="as-list">
        {state.explodedViews.map((v, i) => (
          <li key={i} className={`as-row ${view === i ? 'as-selected' : ''}`} onClick={() => onSelectView(view === i ? null : i)}>
            <span className="as-name">
              {t('assembly.explode.steps', { name: v.name, count: v.steps.length })}
            </span>
            <span className="as-actions" onClick={(e) => e.stopPropagation()}>
              <button type="button" onClick={() => onRemoveView(i)} title={t('assembly.explode.remove')}>
                ✕
              </button>
            </span>
          </li>
        ))}
      </ul>
      {current && (
        <>
          <label className="as-field">
            {current.sequential === false
              ? t('assembly.explode.progressTogether', { progress: progress.toFixed(2) })
              : t('assembly.explode.progress', { progress: progress.toFixed(2), count: current.steps.length })}
            <input
              type="range"
              min={0}
              max={full}
              step={0.05}
              value={progress}
              onChange={(e) => onProgress(Number(e.target.value))}
              data-testid="explode-slider"
            />
          </label>
          {onPlay && (
            <div className="as-actions">
              <button type="button" data-testid="explode-play" disabled={playing !== null} onClick={() => onPlay('explode')}>
                {t('assembly.explode.playExplode')}
              </button>
              <button type="button" data-testid="explode-play-assemble" disabled={playing !== null} onClick={() => onPlay('assemble')}>
                {t('assembly.explode.playAssemble')}
              </button>
              <button type="button" data-testid="explode-stop" disabled={playing === null} onClick={() => onPlay(null)}>
                {t('assembly.explode.stop')}
              </button>
            </div>
          )}
          {onAnimation && (
            <label className="as-field">
              {t('assembly.explode.duration')}
              <input
                value={duration}
                onChange={(e) => setDuration(e.target.value)}
                onBlur={() => num(duration) > 0 && onAnimation(view as number, { duration: num(duration), easing: current.animation?.easing ?? 'easeInOut' })}
                data-testid="explode-duration"
              />
            </label>
          )}
          {onShowLines && (
            <label className="as-field">
              <input
                type="checkbox"
                checked={current.showLines !== false}
                onChange={(e) => onShowLines(view as number, e.target.checked)}
                data-testid="explode-lines"
              />
              {t('assembly.explode.lines')}
            </label>
          )}
        </>
      )}
      {onAutoView && (
        <>
          <h2>{t('assembly.explode.auto')}</h2>
          <label className="as-field">
            {t('assembly.explode.gap')}
            <input value={gap} onChange={(e) => setGap(e.target.value)} data-testid="explode-gap" />
          </label>
          <label className="as-field">
            <input type="checkbox" checked={avoid} onChange={(e) => setAvoid(e.target.checked)} data-testid="explode-avoid" />
            {t('assembly.explode.avoid')}
          </label>
          <button
            type="button"
            data-testid="explode-auto-mates"
            onClick={() =>
              onAutoView({ mode: 'mates', gap: num(gap), distance: num(distance), pivot: pivotV3(), axis: DIRECTIONS[direction], avoidCollisions: avoid })
            }
          >
            {t('assembly.explode.autoMates')}
          </button>
          <button
            type="button"
            data-testid="explode-auto-radial"
            onClick={() =>
              onAutoView({ mode: 'radial', gap: num(gap), distance: num(distance), pivot: pivotV3(), axis: DIRECTIONS[direction], avoidCollisions: avoid })
            }
          >
            {t('assembly.explode.autoRadial')}
          </button>
        </>
      )}
      <h2>{t('assembly.explode.newView')}</h2>
      <label className="as-field">
        {t('assembly.explode.name')}
        <input value={name} onChange={(e) => setName(e.target.value)} />
      </label>
      <label className="as-field">
        {t('assembly.explode.kind')}
        <select value={kind} onChange={(e) => setKind(e.target.value as 'linear' | 'rotate' | 'radial')} data-testid="explode-kind">
          <option value="linear">{t('assembly.explode.kindLinear')}</option>
          <option value="rotate">{t('assembly.explode.kindRotate')}</option>
          <option value="radial">{t('assembly.explode.kindRadial')}</option>
        </select>
      </label>
      <label className="as-field">
        {kind === 'linear' ? t('assembly.explode.direction') : t('assembly.explode.axis')}
        <select value={direction} onChange={(e) => setDirection(e.target.value)} data-testid="explode-direction">
          {Object.keys(DIRECTIONS).map((d) => (
            <option key={d}>{d}</option>
          ))}
        </select>
      </label>
      {kind !== 'linear' && (
        <label className="as-field">
          {t('assembly.explode.pivot')}
          <span>
            {[0, 1, 2].map((k) => (
              <input
                key={k}
                size={5}
                value={pivot[k]}
                data-testid={`explode-pivot-${'xyz'[k]}`}
                onChange={(e) => setPivot(pivot.map((v, j) => (j === k ? e.target.value : v)) as [string, string, string])}
              />
            ))}
          </span>
        </label>
      )}
      {kind === 'rotate' && (
        <label className="as-field">
          {t('assembly.explode.angle')}
          <input value={angle} onChange={(e) => setAngle(e.target.value)} data-testid="explode-angle" />
        </label>
      )}
      {selectedNested !== null && (
        <label className="as-field">
          {t('assembly.explode.frame')}
          <select value={frame} onChange={(e) => setFrame(e.target.value as 'world' | 'parent')} data-testid="explode-frame">
            <option value="parent">{t('assembly.explode.frameParent')}</option>
            <option value="world">{t('assembly.explode.frameWorld')}</option>
          </select>
        </label>
      )}
      {kind === 'radial' && (
        <label className="as-field">
          {t('assembly.explode.reference')}
          <select
            value={reference}
            onChange={(e) => setReference(e.target.value as 'boxCenter' | 'massCenter')}
            data-testid="explode-reference"
          >
            <option value="massCenter">{t('assembly.explode.referenceMass')}</option>
            <option value="boxCenter">{t('assembly.explode.referenceBox')}</option>
          </select>
        </label>
      )}
      <label className="as-field">
        {kind === 'rotate' ? t('assembly.explode.travel') : t('assembly.explode.distance')}
        <input value={distance} onChange={(e) => setDistance(e.target.value)} data-testid="explode-distance" />
      </label>
      <label className="as-field">
        <input type="checkbox" checked={sequential} onChange={(e) => setSequential(e.target.checked)} data-testid="explode-sequential" />
        {t('assembly.explode.sequential')}
      </label>
      <button
        type="button"
        disabled={selectedComponent === null || selectedNested !== null}
        onClick={() => selectedComponent !== null && setSteps([...steps, draft({ occurrences: [selectedComponent] })])}
        data-testid="explode-add-step"
      >
        {t('assembly.explode.addStep')}
      </button>
      <button
        type="button"
        disabled={selectedNested === null}
        onClick={() => selectedNested !== null && setSteps([...steps, draft({ occurrences: [], nested: [selectedNested] })])}
        data-testid="explode-add-nested-step"
      >
        {t('assembly.explode.addNestedStep')}
      </button>
      <ol className="as-list">
        {steps.map((s, i) => (
          <li key={i}>{describe(s)}</li>
        ))}
      </ol>
      <button
        type="button"
        className="as-primary"
        disabled={steps.length === 0}
        onClick={() => {
          onAddView({ name, sequential, steps });
          setSteps([]);
        }}
        data-testid="explode-create"
      >
        {t('assembly.explode.create')}
      </button>
    </div>
  );
};

// ------------------------------------------------------------------ pattern

export type PatternKindId = 'linear' | 'circular' | 'feature' | 'curve' | 'chain' | 'points' | 'table';

export interface PatternPanelProps {
  seed: OccurrenceInfo | null;
  hole: PickedElement | null;
  onAdd: (spec: Record<string, unknown> & { kind: PatternKindId; seed: number }) => void;
}

export const PatternPanel: React.FC<PatternPanelProps> = ({ seed, hole, onAdd }) => {
  const { t } = useI18n();
  const [kind, setKind] = useState<PatternKindId>('linear');
  const [dir, setDir] = useState('1, 0, 0');
  const [spacing, setSpacing] = useState('50');
  const [count, setCount] = useState('3');
  const [axisPoint, setAxisPoint] = useState('0, 0, 0');
  const [angle, setAngle] = useState('90');
  const [source, setSource] = useState<'edge' | 'circle' | 'line'>('edge');
  const [curveAxis, setCurveAxis] = useState('0, 0, 1');
  const [p0, setP0] = useState('0, 0, 0');
  const [p1, setP1] = useState('100, 0, 0');
  const [radius, setRadius] = useState('50');
  const [step, setStep] = useState('0');
  const [pitch, setPitch] = useState('0');
  const [offset, setOffset] = useState('0');
  const [orient, setOrient] = useState(true);
  const [alternate, setAlternate] = useState('0');
  const [pointsText, setPointsText] = useState('0, 0, 0\n50, 0, 0');
  const [tableText, setTableText] = useState('0, 0, 0, 0, 0, 0\n50, 0, 0, 0, 0, 90');
  const vec = (s: string): V3 => {
    const p = s.split(/[;,\s]+/).filter(Boolean).map((x) => num(x));
    return [p[0] ?? 0, p[1] ?? 0, p[2] ?? 0];
  };
  const curveSource = kind === 'curve' || kind === 'chain';
  const curveSpec = (): Record<string, unknown> | null => {
    if (source === 'edge') return hole ? { edge: hole.ref } : null;
    if (source === 'circle') return circleCurve(vec(axisPoint), vec(curveAxis), num(radius));
    return { segments: [{ kind: 'line', p0: vec(p0), p1: vec(p1) }] };
  };
  const ready = () => {
    if (!seed) return false;
    if (kind === 'feature') return !!hole;
    if (curveSource) return curveSpec() !== null;
    return true;
  };
  const add = () => {
    if (!seed || !ready()) return;
    if (kind === 'linear') onAdd({ kind, seed: seed.id, direction: vec(dir), spacing: num(spacing), count: Math.round(num(count, 2)) });
    else if (kind === 'circular')
      onAdd({ kind, seed: seed.id, axisPoint: vec(axisPoint), axisDirection: vec(dir), angleStep: num(angle), count: Math.round(num(count, 2)) });
    else if (kind === 'feature' && hole) onAdd({ kind, seed: seed.id, seedHole: hole.ref });
    else if (kind === 'curve')
      onAdd({ kind, seed: seed.id, curve: curveSpec(), count: Math.round(num(count, 2)), step: num(step), offset: num(offset), orient });
    else if (kind === 'chain')
      onAdd({
        kind,
        seed: seed.id,
        curve: curveSpec(),
        pitch: num(pitch),
        count: num(pitch) > 0 ? 0 : Math.round(num(count, 0)),
        offset: num(offset),
        alternateAngle: num(alternate),
      });
    else if (kind === 'points')
      onAdd({ kind, seed: seed.id, points: parseNumberRows(pointsText).map((r) => ({ position: [r.numbers[0] ?? 0, r.numbers[1] ?? 0, r.numbers[2] ?? 0] })) });
    else if (kind === 'table')
      onAdd({
        kind,
        seed: seed.id,
        rows: parseNumberRows(tableText).map((r) => ({
          ...(r.text[0] ? { key: r.text[0] } : {}),
          position: [r.numbers[0] ?? 0, r.numbers[1] ?? 0, r.numbers[2] ?? 0],
          rotation: [r.numbers[3] ?? 0, r.numbers[4] ?? 0, r.numbers[5] ?? 0],
        })),
      });
  };
  const field = (label: string, value: string, set: (v: string) => void, testId?: string) => (
    <label className="as-field">
      {label}
      <input value={value} onChange={(e) => set(e.target.value)} data-testid={testId} />
    </label>
  );
  return (
    <div className="as-panel" data-testid="pattern-panel">
      <h2>{t('assembly.pattern.title')}</h2>
      <p>
        {t('assembly.pattern.seed')} {seed ? seed.name : <span className="as-muted">{t('assembly.pattern.pickSeed')}</span>}
      </p>
      <label className="as-field">
        {t('assembly.pattern.kind')}
        <select value={kind} onChange={(e) => setKind(e.target.value as PatternKindId)} data-testid="pattern-kind">
          <option value="linear">{t('assembly.pattern.linear')}</option>
          <option value="circular">{t('assembly.pattern.circular')}</option>
          <option value="feature">{t('assembly.pattern.feature')}</option>
          <option value="curve">{t('assembly.pattern.curve')}</option>
          <option value="chain">{t('assembly.pattern.chain')}</option>
          <option value="points">{t('assembly.pattern.points')}</option>
          <option value="table">{t('assembly.pattern.table')}</option>
        </select>
      </label>
      {curveSource && (
        <label className="as-field">
          {t('assembly.pattern.source')}
          <select value={source} onChange={(e) => setSource(e.target.value as typeof source)} data-testid="pattern-source">
            <option value="edge">{t('assembly.pattern.sourceEdge')}</option>
            <option value="circle">{t('assembly.pattern.sourceCircle')}</option>
            {kind === 'curve' && <option value="line">{t('assembly.pattern.sourceLine')}</option>}
          </select>
        </label>
      )}
      {curveSource && source === 'edge' && (
        <p>
          {t('assembly.pattern.curveEdge')}{' '}
          {hole ? `${hole.label} (${caption(t, 'assembly.geometry.', hole.geometry)})` : <span className="as-muted">{t('assembly.pattern.pickEdge')}</span>}
        </p>
      )}
      {curveSource && source === 'line' && (
        <>
          {field(t('assembly.pattern.lineStart'), p0, setP0)}
          {field(t('assembly.pattern.lineEnd'), p1, setP1)}
        </>
      )}
      {curveSource && source === 'circle' && field(t('assembly.pattern.radius'), radius, setRadius, 'pattern-radius')}
      {(kind === 'linear' || kind === 'circular') &&
        field(kind === 'linear' ? t('assembly.pattern.direction') : t('assembly.pattern.axisDirection'), dir, setDir)}
      {curveSource && source === 'circle' && field(t('assembly.pattern.axisDirection'), curveAxis, setCurveAxis, 'pattern-curve-axis')}
      {(kind === 'circular' || (curveSource && source === 'circle')) && field(t('assembly.pattern.axisPoint'), axisPoint, setAxisPoint, 'pattern-axis-point')}
      {kind === 'linear' && field(t('assembly.pattern.spacing'), spacing, setSpacing)}
      {kind === 'circular' && field(t('assembly.pattern.angle'), angle, setAngle)}
      {kind === 'curve' && field(t('assembly.pattern.step'), step, setStep, 'pattern-step')}
      {kind === 'chain' && field(t('assembly.pattern.pitch'), pitch, setPitch, 'pattern-pitch')}
      {curveSource && field(t('assembly.pattern.offset'), offset, setOffset)}
      {kind === 'chain' && field(t('assembly.pattern.alternate'), alternate, setAlternate)}
      {kind === 'curve' && (
        <label className="as-field">
          <input type="checkbox" checked={orient} onChange={(e) => setOrient(e.target.checked)} /> {t('assembly.pattern.orient')}
        </label>
      )}
      {(kind === 'linear' || kind === 'circular' || kind === 'curve' || kind === 'chain') &&
        field(kind === 'chain' ? t('assembly.pattern.countOrPitch') : t('assembly.pattern.count'), count, setCount, 'pattern-count')}
      {kind === 'points' && (
        <label className="as-field">
          {t('assembly.pattern.pointsList')}
          <textarea rows={4} value={pointsText} onChange={(e) => setPointsText(e.target.value)} data-testid="pattern-points" />
        </label>
      )}
      {kind === 'table' && (
        <label className="as-field">
          {t('assembly.pattern.tableRows')}
          <textarea rows={4} value={tableText} onChange={(e) => setTableText(e.target.value)} data-testid="pattern-table" />
        </label>
      )}
      {kind === 'feature' && (
        <p>
          {t('assembly.pattern.seedHole')}{' '}
          {hole ? `${hole.label} (${caption(t, 'assembly.geometry.', hole.geometry)})` : <span className="as-muted">{t('assembly.pattern.pickHole')}</span>}
        </p>
      )}
      <button type="button" className="as-primary" disabled={!ready()} onClick={add} data-testid="pattern-create">
        {t('assembly.pattern.create')}
      </button>
    </div>
  );
};

// ------------------------------------------------------------------ mirror

export interface MirrorPanelProps {
  occurrence: OccurrenceInfo | null;
  onMirror: (spec: {
    occurrence: number;
    plane: { point: V3; normal: V3 };
    mode: 'auto' | 'rotated' | 'new';
    name?: string;
  }) => void;
}

export const MirrorPanel: React.FC<MirrorPanelProps> = ({ occurrence, onMirror }) => {
  const { t } = useI18n();
  const [point, setPoint] = useState('0, 0, 0');
  const [normal, setNormal] = useState('1, 0, 0');
  const [mode, setMode] = useState<'auto' | 'rotated' | 'new'>('auto');
  const [name, setName] = useState('');
  const vec = (s: string): V3 => {
    const p = s.split(/[;,\s]+/).filter(Boolean).map((x) => num(x));
    return [p[0] ?? 0, p[1] ?? 0, p[2] ?? 0];
  };
  return (
    <div className="as-panel" data-testid="mirror-panel">
      <h2>{t('assembly.mirror.title')}</h2>
      <p>
        {t('assembly.mirror.component')}{' '}
        {occurrence ? occurrence.name : <span className="as-muted">{t('assembly.pattern.pickSeed')}</span>}
      </p>
      <label className="as-field">
        {t('assembly.mirror.planePoint')}
        <input value={point} onChange={(e) => setPoint(e.target.value)} data-testid="mirror-point" />
      </label>
      <label className="as-field">
        {t('assembly.mirror.planeNormal')}
        <input value={normal} onChange={(e) => setNormal(e.target.value)} data-testid="mirror-normal" />
      </label>
      <label className="as-field">
        {t('assembly.mirror.mode')}
        <select value={mode} onChange={(e) => setMode(e.target.value as typeof mode)} data-testid="mirror-mode">
          <option value="auto">{t('assembly.mirror.auto')}</option>
          <option value="rotated">{t('assembly.mirror.rotated')}</option>
          <option value="new">{t('assembly.mirror.new')}</option>
        </select>
      </label>
      {mode !== 'rotated' && (
        <label className="as-field">
          {t('assembly.mirror.name')}
          <input value={name} onChange={(e) => setName(e.target.value)} />
        </label>
      )}
      <button
        type="button"
        className="as-primary"
        disabled={!occurrence}
        data-testid="mirror-create"
        onClick={() => occurrence && onMirror({ occurrence: occurrence.id, plane: { point: vec(point), normal: vec(normal) }, mode, ...(name ? { name } : {}) })}
      >
        {t('assembly.mirror.create')}
      </button>
    </div>
  );
};

// ------------------------------------------------------------------ properties

export interface PropertiesPanelProps {
  occurrence: OccurrenceInfo | null;
  definition: DefinitionInfo | null;
  onRename: (name: string) => void;
  onProperties: (p: Partial<PartProperties>) => void;
  /** Configuration of the component's part document ('' — as saved). */
  onConfiguration?: (configuration: string) => void;
  /** Kernel material library: choosing a material fills in its name and density. */
  materials?: readonly LibraryMaterial[];
}

export const PropertiesPanel: React.FC<PropertiesPanelProps> = ({ occurrence, definition, onRename, onProperties, onConfiguration, materials = [] }) => {
  const { t } = useI18n();
  const [name, setName] = useState('');
  const [designation, setDesignation] = useState('');
  const [title, setTitle] = useState('');
  const [material, setMaterial] = useState('');
  const [density, setDensity] = useState('');
  const [massOverride, setMassOverride] = useState('');
  const [centerOfMass, setCenterOfMass] = useState('');
  // A layout effect: the fields are re-seeded before the browser paints the new component. With a
  // passive effect the panel already showed the new component (data-occurrence) while the inputs
  // still held the previous one's values, and the reset then erased what had been typed in between.
  useLayoutEffect(() => {
    setName(occurrence?.name ?? '');
    setDesignation(definition?.properties.designation ?? '');
    setTitle(definition?.properties.name ?? '');
    setMaterial(definition?.properties.material ?? '');
    setDensity(definition?.properties.density !== null && definition?.properties.density !== undefined ? String(definition.properties.density) : '');
    setMassOverride(definition?.properties.massOverride != null ? String(definition.properties.massOverride) : '');
    setCenterOfMass(definition?.properties.centerOfMass ? definition.properties.centerOfMass.join('; ') : '');
    // Keyed by the values, not the object identity: every state refresh brings new objects, and
    // resetting on identity erased what the user had typed before pressing Apply.
  }, [occurrence?.id, occurrence?.name, definition?.id, JSON.stringify(definition?.properties ?? null)]);
  if (!occurrence || !definition) {
    return (
      <div className="as-panel" data-testid="properties-panel">
        <h2>{t('assembly.props.title')}</h2>
        <p className="as-hint">{t('assembly.props.pick')}</p>
      </div>
    );
  }
  return (
    <div className="as-panel" data-testid="properties-panel" data-occurrence={occurrence.id}>
      <h2>{t('assembly.props.component')}</h2>
      <label className="as-field">
        {t('assembly.props.occurrenceName')}
        <input value={name} onChange={(e) => setName(e.target.value)} onBlur={() => name !== occurrence.name && onRename(name)} />
      </label>
      <p className="as-muted">
        {t('assembly.props.definition', {
          name: definition.name,
          kind: definition.kind === 'part' ? t('assembly.props.part') : t('assembly.props.assembly'),
          readOnly: definition.readOnly ? t('assembly.props.readOnly') : '',
          counts: definition.faces !== undefined ? t('assembly.props.counts', { faces: definition.faces, edges: definition.edges ?? 0 }) : '',
        })}
      </p>
      {definition.configurations && definition.configurations.length > 0 && (
        <label className="as-field">
          {t('assembly.props.configuration')}
          <select
            value={definition.configuration}
            data-testid="prop-configuration"
            disabled={occurrence.pattern !== null}
            title={occurrence.pattern !== null ? t('assembly.props.configurationPattern') : ''}
            onChange={(e) => onConfiguration?.(e.target.value)}
          >
            <option value="">{t('assembly.props.configurationSaved')}</option>
            {definition.configurations.map((c) => (
              <option key={c.designation} value={c.designation}>
                {c.name ? `${c.fullDesignation} — ${c.name}` : c.fullDesignation}
              </option>
            ))}
          </select>
        </label>
      )}
      <label className="as-field">
        {t('assembly.props.designation')}
        <input value={designation} onChange={(e) => setDesignation(e.target.value)} data-testid="prop-designation" />
      </label>
      <label className="as-field">
        {t('assembly.props.name')}
        <input value={title} onChange={(e) => setTitle(e.target.value)} />
      </label>
      <label className="as-field">
        {t('assembly.props.material')}
        <LibraryMaterialSelect
          materials={materials}
          value={material}
          testId="prop-material-library"
          onChoose={(m) => {
            setMaterial(m.name);
            setDensity(String(m.density));
          }}
        />
        <input value={material} onChange={(e) => setMaterial(e.target.value)} data-testid="prop-material" />
      </label>
      <label className="as-field">
        {t('assembly.props.density')}
        <input value={density} onChange={(e) => setDensity(e.target.value)} data-testid="prop-density" />
      </label>
      {definition.kind === 'part' && (
        <fieldset className="as-field" data-testid="prop-purchased">
          <legend>{t('assembly.props.purchased')}</legend>
          <label className="as-field">
            {t('assembly.props.massOverride')}
            <input value={massOverride} onChange={(e) => setMassOverride(e.target.value)} data-testid="prop-mass-override" />
          </label>
          <label className="as-field">
            {t('assembly.props.centerOfMass')}
            <input
              value={centerOfMass}
              disabled={massOverride.trim() === ''}
              placeholder="x; y; z"
              onChange={(e) => setCenterOfMass(e.target.value)}
              data-testid="prop-center-of-mass"
            />
          </label>
        </fieldset>
      )}
      <button
        type="button"
        className="as-primary"
        onClick={() => {
          const props: Partial<PartProperties> = {
            designation,
            name: title,
            material,
            density: density.trim() === '' ? null : num(density),
          };
          if (definition.kind === 'part') {
            props.massOverride = massOverride.trim() === '' ? null : num(massOverride);
            const c = centerOfMass
              .split(/[;\s]+/)
              .filter((x) => x !== '')
              .map((x) => num(x, NaN));
            props.centerOfMass = massOverride.trim() === '' || c.length !== 3 || c.some(Number.isNaN) ? null : [c[0], c[1], c[2]];
          }
          onProperties(props);
        }}
        data-testid="prop-apply"
      >
        {t('assembly.props.apply')}
      </button>
    </div>
  );
};
