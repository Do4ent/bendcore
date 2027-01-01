// Narrow sections of a drawing are filled instead of hatched (format v9; docs/drawing/SECTIONS_LEVEL2.md, "Blackened sections"):
// the width of a region, its convex parts for the solid fill and the gap between the fills of neighbouring regions.
// The threshold (2 mm of the sheet) and the minimum gap (0.8 mm) are working assumptions, not values of a standard.

#include <bendcore/drawing_v2/view_sheet.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace bendcore::drawing_v2::views {

namespace {

using Loops = std::vector<std::vector<Point2>>;

double cross(Point2 o, Point2 a, Point2 b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); }

double signedArea(const std::vector<Point2>& p) {
    double s = 0;
    for (std::size_t i = 0; i < p.size(); ++i) {
        const Point2& a = p[i];
        const Point2& b = p[(i + 1) % p.size()];
        s += a.x * b.y - b.x * a.y;
    }
    return 0.5 * s;
}

double segmentDistance(Point2 p, Point2 a, Point2 b) {
    const double dx = b.x - a.x, dy = b.y - a.y, l2 = dx * dx + dy * dy;
    const double t = l2 > 0 ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / l2, 0.0, 1.0) : 0.0;
    return std::hypot(p.x - a.x - t * dx, p.y - a.y - t * dy);
}

bool insideEvenOdd(const Loops& loops, Point2 p) {
    bool in = false;
    for (const auto& l : loops)
        for (std::size_t i = 0, j = l.size() - 1; i < l.size(); j = i++) {
            const Point2& a = l[i];
            const Point2& b = l[j];
            if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x) in = !in;
        }
    return in;
}

// Distance from a point inside the region to its boundary; negative outside.
double depthAt(const Loops& loops, Point2 p) {
    double d = std::numeric_limits<double>::infinity();
    for (const auto& l : loops)
        for (std::size_t i = 0; i < l.size(); ++i) d = std::min(d, segmentDistance(p, l[i], l[(i + 1) % l.size()]));
    return insideEvenOdd(loops, p) ? d : -d;
}

bool properlyCross(Point2 a, Point2 b, Point2 c, Point2 d) {
    const double d1 = cross(a, b, c), d2 = cross(a, b, d), d3 = cross(c, d, a), d4 = cross(c, d, b);
    return ((d1 > 1e-12 && d2 < -1e-12) || (d1 < -1e-12 && d2 > 1e-12)) && ((d3 > 1e-12 && d4 < -1e-12) || (d3 < -1e-12 && d4 > 1e-12));
}

bool samePoint(Point2 a, Point2 b) { return std::abs(a.x - b.x) < 1e-9 && std::abs(a.y - b.y) < 1e-9; }

// Weakly simple polygon without holes from an outer loop (counter-clockwise) and the holes (clockwise) bridged to it.
std::vector<Point2> bridgeHoles(std::vector<Point2> outer, std::vector<std::vector<Point2>> holes) {
    std::sort(holes.begin(), holes.end(), [](const auto& a, const auto& b) {
        auto mx = [](const std::vector<Point2>& l) {
            double m = -1e300;
            for (const Point2& p : l) m = std::max(m, p.x);
            return m;
        };
        return mx(a) > mx(b);
    });
    for (const auto& hole : holes) {
        std::size_t hm = 0;
        for (std::size_t i = 1; i < hole.size(); ++i)
            if (hole[i].x > hole[hm].x) hm = i;
        // The nearest vertex of the polygon that the hole vertex sees.
        std::vector<std::size_t> order(outer.size());
        for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
        const Point2 m = hole[hm];
        std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
            return std::hypot(outer[a].x - m.x, outer[a].y - m.y) < std::hypot(outer[b].x - m.x, outer[b].y - m.y);
        });
        std::size_t best = order.front();
        for (std::size_t v : order) {
            bool clear = true;
            for (std::size_t i = 0; i < outer.size() && clear; ++i)
                clear = !properlyCross(m, outer[v], outer[i], outer[(i + 1) % outer.size()]);
            for (std::size_t i = 0; i < hole.size() && clear; ++i)
                clear = !properlyCross(m, outer[v], hole[i], hole[(i + 1) % hole.size()]);
            // A bridge that passes through a vertex of the polygon or of a hole (touches without crossing) is not a bridge either.
            auto through = [&](const std::vector<Point2>& l) {
                for (const Point2& q : l) {
                    if (samePoint(q, m) || samePoint(q, outer[v])) continue;
                    if (std::abs(cross(m, outer[v], q)) > 1e-9) continue;
                    const double dot = (q.x - m.x) * (outer[v].x - m.x) + (q.y - m.y) * (outer[v].y - m.y);
                    const double len2 = (outer[v].x - m.x) * (outer[v].x - m.x) + (outer[v].y - m.y) * (outer[v].y - m.y);
                    if (dot > 0 && dot < len2) return true;
                }
                return false;
            };
            if (clear) clear = !through(outer);
            for (const auto& other : holes)
                if (clear) clear = !through(other);
            if (clear) {
                best = v;
                break;
            }
        }
        std::vector<Point2> merged(outer.begin(), outer.begin() + long(best) + 1);
        for (std::size_t k = 0; k <= hole.size(); ++k) merged.push_back(hole[(hm + k) % hole.size()]);
        merged.push_back(outer[best]);
        merged.insert(merged.end(), outer.begin() + long(best) + 1, outer.end());
        outer = std::move(merged);
    }
    return outer;
}

