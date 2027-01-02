// Skeleton, published geometry and layout (docs/assembly/SKELETON.md): the logic of the panel and its forms; RU and EN.

import React from 'react';
import { fireEvent, render, screen } from '@testing-library/react';
import { SkeletonPanel } from '../SkeletonPanel';
import type { SkeletonPanelProps } from '../SkeletonPanel';
import { I18nContext, translate } from '../../app/i18n';
import type { I18n, Lang } from '../../app/i18n';
import { DEFAULT_SKELETON_PART, levelsFromText, outsideBindings, partFromSkeletonSpec, publishingSources, rebindable, skeletonSizeOf, sweepArgs, sweepSummary } from '../skeleton';
import type { AssemblyState, OccurrenceInfo, PublicationViolationInfo } from '../../../wasm/bendcore_assembly_api.mjs';

const occurrence = (id: number, name: string): OccurrenceInfo => ({ id, name, definition: id, kind: 'part' }) as unknown as OccurrenceInfo;
const pub = (id: string, name: string, kind: string) => ({ id, name, kind });

function state(over: Partial<AssemblyState> = {}): AssemblyState {
  return {
    occurrences: [occurrence(1, 'Bracket'), occurrence(2, 'Frame'), occurrence(3, 'Bolt')],
    definitions: [
      { id: 1, name: 'Bracket', skeleton: false, skeletonSize: null, publications: [pub('Pub001', 'Seat', 'face')] },
      { id: 2, name: 'Frame', skeleton: true, skeletonSize: null, publications: [pub('Pub001', 'Outline', 'sketch'), pub('Pub002', 'Top', 'plane')] },
      { id: 3, name: 'Bolt', skeleton: false, skeletonSize: null, publications: [] },
    ],
    context: null,
    layout: null,
    strictPublications: false,
    publicationViolations: null,
    ...over,
  } as unknown as AssemblyState;
}

const i18nOf = (lang: Lang): I18n => ({ lang, setLang: () => undefined, t: (k, p) => translate(lang, k, p) });

const callbacks = () => ({
  onInsertSkeleton: jest.fn(),
  onPublishFeature: jest.fn(),
  onPublishElement: jest.fn(),
  onRename: jest.fn(),
  onRemove: jest.fn(),
  onNewPart: jest.fn(),
  onCopy: jest.fn(),
  onRebuild: jest.fn(),
  onLoadLayout: jest.fn(),
  onDrive: jest.fn(),
  onSweep: jest.fn(),
  onLayoutParts: jest.fn(),
  onRemoveLayout: jest.fn(),
  onEditLayout: jest.fn(),
  onLayoutDragPreview: jest.fn(),
  onLayoutDrag: jest.fn(),
  onLayoutMessage: jest.fn(),
  onSkeletonSize: jest.fn(),
  onStrictPublications: jest.fn(),
  onCheckViolations: jest.fn(),
  onRebind: jest.fn(),
});

function renderPanel(lang: Lang, over: Partial<SkeletonPanelProps> = {}) {
  const cb = callbacks();
  const props: SkeletonPanelProps = {
    state: state(),
    occurrence: null,
    published: null,
    pick: null,
    sweep: null,
    layoutSketch: null,
    layoutMessage: null,
    violations: null,
    ...cb,
    ...over,
  };
  render(
    <I18nContext.Provider value={i18nOf(lang)}>
      <SkeletonPanel {...props} />
    </I18nContext.Provider>,
  );
  return cb;
}

describe('skeleton logic', () => {
  it('lists the components that publish, skeletons first', () => {
    expect(publishingSources(state()).map((s) => s.name)).toEqual(['Frame', 'Bracket']);
  });

  it('builds the request of a part only when complete', () => {
    expect(partFromSkeletonSpec(DEFAULT_SKELETON_PART)).toBeNull();
    const form = { ...DEFAULT_SKELETON_PART, source: 2, sketch: 'Pub001', name: ' Box ' };
    expect(partFromSkeletonSpec(form)).toEqual({ name: 'Box', skeleton: 2, sketch: 'Pub001', linked: true, distance: 10 });
    expect(partFromSkeletonSpec({ ...form, distance: '0' })).toBeNull();
    expect(partFromSkeletonSpec({ ...form, distance: '7,5' })?.distance).toBe(7.5);
    expect(partFromSkeletonSpec({ ...form, upTo: 'Pub002', distance: '' })).toEqual({ name: 'Box', skeleton: 2, sketch: 'Pub001', linked: true, upTo: 'Pub002' });
  });

  it('checks the sweep form and summarizes the result', () => {
    expect(sweepArgs({ from: '0', to: '360', steps: '36' })).toEqual({ from: 0, to: 360, steps: 36 });
    expect(sweepArgs({ from: '0', to: '360', steps: '0' })).toBeNull();
    expect(sweepArgs({ from: 'a', to: '1', steps: '2' })).toBeNull();
    expect(sweepSummary({ complete: false, failedAt: 48.6, steps: [] })).toEqual({ key: 'locked', steps: 0, at: '48.60' });
  });
});

