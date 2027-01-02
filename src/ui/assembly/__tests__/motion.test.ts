import type { AnimationFrame, MotionResult, PlacedPart, Placement } from '../../../wasm/bendcore_assembly_api.mjs';
import {
  availableVideoFormats,
  collisionRows,
  frameTimes,
  graphSeries,
  hiddenAtFrame,
  layoutGraph,
  locateSample,
  niceTicks,
  partsAtTime,
  partsOfFrame,
  poseMatrix,
  probeTrajectory,
  runCsv,
  visibleParts,
} from '../motion';

// A run of a point moving along x as x = 10 t (v = 10, a = 0) and turning about z by 90 degrees per second.
function run(): MotionResult {
  const times = [0, 1, 2];
  const q = (deg: number) => [0, 0, Math.sin((deg * Math.PI) / 360), Math.cos((deg * Math.PI) / 360)];
  const poses = new Float64Array(times.length * 7);
  times.forEach((t, i) => poses.set([10 * t, 0, 0, ...q(90 * t)], i * 7));
  return {
    duration: 2,
    steps: 2,
    completed: true,
    failedAt: -1,
    failure: '',
    solves: 3,
    parts: [[7]],
    motors: ['Motor001'],
    probes: ['Probe001'],
    times: Float64Array.from(times),
    motorValues: Float64Array.from([0, 90, 180]),
    probePositions: Float64Array.from(times.flatMap((t) => [10 * t, 0, 0])),
    probeVelocities: Float64Array.from(times.flatMap(() => [10, 0, 0])),
    probeAccelerations: Float64Array.from(times.flatMap(() => [0, 0, 0])),
    derivativesOk: Float64Array.from([1, 0, 1]),
    residual: new Float64Array(3),
    dof: new Float64Array(3),
    poses,
    collisions: [],
  };
}

const identity = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1];
const part = (path: number[]): PlacedPart => ({ path, pathName: path.join('/'), definition: 0, mesh: null, world: { position: [0, 0, 0], rotation: [0, 0, 0, 1], matrix: identity }, color: null });

describe('graph series', () => {
  it('reads one component or the length of the probe vectors and marks the unreliable derivatives', () => {
    const r = run();
    expect(graphSeries(r, 0, 'position', 0).values).toEqual([0, 10, 20]);
    expect(graphSeries(r, 0, 'velocity', 'norm').values).toEqual([10, 10, 10]);
    expect(graphSeries(r, 0, 'velocity', 0).unreliable).toEqual([1]);
    expect(graphSeries(r, 0, 'position', 0).unreliable).toEqual([]);
    expect(graphSeries(r, 3, 'position', 0).values).toEqual([]);
  });

  it('chooses round ticks and scales the series into the box', () => {
    expect(niceTicks(0, 10, 5)).toEqual([0, 2, 4, 6, 8, 10]);
    expect(niceTicks(-1, 1, 4)).toEqual([-1, -0.5, 0, 0.5, 1]);
    expect(niceTicks(3, 3)).toEqual([3]);
    const g = layoutGraph(graphSeries(run(), 0, 'position', 0), 200, 100, 20);
    expect(g.at(0)).toEqual({ x: 20, y: 80 });
    expect(g.at(2)).toEqual({ x: 180, y: 20 });
    expect(g.path.startsWith('M20.00 80.00L100.00 50.00L180.00 20.00')).toBe(true);
    // The unreliable sample breaks the line.
    const v = layoutGraph(graphSeries(run(), 0, 'velocity', 0), 200, 100, 20);
    expect(v.path.match(/M/g)?.length).toBe(2);
    // A flat series is centred, not divided by zero.
    expect(layoutGraph(graphSeries(run(), 0, 'acceleration', 0), 200, 100, 20).at(1)?.y).toBeCloseTo(50, 9);
  });
});

