// Таблица координат точек модели от начала отсчёта (ISO 129-1:2018, разд. 7).
// Документация — docs/drawing/ANNOTATIONS.md, раздел «Таблица координат».

#include <bendcore/drawing_v2/coordinate_table.hpp>

#include <cmath>

namespace bendcore::drawing_v2::annotations {

Result<CoordinateTable> buildCoordinateTable(const CoordinateTableDef& def, const ModelBinding& m, const SheetView& sv) {
    return buildCoordinateTable(def, m, sv.view);
}

Result<CoordinateTable> buildCoordinateTable(const CoordinateTableDef& def, const ModelBinding& m, const views::ProjectedView& view) {
    using R = Result<CoordinateTable>;
    if (def.points.empty()) return R::failure(ErrorCode::InvalidInput, "coordinate table: no points");
    auto po = anchorPoint(def.origin, m, view);
    if (!po) return po.error();
    CoordinateTable t;
    t.origin = po.value();
    t.spec.caption = def.caption;
    t.spec.header = {"№", "X", "Y"};
    for (std::size_t i = 0; i < def.points.size(); ++i) {
        auto p = anchorPoint(def.points[i], m, view);
        if (!p) return p.error();
        CoordinateRow row;
        row.mark = std::to_string(i + 1);
        row.x = p.value().x - po.value().x;
        row.y = p.value().y - po.value().y;
        row.position = p.value();
        t.spec.rows.push_back({row.mark, formatNumber(row.x, def.decimals), formatNumber(row.y, def.decimals)});
        t.rows.push_back(std::move(row));
    }
    return t;
}

Status renderCoordinateMarks(Drawing& drawing, const SheetView& view, const CoordinateTable& table,
                             const AnnotationStyle& style) {
    if (!(view.scale > 0) || !std::isfinite(view.scale)) return Error{ErrorCode::InvalidInput, "coordinate marks: scale must be positive"};
    if (auto s = ensureLayer(drawing, style.layer, style.layerColor); !s) return s;
    for (const CoordinateRow& row : table.rows) {
        if (view.cut() && view.hidden(row.position)) continue;  // not drawn on a broken or cropped view
        const Point2 p = view.toSheet(row.position);
        Text t;
        t.utf8 = row.mark;
        t.height = 3.5;
        t.hAlign = HAlign::Left;
        t.vAlign = VAlign::Baseline;
        t.slanted = style.slantedText;
        t.position = {p.x + 2.0, p.y + 2.0};
        if (auto s = drawing.add(Entity{t, style.layer, LineType::SolidThin}); !s) return s;
    }
    return okStatus();
}

}  // namespace bendcore::drawing_v2::annotations