describe('skeleton panel', () => {
  it('creates a part from the published sketch up to the published plane', () => {
    const cb = renderPanel('en');
    fireEvent.change(screen.getByTestId('skeleton-source'), { target: { value: '2' } });
    expect(screen.getByTestId('skeleton-create')).toBeDisabled();
    fireEvent.change(screen.getByTestId('skeleton-sketch'), { target: { value: 'Pub001' } });
    fireEvent.change(screen.getByTestId('skeleton-upto'), { target: { value: 'Pub002' } });
    fireEvent.click(screen.getByTestId('skeleton-create'));
    expect(cb.onNewPart).toHaveBeenCalledWith({ name: '', skeleton: 2, sketch: 'Pub001', upTo: 'Pub002', linked: true });
  });

  it('publishes a feature and renames a publication of the selected part', () => {
    const published = {
      definition: 2,
      publications: [{ id: 'Pub001', name: 'Outline', kind: 'sketch' as const, dangling: false, reason: '' }],
      features: [{ id: 'Top', type: 'DatumPlane', label: 'Top plane' }],
    };
    const cb = renderPanel('ru', { occurrence: occurrence(2, 'Frame'), published });
    expect(screen.getByTestId('publication-Pub001').textContent).toContain('эскиз');
    expect(screen.getByTestId('publish-feature')).toBeDisabled();
    fireEvent.change(screen.getByTestId('publication-name'), { target: { value: 'Lid' } });
    fireEvent.change(screen.getByTestId('publication-feature'), { target: { value: 'Top' } });
    fireEvent.click(screen.getByTestId('publish-feature'));
    fireEvent.click(screen.getByTestId('publication-rename-Pub001'));
    expect(cb.onPublishFeature).toHaveBeenCalledWith('Lid', 'Top');
    expect(cb.onRename).toHaveBeenCalledWith('Pub001', 'Lid');
  });

  it('drives and checks the layout mechanism and reports a lock', () => {
    const layout = {
      blocks: ['Crank', 'Rod'],
      dimensions: [{ constraint: 4, type: 'angle' as const, value: '30', driven: false }],
      thickness: 5,
      bindings: [],
      solution: { converged: true, dof: 0, redundant: 0, residual: 0, poses: [] },
    };
    const cb = renderPanel('en', { state: state({ layout }), sweep: { complete: false, failedAt: 49, steps: [] } });
    expect(screen.getByTestId('layout-info').textContent).toContain('Crank, Rod');
    expect(screen.getByTestId('layout-sweep-result').textContent).toContain('49.00');
    fireEvent.change(screen.getByTestId('layout-value'), { target: { value: '90' } });
    fireEvent.click(screen.getByTestId('layout-drive'));
    fireEvent.click(screen.getByTestId('layout-sweep'));
    fireEvent.click(screen.getByTestId('layout-parts'));
    expect(cb.onDrive).toHaveBeenCalledWith(4, 90);
    expect(cb.onSweep).toHaveBeenCalledWith(4, 0, 360, 36);
    expect(cb.onLayoutParts).toHaveBeenCalledWith(5);
  });
});

const violation = (over: Partial<PublicationViolationInfo>): PublicationViolationInfo => ({
  definition: 1,
  definitionName: 'Post',
  reference: 'ExtRef001',
  referenceName: 'Base:Face 7',
  source: [4],
  sourceName: 'Base',
  category: 'direct',
  suggested: 'Pub001',
  suggestedName: 'Seat',
  ...over,
});

describe('size of a skeleton', () => {
  it('reads the size of the definition (100 when the file has none)', () => {
    expect(skeletonSizeOf({ skeleton: true, skeletonSize: null })).toBe(100);
    expect(skeletonSizeOf({ skeleton: true, skeletonSize: 500 })).toBe(500);
    expect(skeletonSizeOf({ skeleton: false, skeletonSize: null })).toBeNull();
  });

  it.each(['ru', 'en'] as const)('applies a size and fits the parts (%s)', (lang) => {
    const cb = renderPanel(lang, {
      state: state({ definitions: [{ id: 2, name: 'Frame', skeleton: true, skeletonSize: 250, publications: [] }] as unknown as AssemblyState['definitions'] }),
    });
    const input = screen.getByTestId('skeleton-size') as HTMLInputElement;
    expect(input.value).toBe('250');
    fireEvent.change(input, { target: { value: '500' } });
    fireEvent.click(screen.getByTestId('skeleton-size-apply'));
    fireEvent.click(screen.getByTestId('skeleton-size-fit'));
    expect(cb.onSkeletonSize).toHaveBeenNthCalledWith(1, 2, 500);
    expect(cb.onSkeletonSize).toHaveBeenNthCalledWith(2, 2, { fit: 0.2 });
    fireEvent.change(input, { target: { value: '-3' } });
    expect(screen.getByTestId('skeleton-size-apply')).toBeDisabled();
  });
});

