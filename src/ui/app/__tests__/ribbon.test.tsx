// Ribbon of the editors (docs/ui/APP_SHELL.md, "Лента"): layout of groups, display mode kept in
// localStorage (closed storage tolerated), tooltips, unavailable commands, collapsing, the active
// tab of the scrolled strip; the ribbons of the part, sketch, assembly, drawing and STEP viewer
// editors: tabs and groups, commands of the kernel catalog, unique test ids, known icons.

import React from 'react';
import { act, fireEvent, render, screen } from '@testing-library/react';
import Ribbon from '../Ribbon';
import { I18nContext, translate } from '../i18n';
import type { I18n, Lang } from '../i18n';
import {
  DEFAULT_RIBBON_PREFS,
  RIBBON_STORAGE_KEY,
  clampToPanel,
  commandIcon,
  groupLayout,
  iconPixels,
  isCustom,
  loadRibbonPrefs,
  panelAt,
  ribbonProblems,
  saveRibbonPrefs,
  showsCaption,
  tooltipText,
} from '../ribbonModel';
import type { RibbonCommand, RibbonItem, RibbonTab } from '../ribbonModel';
import { FALLBACK_ICON, hasIcon } from '../../icons';
import { partRibbon } from '../../modeling/partRibbon';
import type { PartRibbonActions, PartRibbonState } from '../../modeling/partRibbon';
import { constraintIcon, sketchRibbon } from '../../modeling/sketch/sketchRibbon';
import { assemblyRibbon } from '../../assembly/assemblyRibbon';
import { drawingRibbon } from '../../drawing/drawingRibbon';
import type { DrawingRibbonState } from '../../drawing/drawingRibbon';
import { viewerRibbon } from '../../kernel/viewerRibbon';
import { roundScale } from '../../modeling/sketch/snap';

const tr = (lang: Lang = 'ru') => (key: Parameters<typeof translate>[1], params?: Record<string, string | number>) => translate(lang, key, params);
const t = tr('ru');

const cmd = (id: string, size?: 'large' | 'small', extra: Partial<RibbonCommand> = {}): RibbonCommand => ({ id, icon: 'extrude', label: id, size, ...extra });

class MemoryStorage {
  data = new Map<string, string>();
  getItem(k: string) {
    return this.data.has(k) ? this.data.get(k)! : null;
  }
  setItem(k: string, v: string) {
    this.data.set(k, v);
  }
}
const closedStorage = {
  getItem() {
    throw new Error('SecurityError');
  },
  setItem() {
    throw new Error('SecurityError');
  },
} as unknown as Storage;

describe('ribbon model', () => {
  test('large buttons take a cell each, small ones stack three to a column, custom controls a cell', () => {
    const items: RibbonItem[] = [
      cmd('a', 'large'),
      cmd('b'),
      cmd('c'),
      cmd('d'),
      cmd('e'),
      { kind: 'custom', id: 'x', render: () => null },
      cmd('f'),
      cmd('g', 'large'),
    ];
    const cells = groupLayout(items);
    expect(cells.map((c) => (c.kind === 'column' ? c.items.map((i) => i.id).join('') : `${c.kind}:${c.item.id}`))).toEqual([
      'large:a',
      'bcd',
      'e',
      'custom:x',
      'f',
      'large:g',
    ]);
    expect(isCustom(items[5])).toBe(true);
    expect(iconPixels('large')).toBe(32);
    expect(iconPixels('small')).toBe(16);
    expect(iconPixels(undefined)).toBe(16);
  });

  test('display mode and collapsing are kept in storage; closed or broken storage gives the defaults', () => {
    const store = new MemoryStorage() as unknown as Storage;
    expect(loadRibbonPrefs(store)).toEqual(DEFAULT_RIBBON_PREFS);
    expect(saveRibbonPrefs({ display: 'icons', collapsed: true }, store)).toBe(true);
    expect(loadRibbonPrefs(store)).toEqual({ display: 'icons', collapsed: true });
    store.setItem(RIBBON_STORAGE_KEY, '{not json');
    expect(loadRibbonPrefs(store)).toEqual(DEFAULT_RIBBON_PREFS);
    store.setItem(RIBBON_STORAGE_KEY, JSON.stringify({ display: 'large', collapsed: 'yes' }));
    expect(loadRibbonPrefs(store)).toEqual(DEFAULT_RIBBON_PREFS);
    expect(loadRibbonPrefs(closedStorage)).toEqual(DEFAULT_RIBBON_PREFS);
    expect(saveRibbonPrefs({ display: 'icons', collapsed: false }, closedStorage)).toBe(false);
    expect(saveRibbonPrefs({ display: 'icons', collapsed: false }, null)).toBe(false);
    expect(showsCaption('labels')).toBe(true);
    expect(showsCaption('icons')).toBe(false);
  });

  test('tooltip: name, shortcut, one line of description, reason only when unavailable', () => {
    const c = cmd('save', 'small', { label: 'Сохранить', hotkey: 'Ctrl+S', tip: 'Сохранить документ в файл' });
    expect(tooltipText(c, t)).toEqual({ title: 'Сохранить', hotkey: 'Клавиши: Ctrl+S', description: 'Сохранить документ в файл', reason: null });
    expect(tooltipText({ ...c, disabled: true }, t).reason).toBe('Сейчас недоступно');
    expect(tooltipText({ ...c, disabled: true, reason: 'Нет модели' }, t).reason).toBe('Нет модели');
    expect(tooltipText({ ...c, disabled: true }, tr('en')).reason).toBe('Not available now');
    expect(tooltipText(cmd('x'), t)).toEqual({ title: 'x', hotkey: null, description: null, reason: null });
  });

  test('active tab of the strip: the panel under the middle, the view kept inside it', () => {
    const panels = [
      { id: 'a', left: 0, width: 800 },
      { id: 'b', left: 800, width: 1200 },
      { id: 'c', left: 2000, width: 800 },
    ];
    expect(panelAt(panels, 0, 800)).toBe('a');
    expect(panelAt(panels, 500, 800)).toBe('b');
    expect(panelAt(panels, 1700, 800)).toBe('c');
    expect(panelAt(panels, 5000, 800)).toBe('c');
    expect(panelAt([], 0, 800)).toBeNull();
    expect(clampToPanel(panels[1], 500, 800)).toBe(800);
    expect(clampToPanel(panels[1], 1000, 800)).toBe(1000);
    expect(clampToPanel(panels[1], 1500, 800)).toBe(1200);
    expect(clampToPanel(panels[0], 300, 800)).toBe(0);
  });

  test('an unknown command icon becomes the general feature icon', () => {
    expect(commandIcon('extrude')).toBe('extrude');
    expect(commandIcon('NewKernelThing')).toBe(FALLBACK_ICON);
  });

  test('repeated ids and test ids are reported', () => {
    const tabs: RibbonTab[] = [
      { id: 'x', label: 'x', groups: [{ id: 'g', label: 'g', items: [cmd('a', 'large', { testId: 't1' }), cmd('a', 'small', { testId: 't1' })] }] },
    ];
    expect(ribbonProblems(tabs)).toEqual(['command a is repeated', 'test id t1 is repeated']);
  });
});

