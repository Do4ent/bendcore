#pragma once

// Таблица координат (ISO 129-1:2018, разд. 7 — координатные размеры; ГОСТ 2.307-2011): центры или
// точки модели от начала отсчёта; в таблице — номер и координаты, на виде — номера у точек.
// Значения берутся из модели через ссылки (ассоциативно), а не из рисунка. Документация —
// docs/drawing/ANNOTATIONS.md, раздел «Таблица координат».

#include <bendcore/drawing_v2/dimensions.hpp>
#include <bendcore/drawing_v2/sheet_tables.hpp>

#include <string>
#include <vector>

namespace bendcore::drawing_v2::annotations {

struct CoordinateTableDef {
    Anchor origin;                    // начало отсчёта
    std::vector<Anchor> points;       // точки в порядке номеров 1, 2, …
    std::string caption = "Таблица координат";
    int decimals = 2;
};

struct CoordinateRow {
    std::string mark;                 // «1», «2», …
    double x = 0.0, y = 0.0;          // от начала, мм модели, по осям вида
    Point2 position;                  // точка на виде, мм модели
};

struct CoordinateTable {
    std::vector<CoordinateRow> rows;
    Point2 origin;                    // начало отсчёта на виде, мм модели
    TableSpec spec;                   // графы «№», «X», «Y»
};

// Таблица по ссылкам. Точка, не изображённая на виде, — ошибка (OperationFailed, как у anchorPoint);
// нет точек — InvalidInput.
Result<CoordinateTable> buildCoordinateTable(const CoordinateTableDef& def, const ModelBinding& model,
                                             const SheetView& view);
// То же по рёбрам вида (до компоновки листа положение вида не нужно: координаты — в системе вида).
Result<CoordinateTable> buildCoordinateTable(const CoordinateTableDef& def, const ModelBinding& model,
                                             const views::ProjectedView& view);

// Номера точек на виде: надпись (h = 3,5) в 2 мм правее и выше точки, слой — как у размеров.
Status renderCoordinateMarks(Drawing& drawing, const SheetView& view, const CoordinateTable& table,
                             const AnnotationStyle& style = {});

}  // namespace bendcore::drawing_v2::annotations
