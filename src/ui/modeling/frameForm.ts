// Frame form (docs/modeling/FRAMES.md, stage C2a): groups of segments and joints are stored by the kernel as
// JSON text in the options "groups" and "joints"; here they are parsed and written, and the cut list rows
// are described for the panel. Pure functions, tested by __tests__/frameForm.test.ts.

import type { CutListRow, FrameProfileLibrary, FrameProfileStandard, WeldSeamView } from '../../wasm/bendcore_modeling_api.mjs';

export interface FrameGroupForm {
  name: string;
  /** Segment numbers as typed: "1, 2, 5-8". */
  segments: string;
  standard: string;
  designation: string;
  rotation: string;
  anchor: string;
  mirror: boolean;
}

export interface FrameJointForm {
  a: string;
  b: string;
  type: 'miter' | 'butt' | 'overlap';
  /** "" = the lower number continues. */
  continues: string;
}

export const JOINT_TYPES: readonly FrameJointForm['type'][] = ['miter', 'butt', 'overlap'];

/** Segment numbers of a list "1, 2, 5-8"; null for text that is not such a list. */
export function parseSegmentList(text: string): number[] | null {
  const out: number[] = [];
  for (const part of text.split(/[,;\s]+/).filter(Boolean)) {
    const m = /^(\d+)(?:-(\d+))?$/.exec(part);
    if (!m) return null;
    const a = Number(m[1]);
    const b = m[2] === undefined ? a : Number(m[2]);
    if (a < 1 || b < a || b - a > 10000) return null;
    for (let i = a; i <= b; ++i) if (!out.includes(i)) out.push(i);
  }
  return out;
}

/** Segment numbers written as a short list: [1, 2, 3, 5] -> "1-3, 5". */
export function formatSegmentList(segments: readonly number[]): string {
  const s = [...segments].sort((a, b) => a - b);
  const parts: string[] = [];
  for (let i = 0; i < s.length; ) {
    let j = i;
    while (j + 1 < s.length && s[j + 1] === s[j] + 1) j += 1;
    parts.push(j > i + 1 ? `${s[i]}-${s[j]}` : j === i + 1 ? `${s[i]}, ${s[j]}` : `${s[i]}`);
    i = j + 1;
  }
  return parts.join(', ');
}

/** Groups of the option text; an empty or damaged text gives no groups. */
export function parseGroups(text: string): FrameGroupForm[] {
  if (!text.trim()) return [];
  try {
    const arr = JSON.parse(text);
    if (!Array.isArray(arr)) return [];
    return arr.map((g: Record<string, unknown>, i) => ({
      name: typeof g.name === 'string' ? g.name : `G${i + 1}`,
      segments: Array.isArray(g.segments) ? formatSegmentList(g.segments.filter((x): x is number => typeof x === 'number')) : '',
      standard: typeof g.standard === 'string' ? g.standard : '',
      designation: typeof g.designation === 'string' ? g.designation : '',
      rotation: typeof g.rotation === 'number' ? String(g.rotation) : '',
      anchor: typeof g.anchor === 'string' ? g.anchor : '',
      mirror: g.mirror === true,
    }));
  } catch {
    return [];
  }
}

/** Option text of the groups; a group takes the node's settings for every field left empty. */
export function serializeGroups(groups: readonly FrameGroupForm[]): string {
  if (groups.length === 0) return '';
  return JSON.stringify(
    groups.map((g) => {
      const o: Record<string, unknown> = { name: g.name, segments: parseSegmentList(g.segments) ?? [] };
      if (g.standard) o.standard = g.standard;
      if (g.designation) o.designation = g.designation;
      if (g.rotation.trim() !== '' && Number.isFinite(Number(g.rotation))) o.rotation = Number(g.rotation);
      if (g.anchor) o.anchor = g.anchor;
      if (g.mirror) o.mirror = true;
      return o;
    }),
  );
}

