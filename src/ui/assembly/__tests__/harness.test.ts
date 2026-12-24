import { emptyHarnessForm, harnessFormFromParams, paramsFromHarnessForm } from '../harness';

const params = (form = emptyHarnessForm) => {
  const out = paramsFromHarnessForm(form);
  if ('invalid' in out) throw new Error(out.invalid.field);
  return JSON.parse(out.params);
};

describe('harness form', () => {
  it('reads wires, cables, junctions, supports and clamps on faces', () => {
    const p = params({
      ...emptyHarnessForm,
      wires: '1 0,75 red X1:1 X2:1 W1',
      nodes: 'J 300 0 0',
      branches: 'X1 J 100 0 0 @4.2:1:12,5\nJ X2',
    });
    expect(p.wires).toEqual([{ name: '1', section: 0.75, color: 'red', from: 'X1:1', to: 'X2:1', cable: 'W1' }]);
    expect(p.nodes).toEqual([{ name: 'J', point: [300, 0, 0] }]);
    expect(p.branches[0].via).toEqual([[100, 0, 0], { component: [4, 2], face: 1, offset: 12.5 }]);
    expect(p.packing).toBe(1.2);
  });

  it('names the field and the line that cannot be read', () => {
    expect(paramsFromHarnessForm({ ...emptyHarnessForm, wires: '1 x red X1:1 X2:1' })).toEqual({ invalid: { field: 'wires', line: 1 } });
    expect(paramsFromHarnessForm({ ...emptyHarnessForm, branches: 'X1 X2 1 2' })).toEqual({ invalid: { field: 'branches', line: 1 } });
    expect(paramsFromHarnessForm({ ...emptyHarnessForm, nodes: 'J 1 2 3 4 5 6' })).toEqual({ invalid: { field: 'nodes', line: 1 } });
    expect(paramsFromHarnessForm({ ...emptyHarnessForm, packing: '' })).toEqual({ invalid: { field: 'packing' } });
  });

  it('keeps the harness through the stored parameters', () => {
    const first = params({ ...emptyHarnessForm, nodes: 'J @3:2:5', branches: 'X1 J @4:1:0\nJ X2 1 2 3' });
    expect(params(harnessFormFromParams(JSON.stringify(first)))).toEqual(first);
  });
});