function withI18n(ui: React.ReactElement, lang: Lang = 'ru') {
  const value: I18n = { lang, t: tr(lang), setLang: () => undefined };
  return <I18nContext.Provider value={value}>{ui}</I18nContext.Provider>;
}

describe('Ribbon component', () => {
  beforeEach(() => window.localStorage.clear());

  const tabs = (onExtrude: () => void): RibbonTab[] => [
    {
      id: 'features',
      label: 'Операции',
      groups: [
        {
          id: 'body',
          label: 'Формообразующие',
          items: [
            cmd('extrude', 'large', { testId: 'add-Extrude', label: 'Выдавливание', tip: 'Вытянуть профиль', onClick: onExtrude }),
            cmd('shell', 'small', { testId: 'add-Shell', label: 'Оболочка', disabled: true, reason: 'Нет тела' }),
          ],
        },
        { id: 'empty', label: 'Пустая', items: [] },
      ],
    },
    { id: 'patterns', label: 'Массивы', groups: [{ id: 'p', label: 'Массивы операций', items: [cmd('pattern', 'large', { testId: 'add-LinearPattern', label: 'Линейный массив', icon: 'pattern-linear' })] }] },
    { id: 'nothing', label: 'Ничего', groups: [] },
  ];

  test('tabs, captioned groups, large and small buttons; empty groups and tabs are left out', () => {
    const onExtrude = jest.fn();
    render(withI18n(<Ribbon title="деталь" testId="rb" quick={[cmd('save', 'small', { testId: 'doc-save', label: 'Сохранить', icon: 'save' })]} tabs={tabs(onExtrude)} />));
    expect(screen.getAllByRole('tab').map((x) => x.textContent)).toEqual(['Операции', 'Массивы']);
    expect(screen.getByRole('group', { name: 'Формообразующие' })).toBeInTheDocument();
    expect(screen.queryByRole('group', { name: 'Пустая' })).toBeNull();
    const extrude = screen.getByTestId('add-Extrude');
    expect(extrude).toHaveClass('bc-rb-large');
    expect(extrude).toHaveAccessibleName('Выдавливание');
    expect(extrude.querySelector('svg')?.getAttribute('width')).toBe('32');
    expect(screen.getByTestId('add-Shell')).toHaveClass('bc-rb-small');
    expect(screen.getByTestId('add-Shell').querySelector('svg')?.getAttribute('width')).toBe('16');
    expect(screen.getByTestId('doc-save')).toHaveAccessibleName('Сохранить');
    fireEvent.click(extrude);
    expect(onExtrude).toHaveBeenCalledTimes(1);
    // Every tab's panel is in the page (keyboard and automation reach every command).
    expect(screen.getByTestId('add-LinearPattern')).toBeInTheDocument();
  });

  test('unavailable commands are disabled and shaded; the tooltip names the reason', () => {
    jest.useFakeTimers();
    try {
      render(withI18n(<Ribbon title="деталь" tabs={tabs(() => undefined)} />));
      const shell = screen.getByTestId('add-Shell');
      expect(shell).toBeDisabled();
      expect(shell).toHaveClass('bc-rb-disabled');
      fireEvent.mouseEnter(shell.parentElement!);
      act(() => {
        jest.advanceTimersByTime(600);
      });
      const tip = screen.getByRole('tooltip');
      expect(tip).toBeVisible();
      expect(tip).toHaveTextContent('Оболочка');
      expect(tip).toHaveTextContent('Нет тела');
      fireEvent.mouseLeave(shell.parentElement!);
      expect(screen.getByTestId('ribbon-tooltip')).not.toBeVisible();

      fireEvent.focus(screen.getByTestId('add-Extrude'));
      act(() => {
        jest.advanceTimersByTime(600);
      });
      expect(screen.getByRole('tooltip')).toHaveTextContent('ВыдавливаниеВытянуть профиль');
    } finally {
      jest.useRealTimers();
    }
  });

  test('"icons only" hides the captions, keeps the names and is remembered', () => {
    const { unmount } = render(withI18n(<Ribbon title="деталь" testId="rb" tabs={tabs(() => undefined)} />));
    expect(screen.getByTestId('add-Extrude')).toHaveTextContent('Выдавливание');
    fireEvent.click(screen.getByTestId('ribbon-display'));
    expect(screen.getByTestId('rb')).toHaveAttribute('data-display', 'icons');
    expect(screen.getByTestId('add-Extrude')).toHaveTextContent('');
    expect(screen.getByTestId('add-Extrude')).toHaveAccessibleName('Выдавливание');
    expect(JSON.parse(window.localStorage.getItem(RIBBON_STORAGE_KEY)!)).toEqual({ display: 'icons', collapsed: false });
    unmount();
    render(withI18n(<Ribbon title="деталь" testId="rb" tabs={tabs(() => undefined)} />));
    expect(screen.getByTestId('rb')).toHaveAttribute('data-display', 'icons');
    expect(screen.getByTestId('ribbon-display')).toHaveAccessibleName('Значки и подписи');
  });

  test('collapsing hides the panels until a tab opens them over the page', () => {
    render(withI18n(<Ribbon title="деталь" testId="rb" tabs={tabs(() => undefined)} />, 'en'));
    expect(screen.getByTestId('ribbon-collapse')).toHaveAccessibleName('Collapse the ribbon');
    fireEvent.click(screen.getByTestId('ribbon-collapse'));
    expect(screen.getByTestId('rb')).toHaveAttribute('data-collapsed', 'true');
    expect(screen.getByTestId('rb-body')).not.toBeVisible();
    expect(JSON.parse(window.localStorage.getItem(RIBBON_STORAGE_KEY)!).collapsed).toBe(true);
    fireEvent.click(screen.getByTestId('ribbon-tab-patterns'));
    expect(screen.getByTestId('rb-body')).toBeVisible();
    expect(screen.getByTestId('rb-body')).toHaveClass('bc-rb-peek');
    // A command closes the opened panels again.
    fireEvent.click(screen.getByTestId('add-LinearPattern'));
    expect(screen.getByTestId('rb-body')).not.toBeVisible();
    fireEvent.click(screen.getByTestId('ribbon-collapse'));
    expect(screen.getByTestId('rb-body')).toBeVisible();
    expect(screen.getByTestId('ribbon-collapse')).toHaveAccessibleName('Collapse the ribbon');
  });

  test('a tab click selects the tab', () => {
    render(withI18n(<Ribbon title="деталь" testId="rb" tabs={tabs(() => undefined)} />));
    expect(screen.getByTestId('ribbon-tab-features')).toHaveAttribute('aria-selected', 'true');
    fireEvent.click(screen.getByTestId('ribbon-tab-patterns'));
    expect(screen.getByTestId('ribbon-tab-patterns')).toHaveAttribute('aria-selected', 'true');
    expect(screen.getByTestId('rb')).toHaveAttribute('data-active-tab', 'patterns');
  });

  test('a file command is a captioned input', () => {
    const onFiles = jest.fn();
    render(withI18n(<Ribbon title="деталь" quick={[cmd('open', 'small', { kind: 'file', testId: 'doc-open', label: 'Открыть…', icon: 'open', accept: '.json', onFiles })]} tabs={[]} />));
    const input = screen.getByTestId('doc-open') as HTMLInputElement;
    expect(input.type).toBe('file');
    expect(input.accept).toBe('.json');
    expect(input.closest('label')).toHaveTextContent('Открыть…');
    fireEvent.change(input, { target: { files: [] } });
    expect(onFiles).toHaveBeenCalledTimes(1);
  });
});

