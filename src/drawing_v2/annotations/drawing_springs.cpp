// Images of helical compression springs (GOST 2.401-68): see include/bendcore/drawing_v2/drawing_springs.hpp.

#include <bendcore/drawing_v2/drawing_springs.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace bendcore::drawing_v2::annotations {

namespace {

constexpr double kPi = 3.14159265358979323846;

Point2 add(Point2 a, Point2 b) { return {a.x + b.x, a.y + b.y}; }
Point2 mul(double k, Point2 a) { return {k * a.x, k * a.y}; }

struct Frame {
    Point2 c, u, w;
    double k;
    Point2 at(double s, double t) const { return add(c, add(mul(s * k, u), mul(t * k, w))); }
};

using Interval = std::pair<double, double>;  // angles in the local (u, w) basis, radians

// Parts of a circle (centre axial coordinate sc, radius r) with s in [lo, hi], as angle intervals
// within [-pi, pi] (angle measured from the axis direction u towards w).
std::vector<Interval> keptIntervals(double sc, double r, double lo, double hi) {
    const double a = std::acos(std::clamp((lo - sc) / r, -1.0, 1.0));  // s >= lo  <=>  |phi| <= a
    const double b = std::acos(std::clamp((hi - sc) / r, -1.0, 1.0));  // s <= hi  <=>  |phi| >= b
    if (!(a > b)) return {};
    return {{b, a}, {-a, -b}};
}

}  // namespace

std::optional<SpringInfo> recognizeSpring(const modeling::NamedShape& map, std::string* why) {
    if (map.isNull()) return std::nullopt;
    const auto end1 = map.find(modeling::ElementKind::Face, "Spring:End1");
    if (!end1 || !map.find(modeling::ElementKind::Face, "Spring:End2")) return std::nullopt;
    const modeling::ElementRecord& r = map.record(modeling::ElementKind::Face, *end1);
    auto attr = [&](const char* key) -> std::optional<double> {
        for (const auto& [k, v] : r.attributes)
            if (k == key) {
                try {
                    return std::stod(v);
                } catch (const std::exception&) {
                    return std::nullopt;
                }
            }
        return std::nullopt;
    };
    const auto d = attr("standard.d"), D = attr("standard.D"), n = attr("standard.n"), n1 = attr("standard.n1"),
               l0 = attr("standard.l0");
    if (!d || !D || !n || !n1 || !l0) {
        if (why) *why = "the spring has no parameters d, D, n, n1, l0 in its attributes";
        return std::nullopt;
    }
    SpringInfo s;
    s.wire = *d;
    s.meanDiameter = *D;
    s.activeCoils = *n;
    s.endCoils = *n1 - *n;
    s.freeLength = *l0;
    s.origin = {0, 0, 0};
    s.axis = {0, 0, 1};
    // The hand of the coil: the springs of the library are right-hand and carry no record of it; a model that
    // writes "standard.hand" = "left" is drawn left-hand. Geometry of the helix is not examined.
    for (const auto& [k, v] : r.attributes)
        if (k == "standard.hand" && v == "left") s.rightHand = false;
    if (!validateSpring(s).ok()) {
        if (why) *why = "the spring parameters are not consistent: " + validateSpring(s).error().message;
        return std::nullopt;
    }
    return s;
}

Status validateSpring(const SpringInfo& s) {
    if (!(s.wire > 0 && s.meanDiameter > s.wire && s.freeLength > 0 && s.activeCoils >= 1))
        return Status::failure(ErrorCode::InvalidInput, "spring wire, diameter, length or coils are out of range");
    if (!(s.endCoils >= 1 && s.endCoils <= 4))
        return Status::failure(ErrorCode::InvalidInput, "the number of end coils must be from 1 to 4");
    if (!(springPitch(s) > s.wire))
        return Status::failure(ErrorCode::InvalidInput, "the pitch of the spring is not larger than the wire");
    return okStatus();
}

double springPitch(const SpringInfo& s) { return (s.freeLength - (s.endCoils - 0.5) * s.wire) / s.activeCoils; }

std::vector<SpringCrossing> springCrossings(const SpringInfo& s) {
    std::vector<SpringCrossing> out;
    const double t = springPitch(s);
    const int steps = std::max(1, int(std::lround(2.0 * (s.activeCoils + s.endCoils))));
    const int support = std::clamp(int(std::lround(s.endCoils)), 0, steps / 2);  // half-turns per end
    std::vector<double> z{-s.wire / 4};
    for (int j = 0; j < steps; ++j) z.push_back(z.back() + ((j < support || j >= steps - support) ? s.wire : t) / 2);
    // Fractional turn counts: stretch the centre line so that the last centre is d/4 above the last face.
    const double span = z.back() - z.front(), want = s.freeLength + s.wire / 2;
    for (double& v : z) v = z.front() + (v - z.front()) * want / span;
    for (int j = 0; j <= steps; ++j) out.push_back({z[std::size_t(j)], j % 2 == 0 ? 1 : -1});
    return out;
}