// Strictly inside: a vertex on the edge of the triangle (the bridge of a hole, a vertex that touches the diagonal) does not block the
// ear; a hole that reaches into the triangle has a vertex strictly inside.
bool inTriangle(Point2 p, Point2 a, Point2 b, Point2 c) {
    return cross(a, b, p) > 1e-9 && cross(b, c, p) > 1e-9 && cross(c, a, p) > 1e-9;
}

// Ear clipping of a weakly simple counter-clockwise polygon.
bool earClip(std::vector<Point2> poly, std::vector<std::vector<Point2>>& out) {
    std::size_t guard = poly.size() * poly.size() + 16;
    while (poly.size() > 3 && guard-- > 0) {
        bool clipped = false;
        const std::size_t n = poly.size();
        for (std::size_t i = 0; i < n && !clipped; ++i) {
            const Point2 a = poly[(i + n - 1) % n], b = poly[i], c = poly[(i + 1) % n];
            if (cross(a, b, c) <= 1e-12) continue;  // reflex or flat vertex
            bool ear = true;
            for (std::size_t k = 0; k < n && ear; ++k) {
                const Point2 p = poly[k];
                if (samePoint(p, a) || samePoint(p, b) || samePoint(p, c)) continue;
                if (inTriangle(p, a, b, c)) ear = false;
            }
            if (!ear) continue;
            out.push_back({a, b, c});
            poly.erase(poly.begin() + long(i));
            clipped = true;
        }
        if (!clipped) {
            // A flat or repeated vertex (the bridges of the holes): drop it.
            bool dropped = false;
            for (std::size_t i = 0; i < poly.size() && !dropped; ++i) {
                const Point2 a = poly[(i + poly.size() - 1) % poly.size()], b = poly[i], c = poly[(i + 1) % poly.size()];
                if (std::abs(cross(a, b, c)) <= 1e-12) {
                    poly.erase(poly.begin() + long(i));
                    dropped = true;
                }
            }
            if (!dropped) return false;
        }
    }
    if (poly.size() == 3 && cross(poly[0], poly[1], poly[2]) > 1e-12) out.push_back(poly);
    return true;
}

}  // namespace