// ------------------------------------------------------------------ editors

const allCommands = (r: { quick: RibbonCommand[]; tabs: RibbonTab[] }) => [
  ...r.quick,
  ...r.tabs.flatMap((tab) => tab.groups.flatMap((g) => g.items.filter((i): i is RibbonCommand => !isCustom(i)))),
];
const layout = (r: { tabs: RibbonTab[] }) => r.tabs.map((tab) => [tab.label, tab.groups.filter((g) => g.items.length > 0).map((g) => g.label)]);
const group = (r: { tabs: RibbonTab[] }, tab: string, g: string) => r.tabs.find((x) => x.id === tab)!.groups.find((x) => x.id === g)!.items;
const ids = (items: RibbonItem[]) => items.map((i) => (isCustom(i) ? i.id : i.testId ?? i.id));

const noop = () => undefined;

function partState(over: Partial<PartRibbonState> = {}): PartRibbonState {
  return {
    ready: true,
    busy: false,
    catalog: [
      { type: 'Sketch' },
      { type: 'Extrude', options: [{ name: 'mode', allowed: ['boss', 'cut'] }] },
      { type: 'Fillet' },
      { type: 'Box' },
      { type: 'LinearPattern' },
      { type: 'DatumPlane' },
      { type: 'TorusKnot' },
    ],
    canUndo: true,
    canRedo: false,
    undoName: 'Edit Body',
    redoName: null,
    canCreateDrawing: true,
    measuring: false,
    section: false,
    configurationRows: 0,
    canExport: true,
    ...over,
  };
}
const partActions = (addFeature = jest.fn()): PartRibbonActions => ({
  newDocument: noop,
  openFile: noop,
  save: noop,
  undo: noop,
  redo: noop,
  createDrawing: noop,
  drawSketch: noop,
  plane: () => null,
  addFeature,
  toggleMeasure: noop,
  toggleSection: noop,
  insertMesh: noop,
  checkConfigurations: noop,
  saveBodiesAsPart: noop,
  insertPart: noop,
  updateLinks: noop,
  exportModel: noop,
});

