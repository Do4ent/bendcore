// Moulds (PART_LEVEL2_PLAN D1; docs/modeling/MOLDS.md): the fields of the forms, the place on the ribbon, the check
// panel (list, highlight, undercut warning, bad threshold) and the kernel messages of the mould nodes.
import React from 'react';
import { act, fireEvent, render, screen, waitFor } from '@testing-library/react';

import type { MoldCheck } from '../../../wasm/bendcore_modeling_api.mjs';
import { I18nContext, translate } from '../../app/i18n';
import type { MessageKey } from '../../app/i18n';
import { CAD_ICONS } from '../../icons/cad';
import { requiredGroups, missingGroups } from '../dressUpForm';
import type { FeatureForm } from '../featureForm';
import MoldCheckPanel from '../MoldCheckPanel';
import { MOLD_PULLS, moldPullVector, parseThreshold } from '../moldCheck';
import { MOLD_TYPES, moldHidden } from '../moldForm';
import { FEATURE_PLACES, PART_GROUPS } from '../partRibbon';

const form = (options: Record<string, string> = {}, links: Record<string, string> = {}, references: Record<string, never[]> = {}): FeatureForm =>
  ({ parameters: {}, options, references, links, tables: {} }) as unknown as FeatureForm;

describe('mould nodes in the part editor', () => {
  it('are on the ribbon in the group "mold" with an icon and a caption in both languages', () => {
    for (const type of MOLD_TYPES) {
      expect(FEATURE_PLACES[type]).toMatchObject({ tab: 'features', group: 'mold' });
      expect(CAD_ICONS[FEATURE_PLACES[type].icon]).toBeDefined();
      for (const lang of ['ru', 'en'] as const) {
        expect(translate(lang, `part.feature.${type}` as MessageKey)).not.toContain('part.feature');
        expect(translate(lang, `ribbon.tip.feature.${type}` as MessageKey)).not.toContain('ribbon.tip');
      }
    }
    expect(CAD_ICONS['mold-check']).toBeDefined();
    expect(PART_GROUPS.features).toContain('mold');
    for (const lang of ['ru', 'en'] as const) expect(translate(lang, 'ribbon.group.mold')).not.toBe('ribbon.group.mold');
  });

  it('hide the fields of the other shrinkage mode and of the pull vector', () => {
    expect([...moldHidden('MoldScale', form())!.parameters].sort()).toEqual(['shrinkX', 'shrinkY', 'shrinkZ']);
    expect([...moldHidden('MoldScale', form({ mode: 'axes' }))!.parameters]).toEqual(['shrink']);
    expect(moldHidden('MoldScale', form())!.references.has('point')).toBe(true);
    expect(moldHidden('MoldScale', form({ center: 'point' }))!.references.has('point')).toBe(false);
    expect([...moldHidden('PartingLine', form())!.parameters].sort()).toEqual(['vx', 'vy', 'vz']);
    expect(moldHidden('PartingLine', form({ pull: 'vector' }))!.parameters.size).toBe(0);
    expect(moldHidden('MoldSplit', form())).toBeNull();
  });

  it('ask for the parting line node of the surface and the split', () => {
    expect(requiredGroups('PartingSurface', form())).toEqual([['link:line']]);
    expect(missingGroups('MoldSplit', form())).toEqual(['line']);
    expect(missingGroups('MoldSplit', form({}, { line: 'PartingLine001' }))).toEqual([]);
    expect(requiredGroups('PartingLine', form())).toEqual([]);
    expect(requiredGroups('MoldScale', form({ center: 'point' }))).toEqual([['point']]);
  });

  it('turn the pull direction and the threshold of the check into numbers', () => {
    expect(MOLD_PULLS.map(moldPullVector)).toEqual([[0, 0, 1], [0, 0, -1], [1, 0, 0], [-1, 0, 0], [0, 1, 0], [0, -1, 0]]);
    expect(parseThreshold('1,5')).toBe(1.5);
    expect(parseThreshold('0')).toBe(0);
    expect(parseThreshold('90')).toBeNull();
    expect(parseThreshold('')).toBeNull();
    expect(parseThreshold('x')).toBeNull();
  });
});

const CHECK: MoldCheck = {
  lowDraft: [
    { face: 2, area: 100, minAngle: 0, maxAngle: 0 },
    { face: 4, area: 50, minAngle: 0.5, maxAngle: 0.5 },
  ],
  undercuts: [{ face: 7, area: 30, blockedRatio: 0.5, blockDistance: 12 }],
  lowDraftArea: 150,
  undercutArea: 15,
};

function renderPanel(props: Partial<React.ComponentProps<typeof MoldCheckPanel>> = {}) {
  const onHighlight = jest.fn();
  const check = jest.fn(async () => CHECK);
  const all: React.ComponentProps<typeof MoldCheckPanel> = { check, modelKey: 1, onHighlight, onClose: jest.fn(), ...props };
  const view = render(
    <I18nContext.Provider value={{ lang: 'ru', t: (key, params) => translate('ru', key, params), setLang: () => undefined }}>
      <MoldCheckPanel {...all} />
    </I18nContext.Provider>,
  );
  return { onHighlight, check: all.check as jest.Mock, view };
}

describe('mould check panel', () => {
  it('lists the faces, warns about undercuts and highlights a clicked row, a second click drops it', async () => {
    const { onHighlight, check } = renderPanel();
    await screen.findByTestId('mold-check-draft-2');
    expect(check).toHaveBeenCalledWith([0, 0, 1], 1);
    expect(screen.getByTestId('mold-check-summary').textContent).toContain('2');
    expect(screen.getByTestId('mold-check-undercut-warning')).toBeTruthy();
    await act(async () => {
      fireEvent.click(screen.getByTestId('mold-check-draft-2').querySelector('button')!);
    });
    expect(onHighlight).toHaveBeenLastCalledWith({ faces: [2], edges: [] });
    await act(async () => {
      fireEvent.click(screen.getByTestId('mold-check-draft-2').querySelector('button')!);
    });
    expect(onHighlight).toHaveBeenLastCalledWith(null);
    await act(async () => {
      fireEvent.click(screen.getByTestId('mold-check-undercut-all'));
    });
    expect(onHighlight).toHaveBeenLastCalledWith({ faces: [7], edges: [] });
  });

  it('runs the check again for another direction and refuses a bad threshold', async () => {
    const { check } = renderPanel();
    await screen.findByTestId('mold-check-summary');
    await act(async () => {
      fireEvent.change(screen.getByTestId('mold-check-pull'), { target: { value: '-X' } });
    });
    await waitFor(() => expect(check).toHaveBeenLastCalledWith([-1, 0, 0], 1));
    await act(async () => {
      fireEvent.change(screen.getByTestId('mold-check-threshold'), { target: { value: '95' } });
    });
    await screen.findByTestId('mold-check-error');
    expect(screen.queryByTestId('mold-check-summary')).toBeNull();
  });

  it('says that the part is clean', async () => {
    renderPanel({ check: async () => ({ lowDraft: [], undercuts: [], lowDraftArea: 0, undercutArea: 0 }) });
    const summary = await screen.findByTestId('mold-check-summary');
    expect(summary.getAttribute('data-clean')).toBe('true');
    expect(screen.queryByTestId('mold-check-undercut-warning')).toBeNull();
  });
});
