// Closed regions of a view (W2-1): the planar graph of the visible edges, its faces, the face around a point, and the hatching of
// such a region (docs/drawing/VIEWS.md, "Area hatching"; GOST 2.306).

#include <bendcore/drawing_v2/view_sheet.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <unordered_map>

namespace bendcore::drawing_v2::views {

namespace {

struct Seg {
    Point2 a, b;
};

Status addEntity(Drawing& d, Geometry g, const std::string& layer, LineType t) { return d.add(Entity{std::move(g), layer, t}); }

double len(Point2 v) { return std::hypot(v.x, v.y); }
double cross(Point2 a, Point2 b) { return a.x * b.y - a.y * b.x; }
Point2 minus(Point2 a, Point2 b) { return {a.x - b.x, a.y - b.y}; }

// A curve of a view edge as a polyline: lines as they are, arcs and circles within `sagitta` of the curve.
void flatten(const Curve2& c, double sagitta, std::vector<std::vector<Point2>>& out) {
    auto arcPoints = [&](Point2 center, double r, double startDeg, double sweepDeg, bool closed) {
        const double sweep = sweepDeg * std::numbers::pi / 180.0;
        const double step = r > sagitta ? 2.0 * std::acos(1.0 - sagitta / r) : std::numbers::pi / 2.0;
        int n = std::max(int(std::ceil(std::abs(sweep) / std::max(step, 1e-3))), closed ? 8 : 2);
        std::vector<Point2> pts;
        const double a0 = startDeg * std::numbers::pi / 180.0;
        for (int i = 0; i <= n; ++i) {
            const double a = a0 + sweep * double(i) / n;
            pts.push_back({center.x + r * std::cos(a), center.y + r * std::sin(a)});
        }
        if (closed) pts.back() = pts.front();
        out.push_back(std::move(pts));
    };
    if (const auto* l = std::get_if<LineSeg>(&c)) {
        out.push_back({l->a, l->b});
    } else if (const auto* p = std::get_if<Polyline>(&c)) {
        std::vector<Point2> pts = p->points;
        if (p->closed && !pts.empty()) pts.push_back(pts.front());
        out.push_back(std::move(pts));
    } else if (const auto* a = std::get_if<Arc>(&c)) {
        double sweep = a->endDeg - a->startDeg;
        while (sweep <= 0) sweep += 360.0;
        arcPoints(a->center, a->radius, a->startDeg, sweep, false);
    } else if (const auto* ci = std::get_if<Circle>(&c)) {
        arcPoints(ci->center, ci->radius, 0.0, 360.0, true);
    }
}

struct Grid {
    double cell;
    std::unordered_map<long long, std::vector<int>> cells;
    long long key(long long ix, long long iy) const { return ix * 1000003LL + iy; }
    long long coord(double v) const { return static_cast<long long>(std::floor(v / cell)); }
    void insert(int id, double x0, double y0, double x1, double y1) {
        for (long long ix = coord(x0); ix <= coord(x1); ++ix)
            for (long long iy = coord(y0); iy <= coord(y1); ++iy) cells[key(ix, iy)].push_back(id);
    }
};

// Even-odd test of a point against a closed polyline.
bool inside(const std::vector<Point2>& poly, Point2 p) {
    bool in = false;
    for (std::size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        const Point2 a = poly[i], b = poly[j];
        if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x) in = !in;
    }
    return in;
}

double signedArea(const std::vector<Point2>& poly) {
    double s = 0;
    for (std::size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) s += poly[j].x * poly[i].y - poly[i].x * poly[j].y;
    return 0.5 * s;
}

struct Cycle {
    std::vector<Point2> poly;
    double area = 0.0;
    int comp = 0;
    double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};

}  // namespace

