// Broken and cropped views (docs/drawing/VIEWS.md, "Breaks" and "Cropped view").
//
// The picture of a view is drawn with the linear transform and then cut: to the crop contour, then to the strips of the breaks,
// with the parts beyond a break moved together. This keeps every renderer of the view unchanged, and a view without breaks and
// without a contour is not touched at all.

#include "views_internal.hpp"

#include <bendcore/drawing_v2/view_sheet.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace bendcore::drawing_v2::views {

namespace {

constexpr double kEps = 1e-7;
constexpr double kFar = 1e6;  // mm of the sheet: "no limit" of a cell of the broken picture

using Loops = std::vector<std::vector<Point2>>;

Error invalid(std::string m) { return Error{ErrorCode::InvalidInput, std::move(m)}; }

double cross2(Point2 a, Point2 b) { return a.x * b.y - a.y * b.x; }
Point2 sub(Point2 a, Point2 b) { return {a.x - b.x, a.y - b.y}; }
Point2 lerp(Point2 a, Point2 b, double t) { return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t}; }
double dist(Point2 a, Point2 b) { return std::hypot(b.x - a.x, b.y - a.y); }

double segmentPointDistance(Point2 p, Point2 a, Point2 b) {
    const Point2 d = sub(b, a);
    const double l2 = d.x * d.x + d.y * d.y;
    const double t = l2 > 0 ? std::clamp(((p.x - a.x) * d.x + (p.y - a.y) * d.y) / l2, 0.0, 1.0) : 0.0;
    return dist(p, lerp(a, b, t));
}

// Even-odd rule over all loops.
bool insideLoops(Point2 p, const Loops& loops) {
    bool in = false;
    for (const auto& loop : loops)
        for (std::size_t i = 0, j = loop.size() - 1; i < loop.size(); j = i++) {
            const Point2 a = loop[j], b = loop[i];
            if ((b.y > p.y) != (a.y > p.y) && p.x < (a.x - b.x) * (p.y - b.y) / (a.y - b.y) + b.x) in = !in;
        }
    return in;
}

bool insideOrOn(Point2 p, const std::vector<Point2>& poly) {
    for (std::size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++)
        if (segmentPointDistance(p, poly[j], poly[i]) < 1e-6) return true;
    return insideLoops(p, {poly});
}

// Parameters of [a, b] where it meets the segment [c, d] (both ends of an overlap for collinear segments).
void cutParameters(Point2 a, Point2 b, Point2 c, Point2 d, std::vector<double>& out) {
    const Point2 r = sub(b, a), s = sub(d, c), ac = sub(c, a);
    const double den = cross2(r, s), len = std::hypot(r.x, r.y);
    if (len < 1e-12) return;
    if (std::abs(den) > 1e-12 * len * std::max(1.0, std::hypot(s.x, s.y))) {
        const double t = cross2(ac, s) / den, u = cross2(ac, r) / den;
        if (t > 0 && t < 1 && u >= -1e-9 && u <= 1 + 1e-9) out.push_back(t);
        return;
    }
    if (std::abs(cross2(ac, r)) / len > 1e-7) return;  // parallel apart
    for (const Point2& p : {c, d}) {
        const Point2 ap = sub(p, a);
        const double t = (ap.x * r.x + ap.y * r.y) / (len * len);
        if (t > 0 && t < 1) out.push_back(t);
    }
}

// Pieces of [a, b] inside the polygon (its boundary counts).
std::vector<std::pair<Point2, Point2>> clipSegment(Point2 a, Point2 b, const std::vector<Point2>& poly) {
    std::vector<double> ts{0.0, 1.0};
    for (std::size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) cutParameters(a, b, poly[j], poly[i], ts);
    std::sort(ts.begin(), ts.end());
    std::vector<std::pair<Point2, Point2>> out;
    bool open = false;
    double from = 0.0, to = 0.0;
    auto flush = [&]() {
        if (open && (to - from) * dist(a, b) > kEps) out.emplace_back(lerp(a, b, from), lerp(a, b, to));
        open = false;
    };
    for (std::size_t i = 0; i + 1 < ts.size(); ++i) {
        if (ts[i + 1] - ts[i] < 1e-12) continue;
        if (insideOrOn(lerp(a, b, 0.5 * (ts[i] + ts[i + 1])), poly)) {
            if (!open) from = ts[i];
            open = true;
            to = ts[i + 1];
        } else {
            flush();
        }
    }
    flush();
    return out;
}

