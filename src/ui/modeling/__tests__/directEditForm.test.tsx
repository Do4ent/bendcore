// Direct editing (PART_LEVEL2_PLAN B5; docs/modeling/DIRECT_EDIT.md): the fields of the forms, the descriptions of the
// recognised elements, the panel of recognised elements (list, highlight, conversion) and the kernel messages.
import React from 'react';
import { act, fireEvent, render, screen, waitFor } from '@testing-library/react';

import type { FeatureTypeSpec } from '../../../wasm/bendcore_modeling_api.mjs';
import { I18nContext, translate } from '../../app/i18n';
import type { Lang, MessageKey } from '../../app/i18n';
import { localizeKernelError } from '../../app/kernelMessages';
import { missingGroups, visibleSpec } from '../dressUpForm';
import { newFeatureForm } from '../featureForm';
import type { FeatureForm } from '../featureForm';
import { DIRECT_EDIT_TYPES, describeRecognized, directEditHidden, directEditRequiredGroups, faceNamesOf } from '../directEditForm';
import type { RecognizedLike } from '../directEditForm';
import RecognizedPanel from '../RecognizedPanel';

const slot = (name: string, kind: 'face' | 'edge', optional = false) => ({ name, kind, multiple: true, optional });
const param = (name: string, defaultExpression: string) => ({ name, defaultExpression });

const MOVE: FeatureTypeSpec = {
  type: 'MoveFace',
  parameters: [param('distance', '1'), param('dx', '0'), param('dy', '0'), param('dz', '0'), param('angle', '10')],
  references: [slot('faces', 'face'), slot('axisEdge', 'edge', true)],
  options: [
    { name: 'kind', allowed: ['translate', 'rotate'] },
    { name: 'direction', allowed: ['normal', 'X', 'Y', 'Z', 'vector'] },
    { name: 'axis', allowed: ['edge', 'X', 'Y', 'Z', 'datum'] },
  ],
  links: [{ name: 'axis', types: ['DatumAxis'], optional: true }],
  tables: [],
  hasSketch: false,
};
const HOLE: FeatureTypeSpec = {
  type: 'EditHole',
  parameters: [param('diameter', '5'), param('depth', '10')],
  references: [slot('faces', 'face')],
  options: [{ name: 'end', allowed: ['blind', 'through'] }],
  links: [],
  tables: [],
  hasSketch: false,
};
const DIM: FeatureTypeSpec = {
  type: 'FaceDimension',
  parameters: [param('value', '10')],
  references: [slot('fixed', 'face'), slot('moved', 'face')],
  options: [{ name: 'kind', allowed: ['distance', 'angle'] }],
  links: [],
  tables: [],
  hasSketch: false,
};

const formOf = (spec: FeatureTypeSpec, options: Record<string, string> = {}): FeatureForm => {
  const form = newFeatureForm(spec, [], 0);
  return { ...form, options: { ...form.options, ...options } };
};
const names = (xs: readonly { name: string }[]) => xs.map((x) => x.name);