describe('poses', () => {
  it('builds the matrix of a position and a quaternion (a quarter turn about z)', () => {
    const m = poseMatrix([1, 2, 3], [0, 0, Math.SQRT1_2, Math.SQRT1_2]);
    // The x axis goes to y, the y axis to -x.
    expect(m[0]).toBeCloseTo(0, 12);
    expect(m[1]).toBeCloseTo(1, 12);
    expect(m[4]).toBeCloseTo(-1, 12);
    expect(m.slice(12)).toEqual([1, 2, 3, 1]);
  });

  it('finds the sample of a time', () => {
    expect(locateSample([0, 1, 2], -1)).toEqual({ index: 0, fraction: 0 });
    expect(locateSample([0, 1, 2], 1.25)).toEqual({ index: 1, fraction: 0.25 });
    expect(locateSample([0, 1, 2], 5)).toEqual({ index: 2, fraction: 0 });
  });

  it('interpolates the recorded poses: the position linearly, the rotation along the arc', () => {
    const parts = [part([7]), part([8])];
    const at = partsAtTime(parts, run(), 0.5);
    // Half way between 0 and 90 degrees is 45 degrees, x = 5.
    expect(at[0].world.matrix[12]).toBeCloseTo(5, 12);
    expect(at[0].world.matrix[0]).toBeCloseTo(Math.cos(Math.PI / 4), 12);
    expect(at[0].world.matrix[1]).toBeCloseTo(Math.sin(Math.PI / 4), 12);
    expect(at[1]).toBe(parts[1]);
    // A run without poses leaves the parts as they are.
    expect(partsAtTime(parts, { ...run(), poses: new Float64Array(0) }, 1)[0]).toBe(parts[0]);
  });

  it('moves the parts of a component to the placement of the animation frame', () => {
    const placement = (x: number): Placement => ({ position: [x, 0, 0], rotation: [0, 0, 0, 1], matrix: poseMatrix([x, 0, 0], [0, 0, 0, 1]) });
    const frame: AnimationFrame = { time: 1, placements: [{ occurrence: 4, placement: placement(30) }], visibility: [{ occurrence: 5, visible: false }], camera: null, explode: null };
    const nested = { ...part([4, 1]), world: placement(12) }; // a part 2 mm in front of its component at x = 10
    const moved = partsOfFrame([nested, part([5])], frame, new Map([[4, placement(10)]]));
    expect(moved[0].world.matrix[12]).toBeCloseTo(32, 12);
    expect(moved[1].world.matrix).toEqual(identity);
  });

  it('hides components by visibility keys', () => {
    const frame: AnimationFrame = { time: 0, placements: [], visibility: [{ occurrence: 5, visible: false }, { occurrence: 6, visible: true }], camera: null, explode: null };
    const hidden = hiddenAtFrame(frame, new Set([6, 9]));
    expect([...hidden].sort()).toEqual([5, 9]);
    expect(visibleParts([part([5]), part([6, 1]), part([9])], hidden).map((p) => p.path[0])).toEqual([6]);
    expect(visibleParts([part([5])], new Set()).length).toBe(1);
  });
});

describe('reports', () => {
  it('extracts the trajectory, the collision rows and the CSV', () => {
    const r = run();
    expect([...probeTrajectory(r, 0)]).toEqual([0, 0, 0, 10, 0, 0, 20, 0, 0]);
    expect(probeTrajectory(r, 2).length).toBe(0);
    const rows = collisionRows([
      { a: [1], b: [2], nameA: 'Wall', nameB: 'Block', start: 4, end: 5, atStart: false, open: false },
      { a: [1], b: [3], nameA: 'Wall', nameB: 'Pin', start: 0, end: 1, atStart: true, open: false },
    ]);
    expect(rows.map((x) => x.pair)).toEqual(['Wall / Pin', 'Wall / Block']);
    const csv = runCsv(r).split('\n');
    expect(csv[0]).toBe('t,motor Motor001,Probe001 xx,Probe001 xy,Probe001 xz,Probe001 vx,Probe001 vy,Probe001 vz,Probe001 ax,Probe001 ay,Probe001 az');
    expect(csv[2]).toBe('1,90,10,0,0,10,0,0,0,0,0');
  });
});

describe('video', () => {
  it('lists WebM first and MP4 only where the recorder accepts it', () => {
    expect(availableVideoFormats(() => false)).toEqual([]);
    expect(availableVideoFormats((m) => m === 'video/webm').map((f) => f.extension)).toEqual(['webm']);
    expect(availableVideoFormats((m) => m.startsWith('video/')).map((f) => f.mime)).toEqual(['video/webm;codecs=vp9', 'video/mp4;codecs=avc1']);
    expect(availableVideoFormats((m) => m === 'video/mp4').map((f) => f.extension)).toEqual(['mp4']);
  });

  it('gives the frame times of a clip', () => {
    expect(frameTimes(1, 4)).toEqual([0, 0.25, 0.5, 0.75, 1]);
    expect(frameTimes(0, 30)).toEqual([0, 0]);
    expect(frameTimes(-1, 30)).toEqual([]);
    expect(frameTimes(2, 0)).toEqual([]);
  });
});
