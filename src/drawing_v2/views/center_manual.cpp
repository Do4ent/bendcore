// Manual centre lines of a view (W2-1): the axis between two edges, the axis through two points, the circle of centres through
// three or more centres, the suppression of the automatic marks and axes, and the pick of an automatic mark (docs/drawing/VIEWS.md,
// "Manual centre lines"; GOST 2.303, table 1; GOST 2.305).

#include <bendcore/drawing_v2/view_sheet.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace bendcore::drawing_v2::views {

namespace {

constexpr double kEps = 1e-9;

double len(Point2 v) { return std::hypot(v.x, v.y); }
double cross(Point2 a, Point2 b) { return a.x * b.y - a.y * b.x; }
double dotp(Point2 a, Point2 b) { return a.x * b.x + a.y * b.y; }
Point2 minus(Point2 a, Point2 b) { return {a.x - b.x, a.y - b.y}; }
Point2 plus(Point2 a, Point2 b) { return {a.x + b.x, a.y + b.y}; }
Point2 times(double k, Point2 a) { return {k * a.x, k * a.y}; }

double distanceToSegment(Point2 p, Point2 a, Point2 b) {
    const Point2 d = minus(b, a);
    const double l2 = dotp(d, d);
    const double t = l2 < kEps * kEps ? 0.0 : std::clamp(dotp(minus(p, a), d) / l2, 0.0, 1.0);
    return len(minus(p, plus(a, times(t, d))));
}

}  // namespace

Result<AxisLine> axisBetweenEdges(const LineSeg& a, const LineSeg& b) {
    using R = Result<AxisLine>;
    const double la = len(minus(a.b, a.a)), lb = len(minus(b.b, b.a));
    if (la < kEps || lb < kEps) return R::failure(ErrorCode::InvalidInput, "centre axis: an edge has zero length");
    const Point2 ua = times(1.0 / la, minus(a.b, a.a)), ub = times(1.0 / lb, minus(b.b, b.a));
    const double sine = cross(ua, ub);
    // Parallel (or antiparallel) edges: the middle line over their common part.
    if (std::abs(sine) < 1e-9) {
        const Point2 n{-ua.y, ua.x};
        const double offA = 0.0, offB = dotp(minus(b.a, a.a), n);  // offsets from the line of the first edge
        const double gap = std::abs(offB - offA);
        if (gap < 1e-9) return R::failure(ErrorCode::InvalidInput, "centre axis: the edges lie on one line");
        const double tb0 = dotp(minus(b.a, a.a), ua), tb1 = dotp(minus(b.b, a.a), ua);
        const double t0 = std::max(0.0, std::min(tb0, tb1)), t1 = std::min(la, std::max(tb0, tb1));
        if (t1 - t0 < 1e-9) return R::failure(ErrorCode::InvalidInput, "centre axis: the edges do not overlap along their direction");
        const Point2 base = plus(a.a, times(0.5 * (offA + offB), n));
        return AxisLine{plus(base, times(t0, ua)), plus(base, times(t1, ua)), 0.5 * gap, 0};
    }
    // Edges that meet: the corner P of the two lines, the bisector of the angle that holds the edges.
    const Point2 w = minus(b.a, a.a);
    const double s = cross(w, ub) / sine;
    const Point2 corner = plus(a.a, times(s, ua));
    auto far = [&](const LineSeg& e) { return len(minus(e.a, corner)) >= len(minus(e.b, corner)) ? e.a : e.b; };
    const Point2 fa = far(a), fb = far(b);
    const double da = len(minus(fa, corner)), db = len(minus(fb, corner));
    if (da < 1e-9 || db < 1e-9) return R::failure(ErrorCode::InvalidInput, "centre axis: an edge ends at the corner of the two edges");
    const Point2 dir = plus(times(1.0 / da, minus(fa, corner)), times(1.0 / db, minus(fb, corner)));
    const double dl = len(dir);
    if (dl < 1e-9) return R::failure(ErrorCode::InvalidInput, "centre axis: the edges point in opposite directions");
    const double length = std::min(da, db);
    return AxisLine{corner, plus(corner, times(length / dl, dir)), 0.5 * length, 0};
}

Result<AxisLine> axisThroughPoints(Point2 a, Point2 b, double radius) {
    using R = Result<AxisLine>;
    if (len(minus(b, a)) < 1e-9) return R::failure(ErrorCode::InvalidInput, "centre axis: the two points coincide");
    if (!(radius >= 0.0) || !std::isfinite(radius)) return R::failure(ErrorCode::InvalidInput, "centre axis: the radius must not be negative");
    return AxisLine{a, b, radius, 0};
}

