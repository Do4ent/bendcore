/**
 * Pure helpers of the motion page (docs/assembly/MOTION.md): the arrays of a study run turned into graphs,
 * poses of the parts, the trajectory of a probe and the collision rows; the interpolation of the sampled run
 * for the playback; the choice of the video format. No kernel calls and no DOM.
 */

import type {
  AnimationFrame,
  AssemblyAnimation,
  MotionCollisionEvent,
  MotionResult,
  PlacedPart,
  Placement,
} from '../../wasm/bendcore_assembly_api.mjs';
import type { V3 } from './assemblyMath';
import { movedWorld } from './mateAssist';

export type GraphQuantity = 'position' | 'velocity' | 'acceleration';
/** A component of the vector of the probe, or its length. */
export type GraphComponent = 0 | 1 | 2 | 'norm';

export interface GraphSeries {
  quantity: GraphQuantity;
  /** Times (s) and values (mm, mm/s, mm/s^2) of the samples whose derivatives are valid. */
  times: number[];
  values: number[];
  /** Samples at which the differentiation did not reach its tolerance (not drawn as a line). */
  unreliable: number[];
}

const ARRAYS = {
  position: 'probePositions',
  velocity: 'probeVelocities',
  acceleration: 'probeAccelerations',
} as const;

export const pathKey = (path: readonly number[]) => path.join('/');

/** The series of one probe: a component of the position, velocity or acceleration over the samples. */
export function graphSeries(run: MotionResult, probe: number, quantity: GraphQuantity, component: GraphComponent): GraphSeries {
  const n = run.times.length;
  const probes = run.probes.length;
  const out: GraphSeries = { quantity, times: [], values: [], unreliable: [] };
  if (probe < 0 || probe >= probes) return out;
  const data = run[ARRAYS[quantity]];
  for (let i = 0; i < n; ++i) {
    const o = (i * probes + probe) * 3;
    const value = component === 'norm' ? Math.hypot(data[o], data[o + 1], data[o + 2]) : data[o + component];
    if (quantity !== 'position' && run.derivativesOk[i * probes + probe] !== 1) out.unreliable.push(i);
    out.times.push(run.times[i]);
    out.values.push(value);
  }
  return out;
}

/** "Nice" tick values covering [min, max] with about `count` ticks (steps of 1, 2 or 5 times a power of ten). */
export function niceTicks(min: number, max: number, count = 5): number[] {
  if (!Number.isFinite(min) || !Number.isFinite(max)) return [];
  if (max < min) [min, max] = [max, min];
  if (max - min < 1e-12) return [min];
  const raw = (max - min) / Math.max(1, count);
  const power = Math.pow(10, Math.floor(Math.log10(raw)));
  const unit = raw / power;
  const step = (unit < 1.5 ? 1 : unit < 3.5 ? 2 : unit < 7.5 ? 5 : 10) * power;
  const ticks: number[] = [];
  for (let v = Math.ceil(min / step - 1e-9) * step; v <= max + step * 1e-9; v += step) ticks.push(Number(v.toPrecision(12)));
  return ticks;
}

export interface GraphLayout {
  /** SVG path data of the polyline (segments between unreliable samples are broken). */
  path: string;
  xTicks: { value: number; x: number }[];
  yTicks: { value: number; y: number }[];
  /** Pixel position of the sample at `time`, or null. */
  at(time: number): { x: number; y: number } | null;
  min: number;
  max: number;
}

/** Scales a series to a `width` x `height` box with `margin` (px) on every side; a flat series is centred. */
export function layoutGraph(series: GraphSeries, width: number, height: number, margin = 28): GraphLayout {
  const t = series.times;
  const finite = series.values.filter(Number.isFinite);
  let min = finite.length ? Math.min(...finite) : 0;
  let max = finite.length ? Math.max(...finite) : 1;
  if (max - min < 1e-9) {
    const pad = Math.max(1, Math.abs(max) * 0.1);
    min -= pad;
    max += pad;
  }
  const t0 = t.length ? t[0] : 0;
  const t1 = t.length ? t[t.length - 1] : 1;
  const span = t1 - t0 > 1e-12 ? t1 - t0 : 1;
  const px = (time: number) => margin + ((time - t0) / span) * (width - 2 * margin);
  const py = (value: number) => height - margin - ((value - min) / (max - min)) * (height - 2 * margin);
  const bad = new Set(series.unreliable);
  let path = '';
  let pen = false;
  t.forEach((time, i) => {
    if (bad.has(i) || !Number.isFinite(series.values[i])) {
      pen = false;
      return;
    }
    path += `${pen ? 'L' : 'M'}${px(time).toFixed(2)} ${py(series.values[i]).toFixed(2)}`;
    pen = true;
  });
  return {
    path,
    xTicks: niceTicks(t0, t1, 5).map((value) => ({ value, x: px(value) })),
    yTicks: niceTicks(min, max, 4).map((value) => ({ value, y: py(value) })),
    at(time) {
      if (!t.length) return null;
      let k = 0;
      for (let i = 0; i < t.length; ++i) if (Math.abs(t[i] - time) < Math.abs(t[k] - time)) k = i;
      return Number.isFinite(series.values[k]) ? { x: px(t[k]), y: py(series.values[k]) } : null;
    },
    min,
    max,
  };
}

