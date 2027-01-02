// Broken section and section by a plane at an angle (A1c, format v9; GOST 2.305-2008, sect. 6 - the clause number is not
// verified, see docs/STANDARDS_VERIFICATION.md; docs/drawing/SECTIONS_LEVEL2.md, section 8).
//
// The cutting line is a polyline in the marking view. Every segment is a vertical plane (parallel to the direction of
// the marking view); it cuts the strip of the model between the bisector planes of the neighbouring bends (section_cuts.cpp,
// detail::stripSection) and is projected on its own view. The pictures are joined by a shift along the common horizontal axis:
// the turn of a plane round the axis of the bend (GOST: "the planes are turned until they coincide") is a shift in the picture,
// because the vertical axis of every segment view is the direction of the marking view.

#include <bendcore/drawing_v2/sections.hpp>
#include <bendcore/drawing_v2/view_sheet.hpp>

#include "views_internal.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <type_traits>
#include <variant>

namespace bendcore::drawing_v2::views {

namespace {

Vec3 unit3(Vec3 a) { return (1.0 / length(a)) * a; }

Point2 shifted(Point2 p, double dx) { return {p.x + dx, p.y}; }

Curve2 shiftCurve(const Curve2& c, double dx) {
    return std::visit(
        [dx](const auto& g) -> Curve2 {
            using T = std::decay_t<decltype(g)>;
            if constexpr (std::is_same_v<T, LineSeg>) {
                return LineSeg{shifted(g.a, dx), shifted(g.b, dx)};
            } else if constexpr (std::is_same_v<T, Arc>) {
                Arc a = g;
                a.center = shifted(g.center, dx);
                return a;
            } else if constexpr (std::is_same_v<T, Circle>) {
                Circle k = g;
                k.center = shifted(g.center, dx);
                return k;
            } else {
                Polyline p = g;
                for (Point2& q : p.points) q = shifted(q, dx);
                return p;
            }
        },
        c);
}

// Where two lines p + t d cross; nullopt for parallel lines.
std::optional<Point2> lineCross(Point2 p, Point2 d, Point2 q, Point2 e) {
    const double den = d.x * e.y - d.y * e.x;
    if (std::abs(den) < 1e-12) return std::nullopt;
    const double t = ((q.x - p.x) * e.y - (q.y - p.y) * e.x) / den;
    return Point2{p.x + t * d.x, p.y + t * d.y};
}

}  // namespace

Result<std::vector<BrokenSegment>> brokenSectionSegments(const ViewFrame& mark, const std::vector<Point2>& path, bool flip) {
    using R = Result<std::vector<BrokenSegment>>;
    if (path.size() < 2) return R::failure(ErrorCode::InvalidInput, "broken section: the path needs at least two points");
    std::vector<Point2> pts = path;
    for (const Point2& p : pts)
        if (!std::isfinite(p.x) || !std::isfinite(p.y))
            return R::failure(ErrorCode::InvalidInput, "broken section: a path point is not finite");
    if (flip) std::reverse(pts.begin(), pts.end());
    const Vec3 up = mark.up();
    std::vector<BrokenSegment> segs;
    double offset = 0.0;
    for (std::size_t i = 0; i + 1 < pts.size(); ++i) {
        const double dx = pts[i + 1].x - pts[i].x, dy = pts[i + 1].y - pts[i].y;
        const double len = std::hypot(dx, dy);
        if (!(len > 1e-6)) return R::failure(ErrorCode::InvalidInput, "broken section: neighbouring path points coincide");
        BrokenSegment s;
        s.from = pts[i];
        s.to = pts[i + 1];
        s.length = len;
        s.offset = offset;
        offset += len;
        s.direction = unit3((dx / len) * mark.right + (dy / len) * up);
        s.sight = unit3(cross(mark.toward, s.direction));
        // up = toward x right = mark.toward for every segment: the verticals of all pictures coincide.
        s.frame = ViewFrame{-1.0 * s.sight, s.direction};
        segs.push_back(s);
    }
    for (std::size_t i = 0; i + 1 < segs.size(); ++i)
        if (length(segs[i].direction + segs[i + 1].direction) < 0.1)
            return R::failure(ErrorCode::InvalidInput, "broken section: the path turns back on itself");
    return segs;
}

Result<SectionView> brokenSectionShape(const kernel::Shape& shape, const ViewFrame& mark, const std::vector<Point2>& path, bool flip,
                                       SectionKind kind, const HlrOptions& options, const std::vector<SectionParts>& parts) {
    using R = Result<SectionView>;
    if (shape.isNull()) return R::failure(ErrorCode::InvalidInput, "broken section: shape is null");
    auto sr = brokenSectionSegments(mark, path, flip);
    if (!sr) return sr.error();
    const std::vector<BrokenSegment>& segs = sr.value();
    if (!parts.empty() && parts.size() != segs.size())
        return R::failure(ErrorCode::InvalidInput, "broken section: one SectionParts per segment (" + std::to_string(segs.size()) + ")");
    auto bbox = shape.boundingBox();
    if (!bbox) return bbox.error();
    // Bisector plane of the bend k (between segments k-1 and k): through the bend, normal - the mean direction. Two bends whose
    // bisector planes cross inside the footprint of the model make the strips overlap.
    Box2 foot;
    for (int c = 0; c < 8; ++c) {
        const Vec3 corner{(c & 1) ? bbox.value().max[0] : bbox.value().min[0], (c & 2) ? bbox.value().max[1] : bbox.value().min[1],
                          (c & 4) ? bbox.value().max[2] : bbox.value().min[2]};
        foot.add(mark.project(corner));
    }
    auto bisector = [&](std::size_t k, Point2& dirOut) {
        // direction of the bisector line in the marking view: across the mean direction
        const Vec3 m = unit3(segs[k - 1].direction + segs[k].direction);
        dirOut = {-dot(m, mark.up()), dot(m, mark.right)};
    };
    for (std::size_t k = 1; k + 1 < segs.size(); ++k) {
        Point2 d1, d2;
        bisector(k, d1);
        bisector(k + 1, d2);
        if (auto x = lineCross(segs[k].from, d1, segs[k + 1].from, d2)) {
            const double tol = 1e-6;
            if (x->x >= foot.minX - tol && x->x <= foot.maxX + tol && x->y >= foot.minY - tol && x->y <= foot.maxY + tol)
                return R::failure(ErrorCode::InvalidInput, "broken section: the strips of the segments overlap inside the model");
        }
    }

    auto to3 = [&](Point2 p) { return p.x * mark.right + p.y * mark.up(); };
    SectionView out;
    out.view.frame = segs.front().frame;
    const double x0 = segs.front().frame.project(to3(segs.front().from)).x;
    for (std::size_t i = 0; i < segs.size(); ++i) {
        const BrokenSegment& s = segs[i];
        std::vector<detail::StripBound> bounds;
        if (i > 0) {
            const Vec3 m = unit3(segs[i - 1].direction + s.direction);
            bounds.push_back({to3(s.from), -1.0 * m});  // before the bend: the side of the previous segment is cut away
        }
        if (i + 1 < segs.size()) {
            const Vec3 m = unit3(s.direction + segs[i + 1].direction);
            bounds.push_back({to3(s.to), m});
        }
        const SectionParts p = parts.empty() ? SectionParts{} : parts[i];
        auto sv = detail::stripSection(shape, s.frame, CuttingPlane{to3(s.from), s.sight}, bounds, kind, options, p);
        if (!sv)
            return R::failure(sv.error().code, "broken section: segment " + std::to_string(i + 1) + ": " + sv.error().message);
        const double dx = x0 + s.offset - s.frame.project(to3(s.from)).x;
        SectionSegment seg;
        seg.remaining = sv.value().remaining;
        seg.frame = s.frame;
        seg.shiftX = dx;
        out.segments.push_back(std::move(seg));
        {
            ProjectionAlternative alt{s.frame, dx, {}};
            for (const detail::StripBound& b : bounds) alt.strip.emplace_back(b.point, b.outward);
            out.view.alternatives.push_back(std::move(alt));
        }
        for (ViewEdge e : sv.value().view.edges) {
            e.curve = shiftCurve(e.curve, dx);
            out.view.edges.push_back(std::move(e));
        }
        for (const auto& region : sv.value().regions) {
            auto moved = region;
            for (auto& loop : moved)
                for (Point2& q : loop) q = shifted(q, dx);
            out.regions.push_back(std::move(moved));
        }
        out.regionOwner.insert(out.regionOwner.end(), sv.value().regionOwner.begin(), sv.value().regionOwner.end());
        out.sectionArea += sv.value().sectionArea;
        out.view.stats.milliseconds += sv.value().view.stats.milliseconds;
        out.view.stats.rawPieces += sv.value().view.stats.rawPieces;
        if (i == 0) out.remaining = sv.value().remaining;
    }
    detail::removeOverlaps(out.view.edges);
    out.view.bounds = detail::boundsOf(out.view.edges);
    return out;
}

Result<CenterGeometry> brokenCenterGeometry(const SectionView& section, double minSweepRad) {
    using R = Result<CenterGeometry>;
    CenterGeometry all;
    for (const SectionSegment& seg : section.segments) {
        auto cg = findCenterGeometry(seg.remaining, seg.frame, minSweepRad);
        if (!cg) return cg.error();
        CenterGeometry g = std::move(cg).value();
        const std::size_t markBase = all.marks.size();
        for (CenterMark m : g.marks) {
            m.center = shifted(m.center, seg.shiftX);
            all.marks.push_back(m);
        }
        for (AxisLine a : g.axes) {
            a.a = shifted(a.a, seg.shiftX);
            a.b = shifted(a.b, seg.shiftX);
            all.axes.push_back(a);
        }
        for (PitchCircle c : g.circles) {
            c.center = shifted(c.center, seg.shiftX);
            for (std::size_t& k : c.members) k += markBase;
            all.circles.push_back(std::move(c));
        }
    }
    return all;
}

Result<int> renderBrokenPlaneMark(Drawing& drawing, const SheetView& parent, const std::vector<BrokenSegment>& segments,
                                  const std::string& letter, double strokeLen, const RenderOptions& o) {
    using R = Result<int>;
    if (segments.empty()) return R::failure(ErrorCode::InvalidInput, "broken plane mark: no segments");
    if (!(strokeLen >= 8.0 && strokeLen <= 20.0))
        return R::failure(ErrorCode::InvalidInput, "broken plane mark: stroke length must be 8..20 mm (GOST 2.303)");
    Status st = ensureViewLayers(drawing, o);
    if (!st) return st.error();
    auto sheetPoint = [&](Point2 p) { return parent.toSheet(p); };
    auto sub = [](Point2 a, Point2 b) { return Point2{a.x - b.x, a.y - b.y}; };
    auto madd = [](Point2 a, double k, Point2 d) { return Point2{a.x + k * d.x, a.y + k * d.y}; };
    auto unit = [](Point2 d) {
        const double l = std::hypot(d.x, d.y);
        return Point2{d.x / l, d.y / l};
    };
    const Box2 box = parent.sheetBounds();
    int strokes = 0;
    auto add = [&](Geometry g, LineType t) { return drawing.add(Entity{std::move(g), o.symbolLayer, t}); };
    // End marks (GOST 2.305, sect. 6): the cutting line is extended to the bounds of the marking view; the stroke stands 1 mm outside,
    // the arrow of the sight (head 5 mm, half-width 1.25 mm, shaft 12 mm) 2.5 mm from the outer end, the letter beside it.
    const double clear = 1.0, fromEnd = 2.5, shaft = 12.0, head = 5.0, halfW = 1.25;
    for (int end = 0; end < 2; ++end) {
        const BrokenSegment& s = end == 0 ? segments.front() : segments.back();
        const Point2 at = sheetPoint(end == 0 ? s.from : s.to);
        const Point2 along = unit(sub(sheetPoint(s.to), sheetPoint(s.from)));
        const Point2 outward = end == 0 ? Point2{-along.x, -along.y} : along;
        // Walk from the end point outward to the bounds of the marking view (no walk when the end point is outside).
        double t = 0.0;
        if (at.x >= box.minX && at.x <= box.maxX && at.y >= box.minY && at.y <= box.maxY) {
            t = 1e300;
            if (outward.x > 1e-12) t = std::min(t, (box.maxX - at.x) / outward.x);
            if (outward.x < -1e-12) t = std::min(t, (box.minX - at.x) / outward.x);
            if (outward.y > 1e-12) t = std::min(t, (box.maxY - at.y) / outward.y);
            if (outward.y < -1e-12) t = std::min(t, (box.minY - at.y) / outward.y);
            if (!(t < 1e299)) t = 0.0;
        }
        const Point2 edge = madd(at, t, outward);
        const Point2 inner = madd(edge, clear, outward);
        const Point2 outer = madd(inner, strokeLen, outward);
        // Looking direction in the marking view (view coordinates; the sheet scale is positive).
        const Vec3 up = parent.view.frame.up();
        Point2 sd{dot(s.sight, parent.view.frame.right), dot(s.sight, up)};
        sd = unit(sd);
        const Point2 perp{-sd.y, sd.x};
        const Point2 tip = madd(outer, -fromEnd, outward);
        const Point2 tail = madd(tip, -shaft, sd);
        const Point2 base = madd(tip, -head, sd);
        if (auto a = add(LineSeg{inner, outer}, LineType::Open); !a) return a.error();
        if (auto a = add(LineSeg{tail, base}, LineType::SolidThin); !a) return a.error();
        if (auto a = add(Polyline{{tip, madd(base, halfW, perp), madd(base, -halfW, perp)}, true}, LineType::SolidThin); !a) return a.error();
        Text txt;
        txt.position = madd(madd(tip, -0.5 * shaft, sd), fromEnd + 0.5 * o.letterHeight, outward);
        txt.utf8 = letter;
        txt.height = o.letterHeight;
        txt.hAlign = HAlign::Center;
        txt.vAlign = VAlign::Middle;
        if (auto a = add(std::move(txt), LineType::SolidThin); !a) return a.error();
        ++strokes;
    }
    // Bends: a stroke along each of the two segments, from the bend, strokeLen long, or half of the segment when it is shorter (not below 8 mm: GOST 2.303 limit of the open line).
    for (std::size_t k = 1; k < segments.size(); ++k) {
        const Point2 v = sheetPoint(segments[k].from);
        const Point2 back = sheetPoint(segments[k - 1].from), fwd = sheetPoint(segments[k].to);
        for (const Point2 far : {back, fwd}) {
            const double len = std::hypot(far.x - v.x, far.y - v.y);
            const Point2 d = unit(sub(far, v));
            if (auto a = add(LineSeg{v, madd(v, std::clamp(0.5 * len, 8.0, strokeLen), d)}, LineType::Open); !a) return a.error();
            ++strokes;
        }
    }
    return strokes;
}

}  // namespace bendcore::drawing_v2::views
