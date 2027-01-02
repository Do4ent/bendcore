import { BATCH_MIN_PARTS, BATCH_MIN_REPEATS, chooseLevel, screenRadius, shouldBatch } from '../lod';

describe('large assembly view (docs/assembly/LARGE_ASSEMBLIES.md)', () => {
  it('instances large scenes and repeated parts only', () => {
    expect(shouldBatch(['a', 'b'])).toBe(false);
    expect(shouldBatch(Array.from({ length: BATCH_MIN_PARTS }, (_, i) => `m${i}`))).toBe(true);
    expect(shouldBatch(Array.from({ length: BATCH_MIN_REPEATS }, () => 'bolt'))).toBe(true);
    expect(shouldBatch(Array.from({ length: BATCH_MIN_REPEATS - 1 }, () => 'bolt'))).toBe(false);
  });

  it('projects a sphere to the screen', () => {
    // fov 90 degrees: the half height of the screen is at distance d; radius 1 at d = 100 over 1000 px = 5 px.
    expect(screenRadius(1, 100, 90, 1000)).toBeCloseTo(5, 10);
    expect(screenRadius(10, 5, 90, 1000)).toBe(Number.POSITIVE_INFINITY);
  });

  it('chooses the level of detail and culls what is too small to see', () => {
    expect(chooseLevel(0.5, 3)).toBe(-1);
    expect(chooseLevel(5, 3)).toBe(2);
    expect(chooseLevel(50, 3)).toBe(1);
    expect(chooseLevel(150, 3)).toBe(0);
    expect(chooseLevel(5, 1)).toBe(0);
  });
});
