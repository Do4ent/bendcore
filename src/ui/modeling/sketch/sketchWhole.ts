// Pure helpers of the commands that act on the whole sketch (docs/modeling/SKETCH_EDIT_TOOLS.md, E4.5): "Исправление эскиза"
// (kernel tool repair-sketch). The panel collects the numbers; these functions check them and build the kernel tool.

import type { SketchRepairReport, SketchTool } from '../../../wasm/bendcore_modeling_api.mjs';

// ------------------------------------------------------------------------------------------------ repair

export interface RepairInput {
  /** text of the tolerance field; empty: the kernel default (1e-3 of the sketch size, at most 0.1 mm) */
  tolerance: string;
  dropDegenerate: boolean;
  mergeDuplicates: boolean;
  closeGaps: boolean;
}

export type RepairBuild = { tool: SketchTool } | { error: string; values?: Record<string, string> };

/** The tool of the repair panel; a tolerance outside 1e-6 ... 1 mm is refused here, before the kernel. */
export function buildRepairTool(input: RepairInput): RepairBuild {
  if (!input.dropDegenerate && !input.mergeDuplicates && !input.closeGaps) return { error: 'sketch.repair.err.nothing' };
  const text = input.tolerance.trim().replace(',', '.');
  const tool: SketchTool = { name: 'repair-sketch', dropDegenerate: input.dropDegenerate, mergeDuplicates: input.mergeDuplicates, closeGaps: input.closeGaps };
  if (text !== '') {
    const tolerance = Number(text);
    if (!Number.isFinite(tolerance) || tolerance < 1e-6 || tolerance > 1) return { error: 'sketch.repair.err.tolerance' };
    tool.tolerance = tolerance;
  }
  return { tool };
}

/** Number of changes a repair made. */
export function repairChanges(r: SketchRepairReport): number {
  return r.degenerate + r.merged + r.closed;
}
