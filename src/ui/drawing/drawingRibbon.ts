// Ribbon of the drawing editor (docs/ui/DRAWING_UI.md, "Лента"): quick-access commands of the
// document and the tabs "Виды", "Разрезы", "Размеры", "Обозначения", "Спецификация", "Вывод".
// The tools (data-testid tool-<name>) switch the sheet tool; the other commands call the drawing
// module. Tested by src/ui/drawing/__tests__/drawingRibbon.test.ts.

import type { ChangeEvent, ReactNode, Ref } from 'react';
import type { MessageKey, Translate } from '../app/i18n';
import type { DrawingTool } from './tools/toolTypes';
import { TOOL_ICONS } from './tools/registry';
import type { RibbonCommand, RibbonItem, RibbonTab } from '../app/ribbonModel';

export type { DrawingTool } from './tools/toolTypes';
export { TOOL_ICONS } from './tools/registry';

export type ProjectedSide = 'top' | 'left' | 'right' | 'bottom' | 'rear';

export interface DrawingRibbonState {
  /** The drawing module is loaded. */
  kernel: boolean;
  /** A drawing is open. */
  drawing: boolean;
  tool: DrawingTool;
  canUndo: boolean;
  canRedo: boolean;
  undoLabel: string;
  redoLabel: string;
  hasBase: boolean;
  assembly: boolean;
  /** A valid arrow angle is typed for the auxiliary view. */
  auxiliaryReady: boolean;
  /** The selected view has dimensions to arrange. */
  canArrangeDimensions: boolean;
  /** The sheet of an assembly drawing has balloons. */
  canArrangeBalloons: boolean;
  /** The panel "Reference dimensions from model measurements" is open. */
  referenceOpen: boolean;
  /** A flat pattern view exists on the sheet (the bend table belongs to it). */
  hasFlat: boolean;
  /** The sheet already has a bend table. */
  hasBendTable: boolean;
  /** A view is selected (hole tables are made for the selected view). */
  hasSelectedView: boolean;
  modelChanged: boolean;
  picture: boolean;
  tab: 'sheet' | 'specification';
}

export interface DrawingRibbonActions {
  openModel(e: ChangeEvent<HTMLInputElement>): void;
  openDrawing(e: ChangeEvent<HTMLInputElement>): void;
  openDrawingRef?: Ref<HTMLInputElement>;
  replaceModel(e: ChangeEvent<HTMLInputElement>): void;
  /** DXF file chosen as an underlay of the current sheet. */
  importUnderlay(e: ChangeEvent<HTMLInputElement>): void;
  save(): void;
  undo(): void;
  redo(): void;
  setTool(tool: DrawingTool): void;
  /** Direction of the front view (rendered by the editor). */
  baseStandard(): ReactNode;
  addBase(): void;
  addProjected(side: ProjectedSide): void;
  addAxonometric(kind: 'isometric' | 'dimetric'): void;
  /** Arrow angle and "rotated" of the auxiliary view (rendered by the editor). */
  auxiliaryFields(): ReactNode;
  addAuxiliary(): void;
  addFlat(): void;
  addBendTable(): void;
  addHoleTable(): void;
  addHoleNotes(): void;
  update(): void;
  fit(): void;
  arrangeDimensions(): void;
  arrangeBalloons(): void;
  /** Opens / closes the panel of reference dimensions from saved model measurements. */
  toggleReference(): void;
  showTab(tab: 'sheet' | 'specification'): void;
  exportFile(format: 'pdf' | 'dxf' | 'svg'): void;
  exportSheetPdf(): void;
  print(): void;
}

export const PROJECTED_SIDES: ProjectedSide[] = ['top', 'left', 'right', 'bottom', 'rear'];