double loopArea(const std::vector<Point2>& p) {
    double a = 0.0;
    for (std::size_t i = 0, j = p.size() - 1; i < p.size(); j = i++) a += cross2(p[j], p[i]);
    return 0.5 * a;
}

// Runs of a polyline inside the polygon.
std::vector<std::vector<Point2>> clipPolyline(const Polyline& line, const std::vector<Point2>& poly) {
    std::vector<Point2> pts = line.points;
    if (line.closed && !pts.empty()) pts.push_back(pts.front());
    std::vector<std::vector<Point2>> runs;
    for (std::size_t i = 0; i + 1 < pts.size(); ++i)
        for (const auto& [a, b] : clipSegment(pts[i], pts[i + 1], poly)) {
            if (!runs.empty() && dist(runs.back().back(), a) < 1e-6)
                runs.back().push_back(b);
            else
                runs.push_back({a, b});
        }
    // A closed line that was cut once: the run through the first point is one.
    if (line.closed && runs.size() > 1 && dist(runs.back().back(), runs.front().front()) < 1e-6) {
        runs.back().insert(runs.back().end(), runs.front().begin() + 1, runs.front().end());
        runs.erase(runs.begin());
    }
    return runs;
}

double norm360(double a) {
    a = std::fmod(a, 360.0);
    return a < 0 ? a + 360.0 : a;
}

// Parts of the arc (center, r) from startDeg counterclockwise over sweepDeg that lie inside the polygon.
std::vector<Geometry> clipArc(Point2 center, double radius, double startDeg, double sweepDeg, const std::vector<Point2>& poly) {
    std::vector<double> at;  // degrees after startDeg
    for (std::size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        const Point2 a = poly[j], d = sub(poly[i], a), f = sub(a, center);
        const double A = d.x * d.x + d.y * d.y, B = 2.0 * (f.x * d.x + f.y * d.y), C = f.x * f.x + f.y * f.y - radius * radius;
        const double disc = B * B - 4.0 * A * C;
        if (A <= 0 || disc <= 0) continue;
        for (const double t : {(-B - std::sqrt(disc)) / (2.0 * A), (-B + std::sqrt(disc)) / (2.0 * A)}) {
            if (t < -1e-9 || t > 1 + 1e-9) continue;
            const Point2 p = lerp(a, poly[i], t);
            const double deg = norm360(std::atan2(p.y - center.y, p.x - center.x) * 180.0 / std::numbers::pi - startDeg);
            if (deg > 1e-7 && deg < sweepDeg - 1e-7) at.push_back(deg);
        }
    }
    std::sort(at.begin(), at.end());
    at.erase(std::unique(at.begin(), at.end(), [](double a, double b) { return b - a < 1e-7; }), at.end());
    const bool full = sweepDeg >= 360.0 - 1e-9;
    auto pointAt = [&](double deg) {
        const double a = (startDeg + deg) * std::numbers::pi / 180.0;
        return Point2{center.x + radius * std::cos(a), center.y + radius * std::sin(a)};
    };
    std::vector<std::pair<double, double>> spans;
    if (full && !at.empty()) {
        for (std::size_t i = 0; i < at.size(); ++i) spans.emplace_back(at[i], i + 1 < at.size() ? at[i + 1] : at[0] + 360.0);
    } else {
        double prev = 0.0;
        for (double d : at) {
            spans.emplace_back(prev, d);
            prev = d;
        }
        spans.emplace_back(prev, sweepDeg);
    }
    std::vector<std::pair<double, double>> kept;
    for (const auto& [a, b] : spans) {
        if (!insideOrOn(pointAt(0.5 * (a + b)), poly)) continue;
        if (!kept.empty() && std::abs(kept.back().second - a) < 1e-7)
            kept.back().second = b;
        else
            kept.emplace_back(a, b);
    }
    // The first and the last piece of a circle meet at the start.
    if (full && kept.size() > 1 && std::abs(kept.back().second - (kept.front().first + 360.0)) < 1e-7) {
        kept.back().second = kept.front().second + 360.0;
        kept.erase(kept.begin());
    }
    std::vector<Geometry> out;
    for (const auto& [a, b] : kept) {
        if (full && b - a >= 360.0 - 1e-7)
            out.emplace_back(Circle{center, radius});
        else
            out.emplace_back(Arc{center, radius, norm360(startDeg + a), norm360(startDeg + b)});
    }
    return out;
}