describe('fields of the direct editing features', () => {
  test('the eight commands of the group', () => {
    expect([...DIRECT_EDIT_TYPES]).toEqual([
      'DeleteFaceHeal',
      'OffsetFaces',
      'MoveFace',
      'FaceDimension',
      'ChangeFilletRadius',
      'ChangeChamfer',
      'EditHole',
      'EditBoss',
    ]);
  });

  test('move face: a translation by the normal asks for the distance only', () => {
    const v = visibleSpec(MOVE, formOf(MOVE, { kind: 'translate', direction: 'normal' }));
    expect(names(v.parameters)).toEqual(['distance']);
    expect(names(v.options)).toEqual(['kind', 'direction']);
    expect(names(v.references)).toEqual(['faces']);
    expect(names(v.links)).toEqual([]);
    expect(missingGroups('MoveFace', formOf(MOVE))).toEqual(['faces']);
  });

  test('move face: a translation by a vector asks for the three components', () => {
    const v = visibleSpec(MOVE, formOf(MOVE, { kind: 'translate', direction: 'vector' }));
    expect(names(v.parameters)).toEqual(['dx', 'dy', 'dz']);
  });

  test('move face: a rotation asks for the angle and the axis chosen by the form', () => {
    const edge = visibleSpec(MOVE, formOf(MOVE, { kind: 'rotate', axis: 'edge' }));
    expect(names(edge.parameters)).toEqual(['angle']);
    expect(names(edge.options)).toEqual(['kind', 'axis']);
    expect(names(edge.references)).toEqual(['faces', 'axisEdge']);
    expect(names(edge.links)).toEqual([]);
    expect(directEditRequiredGroups('MoveFace', formOf(MOVE, { kind: 'rotate', axis: 'edge' }))).toEqual([['faces'], ['axisEdge']]);
    const datum = visibleSpec(MOVE, formOf(MOVE, { kind: 'rotate', axis: 'datum' }));
    expect(names(datum.references)).toEqual(['faces']);
    expect(names(datum.links)).toEqual(['axis']);
    expect(directEditRequiredGroups('MoveFace', formOf(MOVE, { kind: 'rotate', axis: 'datum' }))).toEqual([['faces'], ['link:axis']]);
    const fixed = visibleSpec(MOVE, formOf(MOVE, { kind: 'rotate', axis: 'Z' }));
    expect(names(fixed.references)).toEqual(['faces']);
    expect(directEditRequiredGroups('MoveFace', formOf(MOVE, { kind: 'rotate', axis: 'Z' }))).toEqual([['faces']]);
  });

  test('edit hole: the depth belongs to a blind hole', () => {
    expect(names(visibleSpec(HOLE, formOf(HOLE, { end: 'blind' })).parameters)).toEqual(['diameter', 'depth']);
    expect(names(visibleSpec(HOLE, formOf(HOLE, { end: 'through' })).parameters)).toEqual(['diameter']);
  });

  test('dimension between faces: both faces are required', () => {
    expect(missingGroups('FaceDimension', formOf(DIM))).toEqual(['fixed', 'moved']);
    expect(directEditRequiredGroups('FaceDimension', formOf(DIM))).toEqual([['fixed'], ['moved']]);
  });

  test('other types have no direct editing fields', () => {
    expect(directEditHidden('Fillet', formOf(DIM))).toBeNull();
    expect(directEditRequiredGroups('Fillet', formOf(DIM))).toBeNull();
  });
});

const hole = (over: Partial<RecognizedLike> = {}): RecognizedLike => ({
  id: 'hole:F7',
  kind: 'hole',
  faces: ['F7', 'F8'],
  diameter: 10,
  depth: 10,
  through: true,
  bottom: 'none',
  radius: 0,
  length: 0,
  distance1: 0,
  distance2: 0,
  convex: false,
  editType: 'EditHole',
  ...over,
});
const fillet = (): RecognizedLike => hole({ id: 'fillet:F3', kind: 'fillet', faces: ['F3'], diameter: 0, depth: 0, through: false, radius: 2.5, length: 20, convex: true, editType: 'ChangeFilletRadius' });

