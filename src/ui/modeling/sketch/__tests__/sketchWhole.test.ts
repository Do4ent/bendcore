// Pure helpers of the group "Эскиз целиком" (sketchWhole.ts): the tool of the repair panel.

import { checkIssueOfKind } from '../sketchCheck';
import { buildRepairTool, repairChanges } from '../sketchWhole';

describe('buildRepairTool', () => {
  it('builds the tool with the switches; an empty tolerance is left to the kernel', () => {
    expect(buildRepairTool({ tolerance: '', dropDegenerate: true, mergeDuplicates: true, closeGaps: true })).toEqual({
      tool: { name: 'repair-sketch', dropDegenerate: true, mergeDuplicates: true, closeGaps: true },
    });
    expect(buildRepairTool({ tolerance: ' 0,05 ', dropDegenerate: false, mergeDuplicates: true, closeGaps: true })).toEqual({
      tool: { name: 'repair-sketch', dropDegenerate: false, mergeDuplicates: true, closeGaps: true, tolerance: 0.05 },
    });
  });

  it('refuses a tolerance outside 1e-6 ... 1 mm, a text, and all three actions switched off', () => {
    const base = { dropDegenerate: true, mergeDuplicates: true, closeGaps: true };
    for (const tolerance of ['0', '1e-7', '1.5', 'abc', '-1']) {
      expect(buildRepairTool({ ...base, tolerance })).toEqual({ error: 'sketch.repair.err.tolerance' });
    }
    expect(buildRepairTool({ ...base, tolerance: '1' })).toHaveProperty('tool');
    expect(buildRepairTool({ ...base, tolerance: '0.000001' })).toHaveProperty('tool');
    expect(buildRepairTool({ tolerance: '', dropDegenerate: false, mergeDuplicates: false, closeGaps: false })).toEqual({ error: 'sketch.repair.err.nothing' });
  });

  it('counts the changes of a report and turns a kernel issue kind into a check issue', () => {
    expect(repairChanges({ degenerate: 1, merged: 2, closed: 3, tolerance: 0.04, remaining: [], notes: [] })).toBe(6);
    expect(checkIssueOfKind('open contour', [1, 3], 0, 20)).toEqual({ code: 'open-contour', entities: [1, 3], location: [0, 20], detail: 'open contour' });
    expect(checkIssueOfKind('something new', [], 1, 2).code).toBe('profile-error');
  });
});
