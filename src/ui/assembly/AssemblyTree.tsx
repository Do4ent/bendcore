/**
 * Assembly tree (docs/ui/ASSEMBLY_UI.md): components with their degrees of freedom, fixed and
 * suppressed states; mates with their solve status; component patterns. Every button calls the
 * assembly document through the callbacks of AssemblyApp.
 */

import React from 'react';
import type { AssemblyState, MateInfo, OccurrenceInfo, SensorReport } from '../../wasm/bendcore_assembly_api.mjs';
import { flattenOccurrences } from './assemblyMath';
import { adaptiveText } from './inContext';
import { filterMates, groupMates } from './mateAssist';
import { caption, translate, useI18n } from '../app/i18n';
import type { Translate } from '../app/i18n';

export interface AssemblyTreeProps {
  state: AssemblyState;
  selectedComponent: number | null;
  onSelectComponent: (id: number | null) => void;
  /** A nested occurrence (path of two or more ids) picked for an exploded-view step. */
  selectedNested?: number[] | null;
  onSelectNested?: (path: number[] | null) => void;
  onSetFixed: (id: number, fixed: boolean) => void;
  /** Rigid / flexible switch of a subassembly occurrence (docs/assembly/ASSEMBLY_DOCUMENT.md, section 16). */
  onSetFlexible?: (id: number, flexible: boolean) => void;
  /** Drag and drop of a component onto a subassembly or the top level: path of the component and of the new parent ([] — top level). */
  onMoveToLevel?: (source: number[], parent: number[]) => void;
  /** Ctrl/Shift/Cmd click on a top-level row adds or removes the component to the multiple selection (section 19). */
  onToggleComponent?: (id: number) => void;
  /** Top-level components of the multiple selection (highlighted like the selected row). */
  selectedMany?: number[];
  /** Activates the subassembly of an occurrence for in-place editing (ASSEMBLY_DOCUMENT.md, section 18). */
  onEditSubassembly?: (id: number) => void;
  /** Activates a part for editing in the context of the assembly (docs/assembly/IN_CONTEXT.md). */
  onEditInContext?: (id: number) => void;
  /** The occurrence being edited in context. */
  activeContext?: number | null;
  onSetSuppressed: (id: number, suppressed: boolean) => void;
  onRemoveComponent: (id: number) => void;
  onSelectMate: (mate: MateInfo) => void;
  onSuppressMate: (id: number, suppressed: boolean) => void;
  onRemoveMate: (id: number) => void;
  /** Mate folders (docs/assembly/ASSEMBLY_DOCUMENT.md, section 18). */
  onAddFolder?: (name: string) => void;
  onRenameFolder?: (id: number, name: string) => void;
  onRemoveFolder?: (id: number) => void;
  onSuppressFolder?: (id: number, suppressed: boolean) => void;
  /** folder null — take the mate out of its folder. */
  onMoveMate?: (mate: number, folder: number | null) => void;
  onRemovePattern: (id: number) => void;
  onSkipPattern: (id: number, keys: string[]) => void;
  onExplodePattern: (id: number) => void;
  /** Evaluated sensors (state.sensors holds their definitions); null — none yet. */
  sensors?: SensorReport | null;
  onSelectSensors?: () => void;
  /** Assembly features and hole series (docs/assembly/ASSEMBLY_FEATURES.md): a click opens the panel. */
  onOpenFeatures?: (panel: 'features' | 'series') => void;
}

/** The mark of an adaptive part in the tree (the assembly drives a parameter of the part). */
export const ADAPTIVE_ICON = '⇔';

const LINK_ORDER = ['lost', 'stale', 'broken', 'frozen', 'current'] as const;
export const LINK_ICONS: Record<(typeof LINK_ORDER)[number], string> = {
  lost: '⚠',
  stale: '↻',
  broken: '⛓',
  frozen: '❄',
  current: '∞',
};