std::vector<SpringImage> springImages(const std::vector<SpringInfo>& springs, const views::ViewFrame& frame, double tol) {
    std::vector<SpringImage> out;
    for (std::size_t i = 0; i < springs.size(); ++i) {
        const SpringInfo& sp = springs[i];
        const double along = views::dot(sp.axis, frame.toward);
        SpringImage img;
        img.spring = i;
        img.info = sp;
        img.origin = frame.project(sp.origin);
        if (std::abs(along) <= tol) {
            const Point2 a = frame.project(sp.axis);
            const double n = std::hypot(a.x, a.y);
            if (!(n > 0)) continue;
            img.axis = {a.x / n, a.y / n};
            img.view = SpringView::Axial;
        } else if (std::abs(along) >= 1.0 - tol) {
            img.view = SpringView::EndOn;
        } else {
            continue;
        }
        out.push_back(img);
    }
    return out;
}

std::vector<SpringImage> springImagesInSection(const std::vector<SpringInfo>& springs, const views::ViewFrame& frame,
                                               const views::CuttingPlane& plane, double tol) {
    std::vector<SpringImage> out;
    const double n = views::length(plane.sight);
    if (!(n > 0)) return out;
    for (const SpringImage& img : springImages(springs, frame, tol)) {
        if (img.view != SpringView::Axial) continue;
        const SpringInfo& sp = img.info;
        if (std::abs(views::dot(sp.origin - plane.point, plane.sight) / n) > 1e-6) continue;
        if (std::abs(views::dot(sp.axis, plane.sight)) > tol * n) continue;
        out.push_back(img);
    }
    return out;
}

