import { nextPlane, planeAxes, planePoint, rayPlane } from '../sketch3dOverlay';

describe('drawing planes of the 3D sketch', () => {
  test('Tab goes XY, YZ, XZ and back; Shift+Tab goes the other way', () => {
    expect(nextPlane('XY')).toBe('YZ');
    expect(nextPlane('YZ')).toBe('XZ');
    expect(nextPlane('XZ')).toBe('XY');
    expect(nextPlane('XY', true)).toBe('XZ');
    expect(nextPlane('XZ', true)).toBe('YZ');
  });

  test('plane coordinates map to the axes of the plane', () => {
    expect(planeAxes('YZ')).toEqual({ u: 1, v: 2, n: 0 });
    expect(planePoint('XY', 5, 1, 2)).toEqual([1, 2, 5]);
    expect(planePoint('YZ', 5, 1, 2)).toEqual([5, 1, 2]);
    expect(planePoint('XZ', 5, 1, 2)).toEqual([1, 5, 2]);
  });

  test('a ray meets the plane at the analytic point', () => {
    // Ray from (0,0,10) towards (1,2,-1): reaches z = 4 after s = 6.
    const p = rayPlane([0, 0, 10], [1, 2, -1], 'XY', 4);
    expect(p).not.toBeNull();
    expect(p![0]).toBeCloseTo(6, 12);
    expect(p![1]).toBeCloseTo(12, 12);
    expect(p![2]).toBeCloseTo(4, 12);
    // x = -3 behind the ray origin: no hit; parallel ray: no hit.
    expect(rayPlane([0, 0, 0], [1, 0, 0], 'YZ', -3)).toBeNull();
    expect(rayPlane([0, 0, 1], [1, 0, 0], 'XY', 0)).toBeNull();
  });
});