describe('part ribbon', () => {
  test('tabs and groups of the part editor', () => {
    const r = partRibbon(t, partState(), partActions());
    expect(layout(r)).toEqual([
      ['Эскиз', ['Эскиз']],
      ['Операции', ['Формообразующие', 'Кромки', 'Тела', 'Прямое редактирование', 'Пресс-форма', 'Сетка', 'Другие операции']],
      ['Массивы', ['Массивы операций']],
      ['Вспомогательная геометрия', ['Вспомогательные элементы', 'Справочные данные']],
      ['Рама', ['Список отрезков']],
      ['Анализ', ['Измерения', 'Анализ геометрии', 'Исполнения', 'Обмен']],
    ]);
    expect(ids(r.quick)).toEqual(['doc-new', 'doc-open', 'doc-save', 'doc-create-drawing', 'undo', 'redo']);
    expect(ids(group(r, 'sketch', 'sketch'))).toEqual(['sketchPlane', 'sketch-draw', 'add-Sketch']);
    expect(ids(group(r, 'features', 'body'))).toEqual(['add-Extrude', 'add-cut']);
    expect(ribbonProblems(r.tabs, r.quick)).toEqual([]);
  });

  test('direct editing (B5): the operations, the import and the panel of recognised elements in one group', () => {
    const addFeature = jest.fn();
    const toggleRecognized = jest.fn();
    const state = partState({
      catalog: [{ type: 'Extrude' }, { type: 'ImportBody' }, { type: 'DeleteFaceHeal' }, { type: 'OffsetFaces' }, { type: 'MoveFace' }, { type: 'FaceDimension' }, { type: 'EditHole' }],
      recognized: true,
    });
    const r = partRibbon(t, state, { ...partActions(addFeature), importBody: noop, toggleRecognized });
    const items = group(r, 'features', 'directEdit') as RibbonCommand[];
    expect(ids(items)).toEqual(['add-DeleteFaceHeal', 'add-OffsetFaces', 'add-MoveFace', 'add-FaceDimension', 'add-EditHole', 'ribbon-import-body', 'ribbon-recognized']);
    // The imported body comes from a file: it has no button of its own among the operations.
    expect(ids(items)).not.toContain('add-ImportBody');
    const panel = items.find((i) => i.testId === 'ribbon-recognized');
    expect(panel?.active).toBe(true);
    panel?.onClick?.();
    expect(toggleRecognized).toHaveBeenCalledTimes(1);
    items.find((i) => i.testId === 'add-MoveFace')?.onClick?.();
    expect(addFeature).toHaveBeenCalledWith('MoveFace');
    expect(ribbonProblems(r.tabs, r.quick)).toEqual([]);
  });

  test('geometry analysis (B6): a command per kind, the open one is active, a click asks for its panel', () => {
    const toggleAnalysis = jest.fn();
    const r = partRibbon(t, partState({ analysis: 'zebra' }), { ...partActions(), toggleAnalysis });
    const items = group(r, 'analysis', 'geometryAnalysis') as RibbonCommand[];
    expect(items.map((c) => c.testId)).toEqual([
      'ribbon-analysis-draft',
      'ribbon-analysis-thickness',
      'ribbon-analysis-curvature',
      'ribbon-analysis-comb',
      'ribbon-analysis-zebra',
      'ribbon-analysis-check',
      'ribbon-analysis-compare',
      'ribbon-analysis-undercut',
    ]);
    expect(items.filter((c) => c.active).map((c) => c.testId)).toEqual(['ribbon-analysis-zebra']);
    items[0].onClick?.();
    expect(toggleAnalysis).toHaveBeenCalledWith('draft');
    for (const c of items) expect(hasIcon(c.icon ?? '')).toBe(true);
    // a panel of a feature is open: the analyses are off, except the one shown
    const busy = group(partRibbon(t, partState({ busy: true, analysis: 'check' }), partActions()), 'analysis', 'geometryAnalysis') as RibbonCommand[];
    expect(busy.filter((c) => !c.disabled).map((c) => c.testId)).toEqual(['ribbon-analysis-check']);
  });

  test('bodies of level 2: the commands of the "Тела" group follow the document state', () => {
    const noBodies = partRibbon(t, partState({ bodies: 0, derivedSources: 0 }), partActions());
    const items = group(noBodies, 'features', 'bodies') as RibbonCommand[];
    expect(items.map((c) => c.testId)).toEqual(['ribbon-save-bodies-as-part', 'ribbon-insert-part', 'ribbon-update-links']);
    expect(items.map((c) => Boolean(c.disabled))).toEqual([true, false, true]);
    const ready = partRibbon(t, partState({ bodies: 2, derivedSources: 1 }), partActions());
    expect((group(ready, 'features', 'bodies') as RibbonCommand[]).map((c) => Boolean(c.disabled))).toEqual([false, false, false]);
    const withTypes = partRibbon(
      t,
      partState({ catalog: ['SplitBody', 'MoveBody', 'ScaleBody', 'MirrorPart', 'DerivedPart'].map((type) => ({ type })) }),
      partActions(),
    );
    expect(ids(group(withTypes, 'features', 'bodies')).slice(0, 5)).toEqual([
      'add-SplitBody', 'add-MoveBody', 'add-ScaleBody', 'add-MirrorPart', 'add-DerivedPart',
    ]);
    expect(allCommands(withTypes).some((c) => c.testId === 'add-TorusKnot')).toBe(false);
  });

  test('a feature the kernel adds later: "other features", general icon, its kernel name; primitives stay off', () => {
    const add = jest.fn();
    const r = partRibbon(t, partState(), partActions(add));
    const other = group(r, 'features', 'other') as RibbonCommand[];
    expect(other).toHaveLength(1);
    expect(other[0]).toMatchObject({ testId: 'add-TorusKnot', icon: FALLBACK_ICON, label: 'TorusKnot', tip: 'Операция ядра «TorusKnot»: открыть панель параметров' });
    expect(allCommands(r).some((c) => c.testId === 'add-Box')).toBe(false);
    other[0].onClick!();
    expect(add).toHaveBeenCalledWith('TorusKnot');
    (group(r, 'features', 'body')[1] as RibbonCommand).onClick!();
    expect(add).toHaveBeenLastCalledWith('Extrude', { mode: 'cut' });
  });

  test('without the cut mode in the catalog there is no cut command', () => {
    const r = partRibbon(t, partState({ catalog: [{ type: 'Extrude', options: [] }] }), partActions());
    expect(allCommands(r).map((c) => c.testId)).not.toContain('add-cut');
  });

  test('commands are unavailable while a panel or sketch is open; undo names the history entry', () => {
    const r = partRibbon(t, partState({ busy: true, configurationRows: 2 }), partActions());
    const by = (id: string) => allCommands(r).find((c) => c.testId === id)!;
    expect(by('add-Extrude').disabled).toBe(true);
    expect(by('sketch-draw').disabled).toBe(true);
    expect(by('undo').disabled).toBe(true);
    expect(by('doc-save').disabled).toBe(false);
    const idle = partRibbon(t, partState(), partActions());
    const idleBy = (id: string) => allCommands(idle).find((c) => c.testId === id)!;
    expect(idleBy('undo').tip).toBe(t('part.undoNamed', { name: 'Edit Body' }));
    expect(idleBy('redo').disabled).toBe(true);
    expect(idleBy('ribbon-check-configurations').disabled).toBe(true);
    expect(partRibbon(t, partState({ section: null }), partActions()).tabs[5].groups[0].items.find((i) => i.id === 'section')).toMatchObject({ disabled: true });
    expect(partRibbon(t, partState({ canCreateDrawing: false }), partActions()).quick.map((c) => c.testId)).not.toContain('doc-create-drawing');
  });

  test('exchange group: four export commands, each opens the dialog with its preset; none without a body', () => {
    const exportModel = jest.fn();
    const r = partRibbon(t, partState(), { ...partActions(), exportModel });
    const group = r.tabs[5].groups.find((g) => g.id === 'exchange')!;
    expect(group.items.map((i) => i.id)).toEqual(['exportModel', 'exportGltf', 'exportObj', 'exportStepPmi']);
    const cmds = allCommands(r);
    for (const id of ['ribbon-export', 'ribbon-export-gltf', 'ribbon-export-obj', 'ribbon-export-step-pmi']) {
      expect(cmds.find((c) => c.testId === id)).toMatchObject({ disabled: false });
    }
    cmds.find((c) => c.testId === 'ribbon-export')!.onClick!();
    cmds.find((c) => c.testId === 'ribbon-export-gltf')!.onClick!();
    cmds.find((c) => c.testId === 'ribbon-export-obj')!.onClick!();
    cmds.find((c) => c.testId === 'ribbon-export-step-pmi')!.onClick!();
    expect(exportModel.mock.calls.map((c) => c[0])).toEqual([undefined, 'glb', 'obj-zip', 'step-pmi']);
    const none = allCommands(partRibbon(t, partState({ canExport: false }), partActions()));
    expect(none.find((c) => c.testId === 'ribbon-export')!.disabled).toBe(true);
  });

  test('English captions', () => {
    const r = partRibbon(tr('en'), partState(), partActions());
    expect(r.tabs.map((x) => x.label)).toEqual(['Sketch', 'Features', 'Patterns', 'Reference geometry', 'Frame', 'Analysis']);
    expect(allCommands(r).find((c) => c.testId === 'add-cut')!.label).toBe('Cut');
  });
});

