// Interface of the drawing editor tools (docs/ui/DRAWING_UI.md, "Tools"). A tool is one entry of
// the registry in registry.ts: its icon, the options panel, the reaction to the picks of edges, to
// a click on the sheet and to the Enter key. DrawingEditorApp holds the state (the options of all
// tools, the picks, the outline) and hands it to the active tool as a ToolContext.

import type { ReactNode } from 'react';
import type { Translate } from '../../app/i18n';
import type { Remote } from '../../worker/wasmClient';
import type { DrawingHandle, GeometricCharacteristic, HatchMaterial, PictureView, Point, SheetPicture, SheetShapeLineType, ViewBreakSpec } from '../../../wasm/bendcore_drawing_api.mjs';
import type { Outline, PickState, Snap, Tool } from '../sheetGeometry';

export type DrawingTool = Tool;
export type Drawing = Remote<DrawingHandle>;

/** Options typed into the panels of the tools; they live while the editor is open. */
export interface ToolParams {
  dimOffset: string;
  groupSpacing: string;
  /** Level-2 dimensions: distance between circles, axis of an ordinate, notation, half dimension. */
  circleMode: 'centers' | 'nearest' | 'farthest';
  ordinateAxis: 'x' | 'y';
  dimNotation: 'none' | 'sphere' | 'square' | 'thickness' | 'depth';
  dimHalf: boolean;
  rough: { method: string; parameter: string; value: string };
  tol: { characteristic: GeometricCharacteristic; tolerance: string; datums: string };
  datumLetter: string;
  detailRadius: string;
  sectionSide: string;
  sectionMode: 'simple' | 'stepped' | 'broken' | 'angled';
  /** Section by a path (broken, at an angle): walk the path from the last point to the first. */
  sectionFlip: boolean;
  /** Section tool figure: a section (cut), an extracted section (slice) or an overlaid section (A1d). */
  sectionFigure: 'cut' | 'slice' | 'overlay';
  /** Turn of an extracted or overlaid section, degrees counter-clockwise (text of the field). */
  sectionAngle: string;
  localDepth: string;
  localSpline: boolean;
  /** The line of the boundary of a local section (A1f): wavy or with breaks. */
  localBreak: 'wavy' | 'zigzag';
  /** Cutaway of a quarter (A1f): the axis of the edge of the wedge (model axis) and the side for a direction that lies in the plane of the view. */
  cutawayAxis: 'x' | 'y' | 'z';
  cutawayFlip: boolean;
  /** Break of a view (W2-3, format v12): the lines and the gap, mm of the sheet (empty - 5). */
  breakStyle: 'straight' | 'wavy' | 'zigzag';
  breakGap: string;
  threadTol: string;
  threadLeader: boolean;
  /** Manual centre lines (format v8): how the axis is made and the radius typed (empty - from the edge). */
  centerAxisMode: 'edges' | 'points' | 'free';
  centerRadius: string;
  /** Area hatching (format v8): seed point or free contour, angle, pitch (empty - by the area), material mark (empty - metal). */
  hatchMode: 'seed' | 'contour';
  hatchAngle: string;
  hatchSpacing: string;
  hatchMaterial: '' | HatchMaterial;
  /** Manual hatching of a section figure (format v9): the figure under the click or the whole view, the typed values (empty - automatic). */
  sectionHatchTarget: 'seed' | 'view';
  sectionHatchAngle: string;
  sectionHatchSpacing: string;
  sectionHatchShift: string;
  sectionHatchMaterial: '' | HatchMaterial;
  sectionHatchOff: boolean;
  /** Free table (W2-6): the options of a new table. */
  tableCaption: string;
  tableCsv: string;
  tableRows: string;
  tableCols: string;
  tableHeaderRows: string;
  tablePlacement: 'corner' | 'at';
  tableOverflow: 'none' | 'columns' | 'sheets';
  /** Free geometry of the sheet (W2-2): line type, layer (empty - GEOMETRY), snapping to the drawing, typed radius of a circle (mm of the sheet; empty - by a click). */
  shapeLineType: SheetShapeLineType;
  shapeLayer: string;
  shapeSnap: boolean;
  shapeRadius: string;
  /** Model items panel: automatic dimensioning of a view (W2-5). */
  autoOverall: boolean;
  autoHoles: boolean;
  autoHoleNotes: boolean;
  autoPositions: 'ordinate' | 'table' | 'none';
}

