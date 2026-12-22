// Part in the context of the assembly (docs/assembly/IN_CONTEXT.md): the specification of a new part, the actions of a
// link, and the state icon of the tree (stale link) with the "In context" button; RU and EN.

import React from 'react';
import { fireEvent, render, screen } from '@testing-library/react';
import AssemblyTree, { linkSummary } from '../AssemblyTree';
import { I18nContext, translate } from '../../app/i18n';
import type { I18n, Lang } from '../../app/i18n';
import { DEFAULT_NEW_PART, linkActions, newPartSpec, sortedLinks, staleDefinitions } from '../inContext';
import type { AssemblyState, ExternalLinkInfo, OccurrenceInfo } from '../../../wasm/bendcore_assembly_api.mjs';

const placement = { position: [0, 0, 0], rotation: [0, 0, 0, 1] } as unknown as OccurrenceInfo['placement'];
const occurrence = (over: Partial<OccurrenceInfo>): OccurrenceInfo =>
  ({ id: 1, name: 'A', definition: 1, kind: 'part', placement, fixed: false, suppressed: false, designation: '', color: null, pattern: null, ...over }) as OccurrenceInfo;

const link = (over: Partial<ExternalLinkInfo>): ExternalLinkInfo => ({
  definition: 5,
  definitionName: 'Блок',
  reference: 'ExtRef001',
  name: 'Потолок',
  kind: 'face',
  state: 'current',
  message: '',
  frozen: false,
  locked: false,
  broken: false,
  lost: false,
  sourceName: 'Плита',
  sourcePath: [2],
  hostPath: [5],
  ...over,
});

function state(links: ExternalLinkInfo[]): AssemblyState {
  return {
    occurrences: [occurrence({ id: 5, name: 'Блок', definition: 5 }), occurrence({ id: 6, name: 'Плита', definition: 6 })],
    definitions: [{ id: 5, hasPartDocument: true }, { id: 6, hasPartDocument: false }],
    mates: [],
    patterns: [],
    sensors: [],
    externalLinks: links,
    context: null,
  } as unknown as AssemblyState;
}

function renderTree(lang: Lang, s: AssemblyState, onEdit?: (id: number) => void) {
  const i18n: I18n = { lang, setLang: () => undefined, t: (k, p) => translate(lang, k, p) };
  return render(
    <I18nContext.Provider value={i18n}>
      <AssemblyTree
        state={s}
        selectedComponent={null}
        onSelectComponent={() => undefined}
        onSetFixed={() => undefined}
        onSetSuppressed={() => undefined}
        onRemoveComponent={() => undefined}
        onSelectMate={() => undefined}
        onSuppressMate={() => undefined}
        onRemoveMate={() => undefined}
        onRemovePattern={() => undefined}
        onEditInContext={onEdit}
      />
    </I18nContext.Provider>,
  );
}

describe('new part in context: the specification', () => {
  const face = { path: [3], index: 7 };
  it('builds a rectangle with the length', () => {
    const r = newPartSpec({ ...DEFAULT_NEW_PART, name: ' Планка ', width: '30', height: '12,5', distance: '8' }, face, null);
    expect(r).toEqual({ spec: { face: { path: [3], kind: 'face', index: 7 }, profile: 'rectangle', width: 30, height: 12.5, outward: true, name: 'Планка', distance: 8 } });
  });
  it('asks for the limit face when built up to a face', () => {
    expect(newPartSpec({ ...DEFAULT_NEW_PART, upTo: true }, face, null)).toEqual({ missing: 'assembly.context.need.limit' });
    const r = newPartSpec({ ...DEFAULT_NEW_PART, upTo: true }, face, { path: [4], index: 2 });
    expect('spec' in r && r.spec.upTo).toEqual({ path: [4], kind: 'face', index: 2 });
    expect('spec' in r && r.spec.distance).toBeUndefined();
  });
  it('refuses a missing face and bad sizes', () => {
    expect(newPartSpec(DEFAULT_NEW_PART, null, null)).toEqual({ missing: 'assembly.context.need.face' });
    expect(newPartSpec({ ...DEFAULT_NEW_PART, width: '0' }, face, null)).toEqual({ missing: 'assembly.context.need.size' });
    expect(newPartSpec({ ...DEFAULT_NEW_PART, distance: 'x' }, face, null)).toEqual({ missing: 'assembly.context.need.distance' });
  });
  it('a circle has no height', () => {
    const r = newPartSpec({ ...DEFAULT_NEW_PART, profile: 'circle', width: '10', height: '' }, face, null);
    expect('spec' in r && r.spec.height).toBeUndefined();
  });
});

describe('links: order and allowed actions', () => {
  it('lists the lost and stale links first', () => {
    const ls = sortedLinks([link({ reference: 'b', state: 'current' }), link({ reference: 'a', state: 'stale' }), link({ reference: 'c', state: 'lost' })]);
    expect(ls.map((l) => l.reference)).toEqual(['c', 'a', 'b']);
  });
  it('a locked link keeps its freeze, break and removal', () => {
    expect(linkActions({ frozen: false, locked: true, broken: false })).toMatchObject({ freeze: false, break: false, remove: false, unlock: true });
    expect(linkActions({ frozen: true, locked: false, broken: false })).toMatchObject({ freeze: false, unfreeze: true, break: true });
    expect(linkActions({ frozen: false, locked: false, broken: true }).freeze).toBe(false);
  });
  it('finds the definitions to rebuild', () => {
    expect(staleDefinitions({ externalLinks: [link({ state: 'stale' }), link({ definition: 9, state: 'stale' }), link({ definition: 7 })] })).toEqual([5, 9]);
  });
});

describe('assembly tree: links and edit in context', () => {
  it('summarises the worst state of the links of a definition', () => {
    const s = state([link({ state: 'current' }), link({ reference: 'x', state: 'stale' })]);
    expect(linkSummary(s, 5)).toEqual({ worst: 'stale', count: 2 });
    expect(linkSummary(s, 6)).toBeNull();
  });
  it('shows the stale icon with the state in RU and EN and offers the part for editing in context', () => {
    const onEdit = jest.fn();
    const { unmount } = renderTree('ru', state([link({ state: 'stale' })]), onEdit);
    const badge = screen.getByTestId('link-state-5');
    expect(badge.getAttribute('data-link-state')).toBe('stale');
    expect(badge.getAttribute('title')).toContain('Источник изменился');
    expect(screen.queryByTestId('link-state-6')).toBeNull();
    expect(screen.queryByTestId('edit-in-context-6')).toBeNull();
    fireEvent.click(screen.getByTestId('edit-in-context-5'));
    expect(onEdit).toHaveBeenCalledWith(5);
    unmount();
    renderTree('en', state([link({ state: 'frozen' })]), onEdit);
    expect(screen.getByTestId('link-state-5').getAttribute('title')).toContain('frozen');
  });
});