/** The most important state of the external links of a definition (null: no links). */
export function linkSummary(state: AssemblyState, definition: number): { worst: (typeof LINK_ORDER)[number]; count: number } | null {
  const links = (state.externalLinks ?? []).filter((l) => l.definition === definition);
  if (links.length === 0) return null;
  const worst = LINK_ORDER.find((s) => links.some((l) => l.state === s)) ?? 'current';
  return { worst, count: links.length };
}

function occurrenceName(state: AssemblyState, path: number[]): string {
  const names: string[] = [];
  let list: OccurrenceInfo[] = state.occurrences;
  for (const id of path) {
    const o = list.find((x) => x.id === id);
    if (!o) return path.join('/');
    names.push(o.name);
    list = o.children ?? [];
  }
  return names.join(' / ');
}

export function refLabel(state: AssemblyState, ref: MateInfo['a'], t: Translate = (k, p) => translate('ru', k, p)): string {
  const where = occurrenceName(state, ref.path);
  if (ref.index === undefined && !ref.name) return where;
  const kind = ref.kind === 'edge' ? t('assembly.ref.edge') : ref.kind === 'vertex' ? t('assembly.ref.vertex') : t('assembly.ref.face');
  return `${where}: ${kind} ${ref.index ?? ref.name}`;
}