// ---------------------------------------------------------------- poses

/** Column-major 4x4 (three.js) of a position and a unit quaternion (x, y, z, w). */
export function poseMatrix(position: V3, q: readonly [number, number, number, number]): number[] {
  const [x, y, z, w] = q;
  const n = Math.hypot(x, y, z, w) || 1;
  const [a, b, c, d] = [x / n, y / n, z / n, w / n];
  return [
    1 - 2 * (b * b + c * c), 2 * (a * b + c * d), 2 * (a * c - b * d), 0,
    2 * (a * b - c * d), 1 - 2 * (a * a + c * c), 2 * (b * c + a * d), 0,
    2 * (a * c + b * d), 2 * (b * c - a * d), 1 - 2 * (a * a + b * b), 0,
    position[0], position[1], position[2], 1,
  ];
}

function slerp(a: readonly number[], b: readonly number[], u: number): [number, number, number, number] {
  let dotp = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
  const sign = dotp < 0 ? -1 : 1;
  dotp *= sign;
  let k0 = 1 - u;
  let k1 = u * sign;
  if (dotp < 0.9995) {
    const theta = Math.acos(Math.min(1, dotp));
    const s = Math.sin(theta);
    k0 = Math.sin((1 - u) * theta) / s;
    k1 = (Math.sin(u * theta) / s) * sign;
  }
  const q: [number, number, number, number] = [k0 * a[0] + k1 * b[0], k0 * a[1] + k1 * b[1], k0 * a[2] + k1 * b[2], k0 * a[3] + k1 * b[3]];
  const n = Math.hypot(...q) || 1;
  return [q[0] / n, q[1] / n, q[2] / n, q[3] / n];
}

/** The index of the sample at or before `time` and the fraction towards the next one. */
export function locateSample(times: ArrayLike<number>, time: number): { index: number; fraction: number } {
  const n = times.length;
  if (n === 0) return { index: 0, fraction: 0 };
  if (time <= times[0]) return { index: 0, fraction: 0 };
  if (time >= times[n - 1]) return { index: n - 1, fraction: 0 };
  let lo = 0;
  let hi = n - 1;
  while (hi - lo > 1) {
    const mid = (lo + hi) >> 1;
    if (times[mid] <= time) lo = mid;
    else hi = mid;
  }
  return { index: lo, fraction: (time - times[lo]) / (times[hi] - times[lo]) };
}

/** The parts of the viewport at `time` of a recorded run: world matrices from the poses (position and slerp between samples). */
export function partsAtTime(parts: readonly PlacedPart[], run: MotionResult, time: number): PlacedPart[] {
  const q = run.parts.length;
  if (run.poses.length === 0 || q === 0) return [...parts];
  const { index, fraction } = locateSample(run.times, time);
  const next = Math.min(index + 1, run.times.length - 1);
  const slot = new Map(run.parts.map((p, i) => [pathKey(p), i]));
  const read = (sample: number, part: number) => {
    const o = (sample * q + part) * 7;
    return run.poses.subarray(o, o + 7);
  };
  return parts.map((p) => {
    const i = slot.get(pathKey(p.path));
    if (i === undefined) return p;
    const a = read(index, i);
    const b = read(next, i);
    const pos: V3 = [a[0] + (b[0] - a[0]) * fraction, a[1] + (b[1] - a[1]) * fraction, a[2] + (b[2] - a[2]) * fraction];
    const rot = slerp([a[3], a[4], a[5], a[6]], [b[3], b[4], b[5], b[6]], fraction);
    return { ...p, world: { ...p.world, matrix: poseMatrix(pos, rot) } };
  });
}

/**
 * The parts of the viewport with the placements of an animation frame: a moved component carries its parts along
 * (`current` holds the placements of the top-level components that the parts were drawn with).
 */
export function partsOfFrame(parts: readonly PlacedPart[], frame: AnimationFrame, current: ReadonlyMap<number, Placement>): PlacedPart[] {
  const moved = new Map(frame.placements.map((p) => [p.occurrence, p.placement]));
  return parts.map((p) => {
    const to = moved.get(p.path[0]);
    const from = current.get(p.path[0]);
    if (!to || !from) return p;
    return { ...p, world: { ...p.world, matrix: movedWorld(p.world.matrix, from, to) } };
  });
}