Result<ViewRegion> regionAtPoint(const std::vector<ViewEdge>& edges, Point2 seed, double sagitta) {
    using R = Result<ViewRegion>;
    if (!(sagitta > 0) || !std::isfinite(sagitta)) return R::failure(ErrorCode::InvalidInput, "area hatching: the sagitta must be positive");
    // 1. The visible edges as segments.
    std::vector<Seg> segs;
    double minX = 1e300, minY = 1e300, maxX = -1e300, maxY = -1e300;
    for (const ViewEdge& e : edges) {
        if (e.visibility != Visibility::Visible || e.cls == EdgeClass::Smooth) continue;
        std::vector<std::vector<Point2>> pieces;
        flatten(e.curve, sagitta, pieces);
        for (const auto& pts : pieces)
            for (std::size_t i = 1; i < pts.size(); ++i) {
                if (!std::isfinite(pts[i - 1].x + pts[i - 1].y + pts[i].x + pts[i].y)) continue;
                segs.push_back({pts[i - 1], pts[i]});
                for (const Point2& q : {pts[i - 1], pts[i]}) {
                    minX = std::min(minX, q.x);
                    maxX = std::max(maxX, q.x);
                    minY = std::min(minY, q.y);
                    maxY = std::max(maxY, q.y);
                }
            }
    }
    if (segs.empty()) return R::failure(ErrorCode::InvalidInput, "area hatching: the view has no visible edges");
    const double diag = std::hypot(maxX - minX, maxY - minY);
    // HLR leaves gaps up to ~1e-4 mm where a fillet meets a plane (the fillet edge ends 1e-4 short): they are closed.
    const double eps = std::max(1e-3, 1e-5 * diag);
    std::erase_if(segs, [&](const Seg& s) { return len(minus(s.b, s.a)) < eps; });
    if (segs.empty()) return R::failure(ErrorCode::InvalidInput, "area hatching: the view has no visible edges");
    for (const Seg& s : segs) {
        const Point2 d = minus(s.b, s.a);
        const double l = len(d);
        const double t = std::clamp(((seed.x - s.a.x) * d.x + (seed.y - s.a.y) * d.y) / (l * l), 0.0, 1.0);
        if (len(minus(seed, {s.a.x + t * d.x, s.a.y + t * d.y})) < std::max(eps, 1e-4 * sagitta))
            return R::failure(ErrorCode::OperationFailed, "area hatching: the seed point lies on an edge of the view");
    }

    // 2. Cut the segments at their crossings, T-junctions and overlaps.
    const int n = int(segs.size());
    Grid grid;
    grid.cell = std::max(diag / 128.0, 10.0 * eps);
    for (int i = 0; i < n; ++i)
        grid.insert(i, std::min(segs[i].a.x, segs[i].b.x) - eps, std::min(segs[i].a.y, segs[i].b.y) - eps,
                    std::max(segs[i].a.x, segs[i].b.x) + eps, std::max(segs[i].a.y, segs[i].b.y) + eps);
    std::vector<std::vector<double>> cuts(n, std::vector<double>{0.0, 1.0});
    auto project = [&](const Seg& s, Point2 p) {
        const Point2 d = minus(s.b, s.a);
        return ((p.x - s.a.x) * d.x + (p.y - s.a.y) * d.y) / (d.x * d.x + d.y * d.y);
    };
    auto pointOn = [&](const Seg& s, double t) { return Point2{s.a.x + t * (s.b.x - s.a.x), s.a.y + t * (s.b.y - s.a.y)}; };
    std::vector<int> partners;
    for (int i = 0; i < n; ++i) {
        partners.clear();
        const Seg& si = segs[i];
        for (long long ix = grid.coord(std::min(si.a.x, si.b.x) - eps); ix <= grid.coord(std::max(si.a.x, si.b.x) + eps); ++ix)
            for (long long iy = grid.coord(std::min(si.a.y, si.b.y) - eps); iy <= grid.coord(std::max(si.a.y, si.b.y) + eps); ++iy) {
                auto it = grid.cells.find(grid.key(ix, iy));
                if (it == grid.cells.end()) continue;
                for (int j : it->second)
                    if (j > i) partners.push_back(j);
            }
        std::sort(partners.begin(), partners.end());
        partners.erase(std::unique(partners.begin(), partners.end()), partners.end());
        const Point2 r = minus(si.b, si.a);
        const double lr = len(r);
        for (int j : partners) {
            const Seg& sj = segs[j];
            const Point2 s = minus(sj.b, sj.a);
            const double ls = len(s);
            const double denom = cross(r, s);
            if (std::abs(denom) > 1e-12 * lr * ls) {
                const Point2 w = minus(sj.a, si.a);
                const double t = cross(w, s) / denom, u = cross(w, r) / denom;
                if (t >= -eps / lr && t <= 1.0 + eps / lr && u >= -eps / ls && u <= 1.0 + eps / ls) {
                    cuts[i].push_back(std::clamp(t, 0.0, 1.0));
                    cuts[j].push_back(std::clamp(u, 0.0, 1.0));
                }
            }
            // An end that lies on the other segment (T-junction, overlap, near parallel).
            for (const Point2& q : {sj.a, sj.b}) {
                const double t = project(si, q);
                if (t > 0.0 && t < 1.0 && len(minus(q, pointOn(si, t))) <= eps) cuts[i].push_back(t);
            }
            for (const Point2& q : {si.a, si.b}) {
                const double u = project(sj, q);
                if (u > 0.0 && u < 1.0 && len(minus(q, pointOn(sj, u))) <= eps) cuts[j].push_back(u);
            }
        }
    }

    // 3. The vertices (points closer than eps are one) and the edges between them.
    std::vector<Point2> vert;
    std::unordered_map<long long, std::vector<int>> vgrid;
    const double vcell = 2.0 * eps;
    auto vkey = [&](long long ix, long long iy) { return ix * 1000003LL + iy; };
    auto vertexOf = [&](Point2 p) {
        const long long ix = static_cast<long long>(std::floor(p.x / vcell)), iy = static_cast<long long>(std::floor(p.y / vcell));
        for (long long dx = -1; dx <= 1; ++dx)
            for (long long dy = -1; dy <= 1; ++dy) {
                auto it = vgrid.find(vkey(ix + dx, iy + dy));
                if (it == vgrid.end()) continue;
                for (int v : it->second)
                    if (len(minus(vert[v], p)) <= eps) return v;
            }
        vert.push_back(p);
        vgrid[vkey(ix, iy)].push_back(int(vert.size()) - 1);
        return int(vert.size()) - 1;
    };
    std::vector<std::pair<int, int>> uedges;
    {
        std::vector<std::pair<int, int>> all;
        for (int i = 0; i < n; ++i) {
            std::sort(cuts[i].begin(), cuts[i].end());
            int prev = vertexOf(segs[i].a);
            for (std::size_t k = 1; k < cuts[i].size(); ++k) {
                if (cuts[i][k] - cuts[i][k - 1] < 1e-12 && k + 1 < cuts[i].size()) continue;
                const Point2 p = k + 1 == cuts[i].size() ? segs[i].b : pointOn(segs[i], cuts[i][k]);
                const int v = vertexOf(p);
                if (v != prev) all.emplace_back(std::min(prev, v), std::max(prev, v));
                prev = v;
            }
        }
        std::sort(all.begin(), all.end());
        all.erase(std::unique(all.begin(), all.end()), all.end());
        uedges = std::move(all);
    }
    const int nv = int(vert.size());
    const int nh = 2 * int(uedges.size());
    if (nh == 0) return R::failure(ErrorCode::OperationFailed, "area hatching: the edges of the view form no closed area");

    // 4. Half-edges, ordered around each vertex by angle; the next half-edge of a face is the one just before the twin.
    auto origin = [&](int h) { return (h & 1) ? uedges[h >> 1].second : uedges[h >> 1].first; };
    auto target = [&](int h) { return (h & 1) ? uedges[h >> 1].first : uedges[h >> 1].second; };
    std::vector<std::vector<int>> outs(nv);
    for (int h = 0; h < nh; ++h) outs[origin(h)].push_back(h);
    std::vector<int> position(nh, 0);
    for (int v = 0; v < nv; ++v) {
        auto angle = [&](int h) {
            const Point2 d = minus(vert[target(h)], vert[v]);
            return std::atan2(d.y, d.x);
        };
        std::sort(outs[v].begin(), outs[v].end(), [&](int a, int b) { return angle(a) < angle(b); });
        for (std::size_t k = 0; k < outs[v].size(); ++k) position[outs[v][k]] = int(k);
    }
    auto next = [&](int h) {
        const int v = target(h);
        const int twin = h ^ 1;
        const auto& list = outs[v];
        const int k = position[twin];
        return list[(k + int(list.size()) - 1) % int(list.size())];
    };

    // 5. Components of the graph and the cycles (the boundaries of the faces).
    std::vector<int> parent(nv);
    for (int v = 0; v < nv; ++v) parent[v] = v;
    auto find = [&](int v) {
        while (parent[v] != v) v = parent[v] = parent[parent[v]];
        return v;
    };
    for (const auto& e : uedges) parent[find(e.first)] = find(e.second);
    std::vector<Cycle> cycles;
    std::vector<char> seen(nh, 0);
    for (int h0 = 0; h0 < nh; ++h0) {
        if (seen[h0]) continue;
        Cycle c;
        for (int h = h0; !seen[h]; h = next(h)) {
            seen[h] = 1;
            c.poly.push_back(vert[origin(h)]);
        }
        c.area = signedArea(c.poly);
        c.comp = find(origin(h0));
        c.x0 = c.y0 = 1e300;
        c.x1 = c.y1 = -1e300;
        for (const Point2& p : c.poly) {
            c.x0 = std::min(c.x0, p.x);
            c.x1 = std::max(c.x1, p.x);
            c.y0 = std::min(c.y0, p.y);
            c.y1 = std::max(c.y1, p.y);
        }
        cycles.push_back(std::move(c));
    }
    const double areaEps = eps * std::max(1.0, diag);
    auto contains = [&](const Cycle& c, Point2 p) {
        return p.x >= c.x0 && p.x <= c.x1 && p.y >= c.y0 && p.y <= c.y1 && inside(c.poly, p);
    };

    // 6. The face of the seed: the smallest counter-clockwise cycle around it.
    int outer = -1;
    for (int i = 0; i < int(cycles.size()); ++i) {
        if (cycles[i].area <= areaEps || !contains(cycles[i], seed)) continue;
        if (outer < 0 || cycles[i].area < cycles[outer].area) outer = i;
    }
    if (outer < 0) return R::failure(ErrorCode::OperationFailed, "area hatching: the seed point is not inside a closed area of the view");

    // 7. The holes: the outer boundary of every other component whose nearest enclosing face is this one.
    ViewRegion region;
    region.loops.push_back(cycles[outer].poly);
    region.area = cycles[outer].area;
    std::map<int, int> boundaryOf;  // component -> its clockwise cycle
    for (int i = 0; i < int(cycles.size()); ++i)
        if (cycles[i].area < -areaEps) boundaryOf[cycles[i].comp] = i;
    for (const auto& [comp, ci] : boundaryOf) {
        if (comp == cycles[outer].comp) continue;
        const Point2 probe = cycles[ci].poly.front();
        int nearest = -1;
        for (int i = 0; i < int(cycles.size()); ++i) {
            if (cycles[i].area <= areaEps || cycles[i].comp == comp || !contains(cycles[i], probe)) continue;
            if (nearest < 0 || cycles[i].area < cycles[nearest].area) nearest = i;
        }
        if (nearest != outer) continue;
        region.loops.push_back(cycles[ci].poly);
        region.area += cycles[ci].area;
    }
    return region;
}