bool arcSweep(const Geometry& g, Point2& center, double& radius, double& start, double& sweep) {
    if (const auto* c = std::get_if<Circle>(&g)) {
        center = c->center;
        radius = c->radius;
        start = 0.0;
        sweep = 360.0;
        return true;
    }
    if (const auto* a = std::get_if<Arc>(&g)) {
        center = a->center;
        radius = a->radius;
        start = a->startDeg;
        sweep = norm360(a->endDeg - a->startDeg);
        if (sweep <= 0) sweep = 360.0;
        return true;
    }
    return false;
}

// Parts of a primitive inside the polygon.
Result<std::vector<Geometry>> clipGeometry(const Geometry& g, const std::vector<Point2>& poly) {
    std::vector<Geometry> out;
    Point2 center;
    double radius = 0, start = 0, sweep = 0;
    if (const auto* l = std::get_if<LineSeg>(&g)) {
        for (const auto& [a, b] : clipSegment(l->a, l->b, poly)) out.emplace_back(LineSeg{a, b});
    } else if (arcSweep(g, center, radius, start, sweep)) {
        return clipArc(center, radius, start, sweep, poly);
    } else if (const auto* p = std::get_if<Polyline>(&g)) {
        bool whole = true;
        for (const Point2& q : p->points) whole = whole && insideOrOn(q, poly);
        auto runs = clipPolyline(*p, poly);
        double kept = 0.0, total = 0.0;
        for (const auto& r : runs)
            for (std::size_t i = 0; i + 1 < r.size(); ++i) kept += dist(r[i], r[i + 1]);
        for (std::size_t i = 0; i + 1 < p->points.size(); ++i) total += dist(p->points[i], p->points[i + 1]);
        if (p->closed && p->points.size() > 2) total += dist(p->points.back(), p->points.front());
        if (whole && std::abs(kept - total) < 1e-6) {
            out.emplace_back(*p);
        } else {
            for (auto& r : runs) out.emplace_back(Polyline{std::move(r), false});
        }
    } else if (const auto* h = std::get_if<Hatch>(&g)) {
        Hatch cut = *h;
        cut.loops = clipLoops(h->loops, poly);
        if (!cut.loops.empty()) out.emplace_back(std::move(cut));
    } else if (const auto* s = std::get_if<SolidFill>(&g)) {
        Loops loops = clipLoops({s->points}, poly);
        if (!loops.empty()) {
            auto parts = convexParts(loops);
            if (!parts) return parts.error();
            for (std::vector<Point2>& part : parts.value()) out.emplace_back(SolidFill{std::move(part)});
        }
    } else if (const auto* t = std::get_if<Text>(&g)) {
        if (insideOrOn(t->position, poly)) out.emplace_back(*t);
    }
    return out;
}

void translate(Geometry& g, double dx, double dy) {
    auto move = [&](Point2& p) {
        p.x += dx;
        p.y += dy;
    };
    std::visit(
        [&](auto& x) {
            using T = std::decay_t<decltype(x)>;
            if constexpr (std::is_same_v<T, LineSeg>) {
                move(x.a);
                move(x.b);
            } else if constexpr (std::is_same_v<T, Arc> || std::is_same_v<T, Circle>) {
                move(x.center);
            } else if constexpr (std::is_same_v<T, Polyline> || std::is_same_v<T, SolidFill>) {
                for (Point2& p : x.points) move(p);
            } else if constexpr (std::is_same_v<T, Text>) {
                move(x.position);
            } else {
                for (auto& loop : x.loops)
                    for (Point2& p : loop) move(p);
            }
        },
        g);
}

// A kept band of one axis in the linear picture, and its shift.
struct Band {
    double lo, hi, shift;
};

