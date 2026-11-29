// Panel "Справочные размеры из измерений модели" (src/ui/drawing/ReferencePanel.tsx): the view it
// dimensions, the value of a measurement, and the kernel's refusals in Russian and in English
// (templates of src/ui/app/kernelMessages.ts; the texts are the kernel's, src/drawing_v2/annotations/
// reference_dimensions.cpp).

import { translate } from '../../app/i18n';
import type { MessageKey, Translate } from '../../app/i18n';
import { localizeKernelMessage } from '../../app/kernelMessages';
import { measurementValueText, referenceViewOf } from '../ReferencePanel';
import type { ModelMeasurementInfo, SheetInfo } from '../../../wasm/bendcore_drawing_api.mjs';

const tRu: Translate = (key: MessageKey, params) => translate('ru', key, params);
const tEn: Translate = (key: MessageKey, params) => translate('en', key, params);

const sheet = { id: 'S1', views: [{ id: 'V1' }, { id: 'V2' }] } as unknown as SheetInfo;
const measurement = (type: ModelMeasurementInfo['type'], value: number, diameter = 0): ModelMeasurementInfo => ({
  id: 'Measure001',
  label: 'M',
  type,
  value,
  diameter,
  unit: type === 'angle' ? 'deg' : type === 'area' ? 'mm2' : 'mm',
  dangling: false,
  reason: '',
});

describe('reference dimension panel', () => {
  test('the view: chosen if on the sheet, else the selected one, else the first', () => {
    expect(referenceViewOf(sheet, 'V2', 'V1')).toBe('V2');
    expect(referenceViewOf(sheet, 'V9', 'V1')).toBe('V1');
    expect(referenceViewOf(sheet, '', null)).toBe('V1');
    expect(referenceViewOf({ id: 'S2', views: [] } as unknown as SheetInfo, '', null)).toBe('');
  });

  test('values as in the viewport: mm with 3 decimals, degrees, mm², radius with the diameter', () => {
    expect(measurementValueText(measurement('distance', 60))).toBe('60 mm');
    expect(measurementValueText(measurement('length', 12.34567))).toBe('12.346 mm');
    expect(measurementValueText(measurement('angle', 143.13010235))).toBe('143.13°');
    expect(measurementValueText(measurement('area', 2400))).toBe('2400 mm²');
    expect(measurementValueText(measurement('radius', 10, 20))).toBe('R 10 (⌀ 20) mm');
  });

  test('refusals of the kernel in Russian and English', () => {
    const cases: [string, string, string][] = [
      [
        "reference dimension from measurement 'Глубина' on view 'V1': the distance is not parallel to the view plane (90° to it): it is shortened in this view",
        'Справочный размер из измерения «Глубина» на виде «V1»: расстояние не параллельно плоскости вида (под углом 90° к ней): на этом виде оно искажается',
        'refDimFrom',
      ],
      [
        "reference dimension from measurement 'Pin' on view 'V2': edge #7 'Body:E3' is perpendicular to the view plane: it is seen as a point",
        'Справочный размер из измерения «Pin» на виде «V2»: элемент «ребро #7 \'Body:E3\'» перпендикулярен плоскости вида: на виде он изображается точкой',
        'refDimFrom',
      ],
      [
        "reference dimension from measurement 'S' on view 'V1': an area is not a dimension of a view: drawing dimensions are lengths and angles",
        'Справочный размер из измерения «S» на виде «V1»: площадь не проставляется размером вида: размеры чертежа — длины и углы',
        'refDimFrom',
      ],
      ['the view gives 59.8 mm, the measurement 60 mm', 'По виду получается 59.8 мм, по измерению — 60 мм', 'refDimViewGivesMm'],
      ["reference dimension: measurement 'Measure002' is dangling: element A 'X' is gone", 'Справочный размер: измерение «Measure002» потеряло привязку к модели: element A \'X\' is gone', 'refDimDangling'],
    ];
    for (const [original, ru, template] of cases) {
      const m = localizeKernelMessage(tRu, 'Unsupported', original);
      expect([original, m.template]).toEqual([original, template]);
      expect(m.text?.toLowerCase()).toBe(ru.toLowerCase());
      // English: the kernel's own wording.
      expect(localizeKernelMessage(tEn, 'Unsupported', original).text).toBe(original);
    }
  });
});
