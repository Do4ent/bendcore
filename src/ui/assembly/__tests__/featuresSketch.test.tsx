// The cut by a sketch: the button "Sketch..." opens the graphic editor on the contour of the form (F3, question 36);
// "Done" puts the sketch into the form as kept data and updates the vertex list when the sketch is simple.

import React from 'react';
import { fireEvent, render, screen } from '@testing-library/react';
import { AssemblyFeaturesPanel } from '../AssemblyFeaturesPanel';
import { I18nContext, translate } from '../../app/i18n';
import type { I18n, Lang } from '../../app/i18n';
import { planeAxes } from '../asmFeatures';
import type { AssemblyState } from '../../../wasm/bendcore_assembly_api.mjs';

const state = { occurrences: [], definitions: [], assemblyFeatures: [], holeSeries: [] } as unknown as AssemblyState;
const i18nOf = (lang: Lang): I18n => ({ lang, setLang: () => undefined, t: (k, p) => translate(lang, k, p) });

function open(lang: Lang) {
  const onOpenSketch = jest.fn();
  render(
    <I18nContext.Provider value={i18nOf(lang)}>
      <AssemblyFeaturesPanel state={state} pick={null} onAdd={jest.fn()} onEdit={jest.fn()} onSuppress={jest.fn()} onRemove={jest.fn()} onOpenSketch={onOpenSketch} />
    </I18nContext.Provider>,
  );
  fireEvent.change(screen.getByTestId('feature-plane'), { target: { value: 'xz' } });
  fireEvent.change(screen.getByTestId('feature-profile'), { target: { value: 'sketch' } });
  return onOpenSketch;
}

describe('cut by a sketch drawn in the editor', () => {
  it('names the axes of the plane of the operation', () => {
    expect(planeAxes('xy')).toEqual({ x: 'X', y: 'Y' });
    expect(planeAxes('xz')).toEqual({ x: 'X', y: 'Z' });
    expect(planeAxes('yz')).toEqual({ x: 'Y', y: 'Z' });
    expect(planeAxes('face')).toEqual({ x: 'faceX', y: 'faceY' });
  });

  it.each(['ru', 'en'] as const)('opens the editor with the hint and takes a simple sketch back as a contour (%s)', (lang) => {
    const onOpenSketch = open(lang);
    fireEvent.click(screen.getByTestId('feature-sketch-open'));
    expect(onOpenSketch).toHaveBeenCalledTimes(1);
    const [initial, hint, done] = onOpenSketch.mock.calls[0];
    expect(initial).toBeNull();
    expect(hint).toContain(lang === 'ru' ? 'ось Z' : 'Z axis');
    const triangle = {
      points: [
        { x: '0', y: '0', fixed: true },
        { x: '10', y: '0', fixed: true },
        { x: '0', y: '5', fixed: true },
      ],
      geometry: [
        { type: 'line', start: 0, end: 1 },
        { type: 'line', start: 1, end: 2 },
        { type: 'line', start: 2, end: 0 },
      ],
      constraints: [],
      regions: [],
    };
    React.act(() => done(triangle));
    expect(screen.getByTestId('feature-contour-kept')).toBeTruthy();
    expect((screen.getByTestId('contour-x-1') as HTMLInputElement).value).toBe('10');
    // Open again: the editor starts from the kept sketch, not from the vertex list.
    fireEvent.click(screen.getByTestId('feature-sketch-open'));
    expect(JSON.parse(onOpenSketch.mock.calls[1][0])).toEqual(triangle);
  });

  it('keeps a sketch that the vertex list cannot show (an arc) as it is', () => {
    const onOpenSketch = open('en');
    fireEvent.click(screen.getByTestId('feature-sketch-open'));
    const arc = {
      points: [
        { x: '0', y: '0', fixed: true },
        { x: '10', y: '0', fixed: true },
        { x: '0', y: '10', fixed: true },
      ],
      geometry: [{ type: 'arc', center: 0, start: 1, end: 2, counterClockwise: true }],
      constraints: [],
      regions: [],
    };
    React.act(() => onOpenSketch.mock.calls[0][2](arc));
    expect(screen.getByTestId('feature-contour-kept')).toBeTruthy();
    fireEvent.click(screen.getByTestId('feature-sketch-open'));
    expect(JSON.parse(onOpenSketch.mock.calls[1][0])).toEqual(arc);
  });
});
