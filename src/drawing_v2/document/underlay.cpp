// Подложка листа чертежа из DXF (docs/drawing/DXF_IMPORT.md, «Подложка листа чертежа»).

#include <bendcore/drawing_v2/underlay.hpp>

#include <bendcore/dxf_reader.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <numbers>
#include <variant>

namespace bendcore::drawing_v2::document {

namespace {

namespace dxf = bendcore::dxf;

Error invalidInput(const std::string& message) { return Error{ErrorCode::InvalidInput, message}; }

std::string upper(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = char(std::toupper(static_cast<unsigned char>(c)));
    return out;
}

Point2 pt(const dxf::Point2D& p) { return {p.x, p.y}; }

double normDeg(double a) {
    a = std::fmod(a, 360.0);
    return a < 0 ? a + 360.0 : a;
}

// Ближайшая высота ряда ГОСТ 2.304 (не меньше 2,5 мм).
double gostHeight(double h) {
    double best = kGostTextHeights.front();
    for (double g : kGostTextHeights)
        if (std::fabs(g - h) < std::fabs(best - h)) best = g;
    return best;
}

struct Box {
    double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
    void add(Point2 p) {
        x0 = std::min(x0, p.x);
        y0 = std::min(y0, p.y);
        x1 = std::max(x1, p.x);
        y1 = std::max(y1, p.y);
    }
    bool empty() const { return x0 > x1; }
};

// Крайние точки дуги против часовой стрелки от a до b (градусы): концы и точки на осях.
void addArc(Box& box, Point2 c, double r, double a, double b) {
    a = normDeg(a);
    double sweep = normDeg(b - a);
    if (sweep < 1e-12) sweep = 360.0;
    auto at = [&](double deg) {
        const double t = deg * std::numbers::pi / 180.0;
        box.add({c.x + r * std::cos(t), c.y + r * std::sin(t)});
    };
    at(a);
    at(a + sweep);
    for (int k = 0; k < 8; ++k) {
        const double axis = 90.0 * k;
        if (normDeg(axis - a) <= sweep) at(axis);
    }
}

}  // namespace

LineType underlayLineType(std::string_view dxfLinetype) {
    const std::string n = upper(dxfLinetype);
    auto has = [&](const char* s) { return n.find(s) != std::string::npos; };
    if (has("DASHDOT") || has("CENTER")) return LineType::DashDotThin;
    if (has("PHANTOM") || has("DIVIDE")) return LineType::DashDotDot;
    if (has("DASH") || has("HIDDEN")) return LineType::Dashed;
    return LineType::SolidThin;
}

Result<UnderlayImport> underlayFromDxf(std::string_view dxfText, const UnderlayImportOptions& options) {
    if (options.id.empty()) return invalidInput("underlay: empty id");
    if (options.unitMm && !(std::isfinite(*options.unitMm) && *options.unitMm > 0))
        return invalidInput("underlay: the unit must be a positive number of millimetres");
    if (!(std::isfinite(options.tolerance) && options.tolerance > 0))
        return invalidInput("underlay: the tolerance must be positive");
    auto parsed = dxf::parseDxf(dxfText);
    if (!parsed) return parsed.error();
    dxf::Document doc = std::move(parsed).value();
    UnderlayImport out;
    out.warnings = doc.warnings;
    out.skipped = doc.skipped;
    // Единицы: явный множитель, затем $INSUNITS, иначе — мм с предупреждением.
    double k = 1.0;
    if (options.unitMm) {
        k = *options.unitMm;
    } else if (auto mm = dxf::millimetersPerUnit(doc.insunits)) {
        k = *mm;
    } else {
        out.warnings.push_back("the DXF file has no drawing units ($INSUNITS); millimetres are assumed");
    }
    auto P = [&](const dxf::Point2D& p) { return Point2{p.x * k, p.y * k}; };

    // Тип линии примитива: свой или слоя (BYLAYER, BYBLOCK).
    auto lineTypeOf = [&](const dxf::EntityProps& props) {
        std::string lt = props.linetype;
        const std::string u = upper(lt);
        if (u == "BYLAYER" || u == "BYBLOCK" || u.empty()) {
            const dxf::Layer* layer = doc.find_layer(props.layer);
            lt = layer ? layer->linetype : "CONTINUOUS";
        }
        return underlayLineType(lt);
    };
    auto takeable = [&](const dxf::EntityProps& props) {
        if (props.paper_space) {
            ++out.skipped["paper space"];
            return false;
        }
        const dxf::Layer* layer = doc.find_layer(props.layer);
        const bool visible = !layer || (!layer->frozen && layer->color >= 0);
        const bool chosen = options.layers.empty() ? visible : options.layers.count(props.layer) > 0;
        if (!chosen) ++out.skipped["layer off"];
        return chosen;
    };
    auto push = [&](Geometry g, const dxf::EntityProps& props, const char* kind) {
        Entity e;
        e.geometry = std::move(g);
        e.layer = props.layer;
        e.lineType = lineTypeOf(props);
        out.item.entities.push_back(std::move(e));
        if (kind) ++out.counts[kind];
    };

    for (const dxf::Line& l : doc.lines) {
        if (!takeable(l.props)) continue;
        const Point2 a = P(l.start), b = P(l.end);
        if (std::hypot(b.x - a.x, b.y - a.y) < 1e-9) continue;
        push(LineSeg{a, b}, l.props, "LINE");
    }
    for (const dxf::Circle& c : doc.circles) {
        if (!takeable(c.props) || !(c.radius > 0)) continue;
        push(Circle{P(c.center), c.radius * k}, c.props, "CIRCLE");
    }
    for (const dxf::Arc& a : doc.arcs) {
        if (!takeable(a.props) || !(a.radius > 0)) continue;
        if (normDeg(a.end_deg - a.start_deg) < 1e-9) {
            push(Circle{P(a.center), a.radius * k}, a.props, "ARC");
            continue;
        }
        push(Arc{P(a.center), a.radius * k, normDeg(a.start_deg), normDeg(a.end_deg)}, a.props, "ARC");
    }
    for (const dxf::Polyline& pl : doc.polylines) {
        if (!takeable(pl.props) || pl.vertices.size() < 2) continue;
        const std::size_t n = pl.vertices.size();
        const std::size_t segments = pl.closed ? n : n - 1;
        bool bulged = false;
        for (std::size_t i = 0; i < segments; ++i) bulged = bulged || std::fabs(pl.vertices[i].bulge) > 1e-12;
        if (!bulged) {
            Polyline g;
            for (const auto& v : pl.vertices) g.points.push_back(P(v.point));
            g.closed = pl.closed && n >= 3;
            push(std::move(g), pl.props, "POLYLINE");
            continue;
        }
        // С дугами: отрезки и дуги по сегментам (выпуклость — дуга против или по часовой стрелке).
        for (std::size_t i = 0; i < segments; ++i) {
            const dxf::Point2D p1 = pl.vertices[i].point, p2 = pl.vertices[(i + 1) % n].point;
            const double bulge = pl.vertices[i].bulge;
            const Point2 a = P(p1), b = P(p2);
            if (std::hypot(b.x - a.x, b.y - a.y) < 1e-9) continue;
            if (std::fabs(bulge) <= 1e-12) {
                push(LineSeg{a, b}, pl.props, nullptr);
                continue;
            }
            auto arc = dxf::bulgeToArc(p1, p2, bulge);
            if (!arc) continue;
            const auto& ba = arc.value();
            const double s = ba.sweep_deg > 0 ? ba.start_deg : ba.start_deg + ba.sweep_deg;
            push(Arc{P(ba.center), ba.radius * k, normDeg(s), normDeg(s + std::fabs(ba.sweep_deg))}, pl.props, nullptr);
        }
        ++out.counts["POLYLINE"];
    }
    for (const dxf::Spline& sp : doc.splines) {
        if (!takeable(sp.props)) continue;
        auto curve = dxf::splineCurve(sp);
        if (!curve) continue;  // такие сплайны parseDxf уже отнёс к skipped
        Polyline g;
        for (const auto& p : dxf::flatten(curve.value(), options.tolerance / k)) g.points.push_back(P(p));
        if (g.points.size() < 2) continue;
        push(std::move(g), sp.props, "SPLINE");
    }
    for (const dxf::Text& t : doc.texts) {
        if (!takeable(t.props)) continue;
        if (!(t.height > 0) || t.value.empty()) {
            ++out.skipped["empty text"];
            continue;
        }
        // Строки MTEXT — отдельные строки с шагом 5/3 высоты (межстрочный интервал MTEXT по умолчанию).
        std::vector<std::string> lines;
        {
            std::string cur;
            for (char c : t.value) {
                if (c == '\n') {
                    lines.push_back(cur);
                    cur.clear();
                } else if (static_cast<unsigned char>(c) >= 0x20 && c != 0x7F) {
                    cur += c;
                }
            }
            lines.push_back(cur);
        }
        HAlign ha = HAlign::Left;
        VAlign va = VAlign::Baseline;
        dxf::Point2D at = t.insertion;
        if (t.multiline) {
            const int col = (t.attachment - 1) % 3, row = (t.attachment - 1) / 3;
            ha = col == 0 ? HAlign::Left : col == 1 ? HAlign::Center : HAlign::Right;
            va = row == 0 ? VAlign::Top : row == 1 ? VAlign::Middle : VAlign::Baseline;
        } else if (t.alignment && (t.h_justify != 0 || t.v_justify != 0)) {
            at = *t.alignment;
            ha = t.h_justify == 2 ? HAlign::Right : (t.h_justify == 1 || t.h_justify == 4) ? HAlign::Center : HAlign::Left;
            va = t.v_justify == 3 ? VAlign::Top : (t.v_justify == 2 || t.h_justify == 4) ? VAlign::Middle : VAlign::Baseline;
        }
        const double h = t.height * k;
        const double step = h * 5.0 / 3.0;
        const double rot = t.rotation_deg * std::numbers::pi / 180.0;
        const Point2 down{std::sin(rot), -std::cos(rot)};  // перпендикуляр к строке, вниз
        // Сдвиг первой строки: верх — от точки вставки вниз, середина — блок по центру, низ — вверх.
        const double total = step * double(lines.size() - 1);
        const double first = va == VAlign::Top ? 0.0 : va == VAlign::Middle ? -total / 2.0 : -total;
        const Point2 base = P(at);
        bool any = false;
        for (std::size_t i = 0; i < lines.size(); ++i) {
            if (lines[i].find_first_not_of(' ') == std::string::npos) continue;
            const double off = first + step * double(i);
            Text g;
            g.position = {base.x + down.x * off, base.y + down.y * off};
            g.utf8 = lines[i];
            g.height = h;
            g.rotationDeg = t.rotation_deg;
            g.slanted = std::fabs(t.oblique_deg) > 1e-9;
            g.widthFactor = std::clamp(t.width_factor, 0.5, 1.0);
            g.hAlign = ha;
            g.vAlign = va;
            Entity e;
            e.geometry = std::move(g);
            e.layer = t.props.layer;
            e.lineType = LineType::SolidThin;
            out.item.entities.push_back(std::move(e));
            any = true;
        }
        if (any) ++out.counts["TEXT"];
        else ++out.skipped["empty text"];
    }
    if (out.item.entities.empty()) return invalidInput("underlay: the DXF file has no entities to take");
    out.item.id = options.id;
    out.item.source = options.source;
    out.bounds = underlayBounds(out.item);
    return out;
}

std::optional<Rect> underlayBounds(const UnderlayItem& item) {
    Box box;
    for (const Entity& e : item.entities) {
        std::visit(
            [&](const auto& g) {
                using T = std::decay_t<decltype(g)>;
                if constexpr (std::is_same_v<T, LineSeg>) {
                    box.add(g.a);
                    box.add(g.b);
                } else if constexpr (std::is_same_v<T, Arc>) {
                    addArc(box, g.center, g.radius, g.startDeg, g.endDeg);
                } else if constexpr (std::is_same_v<T, Circle>) {
                    box.add({g.center.x - g.radius, g.center.y - g.radius});
                    box.add({g.center.x + g.radius, g.center.y + g.radius});
                } else if constexpr (std::is_same_v<T, Polyline>) {
                    for (const Point2& p : g.points) box.add(p);
                } else if constexpr (std::is_same_v<T, Text>) {
                    box.add(g.position);
                }
            },
            e.geometry);
    }
    if (box.empty()) return std::nullopt;
    return Rect{box.x0, box.y0, box.x1, box.y1};
}

Point2 centeredUnderlayPosition(const Rect& bounds, double scale, const Rect& area) {
    return {(area.x0 + area.x1) / 2.0 - scale * (bounds.x0 + bounds.x1) / 2.0,
            (area.y0 + area.y1) / 2.0 - scale * (bounds.y0 + bounds.y1) / 2.0};
}

Status addUnderlay(Drawing& d, const UnderlayItem& item, const TextMetrics* metrics) {
    if (!(std::isfinite(item.scale) && item.scale > 0)) return Error{ErrorCode::InvalidInput, "underlay '" + item.id + "': scale must be positive"};
    if (!d.findLayer(kUnderlayLayer))
        if (auto st = d.addLayer({kUnderlayLayer, 8}); !st) return st;
    const double s = item.scale;
    auto map = [&](Point2 p) { return Point2{item.position.x + s * p.x, item.position.y + s * p.y}; };
    for (const Entity& src : item.entities) {
        Entity e;
        e.layer = kUnderlayLayer;
        e.lineType = src.lineType == LineType::SolidThick || src.lineType == LineType::Open || src.lineType == LineType::DashDotThick
                         ? LineType::SolidThin
                         : src.lineType;
        bool skip = false;
        std::visit(
            [&](const auto& g) {
                using T = std::decay_t<decltype(g)>;
                if constexpr (std::is_same_v<T, LineSeg>) {
                    e.geometry = LineSeg{map(g.a), map(g.b)};
                } else if constexpr (std::is_same_v<T, Arc>) {
                    e.geometry = Arc{map(g.center), s * g.radius, g.startDeg, g.endDeg};
                } else if constexpr (std::is_same_v<T, Circle>) {
                    e.geometry = Circle{map(g.center), s * g.radius};
                } else if constexpr (std::is_same_v<T, Polyline>) {
                    Polyline q;
                    q.closed = g.closed;
                    for (const Point2& p : g.points) q.points.push_back(map(p));
                    e.geometry = std::move(q);
                } else if constexpr (std::is_same_v<T, Text>) {
                    Text q = g;
                    q.position = map(g.position);
                    q.height = gostHeight(s * g.height);
                    if (metrics) {
                        auto cps = decodeUtf8(g.utf8);
                        if (!cps) {
                            skip = true;
                            return;
                        }
                        std::u32string fixed = cps.value();
                        for (char32_t& c : fixed)
                            if (c != U' ' && !metrics->hasGlyph(c)) c = U'?';
                        q.utf8 = encodeUtf8(fixed);
                    }
                    e.geometry = std::move(q);
                } else {
                    skip = true;
                }
            },
            src.geometry);
        if (skip) continue;
        if (auto st = d.add(std::move(e)); !st)
            return Error{st.error().code, "underlay '" + item.id + "': " + st.error().message};
    }
    return okStatus();
}

}  // namespace bendcore::drawing_v2::document