describe('sketch ribbon', () => {
  test('tools in groups, the current tool pressed, undo unavailable without history', () => {
    const r = sketchRibbon(t, { tool: 'trim', canUndo: false, dxfOpen: false }, { setTool: noop, exit: noop, cancel: noop, undo: noop, fit: noop, openDxf: noop, autoConstrain: noop, autoDimension: noop, makeBlock: noop, explodeBlock: noop, setEditCommand: noop, toggleConstruction: noop, toggleDynamicMirror: noop, modes: () => null });
    expect(layout(r)).toEqual([['Эскиз', ['Рисование', 'Правка', 'Копирование и смещение', 'Преобразования', 'Размеры и области', 'Взаимосвязи', 'Проверка', 'Эскиз целиком', 'Условия', 'Блоки', 'Вставка', 'Режимы', 'Вид']]]);
    expect(ids(group(r, 'sketchEdit', 'draw'))).toEqual([
      'tool-select', 'tool-line', 'tool-centerline', 'tool-rectangle', 'tool-rectangle-center', 'tool-rectangle-3', 'tool-rectangle-3-center',
      'tool-parallelogram', 'tool-slot', 'tool-slot-ends', 'tool-slot-arc-3', 'tool-slot-arc', 'tool-circle', 'tool-circle-3', 'tool-arc', 'tool-arc-3',
      'tool-arc-tangent', 'tool-ellipse', 'tool-elliptical-arc', 'tool-spline', 'tool-spline-fit', 'tool-conic', 'tool-parabola', 'tool-polygon',
      'tool-point', 'tool-text', 'tool-equation-curve',
    ]);
    expect(ids(group(r, 'sketchEdit', 'edit'))).toEqual(['tool-trim', 'tool-extend', 'tool-split', 'tool-fillet', 'tool-chamfer', 'sketch-cmd-construction']);
    expect(ids(group(r, 'sketchEdit', 'copy'))).toEqual(['sketch-cmd-offset', 'sketch-cmd-mirror', 'sketch-cmd-linear', 'sketch-cmd-circular', 'sketch-cmd-dynamic-mirror']);
    expect(ids(group(r, 'sketchEdit', 'transform'))).toEqual(['sketch-cmd-move', 'sketch-cmd-copy', 'sketch-cmd-rotate', 'sketch-cmd-scale', 'sketch-cmd-stretch']);
    expect(ids(group(r, 'sketchEdit', 'dimensions'))).toEqual(['tool-dimension', 'tool-regions', 'sketch-auto-dimension']);
    expect(ids(group(r, 'sketchEdit', 'relations'))).toEqual(['sketch-relation-add', 'sketch-relation-list', 'sketch-relation-merge']);
    expect(ids(group(r, 'sketchEdit', 'check'))).toEqual(['sketch-check']);
    expect(ids(group(r, 'sketchEdit', 'whole'))).toEqual(['sketch-repair', 'sketch-modify']);
    expect(ids(group(r, 'sketchEdit', 'constrain'))).toEqual(['sketch-auto-constrain']);
    expect(ids(group(r, 'sketchEdit', 'blocks'))).toEqual(['sketch-make-block', 'tool-insert-block', 'sketch-explode-block']);
    expect(ids(group(r, 'sketchEdit', 'insert'))).toEqual(['tool-project', 'tool-derive-silhouette', 'tool-derive-section', 'tool-derive-offset', 'sketch-dxf-open']);
    const all = allCommands(r);
    expect(all.find((c) => c.testId === 'tool-trim')).toMatchObject({ active: true, className: 'sk-active' });
    expect(all.find((c) => c.testId === 'tool-line')!.active).toBe(false);
    expect(all.find((c) => c.testId === 'sketch-undo')!.disabled).toBe(true);
    expect(ids(r.quick)).toEqual(['sketch-exit', 'sketch-cancel', 'sketch-undo']);
    expect(ribbonProblems(r.tabs, r.quick)).toEqual([]);
  });

  test('editing commands: the open one is pressed, a click opens it, construction needs a selection', () => {
    const setEditCommand = jest.fn();
    const toggleConstruction = jest.fn();
    const actions = { setTool: noop, exit: noop, cancel: noop, undo: noop, fit: noop, openDxf: noop, autoConstrain: noop, autoDimension: noop, makeBlock: noop, explodeBlock: noop, setEditCommand, toggleConstruction, modes: () => null };
    const none = allCommands(sketchRibbon(t, { tool: 'select', canUndo: false, dxfOpen: false, editCommand: null }, actions));
    expect(none.find((c) => c.testId === 'sketch-cmd-construction')!.disabled).toBe(true);
    for (const k of ['offset', 'mirror', 'linear', 'circular']) expect(none.find((c) => c.testId === `sketch-cmd-${k}`)).toMatchObject({ active: false });
    const open = allCommands(sketchRibbon(t, { tool: 'select', canUndo: false, dxfOpen: false, editCommand: 'mirror', canToggleConstruction: true }, actions));
    expect(open.find((c) => c.testId === 'sketch-cmd-mirror')).toMatchObject({ active: true, className: 'sk-active' });
    expect(open.find((c) => c.testId === 'sketch-cmd-offset')!.active).toBe(false);
    open.find((c) => c.testId === 'sketch-cmd-linear')!.onClick!();
    expect(setEditCommand).toHaveBeenCalledWith('linear');
    for (const k of ['move', 'copy', 'rotate', 'scale', 'stretch']) expect(none.find((c) => c.testId === `sketch-cmd-${k}`)).toMatchObject({ active: false });
    expect(open.find((c) => c.testId === 'sketch-cmd-move')!.active).toBe(false);
    open.find((c) => c.testId === 'sketch-cmd-rotate')!.onClick!();
    expect(setEditCommand).toHaveBeenCalledWith('rotate');
    open.find((c) => c.testId === 'sketch-cmd-stretch')!.onClick!();
    expect(setEditCommand).toHaveBeenCalledWith('stretch');
    const stretching = allCommands(sketchRibbon(t, { tool: 'select', canUndo: false, dxfOpen: false, editCommand: 'stretch' }, actions));
    expect(stretching.find((c) => c.testId === 'sketch-cmd-stretch')).toMatchObject({ active: true, className: 'sk-active', icon: 'sketch-stretch' });
    const splitting = allCommands(sketchRibbon(t, { tool: 'split', canUndo: false, dxfOpen: false }, actions));
    expect(splitting.find((c) => c.testId === 'tool-split')).toMatchObject({ active: true, icon: 'sketch-split' });
    const cons = open.find((c) => c.testId === 'sketch-cmd-construction')!;
    expect(cons.disabled).toBe(false);
    cons.onClick!();
    expect(toggleConstruction).toHaveBeenCalledTimes(1);
  });

  test('relations: add needs proposals, merge needs two points, panels are pressed and toggled by a click', () => {
    const setRelationPanel = jest.fn();
    const mergePoints = jest.fn();
    const actions = { setTool: noop, exit: noop, cancel: noop, undo: noop, fit: noop, openDxf: noop, autoConstrain: noop, autoDimension: noop, makeBlock: noop, explodeBlock: noop, setEditCommand: noop, toggleConstruction: noop, toggleDynamicMirror: noop, setRelationPanel, mergePoints, modes: () => null };
    const idle = allCommands(sketchRibbon(t, { tool: 'select', canUndo: false, dxfOpen: false }, actions));
    expect(idle.find((c) => c.testId === 'sketch-relation-add')).toMatchObject({ disabled: true, active: false, icon: 'constraint' });
    expect(idle.find((c) => c.testId === 'sketch-relation-merge')!.disabled).toBe(true);
    expect(idle.find((c) => c.testId === 'sketch-relation-list')).toMatchObject({ active: false });
    const ready = allCommands(sketchRibbon(t, { tool: 'select', canUndo: false, dxfOpen: false, canAddRelation: true, canMergePoints: true, relationPanel: 'list' }, actions));
    expect(ready.find((c) => c.testId === 'sketch-relation-add')!.disabled).toBe(false);
    expect(ready.find((c) => c.testId === 'sketch-relation-merge')!.disabled).toBe(false);
    expect(ready.find((c) => c.testId === 'sketch-relation-list')).toMatchObject({ active: true, className: 'sk-active' });
    ready.find((c) => c.testId === 'sketch-relation-add')!.onClick!();
    expect(setRelationPanel).toHaveBeenCalledWith('add');
    ready.find((c) => c.testId === 'sketch-relation-list')!.onClick!();
    expect(setRelationPanel).toHaveBeenCalledWith('list');
    ready.find((c) => c.testId === 'sketch-relation-merge')!.onClick!();
    expect(mergePoints).toHaveBeenCalledTimes(1);
    // An open "add" panel stays clickable (to close it) even when the selection is emptied.
    const open = allCommands(sketchRibbon(t, { tool: 'select', canUndo: false, dxfOpen: false, relationPanel: 'add' }, actions));
    expect(open.find((c) => c.testId === 'sketch-relation-add')).toMatchObject({ disabled: false, active: true });
  });

  test('check: the button is pressed while the panel is open and toggles it', () => {
    const toggleCheck = jest.fn();
    const actions = { setTool: noop, exit: noop, cancel: noop, undo: noop, fit: noop, openDxf: noop, autoConstrain: noop, autoDimension: noop, makeBlock: noop, explodeBlock: noop, setEditCommand: noop, toggleConstruction: noop, toggleDynamicMirror: noop, setRelationPanel: noop, mergePoints: noop, toggleCheck, setWholePanel: noop, modes: () => null };
    const closed = allCommands(sketchRibbon(t, { tool: 'select', canUndo: false, dxfOpen: false }, actions)).find((c) => c.testId === 'sketch-check')!;
    expect(closed).toMatchObject({ active: false, icon: 'sketch-check' });
    const open = allCommands(sketchRibbon(t, { tool: 'select', canUndo: false, dxfOpen: false, checkOpen: true }, actions)).find((c) => c.testId === 'sketch-check')!;
    expect(open).toMatchObject({ active: true, className: 'sk-active' });
    open.onClick!();
    expect(toggleCheck).toHaveBeenCalledTimes(1);
  });

  test('whole sketch: repair and modify buttons are pressed while their panel is open and toggle it', () => {
    const setWholePanel = jest.fn();
    const actions = { setTool: noop, exit: noop, cancel: noop, undo: noop, fit: noop, openDxf: noop, autoConstrain: noop, autoDimension: noop, makeBlock: noop, explodeBlock: noop, setEditCommand: noop, toggleConstruction: noop, toggleDynamicMirror: noop, setRelationPanel: noop, mergePoints: noop, toggleCheck: noop, setWholePanel, modes: () => null };
    const state = { tool: 'select' as const, canUndo: false, dxfOpen: false };
    const idle = allCommands(sketchRibbon(t, state, actions));
    expect(idle.find((c) => c.testId === 'sketch-repair')).toMatchObject({ active: false, icon: 'sketch-repair' });
    expect(idle.find((c) => c.testId === 'sketch-modify')).toMatchObject({ active: false, icon: 'sketch-modify' });
    const open = allCommands(sketchRibbon(t, { ...state, wholePanel: 'modify' }, actions));
    expect(open.find((c) => c.testId === 'sketch-modify')).toMatchObject({ active: true, className: 'sk-active' });
    expect(open.find((c) => c.testId === 'sketch-repair')).toMatchObject({ active: false });
    idle.find((c) => c.testId === 'sketch-repair')!.onClick!();
    open.find((c) => c.testId === 'sketch-modify')!.onClick!();
    expect(setWholePanel.mock.calls).toEqual([['repair'], ['modify']]);
  });

  test('equation curve: the button of the group "Рисование" is pressed while its panel is open and opens the panel', () => {
    const setWholePanel = jest.fn();
    const actions = { setTool: noop, exit: noop, cancel: noop, undo: noop, fit: noop, openDxf: noop, autoConstrain: noop, autoDimension: noop, makeBlock: noop, explodeBlock: noop, setEditCommand: noop, toggleConstruction: noop, toggleDynamicMirror: noop, setRelationPanel: noop, mergePoints: noop, toggleCheck: noop, setWholePanel, modes: () => null };
    const state = { tool: 'select' as const, canUndo: false, dxfOpen: false };
    const idle = allCommands(sketchRibbon(t, state, actions)).find((c) => c.testId === 'tool-equation-curve')!;
    expect(idle).toMatchObject({ active: false, icon: 'sketch-equation', label: 'Кривая по уравнению' });
    const open = allCommands(sketchRibbon(t, { ...state, wholePanel: 'equation' }, actions)).find((c) => c.testId === 'tool-equation-curve')!;
    expect(open).toMatchObject({ active: true, className: 'sk-active' });
    idle.onClick!();
    expect(setWholePanel.mock.calls).toEqual([['equation']]);
  });

  test('constraint icons', () => {
    expect(constraintIcon('horizontal')).toBe('constraint-horizontal');
    expect(constraintIcon('equal-radius')).toBe('constraint-equal');
    expect(constraintIcon('symmetric-point')).toBe('constraint-symmetric');
    expect(constraintIcon('point-on-circle')).toBe('constraint-point-on');
    expect(constraintIcon('arc-length')).toBe('constraint');
    expect(constraintIcon('collinear')).toBe('constraint-parallel');
    expect(constraintIcon('curvature-continuous')).toBe('constraint-tangent');
  });

  test('a new sketch starts at a round scale', () => {
    expect(roundScale(6.06)).toBe(5);
    expect(roundScale(7.2)).toBe(5);
    expect(roundScale(4)).toBe(2);
    expect(roundScale(1)).toBe(1);
    expect(roundScale(0.3)).toBeCloseTo(0.2);
    expect(roundScale(0)).toBe(1);
  });
});

