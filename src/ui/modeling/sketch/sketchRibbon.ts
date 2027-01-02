// Ribbon of the sketch editor (docs/ui/SKETCH_EDITOR.md, "Лента"): shown in place of the part
// ribbon while a sketch is edited. Quick access: finish, cancel, undo a step; the tab "Эскиз":
// drawing tools, editing tools, dimensions and regions, insertion (projection of model edges,
// DXF), drawing modes and the view. Tested by src/ui/modeling/__tests__/partRibbon.test.ts.

import type { ReactNode } from 'react';
import type { Translate } from '../../app/i18n';
import type { RibbonCommand, RibbonTab } from '../../app/ribbonModel';
import { DRAW_TOOLS } from './drawTools';
import { EDIT_COMMANDS } from './sketchEditCommands';
import type { SketchEditCommand } from './sketchEditCommands';
import { TRANSFORM_COMMANDS, type SketchTransformCommand } from './sketchTransform';

export const EDIT_TOOLS = ['trim', 'extend', 'split', 'fillet', 'chamfer'] as const;
export const DIMENSION_TOOLS = ['dimension', 'regions'] as const;
/** Curves derived from the faces of the body (silhouette, section by the plane, offset of the face boundary). */
export const DERIVE_TOOLS = ['derive-silhouette', 'derive-section', 'derive-offset'] as const;
export type SketchRibbonTool =
  | 'select'
  | (typeof DRAW_TOOLS)[number]
  | (typeof EDIT_TOOLS)[number]
  | (typeof DIMENSION_TOOLS)[number]
  | (typeof DERIVE_TOOLS)[number]
  | 'insert-block'
  | 'project';

/** Icon of each tool of the sketch editor. */
export const SKETCH_TOOL_ICONS: Record<SketchRibbonTool, string> = {
  select: 'select',
  line: 'sketch-line',
  centerline: 'sketch-centerline',
  rectangle: 'sketch-rectangle',
  'rectangle-center': 'sketch-rectangle-center',
  'rectangle-3': 'sketch-rectangle-3',
  'rectangle-3-center': 'sketch-rectangle-3-center',
  parallelogram: 'sketch-parallelogram',
  slot: 'sketch-slot',
  'slot-ends': 'sketch-slot-ends',
  'slot-arc-3': 'sketch-slot-arc-3',
  'slot-arc': 'sketch-slot-arc',
  circle: 'sketch-circle',
  'circle-3': 'sketch-circle-3',
  arc: 'sketch-arc',
  'arc-3': 'sketch-arc-3',
  'arc-tangent': 'sketch-arc-tangent',
  ellipse: 'sketch-ellipse',
  'elliptical-arc': 'sketch-elliptical-arc',
  spline: 'sketch-spline',
  'spline-fit': 'sketch-spline-fit',
  conic: 'sketch-conic',
  parabola: 'sketch-parabola',
  polygon: 'sketch-polygon',
  point: 'sketch-point',
  text: 'sketch-text',
  trim: 'sketch-trim',
  extend: 'sketch-extend',
  split: 'sketch-split',
  fillet: 'sketch-fillet',
  chamfer: 'sketch-chamfer',
  dimension: 'sketch-dimension',
  regions: 'sketch-regions',
  project: 'sketch-project',
  'derive-silhouette': 'sketch-silhouette',
  'derive-section': 'sketch-section',
  'derive-offset': 'sketch-face-offset',
  'insert-block': 'sketch-block-insert',
};

/** Icon of each editing command of the group "Копирование и смещение". */
export const EDIT_COMMAND_ICONS: Record<SketchEditCommand | SketchTransformCommand, string> = {
  move: 'sketch-move',
  copy: 'sketch-copy',
  rotate: 'sketch-rotate',
  scale: 'sketch-scale',
  stretch: 'sketch-stretch',
  offset: 'sketch-offset',
  mirror: 'sketch-mirror',
  linear: 'sketch-pattern',
  circular: 'pattern-circular',
};

/** Frequent tools: large buttons. */
const LARGE_TOOLS = new Set<SketchRibbonTool>(['select', 'line', 'rectangle', 'circle', 'arc', 'trim', 'dimension']);

