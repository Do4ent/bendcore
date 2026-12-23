// Skeleton, published geometry and layout (docs/assembly/SKELETON.md): the logic of the panel and its forms; RU and EN.

import React from 'react';
import { fireEvent, render, screen } from '@testing-library/react';
import { SkeletonPanel } from '../SkeletonPanel';
import type { SkeletonPanelProps } from '../SkeletonPanel';
import { I18nContext, translate } from '../../app/i18n';
import type { I18n, Lang } from '../../app/i18n';
import { DEFAULT_SKELETON_PART, partFromSkeletonSpec, publishingSources, sweepArgs, sweepSummary } from '../skeleton';
import type { AssemblyState, OccurrenceInfo } from '../../../wasm/bendcore_assembly_api.mjs';

const occurrence = (id: number, name: string): OccurrenceInfo => ({ id, name, definition: id, kind: 'part' }) as unknown as OccurrenceInfo;
const pub = (id: string, name: string, kind: string) => ({ id, name, kind });

function state(over: Partial<AssemblyState> = {}): AssemblyState {
  return {
    occurrences: [occurrence(1, 'Bracket'), occurrence(2, 'Frame'), occurrence(3, 'Bolt')],
    definitions: [
      { id: 1, skeleton: false, publications: [pub('Pub001', 'Seat', 'face')] },
      { id: 2, skeleton: true, publications: [pub('Pub001', 'Outline', 'sketch'), pub('Pub002', 'Top', 'plane')] },
      { id: 3, skeleton: false, publications: [] },
    ],
    context: null,
    layout: null,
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
});

function renderPanel(lang: Lang, over: Partial<SkeletonPanelProps> = {}) {
  const cb = callbacks();
  const props: SkeletonPanelProps = { state: state(), occurrence: null, published: null, pick: null, sweep: null, ...cb, ...over };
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
