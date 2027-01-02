import { clipPlane, parsePoint, regionParams, vecText } from '../meshPanelModel';
import { FEATURE_PLACES, PART_GROUPS } from '../partRibbon';
import type { MeshRegionView } from '../../../wasm/bendcore_modeling_api.mjs';

const region = (over: Partial<MeshRegionView>): MeshRegionView => ({
  index: 0, kind: 'plane', triangles: 2, area: 1, origin: [0, 0, 0], axis: [0, 0, 1], radius: 0, halfAngle: 0, maxError: 0, rmsError: 0, built: true, ...over,
});

describe('mesh panel model', () => {
  test('parameters of the regions', () => {
    expect(regionParams(region({ kind: 'cylinder', radius: 7.0004, axis: [0, 0, 1] }))).toEqual({
      key: 'mesh.param.cylinder',
      values: { radius: '7', axis: '(0; 0; 1)' },
    });
    expect(regionParams(region({ kind: 'sphere', radius: 9, origin: [1, 2, 3] })).values).toEqual({ radius: '9', center: '(1; 2; 3)' });
    expect(regionParams(region({ kind: 'cone', halfAngle: Math.PI / 6, origin: [0, 0, 20] })).values.angle).toBe('30');
    expect(regionParams(region({ kind: 'plane', axis: [0, 1, 0] })).key).toBe('mesh.param.plane');
    expect(vecText([1.23456, -0, 2])).toBe('(1.235; 0; 2)');
  });

  test('a point typed by the user', () => {
    expect(parsePoint('1; 2,5; -3')).toEqual([1, 2.5, -3]);
    expect(parsePoint('1 2 3')).toEqual([1, 2, 3]);
    expect(parsePoint('1; 2')).toBeNull();
    expect(parsePoint('1; x; 3')).toBeNull();
    expect(parsePoint('1; ; 3')).toBeNull();
  });

  test('clip plane along an axis', () => {
    expect(clipPlane('Y', 5)).toEqual({ origin: [0, 5, 0], normal: [0, 1, 0] });
  });

  test('the mesh nodes sit in the group "mesh" of the features tab', () => {
    expect(PART_GROUPS.features).toContain('mesh');
    for (const type of ['MeshToBody', 'MeshFitSurfaces', 'MeshBoolean']) expect(FEATURE_PLACES[type]).toMatchObject({ tab: 'features', group: 'mesh' });
  });
});
