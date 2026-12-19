// Обозначение сварных швов ГОСТ 2.312 и строки спецификации списка отрезков (docs/modeling/FRAMES.md, C2b).

#include <bendcore/drawing_v2/weld_marks.hpp>
#include <bendcore/modeling/weldments.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>

namespace bendcore::drawing_v2::annotations {

namespace {

Error invalid(std::string m) { return Error{ErrorCode::InvalidInput, std::move(m)}; }

std::string number(double v, int digits) {
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%.*f", digits, v);
    std::string t = buf;
    if (t.find('.') != std::string::npos) {
        while (!t.empty() && t.back() == '0') t.pop_back();
        if (!t.empty() && t.back() == '.') t.pop_back();
    }
    std::replace(t.begin(), t.end(), '.', ',');
    return t;
}

}  // namespace

Result<SymbolGeometry> weldSymbol(Point2 target, Point2 knee, const WeldSymbolSpec& spec, const AnnotationStyle& st) {
    if (spec.standardText.empty() || spec.sizeText.empty()) return invalid("weld symbol: the standard text and the size are required");
    const double dxk = knee.x - target.x, dyk = knee.y - target.y;
    if (std::hypot(dxk, dyk) < 1e-9) return invalid("weld symbol: the knee coincides with the target");
    const double h = st.textHeight;
    const double dir = dxk >= 0.0 ? 1.0 : -1.0;
    SymbolGeometry g;
    g.lines.push_back({target, knee});
    g.fills.push_back(arrowHead(target, {target.x - knee.x, target.y - knee.y}, st.arrowLength, st.arrowAngleDeg));
    const std::string head = spec.standardText + "-";
    const double wHead = estimateTextWidth(head, h, st.font), wSize = estimateTextWidth(spec.sizeText, h, st.font);
    const double sign = spec.fillet ? 0.9 * h : 0.0, gap = spec.fillet ? 0.3 * h : 0.0;
    const double total = wHead + sign + gap + wSize;
    const double margin = 1.0, circleR = spec.contour ? 1.75 : 0.0;
    const double length = total + 2.0 * margin + circleR;
    const Point2 shelfEnd{knee.x + dir * length, knee.y};
    g.lines.push_back({knee, shelfEnd});
    if (spec.contour) g.circles.push_back({knee, circleR});
    // The text starts at the left end of the shelf and reads left to right.
    const double left = std::min(knee.x, shelfEnd.x) + margin + (dir > 0 ? circleR : 0.0);
    const double base = spec.visible ? knee.y + st.textGap : knee.y - st.textGap - h;
    g.labels.push_back(DimensionLabel{{left, base}, 0.0, head, h, HAlign::Left});
    double x = left + wHead;
    if (spec.fillet) {
        const double t = sign;
        g.polylines.push_back(Polyline{{{x, base}, {x + t, base}, {x + t / 2.0, base + t * std::sqrt(3.0) / 2.0}}, true});
        x += t + gap;
    }
    g.labels.push_back(DimensionLabel{{x, base}, 0.0, spec.sizeText, h, HAlign::Left});
    if (spec.field) {
        // Flag at the knee: a pole up and a filled pennant that points away from the shelf.
        const double pole = 2.0 * h;
        const Point2 top{knee.x, knee.y + pole};
        g.lines.push_back({knee, top});
        g.fills.push_back(SolidFill{{top, {top.x, top.y - pole / 2.0}, {top.x - dir * pole / 2.0, top.y - pole / 4.0}}});
    }
    return g;
}

Result<std::vector<SymbolGeometry>> weldMarks(const std::vector<modeling::WeldSeam>& welds,
                                              const std::function<Point2(const gp_Pnt&)>& projectPoint,
                                              const WeldMarkLayout& layout, const AnnotationStyle& style) {
    if (!projectPoint) return invalid("weld marks: no projection of model points onto the sheet");
    std::vector<SymbolGeometry> out;
    double stack = 0.0;
    for (const auto& w : welds) {
        const modeling::WeldMark m = modeling::weldMark(w);
        WeldSymbolSpec spec{m.standardText, m.sizeText, m.fillet, m.contour, m.field, m.visible};
        const Point2 target = projectPoint(w.anchor);
        auto g = weldSymbol(target, {target.x + layout.dx, target.y + layout.dy + stack}, spec, style);
        if (!g) return invalid("seam " + w.name + ": " + g.error().message);
        out.push_back(std::move(g).value());
        stack += layout.step;
    }
    return out;
}

std::vector<SpecItem> cutListSpecItems(const std::vector<modeling::CutListRow>& rows, int firstPosition) {
    std::vector<SpecItem> out;
    int pos = firstPosition;
    for (const auto& r : rows) {
        SpecItem it;
        it.position = pos++;
        it.quantity = r.quantity;
        it.mass = r.massEach;
        if (r.kind == "member") {
            it.name = r.standard + " " + r.designation + " L=" + number(r.length, 1);
            it.note = (r.angle[0] != 0.0 || r.angle[1] != 0.0) ? number(r.angle[0], 1) + "°/" + number(r.angle[1], 1) + "°" : "";
        } else {
            const char* kind = r.kind == "EndCap" ? "Заглушка" : r.kind == "Gusset" ? "Косынка" : "Накладка";
            it.name = std::string(kind) + " " + r.designation;
        }
        out.push_back(std::move(it));
    }
    return out;
}

}  // namespace bendcore::drawing_v2::annotations
