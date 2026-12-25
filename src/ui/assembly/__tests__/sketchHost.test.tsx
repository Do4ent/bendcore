// The sketch editor inside the assembly page (SketchHost): the modeling module starts when the editor opens and stops
// when it closes, the temporary document holds the sketch on XY, "Done" gives the data, "Cancel" gives nothing.

import React from 'react';
import { act, fireEvent, render, screen, waitFor } from '@testing-library/react';
import { I18nContext, translate } from '../../app/i18n';
import type { I18n } from '../../app/i18n';
import SketchHost from '../SketchHost';
import { parseSketch, EMPTY_SKETCH } from '../sketchData';

// The editor itself is tested with the part modeler; here a probe with the two exits stands in.
jest.mock('../../modeling/sketch/SketchEditor', () => {
  const Probe = (props: { featureId: string; layoutMode?: boolean; onExit: (d: unknown) => void; onCancel: () => void }) => (
    <div data-testid="editor-probe" data-feature={props.featureId} data-layout={String(Boolean(props.layoutMode))}>
      <button data-testid="probe-done" onClick={() => props.onExit({ points: [{ x: '1', y: '2', fixed: true }], geometry: [], constraints: [], regions: [] })} />
      <button data-testid="probe-cancel" onClick={props.onCancel} />
    </div>
  );
  return { __esModule: true, default: Probe };
});

const i18n: I18n = { lang: 'en', setLang: () => undefined, t: (k, p) => translate('en', k, p) };

function fakeModule() {
  const doc = { addFeature: jest.fn(async () => 'Sketch1'), dispose: jest.fn(async () => undefined) };
  const client = { root: { createDocument: jest.fn(async () => doc) }, dispose: jest.fn() };
  return { doc, client, load: jest.fn(async () => client as never) };
}

const wrap = (node: React.ReactElement) => <I18nContext.Provider value={i18n}>{node}</I18nContext.Provider>;

describe('SketchHost', () => {
  it('loads the module on mount, puts the sketch on XY and gives the data of "Done"', async () => {
    const m = fakeModule();
    const done = jest.fn();
    const initial = JSON.stringify({ points: [{ x: '0', y: '0', fixed: true }], geometry: [], constraints: [], regions: [] });
    const { unmount } = render(wrap(<SketchHost initial={initial} ribbonHost={null} layoutMode loadModeling={m.load} onDone={done} onCancel={jest.fn()} hint="X axis" />));
    expect(m.load).toHaveBeenCalledTimes(1);
    expect(screen.getByTestId('sketch-host').getAttribute('data-state')).toBe('loading');
    await waitFor(() => expect(screen.getByTestId('editor-probe')).toBeTruthy());
    expect(m.doc.addFeature).toHaveBeenCalledWith({ type: 'Sketch', options: { plane: 'XY' }, sketch: JSON.parse(initial) });
    expect(screen.getByTestId('editor-probe').getAttribute('data-layout')).toBe('true');
    expect(screen.getByTestId('sketch-host-hint').textContent).toBe('X axis');
    fireEvent.click(screen.getByTestId('probe-done'));
    expect(done).toHaveBeenCalledWith({ points: [{ x: '1', y: '2', fixed: true }], geometry: [], constraints: [], regions: [] });
    // The module and the document are released with the editor.
    unmount();
    expect(m.doc.dispose).toHaveBeenCalled();
    expect(m.client.dispose).toHaveBeenCalled();
  });

  it('starts from an empty sketch without text and leaves with "Cancel" giving nothing', async () => {
    const m = fakeModule();
    const done = jest.fn();
    const cancel = jest.fn();
    render(wrap(<SketchHost initial={null} ribbonHost={null} loadModeling={m.load} onDone={done} onCancel={cancel} />));
    await waitFor(() => expect(screen.getByTestId('editor-probe')).toBeTruthy());
    expect(m.doc.addFeature).toHaveBeenCalledWith({ type: 'Sketch', options: { plane: 'XY' }, sketch: EMPTY_SKETCH });
    fireEvent.click(screen.getByTestId('probe-cancel'));
    expect(cancel).toHaveBeenCalled();
    expect(done).not.toHaveBeenCalled();
  });

  it('reports a module that does not start and offers to close', async () => {
    const failed = jest.fn();
    const cancel = jest.fn();
    const load = jest.fn(async () => {
      throw new Error('no module');
    });
    render(wrap(<SketchHost initial={null} ribbonHost={null} loadModeling={load as never} onDone={jest.fn()} onCancel={cancel} onFailed={failed} />));
    await waitFor(() => expect(screen.getByTestId('sketch-host-error')).toBeTruthy());
    expect(failed).toHaveBeenCalledTimes(1);
    expect(screen.getByTestId('sketch-host').getAttribute('data-state')).toBe('failed');
    await act(async () => fireEvent.click(screen.getByTestId('sketch-host-close')));
    expect(cancel).toHaveBeenCalled();
  });

  it('does not touch the module before it is mounted and ignores a text that is not a sketch', () => {
    const m = fakeModule();
    expect(m.load).not.toHaveBeenCalled();
    expect(parseSketch('not json')).toBe(EMPTY_SKETCH);
    expect(parseSketch('{"a":1}')).toBe(EMPTY_SKETCH);
    expect(parseSketch(null)).toBe(EMPTY_SKETCH);
    expect(parseSketch('{"points":[],"geometry":[]}')).toEqual({ points: [], geometry: [], constraints: [], regions: [] });
  });
});