export function parseJoints(text: string): FrameJointForm[] {
  if (!text.trim()) return [];
  try {
    const arr = JSON.parse(text);
    if (!Array.isArray(arr)) return [];
    return arr.map((j: Record<string, unknown>) => ({
      a: String(j.a ?? ''),
      b: String(j.b ?? ''),
      type: JOINT_TYPES.includes(j.type as FrameJointForm['type']) ? (j.type as FrameJointForm['type']) : 'miter',
      continues: j.continues ? String(j.continues) : '',
    }));
  } catch {
    return [];
  }
}

export function serializeJoints(joints: readonly FrameJointForm[]): string {
  if (joints.length === 0) return '';
  return JSON.stringify(
    joints.map((j) => {
      const o: Record<string, unknown> = { a: Number(j.a), b: Number(j.b), type: j.type };
      if (j.continues.trim() !== '') o.continues = Number(j.continues);
      return o;
    }),
  );
}

/** Problems of the groups and joints the panel can show before the kernel is asked (one text per problem). */
export function frameFormProblems(groups: readonly FrameGroupForm[], joints: readonly FrameJointForm[]): string[] {
  const out: string[] = [];
  const seen = new Map<number, string>();
  for (const g of groups) {
    const list = parseSegmentList(g.segments);
    if (list === null || list.length === 0) {
      out.push(`group:${g.name}:segments`);
      continue;
    }
    for (const s of list) {
      if (seen.has(s)) out.push(`group:${g.name}:overlap:${s}`);
      else seen.set(s, g.name);
    }
  }
  for (const j of joints) {
    const a = Number(j.a), b = Number(j.b);
    if (!Number.isInteger(a) || !Number.isInteger(b) || a < 1 || b < 1 || a === b) out.push(`joint:${j.a}-${j.b}`);
    else if (j.continues.trim() !== '' && Number(j.continues) !== a && Number(j.continues) !== b) out.push(`joint:${j.a}-${j.b}:continues`);
  }
  return out;
}

export function standardOf(library: FrameProfileLibrary | null, id: string): FrameProfileStandard | undefined {
  return library?.standards.find((s) => s.id === id);
}

/** Designations of a standard in table order. */
export function designationsOf(library: FrameProfileLibrary | null, id: string): string[] {
  return standardOf(library, id)?.sizes.map((s) => s.designation) ?? [];
}

/** Designation of a profile in a list of cuts, e.g. "GOST 8509 50x50x5". */
export function profileLabel(row: Pick<CutListRow, 'standard' | 'designation'>): string {
  return `${row.designation} ${row.standard}`;
}

/** Cut angle: "45", "0" (square cut), numbers with up to two decimals. */
export function formatAngle(deg: number): string {
  return Number(deg.toFixed(2)).toString();
}

/** Length in mm with two decimals at most. */
export function formatLength(mm: number): string {
  return Number(mm.toFixed(2)).toString();
}

export function formatMass(kg: number): string {
  return kg.toFixed(2);
}

/** Total of a cut list: members and mass. */
export function cutListTotals(rows: readonly CutListRow[]): { quantity: number; mass: number; length: number; parts: number } {
  let quantity = 0, mass = 0, length = 0, parts = 0;
  for (const r of rows) {
    mass += r.massTotal;
    if ((r.kind ?? 'member') === 'member') {
      quantity += r.quantity;
      length += r.length * r.quantity;
    } else {
      parts += r.quantity;
    }
  }
  return { quantity, mass, length, parts };
}

/** Total of a list of weld seams: count, length, deposited mass (kg). */
export function weldTotals(welds: readonly Pick<WeldSeamView, 'length' | 'mass'>[]): { count: number; length: number; mass: number } {
  return { count: welds.length, length: welds.reduce((a, w) => a + w.length, 0), mass: welds.reduce((a, w) => a + w.mass, 0) };
}

/** Mark of a seam as the drawing writes it (GOST 2.312): "ГОСТ 5264-80-Т1 — 4", with the triangle sign for a fillet seam. */
export function weldMarkText(w: Pick<WeldSeamView, 'standardText' | 'sizeText' | 'kind'>): string {
  return `${w.standardText}-${w.kind === 'fillet' ? '\u25b3' : ''}${w.sizeText}`;
}
