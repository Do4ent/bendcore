import { emptyRouteForm, paramsFromRouteForm, routeFormFromParams } from '../routing';

const params = (form = emptyRouteForm) => {
  const out = paramsFromRouteForm(form);
  if ('invalid' in out) throw new Error(out.invalid.field);
  return JSON.parse(out.params);
};

describe('route form', () => {
  it('reads points with a decimal comma and counts segments from 1', () => {
    const p = params({ ...emptyRouteForm, points: '0 0 0\n1000,5 0 0\n\n', branches: '1 400 0 0 1 300 - cap', reducers: '1 700 38x2' });
    expect(p.source).toEqual({ type: 'points', points: [[0, 0, 0], [1000.5, 0, 0]] });
    expect(p.branches).toEqual([{ segment: 0, at: 400, direction: [0, 0, 1], length: 300, end: 'cap' }]);
    expect(p.reducers).toEqual([{ segment: 0, at: 700, size: '38x2' }]);
  });

  it('names the field and the line that cannot be read', () => {
    expect(paramsFromRouteForm({ ...emptyRouteForm, points: '0 0 0\n1 2' })).toEqual({ invalid: { field: 'points', line: 2 } });
    expect(paramsFromRouteForm({ ...emptyRouteForm, source: 'ports' })).toEqual({ invalid: { field: 'ports' } });
    expect(paramsFromRouteForm({ ...emptyRouteForm, reducers: '1 a 38x2' })).toEqual({ invalid: { field: 'reducers', line: 1 } });
    expect(paramsFromRouteForm({ ...emptyRouteForm, mode: 'bent', bendRadius: '' })).toEqual({ invalid: { field: 'bendRadius' } });
  });

  it('keeps ports, ends and tees through the stored parameters', () => {
    const form = {
      ...emptyRouteForm,
      source: 'ports' as const,
      points: '',
      from: { component: [1], face: 2, label: 'a' },
      to: { component: [3], face: 4, label: 'b' },
      start: 'flange' as const,
      branches: '1 400 0 0 1 300 38x2 none',
    };
    const first = params(form);
    const again = params(routeFormFromParams(JSON.stringify(first)));
    expect(again).toEqual(first);
    expect(first.source.from).toEqual({ component: [1], face: 2 });
  });
});

describe('route form: slope, supports, avoidance, automatic rebuilding', () => {
  const ports = {
    ...emptyRouteForm,
    source: 'ports' as const,
    points: '',
    from: { component: [1], face: 2, label: 'a' },
    to: { component: [3], face: 4, label: 'b' },
  };

  it('writes the keys only when they are set and keeps them through the stored parameters', () => {
    const plain = params(ports);
    expect(plain).not.toHaveProperty('slope');
    expect(plain).not.toHaveProperty('supports');
    expect(plain.source).not.toHaveProperty('avoid');
    expect(plain.autoUpdate).toBe(true);
    const first = params({ ...ports, slope: '2,5', supportSpacing: '3000', supportOffset: '150', avoidClearance: '20', autoUpdate: false });
    expect(first.slope).toBe(2.5);
    expect(first.supports).toEqual({ spacing: 3000, endOffset: 150 });
    expect(first.source.avoid).toEqual({ clearance: 20, step: 50 });
    expect(params(routeFormFromParams(JSON.stringify(first)))).toEqual(first);
  });

  it('keeps a route stored without autoUpdate switched off', () => {
    const stored = params(ports);
    delete stored.autoUpdate;
    expect(routeFormFromParams(JSON.stringify(stored)).autoUpdate).toBe(false);
  });

  it('refuses intermediate points with avoidance', () => {
    expect(paramsFromRouteForm({ ...ports, points: '1 2 3', avoidClearance: '10' })).toEqual({ invalid: { field: 'avoid' } });
  });
});