std::vector<Band> bands(const SheetView& v, BreakAxis axis) {
    std::vector<ViewBreak> sorted;
    for (const ViewBreak& b : v.breaks)
        if (b.axis == axis) sorted.push_back(b);
    std::sort(sorted.begin(), sorted.end(), [](const ViewBreak& a, const ViewBreak& b) { return a.from < b.from; });
    const double origin = axis == BreakAxis::X ? v.anchor.x : v.anchor.y;
    std::vector<Band> out;
    double lo = -kFar, shift = 0.0;
    for (const ViewBreak& b : sorted) {
        const double from = origin + v.scale * b.from, to = origin + v.scale * b.to;
        out.push_back({lo, from, shift});
        shift -= (to - from) - b.gapMm();
        lo = to;
    }
    out.push_back({lo, kFar, shift});
    return out;
}

bool extent(const Geometry& g, Box2& box) {
    Point2 center;
    double radius = 0, start = 0, sweep = 0;
    if (!arcSweep(g, center, radius, start, sweep)) return false;
    auto at = [&](double deg) {
        const double a = deg * std::numbers::pi / 180.0;
        box.add({center.x + radius * std::cos(a), center.y + radius * std::sin(a)});
    };
    at(start);
    at(start + sweep);
    for (int q = 0; q < 4; ++q)
        if (norm360(90.0 * q - start) <= sweep) at(90.0 * q);
    return true;
}

// The parts of a primitive in the broken picture.
Result<std::vector<Geometry>> breakGeometry(const Geometry& g, const std::vector<Band>& xs, const std::vector<Band>& ys) {
    std::vector<Geometry> out;
    Box2 box;
    if (extent(g, box)) {
        auto place = [](const std::vector<Band>& list, double lo, double hi, double& shift, bool& kept) {
            for (const Band& b : list) {
                if (lo >= b.lo - 1e-6 && hi <= b.hi + 1e-6) {
                    shift = b.shift;
                    kept = true;
                    return true;
                }
            }
            for (const Band& b : list)  // crosses the edge of a kept band
                if ((lo < b.lo - 1e-6 && hi > b.lo + 1e-6) || (lo < b.hi - 1e-6 && hi > b.hi + 1e-6)) return false;
            kept = false;  // wholly inside a removed strip
            return true;
        };
        double dx = 0, dy = 0;
        bool keptX = false, keptY = false;
        if (!place(xs, box.minX, box.maxX, dx, keptX) || !place(ys, box.minY, box.maxY, dy, keptY))
            return Result<std::vector<Geometry>>::failure(ErrorCode::InvalidInput, "an arc or circle crosses the break");
        if (keptX && keptY) {
            out.push_back(g);
            translate(out.back(), dx, dy);
        }
        return out;
    }
    if (const auto* t = std::get_if<Text>(&g)) {
        for (const Band& x : xs)
            for (const Band& y : ys)
                if (t->position.x >= x.lo && t->position.x <= x.hi && t->position.y >= y.lo && t->position.y <= y.hi && out.empty()) {
                    out.emplace_back(*t);
                    translate(out.back(), x.shift, y.shift);
                }
        return out;
    }
    Hatch merged;
    bool isHatch = false;
    if (const auto* h = std::get_if<Hatch>(&g)) {
        merged = *h;
        merged.loops.clear();
        isHatch = true;
    }
    for (const Band& x : xs)
        for (const Band& y : ys) {
            const std::vector<Point2> cell{{x.lo, y.lo}, {x.hi, y.lo}, {x.hi, y.hi}, {x.lo, y.hi}};
            auto parts = clipGeometry(g, cell);
            if (!parts) return parts.error();
            for (Geometry& p : parts.value()) {
                translate(p, x.shift, y.shift);
                if (isHatch) {
                    auto& loops = std::get<Hatch>(p).loops;
                    merged.loops.insert(merged.loops.end(), loops.begin(), loops.end());
                } else {
                    out.push_back(std::move(p));
                }
            }
        }
    if (isHatch && !merged.loops.empty()) out.emplace_back(std::move(merged));
    return out;
}

