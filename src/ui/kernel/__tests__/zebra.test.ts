// Zebra and isophotes (docs/modeling/ANALYSIS_LEVEL2.md): the pure stripe function, its continuity at a
// G1 joint against the jump at a kink, and the agreement of the shader code with the function.

import {
  DEFAULT_ZEBRA,
  ISOPHOTE_TILT_DEG,
  ZEBRA_VERTEX_GLSL,
  patternDirection,
  reflect,
  stripeCoordinate,
  stripeShade,
  zebraFragmentGlsl,
  zebraProblem,
  zebraShade,
  zebraUniforms,
} from '../zebra';
import type { Vec3, ZebraParams } from '../zebra';

const VIEW: Vec3 = [0, 0, 1];
const zebra: ZebraParams = { mode: 'zebra', count: 10, width: 0.5, angleDeg: 0 };
const isophote: ZebraParams = { ...zebra, mode: 'isophote' };

/** Normal of a profile in the x-z plane: flat for x < 0, a circular arc of radius r after it (G1 at x = 0). */
function normalG1(x: number, r: number): Vec3 {
  if (x <= 0) return [0, 0, 1];
  const phi = x / r;
  return [Math.sin(phi), 0, Math.cos(phi)];
}
/** The same profile with a corner of `kink` radians at x = 0: the flat part is tilted. */
function normalKink(x: number, kink: number): Vec3 {
  return x <= 0 ? [0, 0, 1] : [Math.sin(kink), 0, Math.cos(kink)];
}

describe('reflection and pattern direction', () => {
  test('the reflection of the view in a surface facing the viewer is the view itself', () => {
    expect(reflect([0, 0, 1], VIEW)).toEqual([0, 0, 1]);
  });

  test('the reflection of a tilted surface turns by twice the tilt', () => {
    const a = 10 * (Math.PI / 180);
    const r = reflect([Math.sin(a), 0, Math.cos(a)], VIEW);
    expect(r[0]).toBeCloseTo(Math.sin(2 * a), 12);
    expect(r[2]).toBeCloseTo(Math.cos(2 * a), 12);
    expect(Math.hypot(...r)).toBeCloseTo(1, 12);
  });

  test('the pattern direction is a unit vector; the isophote light is tilted from the view axis', () => {
    expect(patternDirection({ ...zebra, angleDeg: 0 })).toEqual([1, 0, 0]);
    const d = patternDirection({ ...isophote, angleDeg: 90 });
    expect(Math.hypot(...d)).toBeCloseTo(1, 12);
    expect(d[2]).toBeCloseTo(Math.cos(ISOPHOTE_TILT_DEG * (Math.PI / 180)), 12);
  });
});

describe('stripe function', () => {
  test('the coordinate is count/2 times the projection on the pattern direction', () => {
    // a surface facing the viewer reflects the view into itself: projection on x is 0
    expect(stripeCoordinate([0, 0, 1], VIEW, zebra)).toBeCloseTo(0, 12);
    const a = 5 * (Math.PI / 180);
    expect(stripeCoordinate([Math.sin(a), 0, Math.cos(a)], VIEW, zebra)).toBeCloseTo((Math.sin(2 * a) * 10) / 2, 12);
  });

  test('the isophotes use the normal itself', () => {
    const n: Vec3 = [0.6, 0, 0.8];
    const dir = patternDirection(isophote);
    expect(stripeCoordinate(n, VIEW, isophote)).toBeCloseTo(((n[0] * dir[0] + n[2] * dir[2]) * 10) / 2, 12);
  });

  test('the dark part of every period is the given width', () => {
    for (const width of [0.25, 0.5, 0.8]) {
      let dark = 0;
      const n = 10000;
      for (let i = 0; i < n; ++i) if (stripeShade((i + 0.5) / n, width) === 0) dark++;
      expect(dark / n).toBeCloseTo(width, 3);
    }
    expect(stripeShade(3.2, 0.5)).toBe(0);
    expect(stripeShade(3.7, 0.5)).toBe(1);
    expect(stripeShade(-0.2, 0.5)).toBe(1);
  });

  test('the shade is 0 or 1 and does not depend on the length of the normal', () => {
    const n: Vec3 = [0.3, 0.1, 0.9];
    expect(zebraShade(n, VIEW, zebra)).toBe(zebraShade([3, 1, 9], VIEW, zebra));
    expect([0, 1]).toContain(zebraShade(n, VIEW, zebra));
  });

  test('the number of stripes over a quarter turn follows the count', () => {
    // the surface normal turns from 0 to 45 degrees: the reflection turns by 90, the coordinate runs 0 .. count/2
    const crossings = (count: number) => {
      let last = Math.floor(stripeCoordinate([0, 0, 1], VIEW, { ...zebra, count }));
      let n = 0;
      for (let i = 1; i <= 2000; ++i) {
        const a = (i / 2000) * (Math.PI / 4);
        const c = Math.floor(stripeCoordinate([Math.sin(a), 0, Math.cos(a)], VIEW, { ...zebra, count }));
        if (c !== last) n++;
        last = c;
      }
      return n;
    };
    expect(crossings(8)).toBe(4);
    expect(crossings(20)).toBe(10);
  });
});