describe('recognised elements', () => {
  test('descriptions of the kinds', () => {
    expect(describeRecognized(hole())).toEqual({ key: 'part.direct.hole.through', params: { diameter: '10', depth: '10' } });
    expect(describeRecognized(hole({ through: false, depth: 7.25, bottom: 'cone' })).key).toBe('part.direct.hole.blind.cone');
    expect(describeRecognized(hole({ through: false, bottom: 'flat' })).key).toBe('part.direct.hole.blind.flat');
    expect(describeRecognized(fillet())).toEqual({ key: 'part.direct.fillet.convex', params: { radius: '2.5', length: '20' } });
    expect(describeRecognized(hole({ kind: 'chamfer', distance1: 1, distance2: 2, length: 30 }))).toEqual({
      key: 'part.direct.chamfer',
      params: { distance1: '1', distance2: '2', length: '30' },
    });
    expect(describeRecognized(hole({ kind: 'boss', diameter: 8, depth: 5 })).key).toBe('part.direct.boss');
  });

  test('every description and caption exists in Russian and English', () => {
    const keys = [
      'part.direct.hole.through',
      'part.direct.hole.blind.flat',
      'part.direct.hole.blind.cone',
      'part.direct.boss',
      'part.direct.fillet.convex',
      'part.direct.fillet.concave',
      'part.direct.chamfer',
      'part.direct.kind.hole',
      'part.direct.kind.boss',
      'part.direct.kind.fillet',
      'part.direct.kind.chamfer',
      'ribbon.group.directEdit',
      ...DIRECT_EDIT_TYPES.map((t) => `part.feature.${t}`),
      ...DIRECT_EDIT_TYPES.map((t) => `ribbon.tip.feature.${t}`),
    ];
    for (const key of keys) {
      for (const lang of ['ru', 'en'] as Lang[]) {
        const text = translate(lang, key as MessageKey);
        expect([key, lang, text === key]).toEqual([key, lang, false]);
      }
    }
    expect(translate('ru', 'part.direct.hole.through', { diameter: '10', depth: '10' })).toBe('Ø10 мм, сквозное');
    expect(translate('en', 'part.direct.fillet.convex', { radius: '2.5', length: '20' })).toBe('R2.5 mm, length 20 mm, convex');
  });

  test('the faces of the elements, unique', () => {
    expect(faceNamesOf([hole(), hole({ id: 'hole:F8', faces: ['F8', 'F9'] })])).toEqual(['F7', 'F8', 'F9']);
  });

  test('the faces and the numbers of a topology refusal are shown in Russian and English', () => {
    const error = { code: 'Unsupported', detail: 'topology change is not supported for this face; faces: F3, F5' };
    const ru = localizeKernelError((k, p) => translate('ru', k, p), error);
    expect(JSON.stringify(ru)).toContain('изменение топологии не поддерживается для этой грани');
    expect(JSON.stringify(ru)).toContain('F3, F5');
    const en = localizeKernelError((k, p) => translate('en', k, p), error);
    expect(JSON.stringify(en)).toContain('topology change is not supported for this face');
  });
});

function renderPanel(props: Partial<React.ComponentProps<typeof RecognizedPanel>> = {}) {
  const onHighlight = jest.fn();
  const convert = jest.fn(async () => true);
  const all: React.ComponentProps<typeof RecognizedPanel> = {
    list: async () => [fillet(), hole()],
    faceIndices: async (n) => n.map((_, i) => i + 10),
    convert,
    modelKey: 1,
    onHighlight,
    onClose: jest.fn(),
    ...props,
  };
  const ui = (p: typeof all) => (
    <I18nContext.Provider value={{ lang: 'ru', t: (key, params) => translate('ru', key, params), setLang: () => undefined }}>
      <RecognizedPanel {...p} />
    </I18nContext.Provider>
  );
  const view = render(ui(all));
  return { onHighlight, convert, view, rerender: (p: Partial<typeof all>) => view.rerender(ui({ ...all, ...p })) };
}

describe('panel of recognised elements', () => {
  test('lists the holes before the fillets, highlights the faces of a clicked row and converts it', async () => {
    const { onHighlight, convert } = renderPanel();
    await screen.findByTestId('recognized-hole:F7');
    const rows = screen.getAllByRole('listitem').map((li) => li.getAttribute('data-kind'));
    expect(rows).toEqual(['hole', 'fillet']);
    expect(screen.getByTestId('recognized-show-hole:F7').textContent).toBe('Отверстие: Ø10 мм, сквозное');
    await act(async () => {
      fireEvent.click(screen.getByTestId('recognized-show-hole:F7'));
    });
    await waitFor(() => expect(onHighlight).toHaveBeenLastCalledWith({ faces: [10, 11], edges: [] }));
    expect(screen.getByTestId('recognized-hole:F7').getAttribute('data-active')).toBe('true');
    // A second click on the same row drops the highlight.
    await act(async () => {
      fireEvent.click(screen.getByTestId('recognized-show-hole:F7'));
    });
    expect(onHighlight).toHaveBeenLastCalledWith(null);
    await act(async () => {
      fireEvent.click(screen.getByTestId('recognized-edit-fillet:F3'));
    });
    expect(convert).toHaveBeenCalledWith('fillet:F3');
  });

  test('a body without elements says so; a failing list shows the localized error', async () => {
    const empty = renderPanel({ list: async () => [] });
    await screen.findByTestId('recognized-empty');
    empty.view.unmount();
    renderPanel({
      list: async () => {
        throw Object.assign(new Error('x'), { code: 'InvalidInput', detail: 'the part has no body' });
      },
    });
    const alert = await screen.findByTestId('recognized-error');
    expect(alert.textContent?.length).toBeGreaterThan(0);
  });
});