export function drawingRibbon(t: Translate, s: DrawingRibbonState, a: DrawingRibbonActions): { quick: RibbonCommand[]; tabs: RibbonTab[] } {
  const off = !s.drawing;
  const tool = (k: DrawingTool, size: 'large' | 'small' = 'large'): RibbonCommand => {
    const balloonOff = k === 'balloon' && !s.assembly;
    return {
      id: `tool:${k}`,
      testId: `tool-${k}`,
      icon: TOOL_ICONS[k],
      label: t(`drawing.tool.${k}`),
      tip: t(`ribbon.tip.tool.${k}`),
      size,
      active: s.tool === k,
      className: s.tool === k ? 'dr-active' : undefined,
      disabled: off || balloonOff,
      reason: balloonOff ? t('drawing.help.balloonPart') : undefined,
      onClick: () => a.setTool(k),
    };
  };
  const quick: RibbonCommand[] = [
    {
      id: 'openModel',
      kind: 'file',
      testId: 'open-model',
      icon: 'import',
      label: t('drawing.openModel'),
      tip: t('ribbon.tip.openModel'),
      accept: '.json,application/json',
      disabled: !s.kernel,
      onFiles: a.openModel,
    },
    {
      id: 'openDrawing',
      kind: 'file',
      testId: 'open-drawing',
      icon: 'open',
      label: t('drawing.file.open'),
      tip: t('drawing.file.openHint'),
      hotkey: 'Ctrl+O',
      accept: '.json,application/json',
      multiple: true,
      inputRef: a.openDrawingRef,
      disabled: !s.kernel,
      onFiles: a.openDrawing,
    },
    { id: 'save', testId: 'drawing-save', icon: 'save', label: t('drawing.save'), tip: t('ribbon.tip.save'), hotkey: 'Ctrl+S', disabled: off, onClick: a.save },
    {
      id: 'undo',
      testId: 'drawing-undo',
      icon: 'undo',
      label: t('drawing.undo'),
      tip: s.undoLabel ? t('drawing.undoHint', { label: s.undoLabel }) : t('ribbon.tip.undo'),
      hotkey: 'Ctrl+Z',
      disabled: off || !s.canUndo,
      onClick: a.undo,
    },
    {
      id: 'redo',
      testId: 'drawing-redo',
      icon: 'redo',
      label: t('drawing.redo'),
      tip: s.redoLabel ? t('drawing.redoHint', { label: s.redoLabel }) : t('ribbon.tip.redo'),
      hotkey: 'Ctrl+Y',
      disabled: off || !s.canRedo,
      onClick: a.redo,
    },
    tool('select', 'small'),
  ];
  const projected: RibbonItem[] = PROJECTED_SIDES.map((side) => ({
    id: `projected:${side}`,
    testId: `add-${side}`,
    icon: 'view-projected',
    label: t('drawing.projectedView', { side: t(`drawing.side.${side}` as MessageKey) }),
    tip: t('ribbon.tip.projected'),
    disabled: off || !s.hasBase,
    onClick: () => a.addProjected(side),
  }));
  const axonometric = (kind: 'isometric' | 'dimetric'): RibbonCommand => ({
    id: kind,
    testId: `add-${kind}`,
    icon: 'view-axonometric',
    label: t(`drawing.${kind}`),
    tip: t(`ribbon.tip.${kind}`),
    disabled: off || !s.hasBase,
    onClick: () => a.addAxonometric(kind),
  });
  const tabs: RibbonTab[] = [
    {
      id: 'views',
      label: t('ribbon.tab.views'),
      groups: [
        {
          id: 'baseView',
          label: t('ribbon.group.baseView'),
          items: [
            { kind: 'custom', id: 'baseStandard', render: a.baseStandard },
            { id: 'addBase', testId: 'add-base', icon: 'view-base', label: t('drawing.baseView'), tip: t('ribbon.tip.baseView'), size: 'large', disabled: off || s.hasBase, onClick: a.addBase },
          ],
        },
        { id: 'projected', label: t('ribbon.group.projected'), items: [...projected, axonometric('isometric'), axonometric('dimetric')] },
        {
          id: 'auxiliary',
          label: t('ribbon.group.auxiliary'),
          items: [
            { kind: 'custom', id: 'auxiliaryFields', render: a.auxiliaryFields },
            {
              id: 'addAuxiliary',
              testId: 'add-auxiliary',
              icon: 'view-auxiliary',
              label: t('drawing.auxiliaryView'),
              tip: t('ribbon.tip.auxiliary'),
              size: 'large',
              disabled: off || !s.hasBase || !s.auxiliaryReady,
              onClick: a.addAuxiliary,
            },
          ],
        },
        {
          id: 'sheetMetal',
          label: t('ribbon.group.sheetMetal'),
          items: [
            { id: 'addFlat', testId: 'add-flat', icon: 'view-flat', label: t('drawing.flatView'), tip: t('ribbon.tip.flat'), size: 'large', disabled: off, onClick: a.addFlat },
            {
              id: 'addBendTable',
              testId: 'add-bend-table',
              icon: 'table-bend',
              label: t('drawing.bendTable'),
              tip: t('ribbon.tip.bendTable'),
              size: 'large',
              disabled: off || !s.hasFlat || s.hasBendTable,
              onClick: a.addBendTable,
            },
            {
              id: 'addHoleTable',
              testId: 'add-hole-table',
              icon: 'table-holes',
              label: t('drawing.holeTable'),
              tip: t('ribbon.tip.holeTable'),
              size: 'large',
              disabled: off || !s.hasSelectedView,
              onClick: a.addHoleTable,
            },
            tool('holeTable', 'small'),
            tool('coordinateTable', 'small'),
            {
              id: 'addHoleNotes',
              testId: 'add-hole-notes',
              icon: 'table-holes',
              label: t('drawing.holeNotes'),
              tip: t('ribbon.tip.holeNotes'),
              size: 'small',
              disabled: off || !s.hasSelectedView,
              onClick: a.addHoleNotes,
            },
            tool('holeNotes', 'small'),
          ],
        },
        {
          id: 'model',
          label: t('ribbon.group.model'),
          items: [
            {
              id: 'update',
              testId: 'update-from-model',
              icon: 'update-from-model',
              label: t('drawing.updateButton'),
              tip: t('ribbon.tip.update'),
              size: 'large',
              active: s.modelChanged ? true : undefined,
              disabled: off,
              onClick: a.update,
            },
            {
              id: 'replaceModel',
              kind: 'file',
              testId: 'replace-model',
              icon: 'insert-part',
              label: t('drawing.file.replaceModel'),
              tip: t('drawing.file.replaceModelHint'),
              accept: '.json,application/json',
              disabled: off,
              onFiles: a.replaceModel,
            },
          ],
        },
        {
          id: 'underlay',
          label: t('ribbon.group.underlay'),
          items: [
            {
              id: 'importUnderlay',
              kind: 'file',
              testId: 'import-underlay',
              icon: 'import',
              label: t('drawing.underlay.import'),
              tip: t('drawing.underlay.importHint'),
              accept: '.dxf,image/vnd.dxf,application/dxf',
              disabled: off,
              onFiles: a.importUnderlay,
            },
          ],
        },
        {
          id: 'view',
          label: t('ribbon.group.view'),
          items: [{ id: 'fit', testId: 'drawing-fit', icon: 'view-fit', label: t('drawing.fit'), tip: t('ribbon.tip.fit'), size: 'large', disabled: !s.picture, onClick: a.fit }],
        },
      ],
    },
    {
      id: 'sections',
      label: t('ribbon.tab.sections'),
      groups: [
        { id: 'sections', label: t('ribbon.group.sections'), items: [tool('section'), tool('localSection'), tool('cutaway')] },
        { id: 'details', label: t('ribbon.group.details'), items: [tool('detail'), tool('viewBreak'), tool('viewCrop')] },
      ],
    },
    {
      id: 'dimensions',
      label: t('ribbon.tab.dimensions'),
      groups: [
        { id: 'linear', label: t('ribbon.group.linear'), items: [tool('dimension'), tool('chain'), tool('baseline'), tool('thread')] },
        {
          id: 'level2',
          label: t('ribbon.group.level2'),
          items: [tool('chamfer'), tool('arcLength'), tool('circleDistance'), tool('ordinate'), tool('ordinateGroup'), tool('taper'), tool('slope')],
        },
        {
          id: 'layout',
          label: t('ribbon.group.layout'),
          items: [
            {
              id: 'arrangeDimensions',
              testId: 'view-arrange-dimensions',
              icon: 'dimension-arrange',
              label: t('drawing.arrangeDimensions'),
              tip: t('drawing.arrangeDimensionsHint'),
              size: 'large',
              disabled: off || !s.canArrangeDimensions,
              onClick: a.arrangeDimensions,
            },
          ],
        },
        {
          id: 'reference',
          label: t('ribbon.group.reference'),
          items: [
            {
              id: 'referenceDimension',
              testId: 'reference-dimension',
              icon: 'measure',
              label: t('drawing.reference.command'),
              tip: t('drawing.reference.commandHint'),
              size: 'large',
              active: s.referenceOpen,
              className: s.referenceOpen ? 'dr-active' : undefined,
              disabled: off,
              onClick: a.toggleReference,
            },
            tool('modelItems'),
          ],
        },
      ],
    },
    {
      id: 'annotations',
      label: t('ribbon.tab.annotations'),
      groups: [
        { id: 'surface', label: t('ribbon.group.surface'), items: [tool('roughness'), tool('tolerance'), tool('datum')] },
        { id: 'positions', label: t('ribbon.group.positions'), items: [tool('balloon')] },
        {
          id: 'centers',
          label: t('ribbon.group.centers'),
          items: [tool('centerMark'), tool('centerAxis'), tool('centerPitch'), tool('centerHide'), tool('areaHatch'), tool('sectionHatch')],
        },
        {
          id: 'shapes',
          label: t('ribbon.group.shapes'),
          items: [tool('shapeLine'), tool('shapeCircle'), tool('shapeArc'), tool('shapePolyline'), tool('freeTable')],
        },
      ],
    },
    {
      id: 'specification',
      label: t('ribbon.tab.specification'),
      groups: [
        {
          id: 'document',
          label: t('ribbon.group.document'),
          items: [
            {
              id: 'showSpecification',
              testId: 'ribbon-show-specification',
              icon: 'specification',
              label: t('ribbon.showSpecification'),
              tip: t('ribbon.tip.showSpecification'),
              size: 'large',
              active: s.tab === 'specification',
              disabled: off,
              onClick: () => a.showTab('specification'),
            },
            {
              id: 'showSheet',
              testId: 'ribbon-show-sheet',
              icon: 'sheet',
              label: t('ribbon.showSheet'),
              tip: t('ribbon.tip.showSheet'),
              size: 'large',
              active: s.tab === 'sheet',
              disabled: off,
              onClick: () => a.showTab('sheet'),
            },
          ],
        },
        {
          id: 'positions',
          label: t('ribbon.group.positions'),
          items: [
            {
              id: 'arrangeBalloons',
              testId: 'arrange-balloons',
              icon: 'balloon-arrange',
              label: t('drawing.arrangeBalloons'),
              tip: t('drawing.arrangeBalloonsHint'),
              size: 'large',
              disabled: off || !s.canArrangeBalloons,
              onClick: a.arrangeBalloons,
            },
          ],
        },
      ],
    },
    {
      id: 'output',
      label: t('ribbon.tab.output'),
      groups: [
        {
          id: 'export',
          label: t('ribbon.group.export'),
          items: [
            { id: 'pdf', testId: 'export-pdf', icon: 'export-pdf', label: 'PDF', tip: t('ribbon.tip.pdf'), size: 'large', disabled: off, onClick: () => a.exportFile('pdf') },
            { id: 'dxf', testId: 'export-dxf', icon: 'export-dxf', label: 'DXF', tip: t('ribbon.tip.dxf'), size: 'large', disabled: off, onClick: () => a.exportFile('dxf') },
            { id: 'svg', testId: 'export-svg', icon: 'export-svg', label: 'SVG', tip: t('ribbon.tip.svg'), size: 'large', disabled: off, onClick: () => a.exportFile('svg') },
            {
              id: 'sheetPdf',
              testId: 'export-sheet-pdf',
              icon: 'export-sheet-pdf',
              label: t('drawing.pdfSheet'),
              tip: t('drawing.pdfSheetHint'),
              size: 'large',
              disabled: off,
              onClick: a.exportSheetPdf,
            },
          ],
        },
        {
          id: 'print',
          label: t('ribbon.group.print'),
          items: [{ id: 'print', testId: 'drawing-print', icon: 'print', label: t('drawing.print'), tip: t('drawing.printHint'), size: 'large', disabled: off, onClick: a.print }],
        },
      ],
    },
  ];
  return { quick, tabs };
}