// Straight pieces of the visible outline in view coordinates, limited by the crop contour (with the contour itself).
std::vector<std::pair<Point2, Point2>> outlineSegments(const SheetView& v) {
    std::vector<std::pair<Point2, Point2>> out;
    auto add = [&](Point2 a, Point2 b) {
        if (v.crop.size() < 3) {
            out.emplace_back(a, b);
            return;
        }
        for (const auto& piece : clipSegment(a, b, v.crop)) out.push_back(piece);
    };
    for (const ViewEdge& e : v.view.edges) {
        if (e.visibility != Visibility::Visible || e.cls == EdgeClass::Smooth) continue;
        if (const auto* l = std::get_if<LineSeg>(&e.curve)) {
            add(l->a, l->b);
        } else if (const auto* p = std::get_if<Polyline>(&e.curve)) {
            for (std::size_t i = 0; i + 1 < p->points.size(); ++i) add(p->points[i], p->points[i + 1]);
            if (p->closed && p->points.size() > 2) add(p->points.back(), p->points.front());
        }
    }
    for (std::size_t i = 0, j = v.crop.size() >= 3 ? v.crop.size() - 1 : 0; i < v.crop.size() && v.crop.size() >= 3; j = i++)
        out.emplace_back(v.crop[j], v.crop[i]);
    return out;
}

// Range of the other coordinate where the outline meets the line {axis = at}.
std::optional<std::pair<double, double>> span(const std::vector<std::pair<Point2, Point2>>& segments, BreakAxis axis, double at) {
    double lo = 1e300, hi = -1e300;
    auto add = [&](double u) {
        lo = std::min(lo, u);
        hi = std::max(hi, u);
    };
    for (const auto& [a, b] : segments) {
        const double ta = axis == BreakAxis::X ? a.x : a.y, tb = axis == BreakAxis::X ? b.x : b.y;
        const double ua = axis == BreakAxis::X ? a.y : a.x, ub = axis == BreakAxis::X ? b.y : b.x;
        if (std::min(ta, tb) > at + 1e-6 || std::max(ta, tb) < at - 1e-6) continue;
        if (std::abs(tb - ta) < 1e-9) {
            add(ua);
            add(ub);
        } else {
            add(ua + (ub - ua) * std::clamp((at - ta) / (tb - ta), 0.0, 1.0));
        }
    }
    if (hi - lo < 1e-6) return std::nullopt;
    return std::pair{lo, hi};
}

}  // namespace

Loops clipLoops(const Loops& loops, const std::vector<Point2>& clip) {
    // The boundary of the intersection is made of the pieces of both boundaries that have the intersection on exactly one side.
    std::vector<std::pair<Point2, Point2>> pieces;
    const Loops clipLoop{clip};
    auto inBoth = [&](Point2 p) { return insideLoops(p, loops) && insideLoops(p, clipLoop); };
    auto split = [&](Point2 a, Point2 b, const Loops& other) {
        std::vector<double> ts{0.0, 1.0};
        for (const auto& loop : other)
            for (std::size_t i = 0, j = loop.size() - 1; i < loop.size(); j = i++) cutParameters(a, b, loop[j], loop[i], ts);
        std::sort(ts.begin(), ts.end());
        const double len = dist(a, b);
        for (std::size_t i = 0; i + 1 < ts.size(); ++i) {
            if ((ts[i + 1] - ts[i]) * len < kEps) continue;
            const Point2 p = lerp(a, b, ts[i]), q = lerp(a, b, ts[i + 1]), m = lerp(p, q, 0.5);
            const double l = dist(p, q);
            const Point2 n{-(q.y - p.y) / l * 1e-6, (q.x - p.x) / l * 1e-6};
            if (inBoth({m.x + n.x, m.y + n.y}) == inBoth({m.x - n.x, m.y - n.y})) continue;
            const bool twice = std::any_of(pieces.begin(), pieces.end(), [&](const auto& s) {
                return (dist(s.first, p) < 1e-6 && dist(s.second, q) < 1e-6) || (dist(s.first, q) < 1e-6 && dist(s.second, p) < 1e-6);
            });
            if (!twice) pieces.emplace_back(p, q);
        }
    };
    for (const auto& loop : loops)
        for (std::size_t i = 0, j = loop.size() - 1; i < loop.size(); j = i++) split(loop[j], loop[i], clipLoop);
    for (std::size_t i = 0, j = clip.size() - 1; i < clip.size(); j = i++) split(clip[j], clip[i], loops);
    // Chain the pieces into closed loops.
    Loops out;
    std::vector<bool> used(pieces.size(), false);
    for (std::size_t s = 0; s < pieces.size(); ++s) {
        if (used[s]) continue;
        used[s] = true;
        std::vector<Point2> chain{pieces[s].first};
        Point2 end = pieces[s].second;
        while (dist(end, chain.front()) > 1e-6) {
            bool found = false;
            for (std::size_t k = 0; k < pieces.size() && !found; ++k) {
                if (used[k]) continue;
                const bool fwd = dist(pieces[k].first, end) < 1e-6, back = !fwd && dist(pieces[k].second, end) < 1e-6;
                if (!fwd && !back) continue;
                used[k] = true;
                chain.push_back(end);
                end = fwd ? pieces[k].second : pieces[k].first;
                found = true;
            }
            if (!found) break;
        }
        if (chain.size() >= 3 && std::abs(loopArea(chain)) > 1e-6) out.push_back(std::move(chain));
    }
    return out;
}