Result<PitchCircle> pitchCircleThrough(const std::vector<Point2>& centers) {
    using R = Result<PitchCircle>;
    if (centers.size() < 3) return R::failure(ErrorCode::InvalidInput, "centre circle: it needs at least three centres");
    // The first three centres that are not on one line (relative to their span).
    const Point2 p = centers[0];
    std::size_t j = 0, k = 0;
    double best = 0.0;
    for (std::size_t a = 1; a + 1 < centers.size(); ++a)
        for (std::size_t b = a + 1; b < centers.size(); ++b) {
            const double c = std::abs(cross(minus(centers[a], p), minus(centers[b], p)));
            if (c > best + 1e-12) {
                best = c;
                j = a;
                k = b;
            }
        }
    if (j == 0) return R::failure(ErrorCode::InvalidInput, "centre circle: the centres lie on one line");
    const Point2 q = centers[j], r = centers[k];
    const double d = 2.0 * (p.x * (q.y - r.y) + q.x * (r.y - p.y) + r.x * (p.y - q.y));
    if (std::abs(d) < 1e-12) return R::failure(ErrorCode::InvalidInput, "centre circle: the centres lie on one line");
    const double p2 = dotp(p, p), q2 = dotp(q, q), r2 = dotp(r, r);
    const Point2 c{(p2 * (q.y - r.y) + q2 * (r.y - p.y) + r2 * (p.y - q.y)) / d,
                   (p2 * (r.x - q.x) + q2 * (p.x - r.x) + r2 * (q.x - p.x)) / d};
    const double radius = len(minus(p, c));
    for (const Point2& x : centers)
        if (std::abs(len(minus(x, c)) - radius) > 1e-5 * std::max(1.0, radius))
            return R::failure(ErrorCode::InvalidInput, "centre circle: the centres do not lie on one circle");
    return PitchCircle{c, radius, {}};
}

std::size_t suppressCenters(CenterGeometry& g, const std::set<std::uint32_t>& faces, const std::set<std::uint32_t>& edges) {
    std::size_t removed = 0;
    std::vector<std::size_t> remap(g.marks.size(), std::numeric_limits<std::size_t>::max());
    std::vector<CenterMark> marks;
    for (std::size_t i = 0; i < g.marks.size(); ++i) {
        const CenterMark& m = g.marks[i];
        const bool byEdge = m.edgeIndex && edges.count(*m.edgeIndex) > 0;
        const bool byFace = !m.edgeIndex && m.faceIndex != std::numeric_limits<std::uint32_t>::max() && faces.count(m.faceIndex) > 0;
        if (byEdge || byFace) {
            ++removed;
            continue;
        }
        remap[i] = marks.size();
        marks.push_back(m);
    }
    const std::size_t before = g.axes.size();
    std::erase_if(g.axes, [&](const AxisLine& a) { return faces.count(a.faceIndex) > 0; });
    removed += before - g.axes.size();
    if (marks.size() == g.marks.size()) return removed;
    std::vector<PitchCircle> circles;
    for (PitchCircle& pc : g.circles) {
        std::vector<std::size_t> kept;
        for (std::size_t m : pc.members)
            if (remap[m] != std::numeric_limits<std::size_t>::max()) kept.push_back(remap[m]);
        if (kept.size() < 3) {
            for (std::size_t m : kept) marks[m].radial.reset();
            continue;
        }
        pc.members = std::move(kept);
        circles.push_back(std::move(pc));
    }
    g.marks = std::move(marks);
    g.circles = std::move(circles);
    return removed;
}

std::optional<std::pair<bool, std::size_t>> nearestCenter(const CenterGeometry& g, Point2 p, double tolerance, double reach) {
    std::optional<std::pair<bool, std::size_t>> best;
    double bestD = tolerance;
    for (std::size_t i = 0; i < g.marks.size(); ++i) {
        const CenterMark& m = g.marks[i];
        const double h = m.radius + reach;
        double d;
        if (m.radial) {
            d = distanceToSegment(p, minus(m.center, times(h, *m.radial)), plus(m.center, times(h, *m.radial)));
        } else {
            d = std::min(distanceToSegment(p, {m.center.x - h, m.center.y}, {m.center.x + h, m.center.y}),
                         distanceToSegment(p, {m.center.x, m.center.y - h}, {m.center.x, m.center.y + h}));
        }
        if (d <= bestD) {
            bestD = d;
            best = {true, i};
        }
    }
    for (std::size_t i = 0; i < g.axes.size(); ++i) {
        const AxisLine& a = g.axes[i];
        const Point2 d = minus(a.b, a.a);
        const double l = len(d);
        const Point2 u = l < kEps ? Point2{0, 0} : times(1.0 / l, d);
        const double dist = distanceToSegment(p, minus(a.a, times(reach, u)), plus(a.b, times(reach, u)));
        if (dist <= bestD) {
            bestD = dist;
            best = {false, i};
        }
    }
    return best;
}

}  // namespace bendcore::drawing_v2::views
