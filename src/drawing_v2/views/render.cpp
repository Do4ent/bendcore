// Вывод видов в модель чертежа: типы линий ГОСТ 2.303-68, штриховка ГОСТ 2.306-68,
// осевые и центровые линии, обозначения разрезов и выносных элементов ГОСТ 2.305-2008.

#include <bendcore/drawing_v2/view_sheet.hpp>

#include <algorithm>
#include <map>
#include <cmath>
#include <numbers>

namespace bendcore::drawing_v2::views {

namespace {

Status addEntity(Drawing& d, Geometry g, const std::string& layer, LineType t) {
    return d.add(Entity{std::move(g), layer, t});
}

Point2 add(Point2 a, Point2 b) { return {a.x + b.x, a.y + b.y}; }
Point2 mul(double k, Point2 a) { return {k * a.x, k * a.y}; }

double polygonArea(const std::vector<Point2>& p) {
    double s = 0;
    for (std::size_t i = 0; i < p.size(); ++i) {
        const Point2& a = p[i];
        const Point2& b = p[(i + 1) % p.size()];
        s += a.x * b.y - b.x * a.y;
    }
    return 0.5 * s;
}

}  // namespace

Status ensureViewLayers(Drawing& drawing, const RenderOptions& o) {
    const std::pair<const std::string*, int> layers[] = {
        {&o.visibleLayer, 7}, {&o.hiddenLayer, 1}, {&o.thinLayer, 3},
        {&o.centerLayer, 4},  {&o.hatchLayer, 8},  {&o.symbolLayer, 2}};
    for (const auto& [name, color] : layers) {
        if (drawing.findLayer(*name)) continue;
        Status st = drawing.addLayer(Layer{*name, color});
        if (!st) return st;
    }
    return okStatus();
}

Status renderView(Drawing& drawing, const SheetView& view, const RenderOptions& o) {
    Status st = ensureViewLayers(drawing, o);
    if (!st) return st;
    if (!(view.scale > 0) || !std::isfinite(view.scale))
        return Status::failure(ErrorCode::InvalidInput, "render view: scale must be positive");
    const double minLen = 1e-6;
    for (const ViewEdge& e : view.view.edges) {
        LineType type = o.thinOutline ? LineType::SolidThin : LineType::SolidThick;
        std::string layer = o.thinOutline ? o.thinLayer : o.visibleLayer;
        if (e.visibility == Visibility::Hidden) {
            if (!o.hidden) continue;
            type = LineType::Dashed;
            layer = o.hiddenLayer;
        } else if (e.cls == EdgeClass::Smooth) {
            if (!o.smooth) continue;
            type = LineType::SolidThin;
            layer = o.thinLayer;
        }
        Geometry g;
        if (auto* l = std::get_if<LineSeg>(&e.curve)) {
            const Point2 a = view.toSheet(l->a), b = view.toSheet(l->b);
            if (std::hypot(b.x - a.x, b.y - a.y) < minLen) continue;
            g = LineSeg{a, b};
        } else if (auto* a = std::get_if<Arc>(&e.curve)) {
            if (a->radius * view.scale < minLen) continue;
            g = Arc{view.toSheet(a->center), a->radius * view.scale, a->startDeg, a->endDeg};
        } else if (auto* c = std::get_if<Circle>(&e.curve)) {
            if (c->radius * view.scale < minLen) continue;
            g = Circle{view.toSheet(c->center), c->radius * view.scale};
        } else {
            const auto& p = std::get<Polyline>(e.curve);
            Polyline q;
            q.closed = p.closed;
            for (const Point2& pt : p.points) q.points.push_back(view.toSheet(pt));
            if (q.points.size() < 2 || (q.closed && q.points.size() < 3)) continue;
            g = std::move(q);
        }
        st = addEntity(drawing, std::move(g), layer, type);
        if (!st) return st;
    }
    return okStatus();
}

double gostHatchSpacing(double sheetAreaMm2) {
    if (!(sheetAreaMm2 > 0)) return 1.0;
    const double s = std::round(std::sqrt(sheetAreaMm2) / 10.0 * 2.0) / 2.0;
    return std::clamp(s, 1.0, 10.0);
}

namespace {

double pointSegmentDistance(Point2 p, Point2 a, Point2 b) {
    const double dx = b.x - a.x, dy = b.y - a.y;
    const double l2 = dx * dx + dy * dy;
    double t = l2 > 0 ? ((p.x - a.x) * dx + (p.y - a.y) * dy) / l2 : 0.0;
    t = std::clamp(t, 0.0, 1.0);
    return std::hypot(p.x - (a.x + t * dx), p.y - (a.y + t * dy));
}

// Контуры двух областей касаются: вершина одной лежит на звене другой (допуск tol).
bool regionsTouch(const std::vector<std::vector<Point2>>& A, const std::vector<std::vector<Point2>>& B, double tol) {
    auto touches = [tol](const std::vector<std::vector<Point2>>& P, const std::vector<std::vector<Point2>>& Q) {
        for (const auto& lp : P)
            for (const Point2& p : lp)
                for (const auto& lq : Q)
                    for (std::size_t i = 0; i < lq.size(); ++i)
                        if (pointSegmentDistance(p, lq[i], lq[(i + 1) % lq.size()]) <= tol) return true;
        return false;
    };
    return touches(A, B) || touches(B, A);
}

HatchPattern paletteEntry(std::size_t k) {
    static constexpr double factors[] = {1.0, 0.6, 1.6, 0.4, 2.2};
    return HatchPattern{k % 2 == 0 ? 45.0 : 135.0, factors[(k / 2) % 5]};
}

}  // namespace

std::vector<HatchPattern> hatchPatterns(const SectionView& section, double tol) {
    const std::size_t n = section.regions.size();
    std::vector<int> owner(n, 0);
    for (std::size_t i = 0; i < n && i < section.regionOwner.size(); ++i) owner[i] = section.regionOwner[i];
    std::vector<int> owners(owner.begin(), owner.end());
    std::sort(owners.begin(), owners.end());
    owners.erase(std::unique(owners.begin(), owners.end()), owners.end());
    std::map<int, std::size_t> color;
    for (int o : owners) {
        std::vector<bool> used;
        for (const auto& [other, c] : color) {
            bool adjacent = false;
            for (std::size_t i = 0; i < n && !adjacent; ++i) {
                if (owner[i] != o) continue;
                for (std::size_t j = 0; j < n && !adjacent; ++j)
                    if (owner[j] == other && regionsTouch(section.regions[i], section.regions[j], tol)) adjacent = true;
            }
            if (adjacent) {
                if (used.size() <= c) used.resize(c + 1, false);
                used[c] = true;
            }
        }
        std::size_t k = 0;
        while (k < used.size() && used[k]) ++k;
        color[o] = k;
    }
    std::vector<HatchPattern> out(n);
    for (std::size_t i = 0; i < n; ++i) out[i] = paletteEntry(color[owner[i]]);
    return out;
}

Result<double> renderSectionHatch(Drawing& drawing, const SheetView& view,
                                  const SectionView& section, double spacing,
                                  const RenderOptions& o, const std::vector<HatchMaterial>& materials,
                                  const std::vector<RegionHatchOverride>& overrides, std::optional<double> blackenBelowMm) {
    Status st = ensureViewLayers(drawing, o);
    if (!st) return st.error();
    if (section.regions.empty())
        return Result<double>::failure(ErrorCode::InvalidInput, "hatch: section has no regions");
    if (spacing <= 0) {
        double area = 0;
        for (const auto& region : section.regions)
            for (const auto& loop : region) area += polygonArea(loop);
        spacing = gostHatchSpacing(std::abs(area) * view.scale * view.scale);
    }
    const std::vector<HatchPattern> patterns = hatchPatterns(section);
    for (std::size_t ri = 0; ri < section.regions.size(); ++ri) {
        const RegionHatchOverride* manual = ri < overrides.size() ? &overrides[ri] : nullptr;
        if (manual && !manual->hatched) continue;
        std::string layer = o.hatchLayer;
        if (manual && !manual->layer.empty()) {
            layer = manual->layer;
            if (!drawing.findLayer(layer)) {
                st = drawing.addLayer(Layer{layer, 8});
                if (!st) return st.error();
            }
        }
        HatchMaterial material = ri < materials.size() ? materials[ri] : HatchMaterial::Metal;
        if (manual && manual->material) material = *manual->material;
        // Металлы: 45° к линиям рамки (ГОСТ 2.306, п. 3); смежные детали — встречный наклон
        // или другой шаг (ГОСТ 2.306, п. 4). У сетки неметалла и узоров без наклона встречный
        // наклон не различим — смежная деталь получает другой шаг (×0,6).
        HatchPattern pattern = patterns[ri];
        if (material != HatchMaterial::Metal && std::abs(pattern.angleDeg - 45.0) > 1e-9 && pattern.spacingFactor == 1.0)
            pattern.spacingFactor = 0.6;
        double step = std::clamp(spacing * pattern.spacingFactor, 1.0, 10.0);
        if (ri < section.regionAngleDeg.size() && section.regionAngleDeg[ri]) pattern.angleDeg = *section.regionAngleDeg[ri];  // A1f: cutaway
        if (manual) {
            if (manual->angleDeg) pattern.angleDeg = *manual->angleDeg;
            if (manual->spacing) step = std::clamp(*manual->spacing, 1.0, 10.0);  // manual pitch: no factor of the pattern
            if (manual->shift) pattern.shiftMm = *manual->shift;
        }
        // A1b: a region with ribs or thin walls is hatched only where it is not a rib (RegionSplit); otherwise as a whole.
        std::vector<const std::vector<std::vector<Point2>>*> pieces;
        const RegionSplit* split = nullptr;
        for (const RegionSplit& sp : section.splits)
            if (sp.region == ri) split = &sp;
        if (split) {
            for (const auto& piece : split->hatched) pieces.push_back(&piece);
        } else {
            pieces.push_back(&section.regions[ri]);
        }
        for (const auto* piece : pieces) {
            std::vector<std::vector<Point2>> loops;
            for (const auto& loop : *piece) {
                std::vector<Point2> l;
                for (const Point2& p : loop) l.push_back(view.toSheet(p));
                loops.push_back(std::move(l));
            }
            if (blackenBelowMm && thinnestWidth(loops) < *blackenBelowMm) {
                // A narrow section is filled instead of hatched (format v9).
                auto parts = convexParts(loops);
                if (!parts) return parts.error();
                for (std::vector<Point2>& part : parts.value()) {
                    st = addEntity(drawing, SolidFill{std::move(part)}, layer, LineType::SolidThin);
                    if (!st) return st.error();
                }
                continue;
            }
            auto g = materialHatchGeometry(loops, material, pattern, step);
            if (!g) return g.error();
            for (Hatch& h : g.value().hatches) {
                st = addEntity(drawing, std::move(h), layer, LineType::SolidThin);
                if (!st) return st.error();
            }
            for (const LineSeg& l : g.value().lines) {
                st = addEntity(drawing, l, layer, LineType::SolidThin);
                if (!st) return st.error();
            }
            for (Polyline& p : g.value().polylines) {
                st = addEntity(drawing, std::move(p), layer, LineType::SolidThin);
                if (!st) return st.error();
            }
            for (const Circle& c : g.value().dots) {
                st = addEntity(drawing, c, layer, LineType::SolidThin);
                if (!st) return st.error();
            }
        }
    }
    return spacing;
}

Result<Polyline> makeWavyPath(const std::vector<Point2>& path, double amplitude, double wavelength) {
    using R = Result<Polyline>;
    if (path.size() < 2) return R::failure(ErrorCode::InvalidInput, "wavy line: the path needs at least two points");
    if (!(amplitude > 0) || !(wavelength > 0) || !std::isfinite(amplitude) || !std::isfinite(wavelength))
        return R::failure(ErrorCode::InvalidInput, "wavy line: amplitude and wavelength must be positive");
    std::vector<Point2> p;
    for (const Point2& q : path) {
        if (!std::isfinite(q.x) || !std::isfinite(q.y)) return R::failure(ErrorCode::InvalidInput, "wavy line: point is not finite");
        if (!p.empty() && std::hypot(q.x - p.back().x, q.y - p.back().y) < 1e-9) continue;
        p.push_back(q);
    }
    if (p.size() < 2) return R::failure(ErrorCode::InvalidInput, "wavy line: the path has zero length");
    std::vector<double> cum{0.0};
    for (std::size_t i = 1; i < p.size(); ++i) cum.push_back(cum.back() + std::hypot(p[i].x - p[i - 1].x, p[i].y - p[i - 1].y));
    const double S = cum.back();
    const bool closed = p.size() > 2 && std::hypot(p.front().x - p.back().x, p.front().y - p.back().y) < 1e-6 * std::max(1.0, S);
    int halves = std::max(1, int(std::lround(2.0 * S / wavelength)));
    if (closed) halves = std::max(2, 2 * int(std::lround(S / wavelength)));
    const double step = std::min(wavelength, 2.0 * S / halves) / 32.0;
    auto tangent = [&](std::size_t i) {  // направление звена i → i+1
        const double dx = p[i + 1].x - p[i].x, dy = p[i + 1].y - p[i].y, l = std::hypot(dx, dy);
        return Point2{dx / l, dy / l};
    };
    Polyline out;
    for (std::size_t i = 0; i + 1 < p.size(); ++i) {
        const Point2 t = tangent(i);
        const double len = cum[i + 1] - cum[i];
        const int n = std::max(1, int(std::ceil(len / step)));
        for (int k = 0; k <= n; ++k) {
            if (k == 0 && i > 0) continue;  // вершина — уже добавлена концом предыдущего звена
            const double u = double(k) / n;
            const double s = cum[i] + u * len;
            Point2 nrm{-t.y, t.x};
            // В вершине — нормаль биссектрисы соседних звеньев.
            if (k == n && i + 2 < p.size()) {
                const Point2 t2 = tangent(i + 1);
                const double bx = -(t.y + t2.y), by = t.x + t2.x, bl = std::hypot(bx, by);
                if (bl > 1e-9) nrm = {bx / bl, by / bl};
            }
            const double off = amplitude * std::sin(std::numbers::pi * halves * s / S);
            out.points.push_back({p[i].x + u * (p[i + 1].x - p[i].x) + off * nrm.x,
                                  p[i].y + u * (p[i + 1].y - p[i].y) + off * nrm.y});
        }
    }
    return out;
}

Result<Polyline> makeZigzagPath(const std::vector<Point2>& path, double pitch, double zigHeight, double zigWidth) {
    using R = Result<Polyline>;
    if (!(pitch > 0) || !(zigHeight > 0) || !(zigWidth > 0) || !std::isfinite(pitch) || !std::isfinite(zigHeight) || !std::isfinite(zigWidth))
        return R::failure(ErrorCode::InvalidInput, "zigzag line: pitch and sizes must be positive");
    std::vector<Point2> p;
    for (const Point2& q : path) {
        if (!std::isfinite(q.x) || !std::isfinite(q.y)) return R::failure(ErrorCode::InvalidInput, "zigzag line: point is not finite");
        if (!p.empty() && std::hypot(q.x - p.back().x, q.y - p.back().y) < 1e-9) continue;
        p.push_back(q);
    }
    if (p.size() < 2) return R::failure(ErrorCode::InvalidInput, "zigzag line: the path has zero length");
    std::vector<double> cum{0.0};
    for (std::size_t i = 1; i < p.size(); ++i) cum.push_back(cum.back() + std::hypot(p[i].x - p[i - 1].x, p[i].y - p[i - 1].y));
    const double S = cum.back();
    Polyline out;
    const int count = std::max(1, int(std::floor(S / pitch + 1e-9)));
    if (S < 2.0 * zigWidth * count) {  // too short for the breaks: the plain line
        out.points = p;
        return out;
    }
    // Events along the path: (arc length, offset across the line). The vertices of the path come with offset 0, a break adds its four
    // points at c - w/2, c - w/6, c + w/6, c + w/2 (offsets 0, +h/2, -h/2, 0: the shape of makeZigzagLine); path vertices inside
    // a break are dropped.
    struct Event {
        double s, off;
    };
    std::vector<Event> ev;
    std::vector<std::pair<double, double>> spans;
    for (int k = 0; k < count; ++k) {
        const double c = S * (k + 0.5) / count;
        spans.push_back({c - zigWidth / 2.0, c + zigWidth / 2.0});
        ev.push_back({c - zigWidth / 2.0, 0.0});
        ev.push_back({c - zigWidth / 6.0, zigHeight / 2.0});
        ev.push_back({c + zigWidth / 6.0, -zigHeight / 2.0});
        ev.push_back({c + zigWidth / 2.0, 0.0});
    }
    for (std::size_t i = 0; i < p.size(); ++i) {
        bool inside = false;
        for (const auto& [lo, hi] : spans) inside = inside || (cum[i] > lo - 1e-9 && cum[i] < hi + 1e-9);
        if (!inside) ev.push_back({cum[i], 0.0});
    }
    std::stable_sort(ev.begin(), ev.end(), [](const Event& x, const Event& y) { return x.s < y.s; });
    std::size_t seg = 0;
    for (const Event& e : ev) {
        while (seg + 2 < p.size() && e.s > cum[seg + 1]) ++seg;
        const double len = cum[seg + 1] - cum[seg];
        const double u = std::clamp((e.s - cum[seg]) / len, 0.0, 1.0);
        const double tx = (p[seg + 1].x - p[seg].x) / len, ty = (p[seg + 1].y - p[seg].y) / len;
        out.points.push_back({p[seg].x + u * (p[seg + 1].x - p[seg].x) - ty * e.off, p[seg].y + u * (p[seg + 1].y - p[seg].y) + tx * e.off});
    }
    return out;
}

Status renderBreakLines(Drawing& drawing, const SheetView& view, const SectionView& section,
                        const RenderOptions& o, double amplitude, double wavelength) {
    Status st = ensureViewLayers(drawing, o);
    if (!st) return st;
    for (std::size_t li = 0; li < section.breakLines.size(); ++li) {
        const auto& line = section.breakLines[li];
        std::vector<Point2> sheet;
        for (const Point2& q : line) sheet.push_back(view.toSheet(q));
        if (li < section.breakStyles.size() && section.breakStyles[li] == BreakStyle::Zigzag) {
            auto zig = makeZigzagPath(sheet);
            if (!zig) return zig.error();
            st = addEntity(drawing, std::move(zig).value(), o.thinLayer, LineType::SolidThinZigzag);
            if (!st) return st;
            continue;
        }
        auto wavy = makeWavyPath(sheet, amplitude, wavelength);
        if (!wavy) return wavy.error();
        st = addEntity(drawing, std::move(wavy).value(), o.thinLayer, LineType::SolidWavy);
        if (!st) return st;
    }
    return okStatus();
}

namespace {

// Вылет o ∈ [2, 5] мм, при котором отрезок длиной half + o, начатый штрихом, кончается
// штрихом длиной не меньше 1 мм (ГОСТ 2.303: штрихпунктирные линии начинаются и
// оканчиваются штрихами). Ищется ближайший к preferred.
double pickOvershoot(double half, const std::vector<double>& pattern, double preferred) {
    double period = 0;
    for (double v : pattern) period += std::abs(v);
    const double dash = pattern.empty() ? 0.0 : pattern.front();
    if (period <= 0 || dash <= 0) return preferred;
    auto ok = [&](double o) {
        const double m = std::fmod(half + o, period);
        return m >= std::min(1.0, dash) && m <= dash;
    };
    preferred = std::clamp(preferred, 2.0, 5.0);
    for (int k = 0; k <= 300; ++k) {
        for (double o : {preferred + 0.01 * k, preferred - 0.01 * k})
            if (o >= 2.0 - 1e-12 && o <= 5.0 + 1e-12 && ok(o)) return o;
    }
    return preferred;
}

// Линия через центр c в направлении u длиной 2·(half + o): две половины от центра
// (пересечение штрихами) или одна сплошная тонкая.
Status centerLine(Drawing& d, Point2 c, Point2 u, double half, bool solid, const RenderOptions& o) {
    if (solid) {
        const double h = half + std::clamp(o.centerOvershoot, 2.0, 5.0);
        return addEntity(d, LineSeg{add(c, mul(-h, u)), add(c, mul(h, u))}, o.centerLayer,
                         LineType::SolidThin);
    }
    const double ov = pickOvershoot(half, d.lineTypeSpec(LineType::DashDotThin).pattern,
                                    o.centerOvershoot);
    const double h = half + ov;
    Status st = addEntity(d, LineSeg{c, add(c, mul(h, u))}, o.centerLayer, LineType::DashDotThin);
    if (!st) return st;
    return addEntity(d, LineSeg{c, add(c, mul(-h, u))}, o.centerLayer, LineType::DashDotThin);
}

}  // namespace

Status renderCenterLines(Drawing& drawing, const SheetView& view, const CenterGeometry& g,
                         const RenderOptions& o) {
    Status st = ensureViewLayers(drawing, o);
    if (!st) return st;
    for (const CenterMark& m : g.marks) {
        const Point2 c = view.toSheet(m.center);
        const double r = m.radius * view.scale;
        const bool solid = 2.0 * r < 12.0;
        if (m.radial) {
            // Элемент кругового массива: радиальная линия; вторая линия — осевая окружность.
            st = centerLine(drawing, c, *m.radial, r, solid, o);
            if (!st) return st;
            continue;
        }
        st = centerLine(drawing, c, {1, 0}, r, solid, o);
        if (!st) return st;
        st = centerLine(drawing, c, {0, 1}, r, solid, o);
        if (!st) return st;
    }
    for (const PitchCircle& pc : g.circles) {
        const double r = pc.radius * view.scale;
        if (r < 1e-6) continue;
        st = addEntity(drawing, Circle{view.toSheet(pc.center), r}, o.centerLayer,
                       2.0 * r < 12.0 ? LineType::SolidThin : LineType::DashDotThin);
        if (!st) return st;
    }
    for (const AxisLine& a : g.axes) {
        const Point2 p = view.toSheet(a.a), q = view.toSheet(a.b);
        const double len = std::hypot(q.x - p.x, q.y - p.y);
        if (len < 1e-6) continue;
        const Point2 u{(q.x - p.x) / len, (q.y - p.y) / len};
        const Point2 c{0.5 * (p.x + q.x), 0.5 * (p.y + q.y)};
        st = centerLine(drawing, c, u, 0.5 * len, 2.0 * a.radius * view.scale < 12.0, o);
        if (!st) return st;
    }
    return okStatus();
}

Status renderHalfSectionAxis(Drawing& drawing, const SheetView& view, Point2 a, Point2 b, const RenderOptions& o) {
    Status st = ensureViewLayers(drawing, o);
    if (!st) return st;
    const Point2 p = view.toSheet(a), q = view.toSheet(b);
    const double len = std::hypot(q.x - p.x, q.y - p.y);
    if (len < 1e-6) return okStatus();
    const Point2 u{(q.x - p.x) / len, (q.y - p.y) / len};
    // A chain line, never the solid line of a short centre line: it divides the two halves whatever the size of the view.
    return centerLine(drawing, {0.5 * (p.x + q.x), 0.5 * (p.y + q.y)}, u, 0.5 * len, false, o);
}

Status renderViewLabel(Drawing& drawing, const SheetView& view, const std::string& text,
                       const RenderOptions& o) {
    Status st = ensureViewLayers(drawing, o);
    if (!st) return st;
    const Box2 b = view.sheetBounds();
    if (b.empty) return Status::failure(ErrorCode::InvalidInput, "view label: empty view");
    Text t;
    t.position = {0.5 * (b.minX + b.maxX), b.maxY + 5.0};
    t.utf8 = text;
    t.height = o.letterHeight;
    t.hAlign = HAlign::Center;
    t.vAlign = VAlign::Baseline;
    return addEntity(drawing, std::move(t), o.symbolLayer, LineType::SolidThin);
}

RotationSignGeometry rotationSignGeometry(Point2 center, double h, bool ccw) {
    // Дуга 270° радиуса h/2 с разрывом справа сверху; стрелка — на конце дуги по касательной.
    RotationSignGeometry g;
    g.center = center;
    const double r = h / 2.0;
    // Одна и та же дуга 270° (Arc — против часовой стрелки от 90° через 180°, 270° к 0°), разрыв —
    // в правой верхней четверти; стрелка — на конце по направлению поворота: против часовой
    // стрелки — в точке 0° вверх, по часовой — в точке 90° вправо.
    g.arc = Arc{center, r, 90.0, 0.0};
    const double endDeg = ccw ? 0.0 : 90.0;
    const double a = endDeg * std::numbers::pi / 180.0;
    const Point2 tip{center.x + r * std::cos(a), center.y + r * std::sin(a)};
    // Касательная в конце по направлению обхода: ccw — (−sin, cos); cw — (sin, −cos).
    const Point2 t = ccw ? Point2{-std::sin(a), std::cos(a)} : Point2{std::sin(a), -std::cos(a)};
    const Point2 n{-t.y, t.x};
    const double len = h / 2.0, half = h / 8.0;
    const Point2 tipFwd = add(tip, mul(len / 2.0, t));
    const Point2 base = add(tip, mul(-len / 2.0, t));
    g.head = Polyline{{tipFwd, add(base, mul(half, n)), add(base, mul(-half, n))}, true};
    return g;
}

Result<std::optional<RotationSignGeometry>> renderAuxiliaryLabel(Drawing& drawing, const SheetView& view,
                                                                 const std::string& text, double rotationDeg,
                                                                 const TextMetrics* font, const RenderOptions& o) {
    using R = Result<std::optional<RotationSignGeometry>>;
    if (auto st = renderViewLabel(drawing, view, text, o); !st) return st.error();
    if (rotationDeg == 0.0) return R(std::optional<RotationSignGeometry>{});
    const Box2 b = view.sheetBounds();
    const double h = o.letterHeight;
    double w = 0.0;
    auto cps = decodeUtf8(text);
    if (!cps) return cps.error();
    w = font ? font->textWidthMm(cps.value(), h) : 0.7 * h * double(cps.value().size());
    // Наклон букв 75° выносит верх строки вправо на h·ctg 75°.
    const double slant = h / std::tan(75.0 * std::numbers::pi / 180.0);
    const Point2 c{0.5 * (b.minX + b.maxX) + w / 2.0 + slant + h / 2.0 + h / 2.0, b.maxY + 5.0 + h / 2.0};
    RotationSignGeometry g = rotationSignGeometry(c, h, rotationDeg > 0.0);
    if (auto st = addEntity(drawing, g.arc, o.symbolLayer, LineType::SolidThin); !st) return st.error();
    if (auto st = addEntity(drawing, g.head, o.symbolLayer, LineType::SolidThin); !st) return st.error();
    return R(std::optional<RotationSignGeometry>{g});
}

Result<ViewArrowGeometry> viewArrowGeometry(const SheetView& parent, Point2 arrow, double letterHeight) {
    using R = Result<ViewArrowGeometry>;
    const double len = std::hypot(arrow.x, arrow.y);
    if (!(len > 1e-9) || !std::isfinite(len)) return R::failure(ErrorCode::InvalidInput, "view arrow: zero direction");
    const Point2 d{arrow.x / len, arrow.y / len};
    const Box2 b = parent.sheetBounds();
    if (b.empty) return R::failure(ErrorCode::InvalidInput, "view arrow: empty parent view");
    const Point2 c{0.5 * (b.minX + b.maxX), 0.5 * (b.minY + b.maxY)};
    const double hw = 0.5 * (b.maxX - b.minX), hh = 0.5 * (b.maxY - b.minY);
    // Расстояние от центра до края габарита против направления взгляда.
    double t = 1e300;
    if (std::abs(d.x) > 1e-12) t = std::min(t, hw / std::abs(d.x));
    if (std::abs(d.y) > 1e-12) t = std::min(t, hh / std::abs(d.y));
    const double clear = 3.0, shaft = 12.0, head = 5.0, halfW = 1.25;
    ViewArrowGeometry g;
    g.direction = d;
    g.tip = add(c, mul(-(t + clear), d));
    const Point2 base = add(g.tip, mul(-head, d));
    const Point2 tail = add(g.tip, mul(-shaft, d));
    const Point2 perp{-d.y, d.x};
    g.shaft = LineSeg{tail, base};
    g.head = Polyline{{g.tip, add(base, mul(halfW, perp)), add(base, mul(-halfW, perp))}, true};
    // Буква — сбоку от середины стержня: выше стрелки (правее для вертикальной).
    Point2 side = perp;
    if (side.y < -1e-9 || (std::abs(side.y) <= 1e-9 && side.x < 0)) side = mul(-1.0, side);
    g.letterPos = add(add(g.tip, mul(-0.5 * shaft, d)), mul(halfW + 1.5 + 0.75 * letterHeight, side));
    return g;
}

Status renderViewArrow(Drawing& drawing, const ViewArrowGeometry& g, const std::string& letter, const RenderOptions& o) {
    Status st = ensureViewLayers(drawing, o);
    if (!st) return st;
    if (st = addEntity(drawing, g.shaft, o.symbolLayer, LineType::SolidThin); !st) return st;
    if (st = addEntity(drawing, g.head, o.symbolLayer, LineType::SolidThin); !st) return st;
    Text txt;
    txt.position = g.letterPos;
    txt.utf8 = letter;
    txt.height = o.letterHeight;
    txt.hAlign = HAlign::Center;
    txt.vAlign = VAlign::Middle;
    return addEntity(drawing, std::move(txt), o.symbolLayer, LineType::SolidThin);
}

Result<SectionMarkGeometry> renderCuttingPlaneMark(Drawing& drawing, const SheetView& parent,
                                                   const CuttingPlane& plane,
                                                   const std::string& letter, double strokeLen,
                                                   const RenderOptions& o) {
    using R = Result<SectionMarkGeometry>;
    if (!(strokeLen >= 8.0 && strokeLen <= 20.0))
        return R::failure(ErrorCode::InvalidInput,
                          "cutting plane mark: stroke length must be 8..20 mm (GOST 2.303)");
    Status st = ensureViewLayers(drawing, o);
    if (!st) return st.error();
    auto tr = cuttingTrace(parent.view.frame, parent.view.bounds, plane);
    if (!tr) return tr.error();
    const Point2 a = parent.toSheet(tr.value().a), b = parent.toSheet(tr.value().b);
    const double len = std::hypot(b.x - a.x, b.y - a.y);
    if (len < 1e-9) return R::failure(ErrorCode::InvalidInput, "cutting plane mark: degenerate trace");
    const Point2 t{(b.x - a.x) / len, (b.y - a.y) / len};
    const Point2 s = tr.value().sight2d;
    const Point2 perp{-s.y, s.x};

    // Параметры стрелки (ГОСТ 2.305, разд. 6): головка 5 мм, полуширина 1,25 мм, стержень 12 мм;
    // стрелка — на 2,5 мм от внешнего конца штриха; штрих — на 1 мм вне габарита изображения.
    const double clear = 1.0, fromEnd = 2.5, shaft = 12.0, head = 5.0, halfW = 1.25;
    SectionMarkGeometry g;
    const Point2 ends[2] = {a, b};
    const Point2 outward[2] = {mul(-1, t), t};
    for (int i = 0; i < 2; ++i) {
        const Point2 inner = add(ends[i], mul(clear, outward[i]));
        const Point2 outer = add(inner, mul(strokeLen, outward[i]));
        g.strokes[i] = LineSeg{inner, outer};
        const Point2 tip = add(outer, mul(-fromEnd, outward[i]));
        const Point2 tail = add(tip, mul(-shaft, s));
        const Point2 base = add(tip, mul(-head, s));
        g.arrowShafts[i] = LineSeg{tail, base};
        g.arrowHeads[i] = Polyline{{tip, add(base, mul(halfW, perp)), add(base, mul(-halfW, perp))}, true};
        g.letterPos[i] = add(add(tip, mul(-0.5 * shaft, s)), mul(fromEnd + 0.5 * o.letterHeight, outward[i]));
        st = addEntity(drawing, g.strokes[i], o.symbolLayer, LineType::Open);
        if (!st) return st.error();
        st = addEntity(drawing, g.arrowShafts[i], o.symbolLayer, LineType::SolidThin);
        if (!st) return st.error();
        st = addEntity(drawing, g.arrowHeads[i], o.symbolLayer, LineType::SolidThin);
        if (!st) return st.error();
        Text txt;
        txt.position = g.letterPos[i];
        txt.utf8 = letter;
        txt.height = o.letterHeight;
        txt.hAlign = HAlign::Center;
        txt.vAlign = VAlign::Middle;
        st = addEntity(drawing, std::move(txt), o.symbolLayer, LineType::SolidThin);
        if (!st) return st.error();
    }
    return g;
}

Result<int> renderSteppedPlaneMark(Drawing& drawing, const SheetView& parent,
                                   const std::vector<CuttingPlane>& planes, const std::string& letter,
                                   double strokeLen, const RenderOptions& o) {
    using R = Result<int>;
    if (planes.size() < 2) return R::failure(ErrorCode::InvalidInput, "stepped plane mark: needs at least two planes");
    if (!(strokeLen >= 8.0 && strokeLen <= 20.0))
        return R::failure(ErrorCode::InvalidInput, "stepped plane mark: stroke length must be 8..20 mm (GOST 2.303)");
    // Следы плоскостей на листе и их порядок вдоль следа.
    struct Tr {
        Point2 a, b, p;  // концы следа и проекция точки плоскости (лист)
        double tau;
    };
    std::vector<Tr> tr;
    Point2 t{0, 0};
    for (const CuttingPlane& pl : planes) {
        auto c = cuttingTrace(parent.view.frame, parent.view.bounds, pl);
        if (!c) return c.error();
        Tr x{parent.toSheet(c.value().a), parent.toSheet(c.value().b), parent.toSheet(parent.view.frame.project(pl.point)), 0};
        const double len = std::hypot(x.b.x - x.a.x, x.b.y - x.a.y);
        if (len < 1e-9) return R::failure(ErrorCode::InvalidInput, "stepped plane mark: degenerate trace");
        t = {(x.b.x - x.a.x) / len, (x.b.y - x.a.y) / len};
        tr.push_back(x);
    }
    for (Tr& x : tr) x.tau = x.p.x * t.x + x.p.y * t.y;
    std::sort(tr.begin(), tr.end(), [](const Tr& u, const Tr& v) { return u.tau < v.tau; });
    // Концы — как обозначение крайних плоскостей (штрих, стрелка и буква только у своего конца).
    int strokes = 0;
    Status st = ensureViewLayers(drawing, o);
    if (!st) return st.error();
    for (int end = 0; end < 2; ++end) {
        const Tr& x = end == 0 ? tr.front() : tr.back();
        // Плоскость крайнего следа.
        CuttingPlane pl = planes.front();
        for (const CuttingPlane& c : planes) {
            const Point2 q = parent.toSheet(parent.view.frame.project(c.point));
            if (std::hypot(q.x - x.p.x, q.y - x.p.y) < 1e-9) pl = c;
        }
        Drawing tmp = drawing;
        auto mk = renderCuttingPlaneMark(tmp, parent, pl, letter, strokeLen, o);
        if (!mk) return mk.error();
        // Из обозначения крайней плоскости берётся конец со своей стороны: i = 0 — у начала следа.
        const SectionMarkGeometry& m = mk.value();
        const int i = end == 0 ? 0 : 1;
        if (auto s1 = addEntity(drawing, m.strokes[i], o.symbolLayer, LineType::Open); !s1) return s1.error();
        if (auto s1 = addEntity(drawing, m.arrowShafts[i], o.symbolLayer, LineType::SolidThin); !s1) return s1.error();
        if (auto s1 = addEntity(drawing, m.arrowHeads[i], o.symbolLayer, LineType::SolidThin); !s1) return s1.error();
        Text txt;
        txt.position = m.letterPos[i];
        txt.utf8 = letter;
        txt.height = o.letterHeight;
        txt.hAlign = HAlign::Center;
        txt.vAlign = VAlign::Middle;
        if (auto s1 = addEntity(drawing, std::move(txt), o.symbolLayer, LineType::SolidThin); !s1) return s1.error();
        ++strokes;
    }
    // Перегибы.
    auto onTrace = [&](const Tr& x, double tau) {
        const double ta = x.a.x * t.x + x.a.y * t.y;
        return add(x.a, mul(tau - ta, t));
    };
    for (std::size_t k = 0; k + 1 < tr.size(); ++k) {
        const double m = 0.5 * (tr[k].tau + tr[k + 1].tau);
        const Point2 c1 = onTrace(tr[k], m), c2 = onTrace(tr[k + 1], m);
        std::vector<LineSeg> segs = {LineSeg{add(c1, mul(-strokeLen, t)), c1}, LineSeg{c2, add(c2, mul(strokeLen, t))}};
        const double lc = std::hypot(c2.x - c1.x, c2.y - c1.y);
        if (lc > 1e-9) {
            const Point2 u{(c2.x - c1.x) / lc, (c2.y - c1.y) / lc};
            if (lc >= 8.0 && lc <= 20.0) {
                segs.push_back({c1, c2});
            } else if (lc > 20.0) {
                segs.push_back({c1, add(c1, mul(strokeLen, u))});
                segs.push_back({add(c2, mul(-strokeLen, u)), c2});
            } else {
                const Point2 mid = mul(0.5, add(c1, c2));
                segs.push_back({add(mid, mul(-4.0, u)), add(mid, mul(4.0, u))});
            }
        }
        for (const LineSeg& sg : segs) {
            if (auto s1 = addEntity(drawing, sg, o.symbolLayer, LineType::Open); !s1) return s1.error();
            ++strokes;
        }
    }
    return strokes;
}

Status renderDetailMark(Drawing& drawing, const SheetView& parent, Point2 center, double radius,
                        const std::string& letter, const RenderOptions& o) {
    if (!(radius > 0)) return Status::failure(ErrorCode::InvalidInput, "detail mark: radius <= 0");
    Status st = ensureViewLayers(drawing, o);
    if (!st) return st;
    const Point2 c = parent.toSheet(center);
    const double r = radius * parent.scale;
    st = addEntity(drawing, Circle{c, r}, o.thinLayer, LineType::SolidThin);
    if (!st) return st;
    // Линия-выноска от окружности под 45° и полка длиной 2·h буквы.
    const double k = std::sqrt(0.5);
    const Point2 p0{c.x + r * k, c.y + r * k};
    const Point2 p1{p0.x + 8.0 * k, p0.y + 8.0 * k};
    const Point2 p2{p1.x + 2.0 * o.letterHeight, p1.y};
    st = addEntity(drawing, LineSeg{p0, p1}, o.thinLayer, LineType::SolidThin);
    if (!st) return st;
    st = addEntity(drawing, LineSeg{p1, p2}, o.thinLayer, LineType::SolidThin);
    if (!st) return st;
    Text t;
    t.position = {0.5 * (p1.x + p2.x), p1.y + 1.0};
    t.utf8 = letter;
    t.height = o.letterHeight;
    t.hAlign = HAlign::Center;
    return addEntity(drawing, std::move(t), o.symbolLayer, LineType::SolidThin);
}

Status renderDetailBoundary(Drawing& drawing, const SheetView& detail, Point2 center,
                            double radius, const RenderOptions& o) {
    if (!(radius > 0)) return Status::failure(ErrorCode::InvalidInput, "detail boundary: radius <= 0");
    Status st = ensureViewLayers(drawing, o);
    if (!st) return st;
    return addEntity(drawing, Circle{detail.toSheet(center), radius * detail.scale}, o.thinLayer,
                     LineType::SolidThin);
}

}  // namespace bendcore::drawing_v2::views
