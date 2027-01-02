// Registry of the drawing editor tools: one entry per tool. A new tool is a ToolDef in one of the
// files of this directory, a line in TOOLS below, its name in the type Tool (sheetGeometry.ts) and
// a button in the ribbon (drawingRibbon.ts); the editor page does not change (docs/ui/DRAWING_UI.md,
// "Tools").

import { balloonTool, threadTool } from './annotationTools';
import { areaHatchTool } from './areaHatch';
import { sectionHatchTool } from './sectionHatch';
import { freeTableTool } from './freeTable';
import { centerAxisTool, centerHideTool, centerMarkTool, centerPitchTool } from './center';
import { baselineTool, chainTool, dimensionTool } from './dimensionTools';
import {
  arcLengthTool,
  chamferTool,
  circleDistanceTool,
  coordinateTableTool,
  holeNotesTool,
  holeTableTool,
  ordinateGroupTool,
  ordinateTool,
  slopeTool,
  taperTool,
} from './level2Tools';
import { datumTool, roughnessTool, toleranceTool } from './markTools';
import { modelItemsTool } from './modelItems';
import { selectTool } from './selectTool';
import { shapeArcTool, shapeCircleTool, shapeLineTool, shapePolylineTool } from './shapes';
import { cutawayTool } from './cutaway';
import { viewBreakTool, viewCropTool } from './viewCuts';
import { detailTool, localSectionTool, sectionTool } from './viewTools';
import type { DrawingTool, ToolDef } from './toolTypes';

export const TOOLS: Record<DrawingTool, ToolDef> = {
  select: selectTool,
  dimension: dimensionTool,
  chain: chainTool,
  baseline: baselineTool,
  chamfer: chamferTool,
  arcLength: arcLengthTool,
  circleDistance: circleDistanceTool,
  ordinate: ordinateTool,
  taper: taperTool,
  slope: slopeTool,
  holeNotes: holeNotesTool,
  ordinateGroup: ordinateGroupTool,
  coordinateTable: coordinateTableTool,
  holeTable: holeTableTool,
  roughness: roughnessTool,
  tolerance: toleranceTool,
  datum: datumTool,
  balloon: balloonTool,
  thread: threadTool,
  section: sectionTool,
  localSection: localSectionTool,
  cutaway: cutawayTool,
  detail: detailTool,
  viewBreak: viewBreakTool,
  viewCrop: viewCropTool,
  centerMark: centerMarkTool,
  centerAxis: centerAxisTool,
  centerPitch: centerPitchTool,
  centerHide: centerHideTool,
  areaHatch: areaHatchTool,
  sectionHatch: sectionHatchTool,
  freeTable: freeTableTool,
  shapeLine: shapeLineTool,
  shapeCircle: shapeCircleTool,
  shapeArc: shapeArcTool,
  shapePolyline: shapePolylineTool,
  modelItems: modelItemsTool,
};

export const TOOL_ICONS = Object.fromEntries(Object.values(TOOLS).map((d) => [d.id, d.icon])) as Record<DrawingTool, string>;
