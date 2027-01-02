import type { FeatureTypeSpec, FeatureView } from '../../../wasm/bendcore_modeling_api.mjs';
import { existingFeatureForm, newFeatureForm, toFeatureEdits, toFeatureSpec, missingInputs } from '../featureForm';
import type { FeatureForm } from '../featureForm';
import { visibleSpec } from '../dressUpForm';
import { patternHidden, patternMissing } from '../patternForm';
import { withColumns } from '../TableEditor';

const spec = (type: string, extra: Partial<FeatureTypeSpec> = {}): FeatureTypeSpec => ({
  type,
  parameters: [],
  references: [],
  options: [],
  links: [],
  tables: [],
  hasSketch: false,
  ...extra,
});

const curve = spec('CurvePattern', {
  parameters: [
    { name: 'count', defaultExpression: '5' },
    { name: 'distance', defaultExpression: '10' },
    { name: 'offset', defaultExpression: '0' },
  ],
  references: [
    { name: 'bodies', kind: 'face', multiple: true, optional: true },
    { name: 'anchorVertex', kind: 'vertex', multiple: false, optional: true },
    { name: 'pathEdges', kind: 'edge', multiple: true, optional: true },
    { name: 'normalFace', kind: 'face', multiple: false, optional: true },
  ],
  options: [
    { name: 'path', allowed: ['sketch', 'edges'] },
    { name: 'spacing', allowed: ['count', 'distance'] },
    { name: 'orientation', allowed: ['translate', 'tangent', 'faceNormal'] },
    { name: 'mirror', allowed: ['none', 'listed', 'all'] },
    { name: 'mirrorAxis', allowed: ['X', 'Y', 'Z'] },
    { name: 'anchor', allowed: ['first', 'centroid', 'vertex'] },
    { name: 'what', allowed: ['feature', 'body'] },
    { name: 'merge', allowed: ['false', 'true'] },
  ],
  links: [
    { name: 'feature', types: [], optional: true },
    { name: 'pathSketch', types: ['Sketch'], optional: true },
  ],
  tables: [
    { name: 'skip', columns: ['index'], freeColumns: false, maxRows: 5000 },
    { name: 'mirrorList', columns: ['index'], freeColumns: false, maxRows: 5000 },
  ],
});

const t = (key: string, p?: Record<string, unknown>) => key + (p ? JSON.stringify(p) : '');

describe('pattern panel modes', () => {
  it('a curve pattern shows the fields of its path, spacing and orientation', () => {
    const f = newFeatureForm(curve, [], 0);
    const v = visibleSpec(curve, f);
    expect(v.parameters.map((p) => p.name)).toEqual(['count', 'offset']);
    expect(v.references.map((r) => r.name)).toEqual([]);
    expect(v.options.some((o) => o.name === 'mirrorAxis')).toBe(false);
    expect(v.tables!.map((x) => x.name)).toEqual(['skip']);
    const g: FeatureForm = { ...f, options: { ...f.options, path: 'edges', spacing: 'distance', orientation: 'faceNormal', mirror: 'listed', anchor: 'vertex' } };
    const w = visibleSpec(curve, g);
    expect(w.parameters.map((p) => p.name)).toEqual(['distance', 'offset']);
    expect(w.references.map((r) => r.name)).toEqual(['anchorVertex', 'pathEdges', 'normalFace']);
    expect(w.links.map((l) => l.name)).toEqual(['feature']);
    expect(w.tables!.map((x) => x.name)).toEqual(['skip', 'mirrorList']);
  });

  it('missing inputs follow the modes', () => {
    const f = newFeatureForm(curve, [], 0);
    const label = (s: string) => s;
    expect(patternMissing('CurvePattern', f, label, t)).toEqual(['part.panel.missingLink{"slot":"pathSketch"}']);
    const g: FeatureForm = { ...f, links: { ...f.links, pathSketch: 'Path' } };
    expect(patternMissing('CurvePattern', g, label, t)).toEqual([]);
    const h: FeatureForm = { ...g, options: { ...g.options, path: 'edges' } };
    expect(patternMissing('CurvePattern', h, label, t)).toEqual(['part.panel.missingLink{"slot":"pathEdges"}']);
    const table = newFeatureForm(spec('TablePattern', { tables: [{ name: 'points', columns: ['x', 'y', 'z'], freeColumns: false, maxRows: 10 }] }), [], 0);
    expect(patternMissing('TablePattern', table, label, t)[0]).toContain('needRows');
    expect(missingInputs(curve, h, label, t)).toContain('part.panel.missingLink{"slot":"pathEdges"}');
  });

  it('references and tables of a mode that was left are not sent', () => {
    const f = newFeatureForm(curve, [], 0);
    const pick = { ref: { name: 'E1', kind: 'edge' as const }, index: 1 };
    const g: FeatureForm = {
      ...f,
      references: { ...f.references, pathEdges: [pick] },
      links: { ...f.links, pathSketch: 'Path' },
      tables: { skip: { columns: ['index'], rows: [['1']] }, mirrorList: { columns: ['index'], rows: [['2']] } },
    };
    const sent = toFeatureSpec(g);
    expect(sent.references!.pathEdges).toEqual([]);
    expect(sent.links!.pathSketch).toBe('Path');
    expect(sent.tables!.skip.rows).toEqual([['1']]);
    expect(sent.tables!.mirrorList.rows).toEqual([]);
    const edit = toFeatureEdits({ ...g, options: { ...g.options, path: 'edges' } });
    expect(edit.links!.pathSketch).toBeUndefined();
    expect(edit.references!.pathEdges).toEqual([pick.ref]);
  });

  it('the form of an existing feature keeps the table of the view', () => {
    const view = {
      type: 'CurvePattern', label: '', parameters: {}, options: {}, links: {}, references: {},
      tables: { skip: { columns: ['index'], rows: [['2'], ['k + 1']] } },
    } as unknown as FeatureView;
    const f = existingFeatureForm(curve, view);
    expect(f.tables!.skip.rows).toEqual([['2'], ['k + 1']]);
    expect(f.tables!.mirrorList).toEqual({ columns: ['index'], rows: [] });
    expect(patternHidden('Box', f)).toBeNull();
  });

  it('cells follow the columns of a variation table', () => {
    expect(withColumns({ columns: ['dx'], rows: [['1'], ['2']] }, ['dx', 'diameter']).rows).toEqual([['1', ''], ['2', '']]);
  });
});
