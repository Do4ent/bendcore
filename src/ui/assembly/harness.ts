/** Pure logic of the panel "Harnesses" (docs/assembly/HARNESS.md): the text form of a harness and its JSON. */

export interface HarnessForm {
  /** "name section colour from to [cable]" per line, from/to - "connector:contact". */
  wires: string;
  /** "name x y z" or "name @component:face:offset" per line: junctions of three and more branches. */
  nodes: string;
  /** "from to [points...]" per line; a point is "x y z" or "@component:face:offset" (a clamp on a face). */
  branches: string;
  bendRadius: string;
  lead: string;
  slackPercent: string;
  slackPerEnd: string;
  packing: string;
}

export const emptyHarnessForm: HarnessForm = {
  wires: '1 0,75 red X1:1 X2:1\n2 0,75 black X1:2 X2:2',
  nodes: '',
  branches: 'X1 X2 200 0 0',
  bendRadius: '0',
  lead: '40',
  slackPercent: '5',
  slackPerEnd: '30',
  packing: '1.2',
};

export type HarnessFormError = { field: 'wires' | 'nodes' | 'branches' | 'bendRadius' | 'lead' | 'slackPercent' | 'slackPerEnd' | 'packing'; line?: number };

const number = (text: string): number | null => {
  const value = Number(text.trim().replace(',', '.'));
  return text.trim() !== '' && Number.isFinite(value) ? value : null;
};
const words = (line: string): string[] => line.trim().split(/[\s;]+/).filter((w) => w !== '');
const lines = (text: string): string[][] => text.split('\n').map(words).filter((w) => w.length > 0);

type Point = number[] | { component: number[]; face: number; offset: number };

/** Points of the words of a line: "@c.c:face:offset" or three numbers. */
function points(list: string[]): Point[] | null {
  const out: Point[] = [];
  for (let i = 0; i < list.length; ) {
    const word = list[i] as string;
    if (word.startsWith('@')) {
      const [path, face, offset] = word.slice(1).split(':');
      const component = (path ?? '').split('.').map(Number);
      const f = Number(face ?? '');
      const o = offset === undefined ? 0 : number(offset);
      if (!component.every((c) => Number.isInteger(c) && c > 0) || !face || !Number.isInteger(f) || f < 0 || o === null) return null;
      out.push({ component, face: f, offset: o });
      i += 1;
    } else {
      const triple = list.slice(i, i + 3).map(number);
      if (triple.length !== 3 || triple.some((v) => v === null)) return null;
      out.push(triple as number[]);
      i += 3;
    }
  }
  return out;
}

export function paramsFromHarnessForm(form: HarnessForm): { params: string } | { invalid: HarnessFormError } {
  const wires: Record<string, unknown>[] = [];
  for (const [i, w] of lines(form.wires).entries()) {
    const section = number(w[1] ?? '');
    if (w.length < 5 || w.length > 6 || section === null) return { invalid: { field: 'wires', line: i + 1 } };
    wires.push({ name: w[0], section, color: w[2], from: w[3], to: w[4], ...(w[5] ? { cable: w[5] } : {}) });
  }
  const nodes: Record<string, unknown>[] = [];
  for (const [i, w] of lines(form.nodes).entries()) {
    const p = points(w.slice(1));
    if (!p || p.length !== 1) return { invalid: { field: 'nodes', line: i + 1 } };
    const at = p[0] as Point;
    nodes.push(Array.isArray(at) ? { name: w[0], point: at } : { name: w[0], ...at });
  }
  const branches: Record<string, unknown>[] = [];
  for (const [i, w] of lines(form.branches).entries()) {
    const via = points(w.slice(2));
    if (w.length < 2 || !via) return { invalid: { field: 'branches', line: i + 1 } };
    branches.push({ from: w[0], to: w[1], via });
  }
  const options: Record<string, number> = {};
  for (const key of ['bendRadius', 'lead', 'slackPercent', 'slackPerEnd', 'packing'] as const) {
    const value = number(form[key]);
    if (value === null) return { invalid: { field: key } };
    options[key] = value;
  }
  return { params: JSON.stringify({ wires, nodes, branches, ...options }) };
}

const pointText = (p: Point): string => (Array.isArray(p) ? p.join(' ') : `@${p.component.join('.')}:${p.face}:${p.offset}`);

/** Form of the stored parameters of a harness (the canonical JSON of the module). */
export function harnessFormFromParams(params: string): HarnessForm {
  const p = JSON.parse(params) as {
    wires: { name: string; section: number; color: string; cable?: string; from: string; to: string }[];
    nodes?: ({ name: string; point?: number[] } & { component?: number[]; face?: number; offset?: number })[];
    branches: { from: string; to: string; via: Point[] }[];
    bendRadius: number;
    lead: number;
    slackPercent: number;
    slackPerEnd: number;
    packing: number;
  };
  return {
    wires: p.wires.map((w) => [w.name, w.section, w.color, w.from, w.to, ...(w.cable ? [w.cable] : [])].join(' ')).join('\n'),
    nodes: (p.nodes ?? []).map((n) => `${n.name} ${pointText(n.point ?? (n as Point))}`).join('\n'),
    branches: p.branches.map((b) => [b.from, b.to, ...b.via.map(pointText)].join(' ')).join('\n'),
    bendRadius: String(p.bendRadius),
    lead: String(p.lead),
    slackPercent: String(p.slackPercent),
    slackPerEnd: String(p.slackPerEnd),
    packing: String(p.packing),
  };
}