describe('assembly ribbon', () => {
  const actions = {
    newDocument: noop,
    open: noop,
    save: noop,
    importModel: noop,
    exportModel: noop,
    insertParts: noop,
    insertSubassembly: noop,
    openComponentPart: noop,
    pickModes: () => null,
    undo: noop,
    redo: noop,
    solve: noop,
    showPanel: jest.fn(),
    mateType: jest.fn(),
    toggleMeasure: noop,
    toggleSection: noop,
  };
  const state = {
    ready: true,
    hasParts: true,
    canUndo: false,
    canRedo: false,
    undoLabel: null,
    redoLabel: null,
    panel: 'mate' as const,
    canOpenComponentPart: false,
    allowedMates: null,
    measuring: false,
    section: null,
    collision: { mode: 'off' as const, physical: false, sound: true },
  };
  const accept = { importAccept: '.step', partAccept: '.json,.step' };

  test('tabs and groups; panel commands keep the panel test ids', () => {
    const r = assemblyRibbon(t, state, actions, accept);
    expect(layout(r)).toEqual([
      ['Компоненты', ['Вставка', 'Компоненты', 'Проект', 'Обмен', 'Выбор', 'Столкновения']],
      ['Сопряжения', ['Сопряжение', 'Типы сопряжений', 'Механические сопряжения', 'Решение']],
      ['Анализ', ['Проверка', 'Большие сборки', 'Представление', 'Датчики', 'Движение', 'Измерения']],
      ['Исполнения', ['Исполнения']],
    ]);
    const all = allCommands(r).map((c) => c.testId);
    for (const p of ['mate', 'fasteners', 'interference', 'bom', 'explode', 'pattern', 'properties', 'configurations', 'compare', 'visualization', 'sensors', 'components']) expect(all).toContain(`tab-${p}`);
    expect(all).toEqual(expect.arrayContaining(['open-input', 'save', 'undo', 'redo', 'solve', 'insert-part-input', 'insert-subassembly-input', 'import-step-input', 'export-open', 'open-component-part']));
    expect(allCommands(r).find((c) => c.testId === 'tab-mate')).toMatchObject({ active: true, className: 'as-tab-active' });
    expect(allCommands(r).find((c) => c.testId === 'open-component-part')!.disabled).toBe(true);
    expect(ribbonProblems(r.tabs, r.quick)).toEqual([]);
  });

  test('mate types: all offered without a picked pair, only the allowed ones for a pair', () => {
    const open = assemblyRibbon(t, state, actions, accept);
    expect((group(open, 'mates', 'mateTypes') as RibbonCommand[]).every((c) => !c.disabled)).toBe(true);
    const pair = assemblyRibbon(t, { ...state, allowedMates: ['coincident', 'distance', 'rigid'] }, actions, accept);
    expect((group(pair, 'mates', 'mateTypes') as RibbonCommand[]).filter((c) => !c.disabled).map((c) => c.testId)).toEqual([
      'ribbon-mate-coincident',
      'ribbon-mate-distance',
      'ribbon-mate-rigid',
    ]);
    (group(pair, 'mates', 'mateTypes')[2] as RibbonCommand).onClick!();
    expect(actions.mateType).toHaveBeenCalledWith('distance');
  });
});