describe('strict publications', () => {
  it('keeps the rebindable violations that have a publication', () => {
    const list = [violation({}), violation({ reference: 'ExtRef002', suggested: '' }), violation({ reference: 'ExtRef003', category: 'noPublications', suggested: '' })];
    expect(rebindable(list).map((v) => v.reference)).toEqual(['ExtRef001']);
  });

  it.each(['ru', 'en'] as const)('shows the count, the categories and rebinds (%s)', (lang) => {
    const list = [violation({}), violation({ definition: 5, reference: 'ExtRef001', category: 'noPublications', suggested: '', suggestedName: '' })];
    const cb = renderPanel(lang, { state: state({ strictPublications: true, publicationViolations: 2 }), violations: list });
    expect((screen.getByTestId('strict-publications') as HTMLInputElement).checked).toBe(true);
    expect(screen.getByTestId('violations-count').getAttribute('data-count')).toBe('2');
    expect(screen.getByTestId('violations-direct')).toBeTruthy();
    expect(screen.getByTestId('violations-noPublications')).toBeTruthy();
    expect(screen.getByTestId('rebind-5-ExtRef001')).toBeDisabled();
    fireEvent.click(screen.getByTestId('rebind-1-ExtRef001'));
    expect(cb.onRebind).toHaveBeenCalledWith(1, 'ExtRef001', 'Pub001');
    fireEvent.click(screen.getByTestId('rebind-all'));
    expect(cb.onRebind).toHaveBeenCalledTimes(2);
    fireEvent.click(screen.getByTestId('strict-publications'));
    expect(cb.onStrictPublications).toHaveBeenCalledWith(false);
    fireEvent.click(screen.getByTestId('violations-check'));
    expect(cb.onCheckViolations).toHaveBeenCalled();
  });

  it('says so when there are no violations', () => {
    renderPanel('en', { violations: [] });
    expect(screen.getByTestId('violations-none')).toBeTruthy();
  });
});

describe('layout drawn in the browser', () => {
  const layout = {
    blocks: ['Crank', 'Rod'],
    dimensions: [],
    thickness: 5,
    bindings: [
      { instance: 2, occurrence: 7, level: 0, outside: false, path: [] },
      { instance: 3, occurrence: 8, level: 1, outside: true, path: [4, 8] },
    ],
    solution: { converged: true, dof: 1, redundant: 0, residual: 0, poses: [] },
  };

  it('offers to draw a layout when there is none and to edit it when there is', () => {
    const none = renderPanel('en');
    fireEvent.click(screen.getByTestId('layout-draw'));
    expect(none.onEditLayout).toHaveBeenCalled();
    expect(screen.queryByTestId('layout-edit')).toBeNull();
  });

  it('edits, says which components do not follow, makes the part of one block with levels', () => {
    const cb = renderPanel('ru', { state: state({ layout }) });
    fireEvent.click(screen.getByTestId('layout-edit'));
    expect(cb.onEditLayout).toHaveBeenCalled();
    expect(screen.getByTestId('layout-outside').textContent).toContain('#3');
    expect(outsideBindings(layout as never).map((b) => b.instance)).toEqual([3]);
    fireEvent.change(screen.getByTestId('layout-levels'), { target: { value: '2:1, 3:-1' } });
    fireEvent.click(screen.getByTestId('layout-parts'));
    expect(cb.onLayoutParts).toHaveBeenLastCalledWith(5, { levels: { 2: 1, 3: -1 } });
    expect(screen.getByTestId('layout-part-one')).toBeDisabled();
    fireEvent.change(screen.getByTestId('layout-part-block'), { target: { value: 'Rod' } });
    fireEvent.click(screen.getByTestId('layout-part-one'));
    expect(cb.onLayoutParts).toHaveBeenLastCalledWith(5, { block: 'Rod', levels: { 2: 1, 3: -1 } });
    fireEvent.change(screen.getByTestId('layout-levels'), { target: { value: 'two' } });
    expect(screen.getByTestId('layout-parts')).toBeDisabled();
  });

  it('parses the levels', () => {
    expect(levelsFromText('')).toEqual({});
    expect(levelsFromText('2:1;3:-2')).toEqual({ 2: 1, 3: -2 });
    expect(levelsFromText('2=1')).toBeNull();
  });
});