std::vector<SymbolLine> springLines(const SpringImage& img, const views::SheetView& view, const views::RenderOptions& o,
                                    const SpringOptions& style) {
    std::vector<SymbolLine> out;
    const SpringInfo& sp = img.info;
    const Frame F{view.toSheet(img.origin), img.axis, {-img.axis.y, img.axis.x}, view.scale};
    const double R = sp.meanDiameter / 2, r = sp.wire / 2;
    auto thick = [&](std::variant<LineSeg, Arc, Circle> c) { out.push_back({c, LineType::SolidThick, o.visibleLayer}); };

    if (img.view == SpringView::EndOn) {
        thick(Circle{F.c, (R + r) * F.k});
        thick(Circle{F.c, (R - r) * F.k});
        return out;
    }

    const std::vector<SpringCrossing> cr = springCrossings(sp);
    const int N = int(cr.size());
    const bool abbreviate = sp.activeCoils + sp.endCoils > style.abbreviateAbove && N > 2 * style.keptCrossingsPerEnd + 1;
    const int keep = style.keptCrossingsPerEnd;
    auto shown = [&](int j) { return !abbreviate || j < keep || j >= N - keep; };
    const double lo = 0.0, hi = sp.freeLength;
    const double theta = std::atan2(F.u.y, F.u.x);  // sheet angle of the local axis

    auto arcOf = [&](const Point2 c, double a0, double a1) {
        // local angles (radians, a0 < a1) to a sheet arc counter-clockwise
        if (a1 - a0 >= 2 * kPi - 1e-12) return thick(Circle{c, r * F.k});
        thick(Arc{c, r * F.k, (theta + a0) * 180.0 / kPi, (theta + a1) * 180.0 / kPi});
    };

    // Segment [p, q] in local (s, t) coordinates clipped to s in [lo, hi].
    auto clippedSegment = [&](double s0, double t0, double s1, double t1) {
        double u0 = 0, u1 = 1;
        const double ds = s1 - s0;
        if (std::abs(ds) < 1e-12) {
            if (s0 < lo || s0 > hi) return;
        } else {
            double ua = (lo - s0) / ds, ub = (hi - s0) / ds;
            if (ua > ub) std::swap(ua, ub);
            u0 = std::max(u0, ua);
            u1 = std::min(u1, ub);
            if (!(u1 > u0)) return;
        }
        thick(LineSeg{F.at(s0 + u0 * ds, t0 + u0 * (t1 - t0)), F.at(s0 + u1 * ds, t0 + u1 * (t1 - t0))});
    };
    // Tangent lines of the half-turn between consecutive crossings j and j+1.
    auto tangents = [&](int j) {
        const double ds = cr[std::size_t(j + 1)].s - cr[std::size_t(j)].s;
        const double dt = (cr[std::size_t(j + 1)].side - cr[std::size_t(j)].side) * R;
        const double len = std::hypot(ds, dt);
        const double ns = -dt / len * r, nt = ds / len * r;  // normal of the tangent offset, length r
        for (double sg : {1.0, -1.0})
            clippedSegment(cr[std::size_t(j)].s + sg * ns, cr[std::size_t(j)].side * R + sg * nt,
                           cr[std::size_t(j + 1)].s + sg * ns, cr[std::size_t(j + 1)].side * R + sg * nt);
    };

    for (int j = 0; j < N; ++j) {
        if (!shown(j)) continue;
        const double sc = cr[std::size_t(j)].s, side = cr[std::size_t(j)].side;
        const Point2 c = F.at(sc, side * R);
        const std::vector<Interval> kept = keptIntervals(sc, r, lo, hi);
        if (style.style == SpringStyle::Section) {
            const bool clipLo = sc - r < lo, clipHi = sc + r > hi;
            if (!clipLo && !clipHi) {
                thick(Circle{c, r * F.k});
            } else if (!kept.empty()) {
                const double a = kept[0].second, b = kept[0].first;
                if (clipLo && !clipHi) {
                    arcOf(c, -a, a);
                    thick(LineSeg{F.at(lo, side * R + r * std::sin(a)), F.at(lo, side * R - r * std::sin(a))});
                } else if (clipHi && !clipLo) {
                    arcOf(c, b, 2 * kPi - b);
                    thick(LineSeg{F.at(hi, side * R + r * std::sin(b)), F.at(hi, side * R - r * std::sin(b))});
                } else {  // both planes cut the wire section
                    arcOf(c, b, a);
                    arcOf(c, -a, -b);
                    thick(LineSeg{F.at(lo, side * R + r * std::sin(a)), F.at(lo, side * R - r * std::sin(a))});
                    thick(LineSeg{F.at(hi, side * R + r * std::sin(b)), F.at(hi, side * R - r * std::sin(b))});
                }
            }
        } else if (!kept.empty()) {
            // Exterior: the outer half of the wire section (away from the axis).
            for (const Interval& iv : kept) {
                const bool outer = side > 0 ? iv.first >= 0 : iv.second <= 0;
                if (outer && iv.second - iv.first > 1e-9) arcOf(c, iv.first, iv.second);
            }
        }
    }
    // Back half-turns (section) or front half-turns (exterior): the wire passes from a crossing on one side
    // to the next one on the other side. In the (u, w) frame the near half-turns of a right-hand helix are
    // the even ones (crossing 0 on the +w side, w = u rotated by +90 degrees, seen from the viewer).
    const int parity = (style.style == SpringStyle::Section) == sp.rightHand ? 1 : 0;
    for (int j = 0; j + 1 < N; ++j)
        if (j % 2 == parity && shown(j) && shown(j + 1)) tangents(j);

    if (abbreviate) {  // thin dash-dot lines through the centres of the omitted wire sections
        for (int side : {1, -1}) {
            int last = -1, first = -1;
            for (int j = 0; j < N; ++j)
                if (cr[std::size_t(j)].side == side && shown(j)) {
                    if (j < keep) last = j;
                    else if (first < 0 && j >= N - keep) first = j;
                }
            if (last >= 0 && first >= 0)
                out.push_back({LineSeg{F.at(cr[std::size_t(last)].s, side * R), F.at(cr[std::size_t(first)].s, side * R)},
                               LineType::DashDotThin, o.centerLayer});
        }
    }
    return out;
}

Status renderSprings(Drawing& drawing, const views::SheetView& view, const std::vector<SpringImage>& images,
                     const views::RenderOptions& options, const SpringOptions& style) {
    for (const SpringImage& img : images)
        if (auto st = renderSymbolLines(drawing, springLines(img, view, options, style), options); !st) return st;
    return okStatus();
}

views::SectionView withUnsectionedSprings(const views::SectionView& section, const std::vector<SpringImage>& images,
                                          const EdgeChildOf& childOf) {
    if (images.empty()) return section;
    std::vector<std::size_t> children;
    for (const SpringImage& i : images) children.push_back(i.info.child);
    auto isSpring = [&](std::size_t c) { return std::find(children.begin(), children.end(), c) != children.end(); };
    views::SectionView out = section;
    out.regions.clear();
    out.regionOwner.clear();
    for (std::size_t i = 0; i < section.regions.size(); ++i) {
        const int owner = i < section.regionOwner.size() ? section.regionOwner[i] : 0;
        if (owner >= 0 && isSpring(std::size_t(owner))) continue;
        out.regions.push_back(section.regions[i]);
        out.regionOwner.push_back(owner);
    }
    std::erase_if(out.view.edges, [&](const views::ViewEdge& e) {
        const auto c = childOf(e);
        return c && isSpring(*c);
    });
    return out;
}

}  // namespace bendcore::drawing_v2::annotations