namespace {

// The parts of a curve inside the crop contour (the whole curve of a view without one), view coordinates.
std::vector<Curve2> shownCurvesCropped(const SheetView& view, const Curve2& curve) {
    SheetView cropOnly = view;
    cropOnly.breaks.clear();
    return shownCurves(cropOnly, curve);
}

}  // namespace

std::vector<Curve2> shownCurves(const SheetView& view, const Curve2& curve) {
    if (!view.cut()) return {curve};
    Geometry g = std::visit([](const auto& c) -> Geometry { return c; }, curve);
    std::vector<Geometry> pieces{std::move(g)};
    auto clip = [&](const std::vector<Point2>& poly, std::vector<Geometry>& out) {
        for (const Geometry& piece : pieces)
            if (auto parts = clipGeometry(piece, poly))
                for (Geometry& p : parts.value()) out.push_back(std::move(p));
    };
    if (view.crop.size() >= 3) {
        std::vector<Geometry> out;
        clip(view.crop, out);
        pieces = std::move(out);
    }
    if (!view.breaks.empty()) {
        // The kept cells of the view plane (no shift: the points stay in view coordinates).
        auto kept = [&](BreakAxis axis) {
            std::vector<ViewBreak> sorted;
            for (const ViewBreak& b : view.breaks)
                if (b.axis == axis) sorted.push_back(b);
            std::sort(sorted.begin(), sorted.end(), [](const ViewBreak& a, const ViewBreak& b) { return a.from < b.from; });
            std::vector<std::pair<double, double>> out;
            double lo = -kFar;
            for (const ViewBreak& b : sorted) {
                out.emplace_back(lo, b.from);
                lo = b.to;
            }
            out.emplace_back(lo, kFar);
            return out;
        };
        std::vector<Geometry> out;
        for (const auto& [x0, x1] : kept(BreakAxis::X))
            for (const auto& [y0, y1] : kept(BreakAxis::Y)) clip({{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}}, out);
        pieces = std::move(out);
    }
    std::vector<Curve2> out;
    for (Geometry& piece : pieces) {
        if (auto* l = std::get_if<LineSeg>(&piece)) out.emplace_back(*l);
        else if (auto* a = std::get_if<Arc>(&piece)) out.emplace_back(*a);
        else if (auto* c = std::get_if<Circle>(&piece)) out.emplace_back(*c);
        else if (auto* p = std::get_if<Polyline>(&piece)) out.emplace_back(std::move(*p));
    }
    return out;
}

