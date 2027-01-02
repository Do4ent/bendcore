// Таблицы чертежа (docs/drawing/SHEET_METAL_VIEWS.md): графы по ширине надписей, правый верхний
// угол — у правого края рамки.

#include <bendcore/drawing_v2/sheet_tables.hpp>

#include <bendcore/drawing_v2/stroke_font.hpp>
#include <bendcore/drawing_v2/view_sheet.hpp>

#include <algorithm>
#include <cmath>

namespace bendcore::drawing_v2::annotations {

namespace {

constexpr double kPad = 2.0;          // поле графы по краям надписи, мм
constexpr double kCaptionRoom = 8.0;  // высота надписи над таблицей с зазором, мм

Error invalid(std::string m) { return Error{ErrorCode::InvalidInput, std::move(m)}; }

const TextMetrics& metricsOf(const TextMetrics* m) { return m ? *m : static_cast<const TextMetrics&>(gostStrokeFont()); }

double textWidth(const std::string& utf8, double h, const TextMetrics& tm) {
    auto u = decodeUtf8(utf8);
    if (!u) return 0.0;
    return tm.textWidthMm(u.value(), h);
}

}  // namespace

double tableHeight(const TableSpec& spec) {
    return spec.rowHeight * double(spec.rows.size() + 1) + (spec.caption.empty() ? 0.0 : kCaptionRoom);
}

std::vector<double> tableColumnWidths(const TableSpec& spec, const TextMetrics* font) {
    const TextMetrics& tm = metricsOf(font);
    std::vector<double> w(spec.header.size(), 0.0);
    for (std::size_t c = 0; c < spec.header.size(); ++c) {
        w[c] = textWidth(spec.header[c], spec.textHeight, tm);
        for (const auto& row : spec.rows)
            if (c < row.size()) w[c] = std::max(w[c], textWidth(row[c], spec.textHeight, tm));
        w[c] += 2.0 * kPad;
        w[c] = std::max(w[c], 10.0);
    }
    return w;
}

Result<TableLayout> addTable(Drawing& drawing, const Rect& frame, double top, const TableSpec& spec, const TextMetrics* font) {
    using R = Result<TableLayout>;
    if (spec.header.empty()) return invalid("table: no columns");
    if (!(spec.rowHeight > 0.0) || !(spec.textHeight > 0.0)) return invalid("table: row and text height must be positive");
    const TextMetrics& tm = metricsOf(font);
    for (std::size_t r = 0; r < spec.rows.size(); ++r)
        if (spec.rows[r].size() != spec.header.size())
            return invalid("table: row " + std::to_string(r + 1) + " has " + std::to_string(spec.rows[r].size()) + " cells, expected " +
                           std::to_string(spec.header.size()));
    auto glyphs = [&](const std::string& s) -> Status {
        auto u = decodeUtf8(s);
        if (!u) return u.error();
        for (char32_t cp : u.value())
            if (cp != U' ' && !tm.hasGlyph(cp)) return Status::failure(ErrorCode::InvalidInput, "table: '" + s + "' has a character outside the font");
        return okStatus();
    };
    if (auto st = glyphs(spec.caption); !st) return st.error();
    for (const std::string& h : spec.header)
        if (auto st = glyphs(h); !st) return st.error();
    for (const auto& row : spec.rows)
        for (const std::string& c : row)
            if (auto st = glyphs(c); !st) return st.error();
    if (auto st = views::ensureViewLayers(drawing); !st) return st.error();

    const std::vector<double> widths = tableColumnWidths(spec, font);
    double total = 0.0;
    for (double w : widths) total += w;
    const double x1 = frame.x1, x0 = x1 - total;
    const double tableTop = top - (spec.caption.empty() ? 0.0 : kCaptionRoom);
    const double y1 = tableTop, y0 = y1 - spec.rowHeight * double(spec.rows.size() + 1);
    if (x0 < frame.x0 - 1e-9 || y0 < frame.y0 - 1e-9 || top > frame.y1 + 1e-9)
        return R::failure(ErrorCode::InvalidInput, "table '" + spec.caption + "' does not fit the frame");

    TableLayout lay;
    lay.box = {x0, y0, x1, y1};
    double x = x0;
    lay.columnEdges.push_back(x);
    for (double w : widths) lay.columnEdges.push_back(x += w);
    for (std::size_t i = 0; i <= spec.rows.size() + 1; ++i) lay.rowEdges.push_back(y1 - spec.rowHeight * double(i));

    auto line = [&](Point2 a, Point2 b, bool thick) {
        return drawing.add(Entity{LineSeg{a, b}, thick ? "VISIBLE" : "THIN", thick ? LineType::SolidThick : LineType::SolidThin});
    };
    // Горизонтальные линии: контур и под шапкой — основные, между группами — основные, прочие — тонкие.
    for (std::size_t i = 0; i < lay.rowEdges.size(); ++i) {
        bool thick = i == 0 || i == 1 || i + 1 == lay.rowEdges.size();
        if (!thick && std::find(spec.groupStarts.begin(), spec.groupStarts.end(), i - 1) != spec.groupStarts.end()) thick = true;
        if (auto st = line({x0, lay.rowEdges[i]}, {x1, lay.rowEdges[i]}, thick); !st) return st.error();
    }
    for (std::size_t c = 0; c < lay.columnEdges.size(); ++c) {
        const bool thick = c == 0 || c + 1 == lay.columnEdges.size();
        if (auto st = line({lay.columnEdges[c], y0}, {lay.columnEdges[c], y1}, thick); !st) return st.error();
    }
    auto cell = [&](const std::string& s, std::size_t col, std::size_t rowEdge, bool header) -> Status {
        if (s.empty()) return okStatus();
        const HAlign al = header || col >= spec.align.size() ? HAlign::Center : spec.align[col];
        const double xa = lay.columnEdges[col], xb = lay.columnEdges[col + 1];
        Text t;
        t.utf8 = s;
        t.height = spec.textHeight;
        t.hAlign = al;
        t.vAlign = VAlign::Middle;
        t.position = {al == HAlign::Left ? xa + kPad : al == HAlign::Right ? xb - kPad : 0.5 * (xa + xb),
                      0.5 * (lay.rowEdges[rowEdge] + lay.rowEdges[rowEdge + 1])};
        return drawing.add(Entity{t, "SYMBOLS", LineType::SolidThin});
    };
    for (std::size_t c = 0; c < spec.header.size(); ++c)
        if (auto st = cell(spec.header[c], c, 0, true); !st) return st.error();
    for (std::size_t r = 0; r < spec.rows.size(); ++r)
        for (std::size_t c = 0; c < spec.header.size(); ++c)
            if (auto st = cell(spec.rows[r][c], c, r + 1, false); !st) return st.error();
    if (!spec.caption.empty()) {
        Text t;
        t.utf8 = spec.caption;
        t.height = spec.textHeight;
        t.hAlign = HAlign::Left;
        t.vAlign = VAlign::Baseline;
        t.position = {x0, y1 + 2.0};
        lay.captionY = t.position.y;
        if (auto st = drawing.add(Entity{t, "SYMBOLS", LineType::SolidThin}); !st) return st.error();
    }
    return lay;
}

}  // namespace bendcore::drawing_v2::annotations
