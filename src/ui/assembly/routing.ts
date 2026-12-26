/** Pure logic of the panel "Pipelines" (docs/assembly/PIPING.md): the form of a route and its JSON text. */

export type RouteSource = 'points' | 'ports' | 'sketch3d';
export type EndKind = 'none' | 'flange' | 'cap';

export interface RoutePort {
  component: number[];
  face: number;
  label: string;
}

export interface RouteForm {
  mode: 'fittings' | 'bent';
  standard: string;
  size: string;
  bendRadius: string;
  material: string;
  pressure: string;
  source: RouteSource;
  /** One point "x y z" per line: the trace, or the intermediate points of a route by ports. */
  points: string;
  from: RoutePort | null;
  to: RoutePort | null;
  lead: string;
  sketchComponent: string;
  sketchFeature: string;
  start: EndKind;
  end: EndKind;
  /** "segment at dx dy dz length [size|-] [none|flange|cap]" per line; segments count from 1. */
  branches: string;
  /** "segment at size" per line; segments count from 1. */
  reducers: string;
  /** Fall in mm per metre, '' — none. */
  slope: string;
  /** Largest distance between supports, '' — no supports. */
  supportSpacing: string;
  supportOffset: string;
  /** Clearance to the components, '' — obstacles are not avoided (routes by ports). */
  avoidClearance: string;
  avoidStep: string;
  autoUpdate: boolean;
}

export const emptyRouteForm: RouteForm = {
  mode: 'fittings',
  standard: 'gost10704',
  size: '57x3.5',
  bendRadius: '150',
  material: '',
  pressure: '16',
  source: 'points',
  points: '0 0 0\n1000 0 0\n1000 500 0',
  from: null,
  to: null,
  lead: '100',
  sketchComponent: '',
  sketchFeature: '',
  start: 'none',
  end: 'none',
  branches: '',
  reducers: '',
  slope: '',
  supportSpacing: '',
  supportOffset: '200',
  avoidClearance: '',
  avoidStep: '50',
  autoUpdate: true,
};

/** The field (and the line) that cannot be read. */
export type RouteFormError = {
  field: 'points' | 'branches' | 'reducers' | 'bendRadius' | 'lead' | 'ports' | 'sketch' | 'slope' | 'supports' | 'avoid';
  line?: number;
};

const number = (text: string): number | null => {
  const value = Number(text.trim().replace(',', '.'));
  return text.trim() !== '' && Number.isFinite(value) ? value : null;
};
/** Words of a line: spaces or semicolons separate them, a comma is the decimal separator. */
const words = (line: string): string[] => line.trim().split(/[\s;]+/).filter((w) => w !== '');
const lines = (text: string): string[][] => text.split('\n').map(words).filter((w) => w.length > 0);