describe('continuity at a joint of two surfaces', () => {
  const eps = 1e-6;
  const jump = (normalAt: (x: number) => Vec3) => Math.abs(stripeCoordinate(normalAt(eps), VIEW, zebra) - stripeCoordinate(normalAt(-eps), VIEW, zebra));

  test('G1 joint (a plane and a tangent arc): the coordinate is continuous, the stripes run on', () => {
    expect(jump((x) => normalG1(x, 25))).toBeLessThan(1e-4);
    // the coordinate is a continuous function along the whole profile
    let prev = stripeCoordinate(normalG1(-5, 25), VIEW, zebra);
    for (let x = -5; x <= 5; x += 0.001) {
      const c = stripeCoordinate(normalG1(x, 25), VIEW, zebra);
      expect(Math.abs(c - prev)).toBeLessThan(0.01);
      prev = c;
    }
  });

  test('G0 joint (a corner): the coordinate jumps by the corner, the stripes break', () => {
    const kink = 4 * (Math.PI / 180);
    const expected = (Math.sin(2 * kink) * 10) / 2;
    expect(jump((x) => normalKink(x, kink))).toBeCloseTo(expected, 9);
    expect(jump((x) => normalKink(x, kink))).toBeGreaterThan(0.2);
  });

  test('a larger corner gives a larger jump (monotone to a quarter turn)', () => {
    const j = (deg: number) => jump((x) => normalKink(x, deg * (Math.PI / 180)));
    expect(j(1)).toBeLessThan(j(2));
    expect(j(2)).toBeLessThan(j(10));
  });

  test('G1 but not G2: the coordinate has no jump but its slope does', () => {
    const slope = (x0: number, x1: number) => (stripeCoordinate(normalG1(x1, 25), VIEW, zebra) - stripeCoordinate(normalG1(x0, 25), VIEW, zebra)) / (x1 - x0);
    expect(Math.abs(slope(-2e-3, -1e-3))).toBeLessThan(1e-9);
    expect(Math.abs(slope(1e-3, 2e-3))).toBeGreaterThan(0.1);
  });
});

describe('parameters and the shader', () => {
  test('parameters are checked', () => {
    expect(zebraProblem(DEFAULT_ZEBRA)).toBeNull();
    expect(zebraProblem({ ...zebra, count: 0 })).toBe('count');
    expect(zebraProblem({ ...zebra, width: 1 })).toBe('width');
    expect(zebraProblem({ ...zebra, width: 0 })).toBe('width');
    expect(zebraProblem({ ...zebra, angleDeg: NaN })).toBe('angle');
    expect(zebraProblem({ ...zebra, mode: 'x' as 'zebra' })).toBe('mode');
  });

  test('the uniforms carry the parameters', () => {
    expect(zebraUniforms(zebra)).toEqual({ count: 10, width: 0.5, dir: [1, 0, 0], mode: 0 });
    expect(zebraUniforms(isophote).mode).toBe(1);
  });

  test('the fragment shader holds the same formulas', () => {
    const glsl = zebraFragmentGlsl();
    expect(glsl).toContain('2.0 * dot(n, v) * n - v');
    expect(glsl).toContain('dot(source, uDir) * uCount / 2.0');
    expect(glsl).toContain('f < uWidth ? 0.0 : 1.0');
    expect(glsl).toContain('uniform float uCount');
    // the varyings of both stages match
    for (const name of ['vNormalView', 'vViewPosition']) {
      expect(ZEBRA_VERTEX_GLSL).toContain(`varying vec3 ${name}`);
      expect(glsl).toContain(`varying vec3 ${name}`);
    }
  });
});
