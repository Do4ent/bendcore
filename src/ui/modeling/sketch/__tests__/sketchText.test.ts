// Text tool of the sketch editor and the Wrap / Emboss forms (docs/modeling/TEXT_WRAP.md):
// the picks of the tool become a text entity with its anchor point; a text without a string is refused.

import { translate } from '../../../app/i18n';
import { requiredGroups, missingGroups } from '../../dressUpForm';
import type { FeatureForm } from '../../featureForm';
import { FEATURE_PLACES, PART_GROUPS } from '../../partRibbon';
import { DRAW_TOOLS, DrawError, PICK_COUNT, PICK_HINTS, drawShape } from '../drawTools';
import { SKETCH_TOOL_ICONS } from '../sketchRibbon';
import { emptySketch } from '../sketchModel';
import { CAD_ICONS } from '../../../icons/cad';

const text = { text: 'Ab 1', height: '5', slant: '0', spacing: '1', angle: '0', alignH: 'left' as const, alignV: 'bottom' as const };

describe('text tool', () => {
  it('is a drawing tool of one pick with a prompt, an icon and captions in both languages', () => {
    expect(DRAW_TOOLS).toContain('text');
    expect(PICK_COUNT.text).toBe(1);
    expect(PICK_HINTS.text).toEqual(['sketch.pick.textAnchor']);
    expect(CAD_ICONS[SKETCH_TOOL_ICONS.text]).toBeDefined();
    for (const lang of ['ru', 'en'] as const) {
      expect(translate(lang, 'sketch.tool.text')).not.toBe('sketch.tool.text');
      expect(translate(lang, 'ribbon.tip.sketchTool.text')).not.toBe('ribbon.tip.sketchTool.text');
    }
  });

  it('adds the anchor point and a text entity with the fields of the form', () => {
    const r = drawShape(emptySketch(), 'text', [{ x: 12, y: 7, kind: 'free' }], [], { text });
    expect(r.data.points).toHaveLength(1);
    expect(r.data.points[0]).toMatchObject({ x: '12', y: '7' });
    expect(r.created).toEqual([1]);
    expect(r.data.geometry[0]).toMatchObject({
      type: 'text',
      center: 0,
      text: 'Ab 1',
      height: '5',
      slant: '0',
      spacing: '1',
      angle: '0',
      alignH: 'left',
      alignV: 'bottom',
      construction: false,
    });
  });

  it('keeps an existing point as the anchor and the construction flag', () => {
    const base = emptySketch();
    base.points.push({ x: '3', y: '4', fixed: true });
    const r = drawShape(base, 'text', [{ x: 3, y: 4, kind: 'point', point: 0 }], [], { text: { ...text, alignH: 'center', alignV: 'middle' }, construction: true });
    expect(r.data.points).toHaveLength(1);
    expect(r.data.geometry[0]).toMatchObject({ center: 0, alignH: 'center', alignV: 'middle', construction: true });
  });

  it('refuses an empty string', () => {
    expect(() => drawShape(emptySketch(), 'text', [{ x: 0, y: 0, kind: 'free' }], [], { text: { ...text, text: '  ' } })).toThrow(DrawError);
    expect(() => drawShape(emptySketch(), 'text', [{ x: 0, y: 0, kind: 'free' }], [], {})).toThrow(DrawError);
  });
});

describe('Wrap and Emboss in the part editor', () => {
  const form = (links: Record<string, string>, references: Record<string, never[]> = {}): FeatureForm =>
    ({ parameters: {}, options: {}, references, links, tables: {} }) as unknown as FeatureForm;

  it('are on the ribbon in the group "textRelief" of the tab "Операции"', () => {
    for (const type of ['Wrap', 'Emboss']) {
      expect(FEATURE_PLACES[type]).toMatchObject({ tab: 'features', group: 'textRelief' });
      expect(CAD_ICONS[FEATURE_PLACES[type].icon]).toBeDefined();
      for (const lang of ['ru', 'en'] as const) {
        expect(translate(lang, `part.feature.${type}` as 'part.feature.Wrap')).not.toContain('part.feature');
        expect(translate(lang, `ribbon.tip.feature.${type}` as 'ribbon.tip.feature.Wrap')).not.toContain('ribbon.tip');
      }
    }
    expect(PART_GROUPS.features).toContain('textRelief');
    for (const lang of ['ru', 'en'] as const) expect(translate(lang, 'ribbon.group.textRelief')).not.toBe('ribbon.group.textRelief');
  });

  it('ask for the face and the sketch of the wrap and for the source of the emboss', () => {
    expect(requiredGroups('Wrap', form({}))).toEqual([['face'], ['link:sketch']]);
    expect(missingGroups('Wrap', form({}))).toEqual(['face', 'sketch']);
    expect(missingGroups('Wrap', form({ sketch: 'Label' }, { face: [] }))).toEqual(['face']);
    expect(requiredGroups('Emboss', form({}))).toEqual([['link:source']]);
    expect(missingGroups('Emboss', form({ source: 'W' }))).toEqual([]);
  });
});