Status applyViewCuts(Drawing& drawing, std::size_t first, const SheetView& view, const RenderOptions& options) {
    if (!view.cut()) return okStatus();
    Status st = ensureViewLayers(drawing, options);
    if (!st) return st;
    std::vector<Entity> entities = drawing.takeEntities(first);
    const Point2 a = view.anchor;
    const double s = view.scale;
    if (view.crop.size() >= 3) {
        std::vector<Point2> contour;
        for (const Point2& p : view.crop) contour.push_back({a.x + s * p.x, a.y + s * p.y});
        std::vector<Entity> inside;
        for (const Entity& e : entities) {
            auto parts = clipGeometry(e.geometry, contour);
            if (!parts) return parts.error();
            for (Geometry& g : parts.value()) inside.push_back(Entity{std::move(g), e.layer, e.lineType});
        }
        // The contour of the crop is a solid thin line (an assumption).
        for (std::size_t i = 0; i < contour.size(); ++i)
            inside.push_back(Entity{LineSeg{contour[i], contour[(i + 1) % contour.size()]}, options.thinLayer, LineType::SolidThin});
        entities = std::move(inside);
    }
    if (!view.breaks.empty()) {
        const std::vector<Band> xs = bands(view, BreakAxis::X), ys = bands(view, BreakAxis::Y);
        std::vector<Entity> moved;
        for (const Entity& e : entities) {
            auto parts = breakGeometry(e.geometry, xs, ys);
            if (!parts) return parts.error();
            for (Geometry& g : parts.value()) moved.push_back(Entity{std::move(g), e.layer, e.lineType});
        }
        entities = std::move(moved);
    }
    for (Entity& e : entities) {
        // A piece that the cut left shorter than a visible mark is dropped.
        if (const auto* l = std::get_if<LineSeg>(&e.geometry); l && dist(l->a, l->b) < 1e-6) continue;
        if (auto added = drawing.add(std::move(e)); !added) return added;
    }
    return okStatus();
}

Status renderViewBreakLines(Drawing& drawing, const SheetView& view, const RenderOptions& options) {
    if (view.breaks.empty()) return okStatus();
    Status st = ensureViewLayers(drawing, options);
    if (!st) return st;
    const auto segments = outlineSegments(view);
    for (const ViewBreak& b : view.breaks) {
        for (const double at : {b.from, b.to}) {
            const auto range = span(segments, b.axis, at);
            if (!range) continue;
            auto point = [&](double u) { return view.toSheet(b.axis == BreakAxis::X ? Point2{at, u} : Point2{u, at}); };
            Point2 p = point(range->first), q = point(range->second);
            const Point2 dir = b.axis == BreakAxis::X ? Point2{0, 1} : Point2{1, 0};
            if (b.style != ViewBreakStyle::Wavy) {
                p = {p.x - kBreakLineOvershoot * dir.x, p.y - kBreakLineOvershoot * dir.y};
                q = {q.x + kBreakLineOvershoot * dir.x, q.y + kBreakLineOvershoot * dir.y};
            }
            if (b.style == ViewBreakStyle::Straight) {
                st = drawing.add(Entity{LineSeg{p, q}, options.thinLayer, LineType::SolidThin});
            } else if (b.style == ViewBreakStyle::Wavy) {
                auto wavy = makeWavyPath({p, q}, std::min(1.0, 0.2 * b.gapMm()), 8.0);
                if (!wavy) return wavy.error();
                st = drawing.add(Entity{std::move(wavy).value(), options.thinLayer, LineType::SolidWavy});
            } else {
                auto zig = makeZigzagPath({p, q}, 30.0, std::min(5.0, 0.8 * b.gapMm()), 4.0);
                if (!zig) return zig.error();
                st = drawing.add(Entity{std::move(zig).value(), options.thinLayer, LineType::SolidThinZigzag});
            }
            if (!st) return st;
        }
    }
    return okStatus();
}

