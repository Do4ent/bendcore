import type { FeatureTypeSpec, FeatureView } from '../../../wasm/bendcore_modeling_api.mjs';
import { newFeatureForm, missingInputs } from '../featureForm';
import { visibleSpec } from '../dressUpForm';
import { curveHidden, linkSlotForCurve, CURVE_LEVEL2_TYPES } from '../curveForm';
import { curveGlyphs } from '../curveGlyphs';
import { FEATURE_PLACES, PART_GROUPS } from '../partRibbon';
import { optionCaption } from '../labels';
import { translate } from '../../app/i18n';
import { CAD_ICONS } from '../../icons/cad';

const spec = (type: string, extra: Partial<FeatureTypeSpec> = {}): FeatureTypeSpec => ({
  type,
  parameters: [],
  references: [],
  options: [],
  links: [],
  tables: [],
  hasSketch: false,
  ...extra,
});

const helix = spec('Helix', {
  parameters: ['radius', 'pitch', 'height', 'turns', 'taperAngle', 'startAngle'].map((name) => ({ name, defaultExpression: '1' })),
  references: [
    { name: 'axisFace', kind: 'face', multiple: false, optional: true },
    { name: 'axisEdge', kind: 'edge', multiple: false, optional: true },
    { name: 'startVertex', kind: 'vertex', multiple: false, optional: true },
  ],
  options: [
    { name: 'definition', allowed: ['pitchTurns', 'heightPitch', 'heightTurns', 'spiral'] },
    { name: 'axis', allowed: ['Z', 'X', 'Y', 'face', 'edge', 'datum', 'sketch'] },
    { name: 'start', allowed: ['angle', 'vertex'] },
  ],
  links: [
    { name: 'axisDatum', types: ['DatumAxis'], optional: true },
    { name: 'axisSketch', types: ['Sketch'], optional: true },
  ],
});

const names = (xs: { name: string }[]) => xs.map((x) => x.name);

const node = (index: number, id: string, type: string, extra: Partial<FeatureView> = {}): FeatureView =>
  ({ index, id, type, label: id, suppressed: false, state: 'ok', orientation: 1, messages: [], parameters: {}, values: {}, options: {}, links: {}, references: {}, tables: {}, referenceReports: [], hasBody: false, ...extra }) as FeatureView;

describe('curves of level 2: panel modes', () => {
  test('a helix by pitch and turns hides the height and the taper', () => {
    const form = newFeatureForm(helix, [], 0);
    const shown = visibleSpec(helix, form);
    expect(names(shown.parameters)).toEqual(['radius', 'pitch', 'turns', 'taperAngle', 'startAngle']);
    expect(names(shown.references)).toEqual([]);
    expect(names(shown.links)).toEqual([]);
  });

  test('the modes show their own inputs only', () => {
    const form = newFeatureForm(helix, [], 0);
    const spiral = { ...form, options: { ...form.options, definition: 'spiral', axis: 'edge', start: 'vertex' } };
    const shown = visibleSpec(helix, spiral);
    expect(names(shown.parameters)).toEqual(['pitch', 'turns']);
    expect(names(shown.references)).toEqual(['axisEdge', 'startVertex']);
    const byHeight = { ...form, options: { ...form.options, definition: 'heightTurns', axis: 'datum' } };
    const h = visibleSpec(helix, byHeight);
    expect(names(h.parameters)).toEqual(['radius', 'height', 'turns', 'taperAngle', 'startAngle']);
    expect(names(h.links)).toEqual(['axisDatum']);
  });

  test('a missing axis of a mode is reported', () => {
    const form = newFeatureForm(helix, [], 0);
    const edge = { ...form, options: { ...form.options, axis: 'edge' } };
    const t = (k: string, p?: Record<string, string | number>) => translate('en', k as never, p);
    const msgs = missingInputs(helix, edge, (s) => s, t as never);
    expect(msgs.length).toBe(1);
  });

  test('other types have no curve modes', () => {
    expect(curveHidden('Extrude', newFeatureForm(spec('Extrude'), [], 0))).toBeNull();
  });

  test('Sweep shows the curve link only for the curve path', () => {
    const sweep = spec('Sweep', {
      options: [{ name: 'path', allowed: ['sketch', 'curve'] }],
      links: [
        { name: 'pathSketch', types: ['Sketch'], optional: true },
        { name: 'pathCurve', types: ['Helix'], optional: true },
      ],
    });
    const form = newFeatureForm(sweep, [], 0);
    expect(names(visibleSpec(sweep, form).links)).toEqual(['pathSketch']);
    const c = { ...form, options: { ...form.options, path: 'curve' } };
    expect(names(visibleSpec(sweep, c).links)).toEqual(['pathCurve']);
  });
});

describe('curves of level 2: viewport and ribbon', () => {
  test('a curve picked in the viewport goes to the first empty accepting slot', () => {
    const sweep = spec('Sweep', {
      options: [{ name: 'path', allowed: ['sketch', 'curve'] }],
      links: [{ name: 'pathCurve', types: ['Helix'], optional: true }],
    });
    const features = [node(0, 'h1', 'Helix')];
    const form = { ...newFeatureForm(sweep, features, 1), options: { path: 'curve' } };
    expect(linkSlotForCurve(sweep, form, features, 1, 'h1')).toBe('pathCurve');
    expect(linkSlotForCurve(sweep, form, features, 0, 'h1')).toBeNull();
    const sketchPath = { ...form, options: { path: 'sketch' } };
    expect(linkSlotForCurve(sweep, sketchPath, features, 1, 'h1')).toBeNull();
  });

  test('glyphs come from built curve nodes only', () => {
    const polylines = [[[0, 0, 0], [1, 0, 0]]] as [number, number, number][][];
    const curve = { kind: 'helix', length: 1, closed: false, components: 1, deviation: 0, polylines } as FeatureView['curve'];
    const out = curveGlyphs([node(0, 'a', 'Helix', { curve }), node(1, 'b', 'Helix', { curve, state: 'error' }), node(2, 'c', 'Extrude')], 'a');
    expect(out.map((g) => [g.id, g.selected])).toEqual([['a', true]]);
  });

  test('every type has a ribbon place, an icon and a caption', () => {
    for (const type of CURVE_LEVEL2_TYPES) {
      const place = FEATURE_PLACES[type];
      expect(place).toBeDefined();
      expect(CAD_ICONS[place.icon]).toBeDefined();
      expect(PART_GROUPS[place.tab]).toContain(place.group);
      expect(translate('ru', `part.feature.${type}` as never)).not.toBe(`part.feature.${type}`);
    }
  });

  test('options with the same name in different types get their own caption', () => {
    const t = ((k: string, p?: Record<string, string | number>) => translate('ru', k as never, p)) as never;
    expect(optionCaption(t, 'ProjectedCurve', 'source')).not.toBe(optionCaption(t, 'Sweep', 'source'));
    expect(optionCaption(t, 'Helix', 'hand')).toBe(optionCaption(t, 'Spring', 'hand'));
  });
});