export interface SketchRibbonState {
  tool: SketchRibbonTool;
  canUndo: boolean;
  dxfOpen: boolean;
  /** the sketch has a body to derive curves from */
  hasBody?: boolean;
  /** the selection holds curves that can become a block */
  canMakeBlock?: boolean;
  /** the selection holds a curve of a block instance */
  canExplode?: boolean;
  /** the sketch has blocks to insert */
  hasBlocks?: boolean;
  /** the editing command whose parameter block is open (null: none) */
  editCommand?: SketchEditCommand | SketchTransformCommand | null;
  /** the selection holds curves that can be switched between regular and construction */
  canToggleConstruction?: boolean;
  /** the dynamic mirror is on: shapes drawn are mirrored at once */
  dynamicMirror?: boolean;
  /** the panel "Проверка эскиза" is open */
  checkOpen?: boolean;
  /** the panel of the group "Эскиз целиком" that is open (repair, modify) */
  wholePanel?: 'repair' | 'modify' | 'equation' | null;
  /** the relations panel that is open ('add': proposals for the selection, 'list': relations of the selection) */
  relationPanel?: 'add' | 'list' | null;
  /** the selection has relations that can be added */
  canAddRelation?: boolean;
  /** exactly two points are selected: they can be merged */
  canMergePoints?: boolean;
}

export interface SketchRibbonActions {
  setTool(tool: SketchRibbonTool): void;
  exit(): void;
  cancel(): void;
  undo(): void;
  fit(): void;
  openDxf(): void;
  /** Adds the constraints that hold in the current geometry. */
  autoConstrain(): void;
  /** Adds dimensions until the sketch is fully defined. */
  autoDimension(): void;
  makeBlock(): void;
  explodeBlock(): void;
  /** Opens the parameter block of an editing command (a second click closes it). */
  setEditCommand(command: SketchEditCommand | SketchTransformCommand): void;
  /** Switches the selected curves between regular and construction. */
  toggleConstruction(): void;
  /** Turns the dynamic mirror on (axis: the selected line) or off. */
  toggleDynamicMirror(): void;
  /** Opens the relations panel (a second click closes it). */
  setRelationPanel(panel: 'add' | 'list'): void;
  /** Opens the panel that checks the sketch for an operation (a second click closes it). */
  toggleCheck(): void;
  /** Opens the panel "Исправление эскиза" or "Изменить эскиз" (a second click closes it). */
  setWholePanel(panel: 'repair' | 'modify' | 'equation'): void;
  /** Merges the two selected points (kernel tool merge-points). */
  mergePoints(): void;
  /** Check boxes of the drawing modes (construction, grid snap, reference dimensions). */
  modes(): ReactNode;
}