const AssemblyTree: React.FC<AssemblyTreeProps> = ({
  state,
  selectedComponent,
  onSelectComponent,
  selectedNested = null,
  onSelectNested,
  onSetFixed,
  onSetFlexible,
  onEditSubassembly,
  onEditInContext,
  activeContext = null,
  onMoveToLevel,
  onToggleComponent,
  selectedMany,
  onSetSuppressed,
  onRemoveComponent,
  onSelectMate,
  onSuppressMate,
  onRemoveMate,
  onAddFolder,
  onRenameFolder,
  onRemoveFolder,
  onSuppressFolder,
  onMoveMate,
  onRemovePattern,
  onSkipPattern,
  onExplodePattern,
  sensors = null,
  onSelectSensors,
  onOpenFeatures,
}) => {
  const { t } = useI18n();
  const rows = flattenOccurrences(state.occurrences);
  const [query, setQuery] = React.useState('');
  const [ofComponent, setOfComponent] = React.useState(false);
  const [collapsed, setCollapsed] = React.useState<Record<number, boolean>>({});
  // Drag and drop between the levels of the tree (section 19).
  const dragSource = React.useRef<number[] | null>(null);
  const [dropTarget, setDropTarget] = React.useState<string | null>(null);
  const canDrop = (parent: number[]) => {
    const src = dragSource.current;
    if (!src || !onMoveToLevel) return false;
    const own = src.slice(0, -1).join('/') === parent.join('/');
    const inside = parent.length >= src.length && src.every((id, i) => parent[i] === id);
    return !own && !inside;
  };
  const dropOn = (parent: number[]) => (e: React.DragEvent) => {
    if (!canDrop(parent)) return;
    e.preventDefault();
    const src = dragSource.current;
    dragSource.current = null;
    setDropTarget(null);
    if (src) onMoveToLevel?.(src, parent);
  };
  const overFor = (parent: number[]) => (e: React.DragEvent) => {
    if (!canDrop(parent)) return;
    e.preventDefault();
    setDropTarget(parent.join('/'));
  };
  const filtered = query.trim() !== '' || ofComponent;
  const visibleMates = filterMates(state, query, ofComponent ? selectedComponent : null, (type) => caption(t, 'assembly.mateType.', type));
  const groups = groupMates(state, visibleMates, filtered);
  const renderMate = (m: MateInfo) => (
    <li
      key={m.id}
      className={`as-row as-mate as-mate-${m.status}`}
      data-testid={`mate-${m.id}`}
      title={`${refLabel(state, m.a, t)} — ${refLabel(state, m.b, t)}${m.broken ? `\n${m.broken}` : ''}`}
      onClick={() => onSelectMate(m)}
    >
      <span className="as-name">
        {m.name || caption(t, 'assembly.mateType.', m.type)}
        {m.type === 'distance' && ` ${t('assembly.mm', { value: m.value })}`}
        {m.type === 'angle' && ` ${m.value}°`}
      </span>
      <span className="as-status">{caption(t, 'assembly.mateStatus.', m.status)}</span>
      {m.limit && m.limit.state !== 'inactive' && (
        <span className="as-status" data-testid={`mate-limit-${m.id}`}>
          {t(m.limit.state === 'min' ? 'assembly.mate.limit.min' : 'assembly.mate.limit.max')}
        </span>
      )}
      <span className="as-actions" onClick={(e) => e.stopPropagation()}>
        {onMoveMate && (state.mateFolders ?? []).length > 0 && (
          <select
            aria-label={t('assembly.tree.moveToFolder')}
            data-testid={`mate-folder-select-${m.id}`}
            value={(state.mateFolders ?? []).find((f) => f.mates.includes(m.id))?.id ?? ''}
            onChange={(e) => onMoveMate(m.id, e.target.value === '' ? null : Number(e.target.value))}
          >
            <option value="">{t('assembly.tree.noFolder')}</option>
            {(state.mateFolders ?? []).map((f) => (
              <option key={f.id} value={f.id}>
                {f.name}
              </option>
            ))}
          </select>
        )}
        <button type="button" onClick={() => onSuppressMate(m.id, !m.suppressed)}>
          {m.suppressed ? t('assembly.tree.unsuppressShort') : t('assembly.tree.suppress')}
        </button>
        <button type="button" title={t('assembly.tree.removeMate')} onClick={() => onRemoveMate(m.id)}>
          ✕
        </button>
      </span>
    </li>
  );
  return (
    <div className="as-tree" data-testid="assembly-tree">
      <h2
        data-testid="tree-drop-top"
        className={dropTarget === '' ? 'as-drop' : undefined}
        onDragOver={overFor([])}
        onDragLeave={() => setDropTarget(null)}
        onDrop={dropOn([])}
        title={onMoveToLevel ? t('assembly.tree.dropTop') : undefined}
      >
        {t('assembly.tree.components')}
      </h2>
      {rows.length === 0 && <p className="pm-hint">{t('assembly.tree.empty')}</p>}
      <ul>
        {rows.map(({ occurrence: o, path, depth }) => {
          const top = depth === 0;
          const cls = [
            'as-row',
            o.suppressed ? 'as-suppressed' : '',
            top && ((selectedComponent === o.id && !selectedNested) || selectedMany?.includes(o.id)) ? 'as-selected' : '',
            !top && selectedNested?.join('/') === path.join('/') ? 'as-selected' : '',
            dropTarget === path.join('/') ? 'as-drop' : '',
          ].join(' ');
          return (
            <li
              key={path.join('/')}
              className={cls}
              style={{ paddingLeft: 4 + depth * 14 }}
              data-testid={`component-${path.join('-')}`}
              draggable={onMoveToLevel !== undefined && o.pattern === null}
              onDragStart={(e) => {
                dragSource.current = path;
                e.dataTransfer.effectAllowed = 'move';
                e.dataTransfer.setData('text/plain', path.join('/'));
              }}
              onDragEnd={() => {
                dragSource.current = null;
                setDropTarget(null);
              }}
              onDragOver={o.kind === 'assembly' ? overFor(path) : undefined}
              onDragLeave={o.kind === 'assembly' ? () => setDropTarget(null) : undefined}
              onDrop={o.kind === 'assembly' ? dropOn(path) : undefined}
              onClick={(e) => {
                if (top && onToggleComponent && (e.ctrlKey || e.shiftKey || e.metaKey)) {
                  onToggleComponent(o.id);
                } else if (top) {
                  onSelectComponent(o.id);
                  onSelectNested?.(null);
                } else {
                  onSelectComponent(path[0]);
                  onSelectNested?.(path);
                }
              }}
            >
              <span className="as-name" title={o.name}>
                {o.kind === 'assembly' ? '▸ ' : ''}
                {o.name}
              </span>
              {top && o.kind === 'assembly' && (
                <span
                  className="as-muted"
                  data-testid={`mode-${o.id}`}
                  data-flexible={o.flexible ? 'true' : 'false'}
                  title={o.flexible ? t('assembly.tree.flexibleHint') : t('assembly.tree.rigidHint')}
                >
                  {o.flexible ? t('assembly.tree.flexible') : t('assembly.tree.rigid')}
                </span>
              )}
              {top && o.kind === 'part' && (() => {
                const state_ = linkSummary(state, o.definition);
                if (!state_) return null;
                return (
                  <span
                    className={`as-link as-link-${state_.worst}`}
                    data-testid={`link-state-${o.id}`}
                    data-link-state={state_.worst}
                    data-links={state_.count}
                    title={t(`assembly.link.state.${state_.worst}`) + ` (${state_.count})`}
                  >
                    {LINK_ICONS[state_.worst]}
                  </span>
                );
              })()}
              {top && o.kind === 'part' && (() => {
                const parameters = state.definitions?.find((d) => d.id === o.definition)?.adaptive ?? [];
                if (parameters.length === 0) return null;
                return (
                  <span
                    className="as-link as-link-adaptive"
                    data-testid={`adaptive-${o.id}`}
                    data-adaptive={parameters.map((a) => a.variable).join(',')}
                    title={t('assembly.adaptive.mark', { values: adaptiveText(parameters) })}
                  >
                    {ADAPTIVE_ICON}
                  </span>
                );
              })()}
              {top && (
                <span
                  className={`as-dof ${o.fixed ? 'as-dof-fixed' : o.dof === 0 ? 'as-dof-zero' : ''}`}
                  data-testid={`dof-${o.id}`}
                  title={o.dofShared ? t('assembly.tree.dofShared') : t('assembly.tree.dofOwn')}
                >
                  {o.fixed ? t('assembly.tree.fixed') : `${t('assembly.tree.dof', { n: o.dof ?? '' })}${o.dofShared ? '*' : ''}`}
                </span>
              )}
              {top && o.pattern === null && (
                <span className="as-actions" onClick={(e) => e.stopPropagation()}>
                  {o.kind === 'assembly' && onSetFlexible && (
                    <button
                      type="button"
                      data-testid={`flex-${o.id}`}
                      aria-pressed={o.flexible === true}
                      title={o.flexible ? t('assembly.tree.makeRigid') : t('assembly.tree.makeFlexible')}
                      onClick={() => onSetFlexible(o.id, !o.flexible)}
                    >
                      {o.flexible ? t('assembly.tree.makeRigidShort') : t('assembly.tree.makeFlexibleShort')}
                    </button>
                  )}
                  {o.kind === 'part' && onEditInContext && state.definitions?.find((d) => d.id === o.definition)?.hasPartDocument && (
                    <button
                      type="button"
                      data-testid={`edit-in-context-${o.id}`}
                      aria-pressed={activeContext === o.id}
                      title={t('assembly.tree.editInContext')}
                      onClick={() => onEditInContext(o.id)}
                    >
                      {t('assembly.tree.editInContextShort')}
                    </button>
                  )}
                  {o.kind === 'assembly' && onEditSubassembly && state.definitions?.find((d) => d.id === o.definition)?.editable && (
                    <button
                      type="button"
                      data-testid={`edit-in-place-${o.id}`}
                      title={t('assembly.tree.editInPlace')}
                      onClick={() => onEditSubassembly(o.id)}
                    >
                      {t('assembly.tree.editInPlaceShort')}
                    </button>
                  )}
                  <button type="button" title={o.fixed ? t('menu.unfix') : t('menu.fix')} onClick={() => onSetFixed(o.id, !o.fixed)}>
                    {o.fixed ? t('menu.unfix') : t('menu.fix')}
                  </button>
                  <button
                    type="button"
                    title={o.suppressed ? t('assembly.tree.unsuppress') : t('assembly.tree.suppress')}
                    onClick={() => onSetSuppressed(o.id, !o.suppressed)}
                  >
                    {o.suppressed ? t('assembly.tree.unsuppressShort') : t('assembly.tree.suppress')}
                  </button>
                  <button type="button" title={t('assembly.tree.removeComponent')} onClick={() => onRemoveComponent(o.id)}>
                    ✕
                  </button>
                </span>
              )}
              {top && o.pattern !== null && <span className="as-muted">{t('assembly.tree.inPattern', { id: o.pattern })}</span>}
            </li>
          );
        })}
      </ul>
      <h2>{t('assembly.tree.mates')}</h2>
      {state.mates.length === 0 && (state.mateFolders ?? []).length === 0 && <p className="pm-hint">{t('assembly.tree.matesEmpty')}</p>}
      {(state.mates.length > 0 || (state.mateFolders ?? []).length > 0) && (
        <div className="as-mate-tools">
          <input
            type="search"
            data-testid="mate-search"
            placeholder={t('assembly.tree.mateSearch')}
            aria-label={t('assembly.tree.mateSearch')}
            value={query}
            onChange={(e) => setQuery(e.target.value)}
          />
          <label title={t('assembly.tree.matesOfComponentHint')}>
            <input
              type="checkbox"
              data-testid="mates-of-component"
              checked={ofComponent}
              disabled={selectedComponent === null}
              onChange={(e) => setOfComponent(e.target.checked)}
            />{' '}
            {t('assembly.tree.matesOfComponent')}
          </label>
          {filtered && (
            <span className="as-muted" data-testid="mate-search-count">
              {t('assembly.tree.mateCount', { shown: visibleMates.length, total: state.mates.length })}
            </span>
          )}
        </div>
      )}
      {onAddFolder && (
        <button
          type="button"
          data-testid="mate-folder-add"
          onClick={() => onAddFolder(t('assembly.tree.folderDefault', { n: (state.mateFolders ?? []).length + 1 }))}
        >
          {t('assembly.tree.addFolder')}
        </button>
      )}
      <ul>
        {groups.folders.map(({ folder, mates }) => {
          const open = !collapsed[folder.id];
          const allSuppressed = folder.mates.length > 0 && folder.mates.every((id) => state.mates.find((m) => m.id === id)?.suppressed);
          return (
            <li key={`f${folder.id}`} className="as-folder" data-testid={`mate-folder-${folder.id}`}>
              <div className="as-row">
                <button
                  type="button"
                  aria-expanded={open}
                  data-testid={`mate-folder-toggle-${folder.id}`}
                  onClick={() => setCollapsed({ ...collapsed, [folder.id]: open })}
                >
                  {open ? '▾' : '▸'}
                </button>
                <input
                  className="as-folder-name"
                  data-testid={`mate-folder-name-${folder.id}`}
                  defaultValue={folder.name}
                  key={folder.name}
                  aria-label={t('assembly.tree.folderName')}
                  onBlur={(e) => {
                    const v = e.target.value.trim();
                    if (v !== '' && v !== folder.name) onRenameFolder?.(folder.id, v);
                    else e.target.value = folder.name;
                  }}
                  onKeyDown={(e) => {
                    if (e.key === 'Enter') (e.target as HTMLInputElement).blur();
                  }}
                />
                <span className="as-muted">{folder.mates.length}</span>
                <span className="as-actions">
                  <button
                    type="button"
                    data-testid={`mate-folder-suppress-${folder.id}`}
                    disabled={folder.mates.length === 0}
                    onClick={() => onSuppressFolder?.(folder.id, !allSuppressed)}
                  >
                    {allSuppressed ? t('assembly.tree.unsuppressShort') : t('assembly.tree.suppress')}
                  </button>
                  <button
                    type="button"
                    data-testid={`mate-folder-remove-${folder.id}`}
                    title={t('assembly.tree.removeFolder')}
                    onClick={() => onRemoveFolder?.(folder.id)}
                  >
                    ✕
                  </button>
                </span>
              </div>
              {open && <ul>{mates.map(renderMate)}</ul>}
            </li>
          );
        })}
        {groups.loose.map(renderMate)}
      </ul>
      <h2>{t('assembly.tree.sensors')}</h2>
      {state.sensors.length === 0 && <p className="pm-hint">{t('assembly.tree.sensorsEmpty')}</p>}
      <ul>
        {state.sensors.map((sensor) => {
          const st = sensors?.sensors.find((x) => x.id === sensor.id);
          const status = st?.status ?? (sensor.enabled ? 'ok' : 'disabled');
          return (
            <li
              key={sensor.id}
              className={`as-row as-sensor as-sensor-${status}`}
              data-testid={`tree-sensor-${sensor.id}`}
              data-status={status}
              title={st?.reason || undefined}
              onClick={onSelectSensors}
            >
              <span className="as-name">{sensor.name}</span>
              <span className="as-status">{caption(t, 'assembly.sensors.status.', status)}</span>
            </li>
          );
        })}
      </ul>
      {state.patterns.length > 0 && (
        <>
          <h2>{t('assembly.tree.patterns')}</h2>
          <ul>
            {state.patterns.map((p) => (
              <li key={p.id} className="as-row" data-testid={`pattern-${p.id}`}>
                <span className="as-name">
                  {caption(t, 'assembly.tree.pattern.', p.kind)}{' '}
                  {occurrenceName(state, [p.seed])} × {p.instances.length + 1}
                </span>
                <span className="as-actions">
                  <button type="button" title={t('assembly.tree.explodePattern')} data-testid={`pattern-split-${p.id}`} onClick={() => onExplodePattern(p.id)}>
                    ⇲
                  </button>
                  <button type="button" title={t('assembly.tree.removePattern')} onClick={() => onRemovePattern(p.id)}>
                    ✕
                  </button>
                </span>
                <span className="as-pattern-keys" data-testid={`pattern-keys-${p.id}`}>
                  {p.memberKeys.map((key) => {
                    const skipped = p.skip.includes(key);
                    return (
                      <label key={key} className="as-key" title={t('assembly.tree.skipKey')}>
                        <input
                          type="checkbox"
                          checked={!skipped}
                          data-testid={`pattern-${p.id}-key-${key}`}
                          onChange={() => onSkipPattern(p.id, skipped ? p.skip.filter((k) => k !== key) : [...p.skip, key])}
                        />
                        {key}
                      </label>
                    );
                  })}
                </span>
              </li>
            ))}
          </ul>
        </>
      )}
      {(state.assemblyFeatures?.length ?? 0) > 0 && (
        <>
          <h2>{t('assembly.features.title')}</h2>
          <ul data-testid="tree-features">
            {state.assemblyFeatures.map((f) => (
              <li key={f.id} data-testid={`tree-feature-${f.id}`} className={f.suppressed ? 'as-suppressed' : undefined}>
                <button type="button" onClick={() => onOpenFeatures?.('features')}>
                  {f.name}
                </button>
                {f.messages.length > 0 && <span className="as-error" title={f.messages.join('; ')}>!</span>}
              </li>
            ))}
          </ul>
        </>
      )}
      {(state.holeSeries?.length ?? 0) > 0 && (
        <>
          <h2>{t('assembly.series.list')}</h2>
          <ul data-testid="tree-series">
            {state.holeSeries.map((h) => (
              <li key={h.id} data-testid={`tree-series-${h.id}`}>
                <button type="button" onClick={() => onOpenFeatures?.('series')}>
                  {`${h.name} M${h.thread}`}
                </button>
                {h.stale && <span className="as-error" title={t('assembly.series.stale')}>!</span>}
              </li>
            ))}
          </ul>
        </>
      )}
    </div>
  );
};

export default AssemblyTree;