export function defaultToolParams(datumDefault: string): ToolParams {
  return {
    dimOffset: '10',
    groupSpacing: '7',
    circleMode: 'centers',
    ordinateAxis: 'x',
    dimNotation: 'none',
    dimHalf: false,
    rough: { method: 'materialRemoval', parameter: 'Ra', value: '3,2' },
    tol: { characteristic: 'parallelism', tolerance: '0,02', datums: datumDefault },
    datumLetter: datumDefault,
    detailRadius: '10',
    sectionSide: 'leftOf',
    sectionMode: 'simple',
    sectionFlip: false,
    sectionFigure: 'cut',
    sectionAngle: '0',
    localDepth: '10',
    localSpline: false,
    localBreak: 'wavy',
    cutawayAxis: 'z',
    cutawayFlip: false,
    breakStyle: 'wavy',
    breakGap: '',
    threadTol: '6H',
    threadLeader: false,
    centerAxisMode: 'edges',
    centerRadius: '',
    hatchMode: 'seed',
    hatchAngle: '45',
    hatchSpacing: '',
    hatchMaterial: '',
    sectionHatchTarget: 'seed',
    sectionHatchAngle: '',
    sectionHatchSpacing: '',
    sectionHatchShift: '',
    sectionHatchMaterial: '',
    sectionHatchOff: false,
    tableCaption: '',
    tableCsv: '',
    tableRows: '3',
    tableCols: '3',
    tableHeaderRows: '1',
    tablePlacement: 'corner',
    tableOverflow: 'columns',
    shapeLineType: 'solidThin',
    shapeLayer: '',
    shapeSnap: true,
    shapeRadius: '',
    autoOverall: true,
    autoHoles: true,
    autoHoleNotes: false,
    autoPositions: 'ordinate',
  };
}

/** What the active tool sees of the editor. */
export interface ToolContext {
  t: Translate;
  /** The current sheet; the actions of a tool are called only when a sheet is open. */
  sheetId: string;
  picture: SheetPicture | null;
  params: ToolParams;
  setParams(patch: Partial<ToolParams>): void;
  pickState: PickState;
  outline: Outline;
  setOutline(o: Outline): void;
  /** The breaks that a view of the current sheet has now. */
  viewBreaks?(view: string): ViewBreakSpec[];
  /** Text of the status line. */
  setMessage(text: string): void;
  /** Runs a kernel action as one drawing transaction (see DrawingEditorApp.run). */
  run(label: string, action: (d: Drawing) => unknown, keepPicks?: boolean): Promise<boolean>;
}

export interface ToolDef {
  id: DrawingTool;
  /** Name of the ribbon icon (src/ui/app/icons). */
  icon: string;
  /** Panel "Tool": help and the options of the tool. */
  options(ctx: ToolContext): ReactNode;
  /** The picks of edges form a complete input: sends them to the kernel. */
  createFromPicks?(ctx: ToolContext, state: PickState): void;
  /** The outline drawn on the sheet is finished (local section, stepped section). */
  finishOutline?(ctx: ToolContext, outline: Outline): void;
  /** The tool draws an outline on the sheet (the canvas shows it). */
  usesOutline?(params: ToolParams): boolean;
  /** Enter key; returns nothing, the tool checks that its input is complete. */
  onEnter?(ctx: ToolContext): void;
  /** Click on the sheet; `view` is the view under the point, if any; `snap` is the drawing point the click snapped to (shape tools; `p` is then its point). */
  onSheetClick?(ctx: ToolContext, p: Point, view: PictureView | null, snap?: Snap | null): void;
}