describe('drawing ribbon', () => {
  const state: DrawingRibbonState = {
    kernel: true,
    drawing: true,
    tool: 'dimension',
    canUndo: false,
    canRedo: false,
    undoLabel: '',
    redoLabel: '',
    hasBase: false,
    assembly: false,
    auxiliaryReady: true,
    canArrangeDimensions: false,
    canArrangeBalloons: false,
    referenceOpen: false,
    modelChanged: false,
    picture: true,
    tab: 'sheet',
  };
  const actions = {
    openModel: noop,
    openDrawing: noop,
    replaceModel: noop,
    importUnderlay: noop,
    save: noop,
    undo: noop,
    redo: noop,
    setTool: jest.fn(),
    baseStandard: () => null,
    addBase: noop,
    addProjected: noop,
    addAxonometric: noop,
    auxiliaryFields: () => null,
    addAuxiliary: noop,
    update: noop,
    fit: noop,
    arrangeDimensions: noop,
    arrangeBalloons: noop,
    toggleReference: jest.fn(),
    showTab: noop,
    exportFile: noop,
    exportSheetPdf: noop,
    print: noop,
  };

  test('tabs and groups of the drawing editor', () => {
    const r = drawingRibbon(t, state, actions);
    expect(layout(r)).toEqual([
      ['Виды', ['Главный вид', 'Проекционные виды', 'Дополнительный вид', 'Листовой металл', 'Модель', 'Подложка', 'Вид']],
      ['Разрезы', ['Разрезы и сечения', 'Выносные элементы']],
      ['Размеры', ['Линейные размеры', 'Фаски, дуги, координаты', 'Компоновка', 'Справочные']],
      ['Обозначения', ['Поверхности и базы', 'Позиции', 'Осевые и штриховка', 'Геометрия листа']],
      ['Спецификация', ['Документ', 'Позиции']],
      ['Вывод', ['Экспорт', 'Печать']],
    ]);
    expect(ids(group(r, 'dimensions', 'linear'))).toEqual(['tool-dimension', 'tool-chain', 'tool-baseline', 'tool-thread']);
    expect(ids(group(r, 'annotations', 'shapes'))).toEqual(['tool-shapeLine', 'tool-shapeCircle', 'tool-shapeArc', 'tool-shapePolyline', 'tool-freeTable']);
    expect(ribbonProblems(r.tabs, r.quick)).toEqual([]);
  });

  test('availability: projections need the front view, balloons an assembly, arranging a view with dimensions', () => {
    const by = (r: ReturnType<typeof drawingRibbon>, id: string) => allCommands(r).find((c) => c.testId === id)!;
    const r = drawingRibbon(t, state, actions);
    expect(by(r, 'add-base').disabled).toBe(false);
    expect(by(r, 'add-top').disabled).toBe(true);
    expect(by(r, 'tool-balloon')).toMatchObject({ disabled: true, reason: 'Позиции ставятся на чертеже сборки.' });
    expect(by(r, 'view-arrange-dimensions').disabled).toBe(true);
    expect(by(r, 'tool-dimension')).toMatchObject({ active: true, className: 'dr-active' });
    const later = drawingRibbon(t, { ...state, hasBase: true, assembly: true, canArrangeDimensions: true }, actions);
    expect(by(later, 'add-base').disabled).toBe(true);
    expect(by(later, 'add-top').disabled).toBe(false);
    expect(by(later, 'tool-balloon').disabled).toBe(false);
    expect(by(later, 'view-arrange-dimensions').disabled).toBe(false);
    const none = drawingRibbon(t, { ...state, drawing: false }, actions);
    expect(allCommands(none).filter((c) => !c.disabled).map((c) => c.testId)).toEqual(['open-model', 'open-drawing', 'drawing-fit']);
    by(r, 'tool-roughness').onClick!();
    expect(actions.setTool).toHaveBeenCalledWith('roughness');
    // Reference dimension from a saved model measurement: a panel switched by the command.
    expect(by(r, 'reference-dimension')).toMatchObject({ disabled: false, active: false, label: 'Справочный размер из измерения' });
    expect(by(drawingRibbon(t, { ...state, referenceOpen: true }, actions), 'reference-dimension')).toMatchObject({ active: true, className: 'dr-active' });
    by(r, 'reference-dimension').onClick!();
    expect(actions.toggleReference).toHaveBeenCalled();
  });
});

