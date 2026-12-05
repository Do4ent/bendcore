#pragma once

// Справочный размер вида по сохранённому измерению детали или сборки (ГОСТ 2.307-2011, разд. 4 —
// справочные размеры со знаком «*»; ISO 129-1:2018 — auxiliary dimension в скобках). Элементы
// измерения (грани, рёбра, вершины модели) сопоставляются с геометрией вида HLR: размер ставится,
// только если элементы изображены на виде и измеренная величина видна на нём в натуральную
// величину; иначе — ошибка с причиной, а не приблизительное число. Документация —
// docs/drawing/ANNOTATIONS.md, «Справочные размеры из измерений модели».

#include <bendcore/drawing_v2/dimensions.hpp>
#include <bendcore/modeling/saved_views.hpp>

#include <vector>

namespace bendcore::drawing_v2::annotations {

// Измерение в системе координат модели вида (деталь — СК детали, сборка — мировая СК).
struct MeasuredElements {
    modeling::MeasurementType type = modeling::MeasurementType::Distance;
    double value = 0.0;     // мм или градусы, как у modeling::measureElements
    double diameter = 0.0;  // Radius: диаметр
    // Distance: точки минимального расстояния на элементах A и B (MeasurementResult::points).
    std::vector<views::Vec3> points;
    // Элементы формы модели вида: 2 у расстояния и угла, 1 у остальных.
    std::vector<ModelRef> elements;
};

struct ReferenceDimensionOptions {
    // Radius: размер диаметра «⌀» (окружность на виде или цилиндр сбоку) вместо радиуса «R».
    bool diameter = false;
    double offset = 10.0;  // линейный: расстояние размерной линии, мм листа; угловой — радиус дуги
    int decimals = 2;
};

struct ReferenceDimension {
    DimensionDef def;             // reference = true
    double viewValue = 0.0;       // значение по геометрии вида (мм модели или градусы)
    double measuredValue = 0.0;   // значение измерения, с которым сверено (диаметр — 2R)
};

// Допуск сверки значения вида с измерением: линейные — 1e-4 · max(1, значение) мм, углы —
// 1e-3°. Ошибки:
//   Unsupported — величина не изображается на виде: площадь; длина кривого ребра; ребро,
//     перпендикулярное плоскости вида (видно точкой); расстояние или ребро не параллельно
//     плоскости вида (на виде сокращается); грань угла не перпендикулярна плоскости вида;
//     окружность не в натуральную величину; элемент не изображён на виде; косое расстояние
//     между точками, которые не являются вершинами на виде;
//   OperationFailed — значение по виду расходится с измерением (сообщение — оба числа);
//   InvalidInput — неверное описание (число элементов, вид ссылки).
Result<ReferenceDimension> referenceDimension(const MeasuredElements& measured, const ModelBinding& model,
                                              const SheetView& view, const AnnotationStyle& style = {},
                                              const ReferenceDimensionOptions& options = {});

}  // namespace bendcore::drawing_v2::annotations