export function sketchRibbon(t: Translate, s: SketchRibbonState, a: SketchRibbonActions): { quick: RibbonCommand[]; tabs: RibbonTab[] } {
  const tool = (k: SketchRibbonTool): RibbonCommand => ({
    id: `tool:${k}`,
    testId: `tool-${k}`,
    icon: SKETCH_TOOL_ICONS[k],
    label: t(`sketch.tool.${k}`),
    tip: t(`ribbon.tip.sketchTool.${k}`),
    size: LARGE_TOOLS.has(k) ? 'large' : 'small',
    active: s.tool === k,
    className: s.tool === k ? 'sk-active' : undefined,
    onClick: () => a.setTool(k),
  });
  const quick: RibbonCommand[] = [
    { id: 'exit', testId: 'sketch-exit', icon: 'sketch-finish', label: t('sketch.exit'), tip: t('ribbon.tip.sketchExit'), className: 'pm-primary', onClick: a.exit },
    { id: 'cancel', testId: 'sketch-cancel', icon: 'close', label: t('sketch.cancel'), tip: t('ribbon.tip.sketchCancel'), hotkey: 'Esc', onClick: a.cancel },
    { id: 'undo', testId: 'sketch-undo', icon: 'undo', label: t('sketch.undoStep'), tip: t('ribbon.tip.sketchUndo'), hotkey: 'Ctrl+Z', disabled: !s.canUndo, onClick: a.undo },
  ];
  const tabs: RibbonTab[] = [
    {
      id: 'sketchEdit',
      label: t('ribbon.tab.sketchEdit'),
      groups: [
        {
          id: 'draw',
          label: t('sketch.drawing'),
          items: [
            tool('select'),
            ...DRAW_TOOLS.map(tool),
            {
              id: 'equation-curve',
              testId: 'tool-equation-curve',
              icon: 'sketch-equation',
              label: t('sketch.equation'),
              tip: t('ribbon.tip.sketchEquation'),
              size: 'small',
              active: s.wholePanel === 'equation',
              className: s.wholePanel === 'equation' ? 'sk-active' : undefined,
              onClick: () => a.setWholePanel('equation'),
            },
          ],
        },
        {
          id: 'edit',
          label: t('ribbon.group.edit'),
          items: [
            ...EDIT_TOOLS.map(tool),
            { id: 'cmd-construction', testId: 'sketch-cmd-construction', icon: 'sketch-construction', label: t('sketch.cmd.construction'), tip: t('ribbon.tip.sketchCmd.construction'), disabled: !s.canToggleConstruction, onClick: a.toggleConstruction },
          ],
        },
        {
          id: 'copy',
          label: t('ribbon.group.sketchCopy'),
          items: EDIT_COMMANDS.map((k) => ({
            id: `cmd-${k}`,
            testId: `sketch-cmd-${k}`,
            icon: EDIT_COMMAND_ICONS[k],
            label: t(`sketch.cmd.${k}`),
            tip: t(`ribbon.tip.sketchCmd.${k}`),
            active: s.editCommand === k,
            className: s.editCommand === k ? 'sk-active' : undefined,
            onClick: () => a.setEditCommand(k),
          })).concat([
            {
              id: 'cmd-dynamic-mirror',
              testId: 'sketch-cmd-dynamic-mirror',
              icon: 'sketch-dynamic-mirror',
              label: t('sketch.cmd.dynamicMirror'),
              tip: t('ribbon.tip.sketchCmd.dynamicMirror'),
              active: s.dynamicMirror === true,
              className: s.dynamicMirror ? 'sk-active' : undefined,
              onClick: a.toggleDynamicMirror,
            },
          ]),
        },
        {
          id: 'transform',
          label: t('ribbon.group.sketchTransform'),
          items: TRANSFORM_COMMANDS.map((k) => ({
            id: `cmd-${k}`,
            testId: `sketch-cmd-${k}`,
            icon: EDIT_COMMAND_ICONS[k],
            label: t(`sketch.cmd.${k}`),
            tip: t(`ribbon.tip.sketchCmd.${k}`),
            active: s.editCommand === k,
            className: s.editCommand === k ? 'sk-active' : undefined,
            onClick: () => a.setEditCommand(k),
          })),
        },
        {
          id: 'dimensions',
          label: t('ribbon.group.dimensions'),
          items: [
            ...DIMENSION_TOOLS.map(tool),
            { id: 'auto-dimension', testId: 'sketch-auto-dimension', icon: 'sketch-auto-dimension', label: t('sketch.autoDimension'), tip: t('ribbon.tip.sketchAutoDimension'), onClick: a.autoDimension },
          ],
        },
        {
          id: 'relations',
          label: t('ribbon.group.relations'),
          items: [
            { id: 'relation-add', testId: 'sketch-relation-add', icon: 'constraint', label: t('sketch.relation.add'), tip: t('ribbon.tip.sketchRelation.add'), active: s.relationPanel === 'add', className: s.relationPanel === 'add' ? 'sk-active' : undefined, disabled: !s.canAddRelation && s.relationPanel !== 'add', onClick: () => a.setRelationPanel('add') },
            { id: 'relation-list', testId: 'sketch-relation-list', icon: 'sketch-relation-list', label: t('sketch.relation.list'), tip: t('ribbon.tip.sketchRelation.list'), active: s.relationPanel === 'list', className: s.relationPanel === 'list' ? 'sk-active' : undefined, onClick: () => a.setRelationPanel('list') },
            { id: 'relation-merge', testId: 'sketch-relation-merge', icon: 'sketch-relation-merge', label: t('sketch.relation.merge'), tip: t('ribbon.tip.sketchRelation.merge'), disabled: !s.canMergePoints, onClick: a.mergePoints },
          ],
        },
        {
          id: 'check',
          label: t('ribbon.group.sketchCheck'),
          items: [
            { id: 'check', testId: 'sketch-check', icon: 'sketch-check', label: t('sketch.check'), tip: t('ribbon.tip.sketchCheck'), active: s.checkOpen === true, className: s.checkOpen ? 'sk-active' : undefined, onClick: a.toggleCheck },
          ],
        },
        {
          id: 'whole',
          label: t('ribbon.group.sketchWhole'),
          items: (['repair', 'modify'] as const).map((k) => ({
            id: `whole-${k}`,
            testId: `sketch-${k}`,
            icon: `sketch-${k}`,
            label: t(`sketch.${k}`),
            tip: t(k === 'repair' ? 'ribbon.tip.sketchRepair' : 'ribbon.tip.sketchModify'),
            active: s.wholePanel === k,
            className: s.wholePanel === k ? 'sk-active' : undefined,
            onClick: () => a.setWholePanel(k),
          })),
        },
        {
          id: 'constrain',
          label: t('ribbon.group.constrain'),
          items: [
            { id: 'auto-constrain', testId: 'sketch-auto-constrain', icon: 'sketch-auto-constrain', label: t('sketch.autoConstrain'), tip: t('ribbon.tip.sketchAutoConstrain'), onClick: a.autoConstrain },
          ],
        },
        {
          id: 'blocks',
          label: t('ribbon.group.blocks'),
          items: [
            { id: 'make-block', testId: 'sketch-make-block', icon: 'sketch-block-make', label: t('sketch.makeBlock'), tip: t('ribbon.tip.sketchMakeBlock'), disabled: !s.canMakeBlock, onClick: a.makeBlock },
            { ...tool('insert-block'), disabled: !s.hasBlocks },
            { id: 'explode-block', testId: 'sketch-explode-block', icon: 'sketch-block-explode', label: t('sketch.explodeBlock'), tip: t('ribbon.tip.sketchExplodeBlock'), disabled: !s.canExplode, onClick: a.explodeBlock },
          ],
        },
        {
          id: 'insert',
          label: t('ribbon.group.insert'),
          items: [
            tool('project'),
            ...DERIVE_TOOLS.map((k) => ({ ...tool(k), disabled: !s.hasBody })),
            { id: 'dxf', testId: 'sketch-dxf-open', icon: 'sketch-dxf', label: t('sketch.dxf.open'), tip: t('ribbon.tip.dxfImport'), disabled: s.dxfOpen, onClick: a.openDxf },
          ],
        },
        { id: 'modes', label: t('ribbon.group.modes'), items: [{ kind: 'custom', id: 'modes', render: a.modes }] },
        {
          id: 'view',
          label: t('ribbon.group.view'),
          items: [{ id: 'fit', testId: 'sketch-fit', icon: 'fit', label: t('sketch.fit'), tip: t('ribbon.tip.fit'), size: 'large', onClick: a.fit }],
        },
      ],
    },
  ];
  return { quick, tabs };
}

/** Icon of a sketch constraint type (the proposals of the selection panel). */
export function constraintIcon(type: string): string {
  if (type.startsWith('equal')) return 'constraint-equal';
  if (type.startsWith('symmetric')) return 'constraint-symmetric';
  if (type.startsWith('point-on')) return 'constraint-point-on';
  if (type === 'collinear') return 'constraint-parallel';
  if (type === 'curvature-continuous' || type === 'equal-curvature') return 'constraint-tangent';
  const own: Record<string, string> = {
    coincident: 'constraint-coincident',
    horizontal: 'constraint-horizontal',
    vertical: 'constraint-vertical',
    parallel: 'constraint-parallel',
    perpendicular: 'constraint-perpendicular',
    tangent: 'constraint-tangent',
    midpoint: 'constraint-midpoint',
    concentric: 'constraint-concentric',
    fix: 'constraint-fix',
  };
  return own[type] ?? 'constraint';
}