describe('every ribbon command has an icon of the registry', () => {
  test('part, sketch, assembly, drawing, viewer', () => {
    const ribbons = [
      partRibbon(t, partState(), partActions()),
      sketchRibbon(t, { tool: 'select', canUndo: true, dxfOpen: false }, { setTool: noop, exit: noop, cancel: noop, undo: noop, fit: noop, openDxf: noop, setEditCommand: noop, toggleConstruction: noop, toggleDynamicMirror: noop, setRelationPanel: noop, mergePoints: noop, toggleCheck: noop, setWholePanel: noop, modes: () => null }),
      assemblyRibbon(
        t,
        { ready: true, hasParts: true, canUndo: true, canRedo: true, undoLabel: null, redoLabel: null, panel: 'bom', canOpenComponentPart: true, allowedMates: null, measuring: false, section: false, collision: { mode: 'off', physical: false, sound: true } },
        { newDocument: noop, open: noop, save: noop, importModel: noop, exportModel: noop, insertParts: noop, insertSubassembly: noop, openComponentPart: noop, pickModes: () => null, undo: noop, redo: noop, solve: noop, showPanel: noop, mateType: noop, toggleMeasure: noop, toggleSection: noop },
        { importAccept: '', partAccept: '' },
      ),
      viewerRibbon(t, { ready: true, busy: false, hasModel: true, measuring: false, section: false }, { open: noop, exportModel: noop, tolerances: () => null, retessellate: noop, toggleMeasure: noop, toggleSection: noop }, '.step'),
    ];
    const missing = ribbons.flatMap(allCommands).filter((c) => c.icon !== FALLBACK_ICON && !hasIcon(c.icon) && c.testId !== 'add-TorusKnot');
    expect(missing.map((c) => `${c.id}: ${c.icon}`)).toEqual([]);
    for (const r of ribbons) expect(ribbonProblems(r.tabs, r.quick)).toEqual([]);
  });
});