Status renderRegionHatch(Drawing& drawing, const std::vector<std::vector<Point2>>& sheetLoops, HatchMaterial material,
                         double angleDeg, double spacing, const std::string& layer, double shift) {
    if (sheetLoops.empty()) return Status::failure(ErrorCode::InvalidInput, "area hatching: no contour");
    if (!drawing.findLayer(layer)) {
        Status st = drawing.addLayer(Layer{layer, 8});
        if (!st) return st;
    }
    auto g = materialHatchGeometry(sheetLoops, material, HatchPattern{angleDeg, 1.0, shift}, spacing);
    if (!g) return g.error();
    for (Hatch& h : g.value().hatches)
        if (Status st = addEntity(drawing, std::move(h), layer, LineType::SolidThin); !st) return st;
    for (const LineSeg& l : g.value().lines)
        if (Status st = addEntity(drawing, l, layer, LineType::SolidThin); !st) return st;
    for (Polyline& p : g.value().polylines)
        if (Status st = addEntity(drawing, std::move(p), layer, LineType::SolidThin); !st) return st;
    for (const Circle& c : g.value().dots)
        if (Status st = addEntity(drawing, c, layer, LineType::SolidThin); !st) return st;
    return okStatus();
}

}  // namespace bendcore::drawing_v2::views