/** The parts that stay after the hidden components (by the first id of the path) are dropped. */
export function visibleParts<T extends { path: readonly number[] }>(parts: readonly T[], hidden: ReadonlySet<number>): T[] {
  return hidden.size === 0 ? [...parts] : parts.filter((p) => !hidden.has(p.path[0]));
}

/** Hidden components at the time of an animation frame: the visibility of the frame over the current set. */
export function hiddenAtFrame(frame: AnimationFrame, hidden: ReadonlySet<number>): Set<number> {
  const next = new Set(hidden);
  for (const v of frame.visibility) {
    if (v.visible) next.delete(v.occurrence);
    else next.add(v.occurrence);
  }
  return next;
}

// ---------------------------------------------------------------- trajectory and collisions

/** The trajectory of a probe as a flat array of points (x, y, z, ...) of the samples. */
export function probeTrajectory(run: MotionResult, probe: number): Float64Array {
  const probes = run.probes.length;
  const out = new Float64Array(run.times.length * 3);
  if (probe < 0 || probe >= probes) return new Float64Array(0);
  for (let i = 0; i < run.times.length; ++i) {
    const o = (i * probes + probe) * 3;
    out.set(run.probePositions.subarray(o, o + 3), i * 3);
  }
  return out;
}

export interface CollisionRow {
  start: number;
  end: number;
  pair: string;
  open: boolean;
  atStart: boolean;
  a: number[];
  b: number[];
}

/** The collision report as rows sorted by the time of the beginning: "time - pair of components". */
export function collisionRows(events: readonly MotionCollisionEvent[]): CollisionRow[] {
  return events
    .map((e) => ({ start: e.start, end: e.end, pair: `${e.nameA} / ${e.nameB}`, open: e.open, atStart: e.atStart, a: e.a, b: e.b }))
    .sort((x, y) => x.start - y.start || x.pair.localeCompare(y.pair));
}

/** The CSV of a run: time, motor values and the probes' position, velocity and acceleration (components). */
export function runCsv(run: MotionResult): string {
  const probes = run.probes.length;
  const head = ['t', ...run.motors.map((m) => `motor ${m}`)];
  for (const p of run.probes) for (const q of ['x', 'v', 'a']) for (const c of ['x', 'y', 'z']) head.push(`${p} ${q}${c}`);
  const rows = [head.join(',')];
  const m = run.motors.length;
  for (let i = 0; i < run.times.length; ++i) {
    const row: number[] = [run.times[i]];
    for (let j = 0; j < m; ++j) row.push(run.motorValues[i * m + j]);
    for (let p = 0; p < probes; ++p)
      for (const data of [run.probePositions, run.probeVelocities, run.probeAccelerations])
        for (let c = 0; c < 3; ++c) row.push(data[(i * probes + p) * 3 + c]);
    rows.push(row.map((v) => (Number.isFinite(v) ? String(Number(v.toPrecision(10))) : '')).join(','));
  }
  return `${rows.join('\n')}\n`;
}

// ---------------------------------------------------------------- video

export interface VideoFormat {
  mime: string;
  extension: 'webm' | 'mp4';
}

/** The candidate containers in the order of preference: WebM always first, MP4 where the browser can record it. */
export const VIDEO_FORMATS: readonly VideoFormat[] = [
  { mime: 'video/webm;codecs=vp9', extension: 'webm' },
  { mime: 'video/webm;codecs=vp8', extension: 'webm' },
  { mime: 'video/webm', extension: 'webm' },
  { mime: 'video/mp4;codecs=avc1', extension: 'mp4' },
  { mime: 'video/mp4', extension: 'mp4' },
];

/** The formats the recorder supports (`supported` is MediaRecorder.isTypeSupported), one per container, WebM first. */
export function availableVideoFormats(supported: (mime: string) => boolean): VideoFormat[] {
  const seen = new Set<string>();
  const out: VideoFormat[] = [];
  for (const f of VIDEO_FORMATS) {
    if (seen.has(f.extension) || !supported(f.mime)) continue;
    seen.add(f.extension);
    out.push(f);
  }
  return out;
}

/** The times (s) of the frames of a video of `duration` seconds at `fps` frames per second (both ends included). */
export function frameTimes(duration: number, fps: number): number[] {
  if (!(duration >= 0) || !(fps > 0)) return [];
  const n = Math.max(1, Math.round(duration * fps));
  return Array.from({ length: n + 1 }, (_, i) => (i / n) * duration);
}

/** A keyframe animation without keys has no duration; the video then follows the motion run. */
export function animationLength(animation: AssemblyAnimation): number {
  return animation.keyframes.length ? animation.keyframes[animation.keyframes.length - 1].time : 0;
}