Status checkViewCuts(const SheetView& view, bool hidden) {
    if (!view.cut()) return okStatus();
    const Box2& bounds = view.view.bounds;
    if (!view.crop.empty()) {
        const auto& c = view.crop;
        if (c.size() < 3) return invalid("the crop contour needs at least 3 points");
        for (const Point2& p : c)
            if (!std::isfinite(p.x) || !std::isfinite(p.y)) return invalid("the crop contour needs finite points");
        for (std::size_t i = 0; i < c.size(); ++i) {
            const Point2 a = c[i], b = c[(i + 1) % c.size()];
            if (dist(a, b) < 1e-6) return invalid("the crop contour has coinciding points");
            for (std::size_t j = i + 1; j < c.size(); ++j) {
                if (j == i || (j + 1) % c.size() == i || (i + 1) % c.size() == j) continue;
                const Point2 p = c[j], q = c[(j + 1) % c.size()];
                const double d1 = cross2(sub(b, a), sub(p, a)), d2 = cross2(sub(b, a), sub(q, a));
                const double d3 = cross2(sub(q, p), sub(a, p)), d4 = cross2(sub(q, p), sub(b, p));
                const bool crossing = d1 * d2 < 0 && d3 * d4 < 0;
                const bool touching = segmentPointDistance(p, a, b) < 1e-6 || segmentPointDistance(q, a, b) < 1e-6 ||
                                      segmentPointDistance(a, p, q) < 1e-6 || segmentPointDistance(b, p, q) < 1e-6;
                if (crossing || touching) return invalid("the crop contour intersects itself");
            }
        }
        if (std::abs(loopArea(c)) < 1e-6) return invalid("the crop contour has no area");
        bool holds = false;
        for (const ViewEdge& e : view.view.edges) {
            if (e.visibility != Visibility::Visible) continue;
            if (const auto* l = std::get_if<LineSeg>(&e.curve))
                holds = holds || !clipSegment(l->a, l->b, c).empty();
            else if (const auto* ci = std::get_if<Circle>(&e.curve))
                holds = holds || !clipArc(ci->center, ci->radius, 0.0, 360.0, c).empty();
            else if (const auto* ar = std::get_if<Arc>(&e.curve))
                holds = holds || !clipArc(ar->center, ar->radius, ar->startDeg, norm360(ar->endDeg - ar->startDeg), c).empty();
            else
                holds = holds || !clipPolyline(std::get<Polyline>(e.curve), c).empty();
        }
        if (!holds) return invalid("the crop contour holds nothing of the view");
    }
    if (view.breaks.size() > kMaxViewBreaks) return invalid("a view has at most 4 breaks");
    const Box2 visible = view.visibleBounds();
    const auto segments = outlineSegments(view);
    for (std::size_t i = 0; i < view.breaks.size(); ++i) {
        const ViewBreak& b = view.breaks[i];
        if (!std::isfinite(b.from) || !std::isfinite(b.to) || !(b.to > b.from)) return invalid("a break needs from less than to");
        if (!std::isfinite(b.gapMm()) || !(b.gapMm() > 0)) return invalid("the gap of a break must be positive");
        for (std::size_t j = 0; j < i; ++j)
            if (view.breaks[j].axis == b.axis && b.from <= view.breaks[j].to && view.breaks[j].from <= b.to)
                return invalid("the breaks of one direction overlap");
        const double lo = b.axis == BreakAxis::X ? visible.minX : visible.minY, hi = b.axis == BreakAxis::X ? visible.maxX : visible.maxY;
        if (!bounds.empty && (b.from < lo - 1e-6 || b.to > hi + 1e-6)) return invalid("a break goes beyond the view");
        if (!((b.to - b.from) * view.scale > b.gapMm())) return invalid("a break removes less than its gap");
        if (!span(segments, b.axis, b.from) || !span(segments, b.axis, b.to)) return invalid("a break does not cross the outline of the view");
    }
    if (view.breaks.empty()) return okStatus();
    SheetView flat = view;
    flat.breaks.clear();
    flat.crop.clear();
    const std::vector<Band> xs = bands(view, BreakAxis::X), ys = bands(view, BreakAxis::Y);
    for (const ViewEdge& e : view.view.edges) {
        if (e.visibility != Visibility::Visible && !hidden) continue;
        if (!std::holds_alternative<Circle>(e.curve) && !std::holds_alternative<Arc>(e.curve)) continue;
        // The parts that stay after the crop, in sheet coordinates as the bands are.
        for (const Curve2& part : shownCurvesCropped(view, e.curve)) {
            Geometry g = std::visit([](const auto& c) -> Geometry { return c; }, part);
            if (auto* ci = std::get_if<Circle>(&g)) {
                ci->center = flat.toSheet(ci->center);
                ci->radius *= view.scale;
            } else if (auto* ar = std::get_if<Arc>(&g)) {
                ar->center = flat.toSheet(ar->center);
                ar->radius *= view.scale;
            }
            if (auto placed = breakGeometry(g, xs, ys); !placed) return Status::failure(placed.error().code, placed.error().message);
        }
    }
    return okStatus();
}

}  // namespace bendcore::drawing_v2::views