double thinnestWidth(const Loops& loops) {
    double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
    std::size_t edges = 0;
    for (const auto& l : loops) {
        edges += l.size();
        for (const Point2& p : l) {
            x0 = std::min(x0, p.x);
            y0 = std::min(y0, p.y);
            x1 = std::max(x1, p.x);
            y1 = std::max(y1, p.y);
        }
    }
    if (!(x1 > x0) || !(y1 > y0) || edges < 3) return 0.0;
    const double bw = x1 - x0, bh = y1 - y0;
    double g = std::clamp(std::min(bw, bh) / 50.0, 0.05, 1.0);
    const double cells = (bw / g + 1) * (bh / g + 1);
    if (cells > 4e5) g *= std::sqrt(cells / 4e5);
    struct Cand {
        double d;
        Point2 p;
    };
    std::vector<Cand> best;
    for (double y = y0 + 0.5 * g; y < y1; y += g)
        for (double x = x0 + 0.5 * g; x < x1; x += g) {
            const double d = depthAt(loops, {x, y});
            if (d <= 0) continue;
            best.push_back({d, {x, y}});
        }
    if (best.empty()) return 0.0;
    std::sort(best.begin(), best.end(), [](const Cand& a, const Cand& b) { return a.d > b.d; });
    // Starts of the search: the best cells and an even sample of the better half (a long strip has a plateau of equal cells, and the
    // larger circle of a corner of the figure is not among them).
    std::vector<Cand> starts;
    for (std::size_t i = 0; i < best.size() && i < 8; ++i) starts.push_back(best[i]);
    const std::size_t half = best.size() / 2 + 1, stride = std::max<std::size_t>(1, half / 96);
    for (std::size_t i = 8; i < half; i += stride) starts.push_back(best[i]);
    // The vertices of the contour: a corner of the figure holds a circle that is larger than the strip next to it (the grid is coarser
    // than the strip), so the search also starts a little inside of the vertices, along the four diagonals.
    std::vector<Point2> vertices;
    for (const auto& l : loops) vertices.insert(vertices.end(), l.begin(), l.end());
    const std::size_t vstep = std::max<std::size_t>(1, vertices.size() / 64);
    for (std::size_t i = 0; i < vertices.size(); i += vstep)
        for (int k = 0; k < 4; ++k) {
            const double a = 0.7853981633974483 * (2 * k + 1);
            const Point2 q{vertices[i].x + 0.5 * best[0].d * std::cos(a), vertices[i].y + 0.5 * best[0].d * std::sin(a)};
            const double d = depthAt(loops, q);
            if (d > 0) starts.push_back({d, q});
        }
    // Pattern search from the starts: the largest inscribed circle is a local maximum of the depth.
    double top = 0.0;
    for (Cand c : starts) {
        double step = g;
        while (step > 1e-5) {
            bool moved = false;
            for (int k = 0; k < 8; ++k) {
                const double a = k * 0.7853981633974483;
                const Point2 q{c.p.x + step * std::cos(a), c.p.y + step * std::sin(a)};
                const double d = depthAt(loops, q);
                if (d > c.d + 1e-12) {
                    c = {d, q};
                    moved = true;
                }
            }
            if (!moved) step *= 0.5;
        }
        top = std::max(top, c.d);
    }
    return 2.0 * top;
}

Result<std::vector<std::vector<Point2>>> convexParts(const Loops& loops) {
    using R = Result<std::vector<std::vector<Point2>>>;
    // Nesting depth of each loop: even - outer contour (counter-clockwise), odd - hole of the contour that encloses it (clockwise).
    std::vector<int> depth(loops.size(), 0);
    std::vector<int> parent(loops.size(), -1);
    for (std::size_t i = 0; i < loops.size(); ++i) {
        if (loops[i].size() < 3) return R::failure(ErrorCode::InvalidInput, "blackened section: a contour needs at least three points");
        double bestArea = 1e300;
        for (std::size_t j = 0; j < loops.size(); ++j) {
            if (i == j || loops[j].size() < 3) continue;
            if (!insideEvenOdd({loops[j]}, loops[i][0])) continue;
            ++depth[i];
            if (std::abs(signedArea(loops[j])) < bestArea) {
                bestArea = std::abs(signedArea(loops[j]));
                parent[i] = int(j);
            }
        }
    }
    std::vector<std::vector<Point2>> parts;
    for (std::size_t i = 0; i < loops.size(); ++i) {
        if (depth[i] % 2 != 0) continue;
        std::vector<Point2> outer = loops[i];
        if (signedArea(outer) < 0) std::reverse(outer.begin(), outer.end());
        std::vector<std::vector<Point2>> holes;
        for (std::size_t j = 0; j < loops.size(); ++j)
            if (depth[j] % 2 != 0 && parent[j] == int(i)) {
                holes.push_back(loops[j]);
                if (signedArea(holes.back()) > 0) std::reverse(holes.back().begin(), holes.back().end());
            }
        const std::vector<Point2> poly = holes.empty() ? outer : bridgeHoles(outer, holes);
        if (!earClip(poly, parts)) return R::failure(ErrorCode::OperationFailed, "blackened section: the region cannot be split into convex parts");
    }
    return parts;
}

double regionGap(const Loops& a, const Loops& b) {
    double d = std::numeric_limits<double>::infinity();
    for (const auto& la : a)
        for (std::size_t i = 0; i < la.size(); ++i) {
            const Point2 p = la[i], q = la[(i + 1) % la.size()];
            for (const auto& lb : b)
                for (std::size_t j = 0; j < lb.size(); ++j) {
                    const Point2 r = lb[j], s = lb[(j + 1) % lb.size()];
                    if (properlyCross(p, q, r, s)) return 0.0;
                    d = std::min({d, segmentDistance(p, r, s), segmentDistance(q, r, s), segmentDistance(r, p, q), segmentDistance(s, p, q)});
                }
        }
    return d;
}

}  // namespace bendcore::drawing_v2::views
