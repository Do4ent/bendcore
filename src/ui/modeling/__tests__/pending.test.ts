/**
 * @jest-environment node
 */
// Unfinished panel and sketch records (src/ui/modeling/pending.ts).
import { asPending, buildPending } from '../pending';
import type { FeatureForm } from '../featureForm';

const form: FeatureForm = { type: 'Extrude', label: 'Extrude', parameters: { distance: '35' }, options: {}, links: {}, references: {}, template: null, dimensions: null };
const sketchData = { points: [{ x: '0', y: '0', fixed: true }], geometry: [], constraints: [], regions: [] } as never;

describe('pending work', () => {
  it('a new-node panel drops the node id of its preview, an edit panel keeps it', () => {
    const add = buildPending({ mode: 'add', type: 'Extrude', featureId: 'E1', position: 2, form, activeSlot: null }, null, null);
    expect(add?.panel?.featureId).toBeNull();
    const edit = buildPending({ mode: 'edit', type: 'Extrude', featureId: 'E1', position: 1, form, activeSlot: 'face' }, null, null);
    expect(edit?.panel).toMatchObject({ featureId: 'E1', activeSlot: 'face', form: { parameters: { distance: '35' } } });
  });

  it('nothing open gives nothing; a sketch needs its draft data', () => {
    expect(buildPending(null, null, null)).toBeUndefined();
    const origin = { spec: { type: 'Sketch' }, position: 3 };
    expect(buildPending(null, { featureId: 'S1', isNew: true, origin, position: 3 }, null)).toBeUndefined();
    const p = buildPending(null, { featureId: 'S1', isNew: true, origin, position: 3 }, { data: sketchData, history: [sketchData] });
    expect(p?.sketch).toMatchObject({ featureId: 'S1', isNew: true, position: 3, spec: { type: 'Sketch' } });
  });

  it('survives storage (JSON) and rejects damaged records', () => {
    const p = buildPending({ mode: 'edit', type: 'Extrude', featureId: 'E1', position: 1, form, activeSlot: null }, null, null);
    expect(asPending(JSON.parse(JSON.stringify(p)))).toEqual(p);
    expect(asPending(null)).toBeNull();
    expect(asPending({ version: 2, panel: p?.panel })).toBeNull();
    expect(asPending({ version: 1, panel: { mode: 'add', type: 'X', position: 0, form: { type: 1 } } })).toBeNull();
    // A new sketch without how it was added cannot be re-created.
    expect(asPending({ version: 1, sketch: { featureId: 'S', isNew: true, position: 0, spec: null, data: sketchData, history: [] } })).toBeNull();
  });
});