export function paramsFromRouteForm(form: RouteForm): { params: string } | { invalid: RouteFormError } {
  const points: number[][] = [];
  for (const [i, w] of lines(form.points).entries()) {
    const p = w.map(number);
    if (p.length !== 3 || p.some((v) => v === null)) return { invalid: { field: 'points', line: i + 1 } };
    points.push(p as number[]);
  }
  const bendRadius = number(form.bendRadius);
  if (form.mode === 'bent' && bendRadius === null) return { invalid: { field: 'bendRadius' } };
  let source: Record<string, unknown>;
  if (form.source === 'points') source = { type: 'points', points };
  else if (form.source === 'ports') {
    const lead = number(form.lead);
    if (lead === null) return { invalid: { field: 'lead' } };
    if (!form.from || !form.to) return { invalid: { field: 'ports' } };
    const port = (p: RoutePort) => ({ component: p.component, face: p.face });
    source = { type: 'ports', from: port(form.from), to: port(form.to), lead, via: points };
    if (form.avoidClearance.trim() !== '') {
      const clearance = number(form.avoidClearance);
      const step = number(form.avoidStep);
      // A search for a path takes no intermediate points.
      if (clearance === null || step === null || points.length > 0) return { invalid: { field: 'avoid' } };
      source.avoid = { clearance, step };
    }
  } else {
    const component = number(form.sketchComponent);
    if (component === null || form.sketchFeature.trim() === '') return { invalid: { field: 'sketch' } };
    source = { type: 'sketch3d', component: [component], feature: form.sketchFeature.trim() };
  }
  const branches: Record<string, unknown>[] = [];
  for (const [i, w] of lines(form.branches).entries()) {
    const n = w.slice(0, 6).map(number);
    const end = w[7] ?? 'none';
    if (w.length < 6 || w.length > 8 || n.some((v) => v === null) || !['none', 'flange', 'cap'].includes(end))
      return { invalid: { field: 'branches', line: i + 1 } };
    const [segment, at, x, y, z, length] = n as number[];
    const branch: Record<string, unknown> = { segment: (segment as number) - 1, at, direction: [x, y, z], length, end };
    if (w[6] !== undefined && w[6] !== '-') branch.size = w[6];
    branches.push(branch);
  }
  const reducers: Record<string, unknown>[] = [];
  for (const [i, w] of lines(form.reducers).entries()) {
    const segment = number(w[0] ?? '');
    const at = number(w[1] ?? '');
    if (w.length !== 3 || segment === null || at === null) return { invalid: { field: 'reducers', line: i + 1 } };
    reducers.push({ segment: segment - 1, at, size: w[2] });
  }
  const slope = form.slope.trim() === '' ? 0 : number(form.slope);
  if (slope === null) return { invalid: { field: 'slope' } };
  let supports: { spacing: number; endOffset: number } | null = null;
  if (form.supportSpacing.trim() !== '') {
    const spacing = number(form.supportSpacing);
    const endOffset = number(form.supportOffset);
    if (spacing === null || endOffset === null) return { invalid: { field: 'supports' } };
    supports = { spacing, endOffset };
  }
  return {
    params: JSON.stringify({
      mode: form.mode,
      pipe: { standard: form.standard, size: form.size },
      bendRadius: bendRadius ?? 0,
      // Without a material the module takes its default steel.
      ...(form.material.trim() === '' ? {} : { material: form.material.trim() }),
      pressure: Number(form.pressure),
      source,
      start: form.start,
      end: form.end,
      branches,
      reducers,
      ...(slope === 0 ? {} : { slope }),
      ...(supports ? { supports } : {}),
      autoUpdate: form.autoUpdate,
    }),
  };
}

interface StoredPort {
  component?: number[];
  face?: number;
}

/** Form of the stored parameters of a route (the canonical JSON of the module). */
export function routeFormFromParams(params: string): RouteForm {
  const p = JSON.parse(params) as {
    mode: 'fittings' | 'bent';
    pipe: { standard: string; size: string };
    bendRadius: number;
    material: string;
    pressure: number;
    source: { type: RouteSource; points?: number[][]; via?: number[][]; from?: StoredPort; to?: StoredPort; lead?: number; component?: number[]; feature?: string; avoid?: { clearance: number; step?: number } };
    start: EndKind;
    end: EndKind;
    branches: { segment: number; at: number; direction: number[]; length: number; size?: string; end: EndKind }[];
    reducers: { segment: number; at: number; size: string }[];
    slope?: number;
    supports?: { spacing: number; endOffset: number };
    autoUpdate?: boolean;
  };
  const port = (x?: StoredPort): RoutePort | null =>
    x?.component && x.face !== undefined ? { component: x.component, face: x.face, label: `${x.component.join('/')}:${x.face}` } : null;
  return {
    ...emptyRouteForm,
    mode: p.mode,
    standard: p.pipe.standard,
    size: p.pipe.size,
    bendRadius: String(p.bendRadius),
    material: p.material ?? '',
    pressure: String(p.pressure),
    source: p.source.type,
    points: (p.source.points ?? p.source.via ?? []).map((q) => q.join(' ')).join('\n'),
    from: port(p.source.from),
    to: port(p.source.to),
    lead: String(p.source.lead ?? emptyRouteForm.lead),
    sketchComponent: p.source.component ? String(p.source.component[0]) : '',
    sketchFeature: p.source.feature ?? '',
    start: p.start,
    end: p.end,
    branches: p.branches
      .map((b) => `${b.segment + 1} ${b.at} ${b.direction.join(' ')} ${b.length} ${b.size ?? '-'} ${b.end}`)
      .join('\n'),
    reducers: p.reducers.map((r) => `${r.segment + 1} ${r.at} ${r.size}`).join('\n'),
    slope: p.slope ? String(p.slope) : '',
    supportSpacing: p.supports ? String(p.supports.spacing) : '',
    supportOffset: String(p.supports?.endOffset ?? emptyRouteForm.supportOffset),
    avoidClearance: p.source.avoid ? String(p.source.avoid.clearance) : '',
    avoidStep: String(p.source.avoid?.step ?? emptyRouteForm.avoidStep),
    // A route stored without the key is not rebuilt automatically.
    autoUpdate: p.autoUpdate ?? false,
  };
}
