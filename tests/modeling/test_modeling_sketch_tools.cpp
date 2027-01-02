// Sketch editing tools and profiles of the new sketch geometry: trim, extend, offset, mirror,
// patterns, fillet and chamfer (coordinates against analytic values); profile with tangent arcs
// (area against the formula) and with a B-spline (area against a numerical integral).
// docs/modeling/SKETCH.md.

#include <bendcore/modeling/sketch_tools.hpp>

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <functional>
#include <numbers>
#include <vector>

using namespace bendcore::modeling;
using bendcore::sketch2d::Id;

namespace {

constexpr double kPi = std::numbers::pi;
constexpr double kTol = 1e-8;

SketchPlacement xy() { return SketchPlacement::fromPlane(gp_Pln()); }

void expectPoint(const BoundSketch& b, Id p, double x, double y, double tol = kTol) {
    EXPECT_NEAR(b.sketch().point(p).x, x, tol) << "point " << p;
    EXPECT_NEAR(b.sketch().point(p).y, y, tol) << "point " << p;
}

Id fixedPoint(BoundSketch& b, double x, double y) {
    const Id p = b.sketch().add_point(x, y);
    b.sketch().fix_point(p);
    return p;
}

double profileArea(const BoundSketch& b) {
    auto curves = b.curves();
    EXPECT_TRUE(curves.ok()) << (curves.ok() ? "" : curves.error().message);
    if (!curves.ok()) return -1;
    auto profile = SketchProfile::build(xy(), curves.value());
    EXPECT_TRUE(profile.ok()) << (profile.ok() ? "" : profile.error().message);
    if (!profile.ok()) return -1;
    double area = 0;
    for (std::size_t r : profile.value().materialRegions()) area += profile.value().regions()[r].area;
    return area;
}

void expectSatisfied(const BoundSketch& b) {
    const auto& s = b.sketch();
    for (Id c = 1; c <= static_cast<Id>(s.constraint_count()); ++c) {
        EXPECT_LT(s.residual(c), 1e-7) << "constraint " << c << " (" << bendcore::sketch2d::to_string(s.constraint(c).kind) << ")";
    }
}

// Rectangle 40 x 20 with a fixed corner at the origin; entities bottom, right, top, left.
struct Rect {
    BoundSketch b;
    Id p0, p1, p2, p3;
    SketchEntityId bottom, right, top, left;
    Id width;
    Rect() {
        auto& s = b.sketch();
        p0 = fixedPoint(b, 0, 0);
        p1 = s.add_point(41, 1);
        p2 = s.add_point(39, 21);
        p3 = s.add_point(1, 19);
        bottom = b.addLine(p0, p1);
        right = b.addLine(p1, p2);
        top = b.addLine(p2, p3);
        left = b.addLine(p3, p0);
        s.constrain_horizontal(p0, p1);
        s.constrain_vertical(p1, p2);
        s.constrain_horizontal(p2, p3);
        s.constrain_vertical(p3, p0);
        width = s.constrain_distance(p0, p1, 40);
        s.constrain_distance(p1, p2, 20);
    }
};

}  // namespace

TEST(SketchProfileGeometry, SlotWithTangentArcs) {
    // Obround: two lines tangent to two arcs of radius R, centres L apart. Area 2RL + πR².
    BoundSketch b;
    auto& s = b.sketch();
    const double R = 8, L = 30;
    const Id c1 = fixedPoint(b, 0, 0);
    const Id c2 = s.add_point(31, 0.5);
    const Id pa = s.add_point(0.4, -7.5), pb = s.add_point(29, -8.4), pc = s.add_point(31.5, 7.7), pd = s.add_point(-0.6, 8.2);
    const auto bottom = b.addLine(pa, pb);
    const auto right = b.addArc(c2, pb, pc, true);
    const auto top = b.addLine(pc, pd);
    const auto left = b.addArc(c1, pd, pa, true);
    s.constrain_horizontal(c1, c2);
    s.constrain_distance(c1, c2, L);
    s.constrain_radius_of(b.entity(left).geo, R);
    s.constrain_equal(b.entity(left).geo, b.entity(right).geo);
    for (auto [l, a] : {std::pair{bottom, right}, {bottom, left}, {top, right}, {top, left}}) {
        s.constrain_tangent(b.entity(l).geo, b.entity(a).geo);
    }
    const auto r = b.solve();
    EXPECT_EQ(r.dof, 0) << r.status;
    EXPECT_EQ(r.status, "определено");
    expectPoint(b, pa, 0, -R);
    expectPoint(b, pb, L, -R);
    expectPoint(b, pc, L, R);
    expectPoint(b, pd, 0, R);
    EXPECT_NEAR(profileArea(b), 2 * R * L + kPi * R * R, 1e-6);

    // The arcs are native: changing the radius dimension keeps tangency and the formula.
    s.set_constraint_value(3, 5);
    ASSERT_EQ(b.solve().status, "определено");
    EXPECT_NEAR(profileArea(b), 2 * 5 * L + kPi * 25, 1e-6);
}

TEST(SketchProfileGeometry, BSplineInProfileAgainstNumericalIntegral) {
    // Clamped cubic B-spline (Bézier) from (0,0) to (40,0) closed by a line.
    BoundSketch b;
    auto& s = b.sketch();
    const double poles[4][2] = {{0, 0}, {10, 30}, {30, 30}, {40, 0}};
    bendcore::sketch2d::BSplineData d;
    for (const auto& p : poles) d.poles.push_back(fixedPoint(b, p[0], p[1]));
    d.degree = 3;
    d.knots = {0, 1};
    d.multiplicities = {4, 4};
    b.addBSpline(d);
    b.addLine(d.poles.back(), d.poles.front());
    // Area under the curve by Simpson's rule on ∫ y dx = ∫ y(t) x'(t) dt over the Bernstein form.
    auto bern = [&](double t, int axis) {
        const double u = 1 - t;
        return u * u * u * poles[0][axis] + 3 * u * u * t * poles[1][axis] + 3 * u * t * t * poles[2][axis] +
               t * t * t * poles[3][axis];
    };
    auto dx = [&](double t) {
        const double u = 1 - t;
        return 3 * (u * u * (poles[1][0] - poles[0][0]) + 2 * u * t * (poles[2][0] - poles[1][0]) + t * t * (poles[3][0] - poles[2][0]));
    };
    const int n = 2000;
    double integral = 0;
    for (int i = 0; i <= n; ++i) {
        const double t = static_cast<double>(i) / n;
        const double w = (i == 0 || i == n) ? 1 : (i % 2 ? 4 : 2);
        integral += w * bern(t, 1) * dx(t);
    }
    integral /= 3.0 * n;
    // Exact value of the polynomial integral (rational arithmetic on the power-basis form): 630.
    EXPECT_NEAR(integral, 630, 1e-6);
    EXPECT_NEAR(profileArea(b), integral, 1e-6);
}

TEST(SketchProfileGeometry, ConstructionGeometryIsNotInTheProfile) {
    Rect r;
    auto& s = r.b.sketch();
    const Id c = s.add_point(20, 10);
    const auto circle = r.b.addCircle(c, 30, true);  // crosses every side, but construction
    ASSERT_EQ(r.b.solve().dof, 3);
    EXPECT_NEAR(profileArea(r.b), 800, 1e-9);
    EXPECT_TRUE(s.is_construction(r.b.entity(circle).geo));
}

TEST(SketchTools, TrimLineAtCrossingAndSplit) {
    BoundSketch b;
    auto& s = b.sketch();
    const auto l1 = b.addLine(fixedPoint(b, 0, 0), fixedPoint(b, 20, 0));
    const auto l2 = b.addLine(fixedPoint(b, 10, -5), fixedPoint(b, 10, 5));
    auto t = trimEntity(b, l1, {15, 0});
    ASSERT_TRUE(t.ok()) << t.error().message;
    EXPECT_EQ(t.value().modified, (std::vector<SketchEntityId>{l1}));
    const auto& e1 = b.entity(l1);
    expectPoint(b, e1.start, 0, 0);
    expectPoint(b, e1.end, 10, 0);
    ASSERT_EQ(t.value().constraints.size(), 1u);
    EXPECT_EQ(s.constraint(t.value().constraints[0]).kind, bendcore::sketch2d::ConstraintKind::PointOn);

    // Split: a horizontal line crossed by two verticals loses its middle piece.
    const auto l3 = b.addLine(fixedPoint(b, 0, 10), fixedPoint(b, 30, 10));
    b.addLine(fixedPoint(b, 12, 5), fixedPoint(b, 12, 15));
    b.addLine(fixedPoint(b, 20, 5), fixedPoint(b, 20, 15));
    auto split = trimEntity(b, l3, {15, 10});
    ASSERT_TRUE(split.ok()) << split.error().message;
    ASSERT_EQ(split.value().created.size(), 1u);
    const auto& piece = b.entity(split.value().created[0]);
    expectPoint(b, b.entity(l3).end, 12, 10);
    expectPoint(b, piece.start, 20, 10);
    expectPoint(b, piece.end, 30, 10);
    b.solve();
    expectSatisfied(b);

    // A piece without intersections removes the entity.
    const auto lone = b.addLine(fixedPoint(b, 100, 100), fixedPoint(b, 110, 100));
    auto gone = trimEntity(b, lone, {105, 100});
    ASSERT_TRUE(gone.ok());
    EXPECT_TRUE(b.entity(lone).removed);
    (void)l2;
}

TEST(SketchTools, TrimCircleKeepsTheOtherArc) {
    BoundSketch b;
    const Id c = fixedPoint(b, 0, 0);
    const auto circle = b.addCircle(c, 10);
    b.sketch().constrain_radius(b.entity(circle).circle, 10);
    b.addLine(fixedPoint(b, -20, 0), fixedPoint(b, 20, 0));
    auto t = trimEntity(b, circle, {0, 10});
    ASSERT_TRUE(t.ok()) << t.error().message;
    ASSERT_EQ(t.value().created.size(), 1u);
    const auto& arc = b.entity(t.value().created[0]);
    EXPECT_EQ(arc.kind, BoundSketch::EntityKind::Arc);
    EXPECT_TRUE(b.entity(circle).removed);
    expectPoint(b, arc.start, -10, 0);
    expectPoint(b, arc.end, 10, 0);
    EXPECT_TRUE(arc.counterClockwise);  // through (0, -10)
    const auto r = b.solve();
    EXPECT_EQ(r.dof, 0) << r.status;    // radius dimension moved to the arc
    EXPECT_NEAR(b.sketch().arc(arc.arc).radius, 10, kTol);
}

TEST(SketchTools, ExtendLineToCircle) {
    BoundSketch b;
    const auto line = b.addLine(fixedPoint(b, 0, 0), b.sketch().add_point(5, 0));
    b.sketch().constrain_horizontal(b.entity(line).start, b.entity(line).end);
    const auto circle = b.addCircle(fixedPoint(b, 20, 0), 5);
    b.sketch().constrain_radius(b.entity(circle).circle, 5);
    auto e = extendEntity(b, line, {4, 0});
    ASSERT_TRUE(e.ok()) << e.error().message;
    expectPoint(b, b.entity(line).end, 15, 0);
    const auto r = b.solve();
    EXPECT_EQ(r.dof, 0) << r.status;
    expectPoint(b, b.entity(line).end, 15, 0);
    EXPECT_FALSE(extendEntity(b, line, {0, 0}).ok()) << "nothing beyond the start";
}

TEST(SketchTools, OffsetClosedRectangleAndSlot) {
    Rect r;
    ASSERT_EQ(r.b.solve().status, "определено");
    // The rectangle runs counter-clockwise: offset to the right (negative) is outward.
    auto o = offsetChain(r.b, {r.bottom, r.right, r.top, r.left}, -5);
    ASSERT_TRUE(o.ok()) << o.error().message;
    ASSERT_EQ(o.value().created.size(), 4u);
    const auto& nb = r.b.entity(o.value().created[0]);
    const auto& nt = r.b.entity(o.value().created[2]);
    expectPoint(r.b, nb.start, -5, -5);
    expectPoint(r.b, nb.end, 45, -5);
    expectPoint(r.b, nt.start, 45, 25);
    expectPoint(r.b, nt.end, -5, 25);
    auto rep = r.b.solve();
    EXPECT_EQ(rep.dof, 0) << rep.status;
    expectSatisfied(r.b);
    // Width 40 -> 60: the offset follows.
    r.b.sketch().set_constraint_value(r.width, 60);
    ASSERT_TRUE(r.b.solve().converged);
    expectPoint(r.b, nb.end, 65, -5, 1e-7);

    // Slot (lines tangent to arcs): offset outward by 2 keeps the tangent joints.
    BoundSketch b;
    auto& s = b.sketch();
    const Id c1 = fixedPoint(b, 0, 0), c2 = fixedPoint(b, 30, 0);
    const Id pa = fixedPoint(b, 0, -8), pb = fixedPoint(b, 30, -8), pc = fixedPoint(b, 30, 8), pd = fixedPoint(b, 0, 8);
    const auto l1 = b.addLine(pa, pb);
    const auto a1 = b.addArc(c2, pb, pc, true);
    const auto l2 = b.addLine(pc, pd);
    const auto a2 = b.addArc(c1, pd, pa, true);
    auto so = offsetChain(b, {l1, a1, l2, a2}, -2);
    ASSERT_TRUE(so.ok()) << so.error().message;
    EXPECT_NEAR(profileArea(b), 2 * 10 * 30 + kPi * 100 - (2 * 8 * 30 + kPi * 64), 1e-6);
    const auto& oa = b.entity(so.value().created[1]);
    EXPECT_NEAR(s.arc(oa.arc).radius, 10, kTol);
    EXPECT_EQ(oa.center, c2);
}

TEST(SketchTools, FilletCornerFollowsDimensions) {
    Rect r;
    ASSERT_EQ(r.b.solve().status, "определено");
    auto f = filletCorner(r.b, r.right, r.top, 5);
    ASSERT_TRUE(f.ok()) << f.error().message;
    ASSERT_EQ(f.value().created.size(), 1u);
    const auto& arc = r.b.entity(f.value().created[0]);
    expectPoint(r.b, arc.center, 35, 15);
    expectPoint(r.b, r.b.entity(r.right).end, 40, 15);
    expectPoint(r.b, r.b.entity(r.top).start, 35, 20);
    const auto rep = r.b.solve();
    EXPECT_EQ(rep.status, "определено") << rep.dof;
    EXPECT_NEAR(profileArea(r.b), 800 - 25 + 25 * kPi / 4, 1e-6);
    // The corner stays as a virtual sharp: the width dimension still drives the sketch.
    r.b.sketch().set_constraint_value(r.width, 60);
    ASSERT_EQ(r.b.solve().status, "определено");
    expectPoint(r.b, arc.center, 55, 15, 1e-7);
    EXPECT_NEAR(profileArea(r.b), 1200 - 25 + 25 * kPi / 4, 1e-6);
    EXPECT_FALSE(filletCorner(r.b, r.bottom, r.left, 30).ok()) << "radius does not fit";
}

TEST(SketchTools, ChamferCorner) {
    Rect r;
    ASSERT_EQ(r.b.solve().status, "определено");
    auto c = chamferCorner(r.b, r.right, r.top, 4, 6);
    ASSERT_TRUE(c.ok()) << c.error().message;
    const auto& line = r.b.entity(c.value().created[0]);
    expectPoint(r.b, line.start, 40, 16);
    expectPoint(r.b, line.end, 34, 20);
    EXPECT_EQ(r.b.solve().status, "определено");
    EXPECT_NEAR(profileArea(r.b), 800 - 12, 1e-9);
}

TEST(SketchTools, MirrorReusesAxisPointsAndFollows) {
    BoundSketch b;
    auto& s = b.sketch();
    const Id a0 = fixedPoint(b, 0, -10), a1 = fixedPoint(b, 0, 10);
    const auto axis = b.addLine(a0, a1, true);
    const Id p = s.add_point(8, 3);
    const auto l1 = b.addLine(a0, p);
    const auto l2 = b.addLine(p, a1);
    const auto circle = b.addCircle(s.add_point(4, 0), 1);
    auto m = mirrorEntities(b, {l1, l2, circle, axis}, axis);
    ASSERT_TRUE(m.ok()) << m.error().message;
    ASSERT_EQ(m.value().created.size(), 3u);
    const auto& m1 = b.entity(m.value().created[0]);
    EXPECT_EQ(m1.start, a0);  // on the axis: reused
    expectPoint(b, m1.end, -8, 3);
    // Moving the original by constraints moves the image.
    s.constrain_distance_x(a0, p, 12);
    s.constrain_distance_y(a0, p, 15);
    s.constrain_fix(b.entity(circle).center);
    s.constrain_radius(b.entity(circle).circle, 2);
    const auto r = b.solve();
    EXPECT_EQ(r.dof, 0) << r.status;
    expectPoint(b, m1.end, -12, 5);
    EXPECT_NEAR(s.circle_radius(b.entity(m.value().created[2]).circle), 2, kTol);
    expectPoint(b, b.entity(m.value().created[2]).center, -4, 0);
}

TEST(SketchTools, LinearAndCircularPatterns) {
    BoundSketch b;
    auto& s = b.sketch();
    const auto circle = b.addCircle(fixedPoint(b, 0, 0), 2);
    s.constrain_radius(b.entity(circle).circle, 2);
    auto lp = linearPattern(b, {circle}, {10, 0}, 3);
    ASSERT_TRUE(lp.ok()) << lp.error().message;
    ASSERT_EQ(lp.value().created.size(), 2u);
    expectPoint(b, b.entity(lp.value().created[1]).center, 20, 0);
    EXPECT_EQ(b.solve().dof, 0);

    const Id o = fixedPoint(b, 100, 0);
    const auto spoke = b.addLine(fixedPoint(b, 110, 0), fixedPoint(b, 115, 0));
    auto cp = circularPattern(b, {spoke}, o, 4, 90);
    ASSERT_TRUE(cp.ok()) << cp.error().message;
    ASSERT_EQ(cp.value().created.size(), 3u);
    const auto& second = b.entity(cp.value().created[0]);
    const auto& fourth = b.entity(cp.value().created[2]);
    expectPoint(b, second.start, 100, 10);
    expectPoint(b, second.end, 100, 15);
    expectPoint(b, fourth.start, 100, -10);
    const auto r = b.solve();
    EXPECT_EQ(r.dof, 0) << r.status;
    expectSatisfied(b);
    EXPECT_FALSE(circularPattern(b, {spoke}, o, 2, 360).ok());
}

// ---- Trim / extend of ellipses, elliptical arcs and splines ----------------------------------

namespace {

// Point of a solved sketch curve at a parameter fraction, through the profile curve kinds.
double polylineLength(const std::function<Point2(double)>& f, int n = 20000) {
    double len = 0;
    Point2 prev = f(0);
    for (int i = 1; i <= n; ++i) {
        const Point2 q = f(static_cast<double>(i) / n);
        len += std::hypot(q.x - prev.x, q.y - prev.y);
        prev = q;
    }
    return len;
}

// Cubic clamped Bezier through sketch points (degree 3, knots 0, 1).
Point2 bezier(const std::array<Point2, 4>& p, double t) {
    const double u = 1 - t;
    const double b0 = u * u * u, b1 = 3 * u * u * t, b2 = 3 * u * t * t, b3 = t * t * t;
    return {b0 * p[0].x + b1 * p[1].x + b2 * p[2].x + b3 * p[3].x, b0 * p[0].y + b1 * p[1].y + b2 * p[2].y + b3 * p[3].y};
}

// De Boor evaluation of a clamped non-rational B-spline of the sketch at parameter u.
Point2 splinePoint(const BoundSketch& b, SketchEntityId id, double u) {
    const auto& d = b.sketch().bspline(b.entity(id).geo.id);
    std::vector<double> flat;
    for (std::size_t k = 0; k < d.knots.size(); ++k) {
        for (int m = 0; m < d.multiplicities[k]; ++m) flat.push_back(d.knots[k]);
    }
    const int p = d.degree;
    const int n = static_cast<int>(d.poles.size());
    int span = p;
    while (span < n - 1 && u >= flat[static_cast<std::size_t>(span + 1)]) ++span;
    std::vector<Point2> dd;
    for (int j = 0; j <= p; ++j) {
        const auto q = b.sketch().point(d.poles[static_cast<std::size_t>(span - p + j)]);
        dd.push_back({q.x, q.y});
    }
    for (int r = 1; r <= p; ++r) {
        for (int j = p; j >= r; --j) {
            const double lo = flat[static_cast<std::size_t>(j + span - p)];
            const double hi = flat[static_cast<std::size_t>(j + 1 + span - r)];
            const double a = hi > lo ? (u - lo) / (hi - lo) : 0;
            dd[static_cast<std::size_t>(j)] = {(1 - a) * dd[static_cast<std::size_t>(j - 1)].x + a * dd[static_cast<std::size_t>(j)].x,
                                               (1 - a) * dd[static_cast<std::size_t>(j - 1)].y + a * dd[static_cast<std::size_t>(j)].y};
        }
    }
    return dd[static_cast<std::size_t>(p)];
}

std::pair<double, double> splineRange(const BoundSketch& b, SketchEntityId id) {
    const auto& d = b.sketch().bspline(b.entity(id).geo.id);
    return {d.knots.front(), d.knots.back()};
}

double splineLength(const BoundSketch& b, SketchEntityId id) {
    const auto [u0, u1] = splineRange(b, id);
    return polylineLength([&](double t) { return splinePoint(b, id, u0 + (u1 - u0) * t); });
}

// Distance from q to the Bezier curve (dense sampling plus local refinement).
double distanceToBezier(const std::array<Point2, 4>& p, Point2 q) {
    double best = 1e300, bt = 0;
    for (int i = 0; i <= 4000; ++i) {
        const double t = i / 4000.0;
        const Point2 x = bezier(p, t);
        const double d = std::hypot(x.x - q.x, x.y - q.y);
        if (d < best) best = d, bt = t;
    }
    for (double h = 1.0 / 4000; h > 1e-14; h *= 0.5) {
        for (double t : {bt - h, bt + h}) {
            if (t < 0 || t > 1) continue;
            const Point2 x = bezier(p, t);
            const double d = std::hypot(x.x - q.x, x.y - q.y);
            if (d < best) best = d, bt = t;
        }
    }
    return best;
}

SketchEntityId addBezier(BoundSketch& b, const std::array<Point2, 4>& p, bool fixed = true) {
    bendcore::sketch2d::BSplineData d;
    for (const Point2& q : p) d.poles.push_back(fixed ? fixedPoint(b, q.x, q.y) : b.sketch().add_point(q.x, q.y));
    d.degree = 3;
    d.knots = {0, 1};
    d.multiplicities = {4, 4};
    return b.addBSpline(d);
}

}  // namespace

TEST(SketchTools, TrimEllipseToArcAndSplitEllipticalArc) {
    BoundSketch b;
    auto& s = b.sketch();
    // Ellipse a = 10 (along X), b = 5: focus at (sqrt(75), 0).
    const Id c = fixedPoint(b, 0, 0), f = fixedPoint(b, std::sqrt(75.0), 0);
    const auto el = b.addEllipse(c, f, 5);
    s.constrain_minor_radius(b.entity(el).geo, 5);
    b.addLine(fixedPoint(b, -20, 0), fixedPoint(b, 20, 0));
    auto t = trimEntity(b, el, {0, 5});
    ASSERT_TRUE(t.ok()) << t.error().message;
    ASSERT_EQ(t.value().created.size(), 1u);
    EXPECT_TRUE(b.entity(el).removed);
    const auto& arc = b.entity(t.value().created[0]);
    EXPECT_EQ(arc.kind, BoundSketch::EntityKind::EllipticalArc);
    EXPECT_EQ(arc.center, c);
    EXPECT_EQ(arc.focus, f);
    expectPoint(b, arc.start, -10, 0);  // the lower half is kept: (-10, 0) -> (0, -5) -> (10, 0)
    expectPoint(b, arc.end, 10, 0);
    auto curve = b.curve(arc.id);
    ASSERT_TRUE(curve.ok());
    const auto& ea = std::get<EllipticalArc2d>(curve.value().geometry);
    EXPECT_NEAR(ea.endParameter - ea.startParameter, kPi, 1e-9);
    EXPECT_NEAR(std::fmod(ea.startParameter + 4 * kPi, 2 * kPi), kPi, 1e-9);
    const auto rep = b.solve();
    EXPECT_EQ(rep.dof, 0) << rep.status;  // minor radius moved to the arc, ends on the line
    EXPECT_TRUE(rep.redundant.empty());
    expectSatisfied(b);

    // Split the half ellipse by two verticals x = -6 and x = 6: the middle piece goes.
    b.addLine(fixedPoint(b, -6, -10), fixedPoint(b, -6, 10));
    b.addLine(fixedPoint(b, 6, -10), fixedPoint(b, 6, 10));
    auto split = trimEntity(b, arc.id, {0, -5});
    ASSERT_TRUE(split.ok()) << split.error().message;
    ASSERT_EQ(split.value().created.size(), 1u);
    const auto& left = b.entity(arc.id);
    const auto& right = b.entity(split.value().created[0]);
    expectPoint(b, left.start, -10, 0);
    expectPoint(b, left.end, -6, -4);    // x = -6 on the ellipse: y = -5 * sqrt(1 - 0.36)
    expectPoint(b, right.start, 6, -4);
    expectPoint(b, right.end, 10, 0);
    EXPECT_EQ(right.center, c);
    EXPECT_EQ(right.focus, f);
    const auto rep2 = b.solve();
    EXPECT_TRUE(rep2.redundant.empty()) << rep2.status;  // equal minor radii only (shared centre and focus)
    EXPECT_EQ(rep2.dof, 0) << rep2.status;
    expectSatisfied(b);
    // The minor radius dimension (moved from the ellipse to the arc) drives both pieces.
    Id minor = 0;
    for (Id k = 1; k <= static_cast<Id>(s.constraint_count()); ++k) {
        if (!s.constraint(k).removed && s.constraint(k).kind == bendcore::sketch2d::ConstraintKind::MinorRadius) minor = k;
    }
    ASSERT_NE(minor, 0);
    s.set_constraint_value(minor, 4);
    ASSERT_TRUE(b.solve().converged);
    EXPECT_NEAR(s.ellipse_arc(right.geo.id).minor_radius, 4, 1e-9);
}

TEST(SketchTools, ExtendEllipticalArcToLine) {
    BoundSketch b;
    const Id c = fixedPoint(b, 0, 0), f = fixedPoint(b, std::sqrt(75.0), 0);
    const Id p0 = fixedPoint(b, 10, 0), p1 = b.sketch().add_point(0, 5);
    const auto arc = b.addEllipticalArc(c, f, 5, p0, p1, true);
    b.sketch().constrain_minor_radius(b.entity(arc).geo, 5);
    b.addLine(fixedPoint(b, -6, -10), fixedPoint(b, -6, 10));
    auto e = extendEntity(b, arc, {0, 5});
    ASSERT_TRUE(e.ok()) << e.error().message;
    expectPoint(b, b.entity(arc).end, -6, 4);  // cos t = -0.6, sin t = 0.8
    const auto rep = b.solve();
    EXPECT_EQ(rep.dof, 0) << rep.status;
    expectPoint(b, b.entity(arc).end, -6, 4);
    // Backwards from the start the ellipse meets the line again at (-6, -4).
    auto back = extendEntity(b, arc, {10, 0});
    ASSERT_TRUE(back.ok()) << back.error().message;
    expectPoint(b, b.entity(arc).start, -6, -4);
}

TEST(SketchTools, TrimSplineAtIntersectionsKeepsTheCurve) {
    BoundSketch b;
    // Point-symmetric about (15, 0): crosses y = 0 at x = 15 for t = 1/2.
    const std::array<Point2, 4> poles{Point2{0, 0}, Point2{10, 20}, Point2{20, -20}, Point2{30, 0}};
    const auto sp = addBezier(b, poles);
    const Id first = b.sketch().bspline(b.entity(sp).geo.id).poles.front();
    const double fullLength = splineLength(b, sp);
    b.addLine(fixedPoint(b, 15, -10), fixedPoint(b, 15, 10));
    auto t = trimEntity(b, sp, bezier(poles, 0.8));
    ASSERT_TRUE(t.ok()) << t.error().message;
    EXPECT_EQ(t.value().modified, (std::vector<SketchEntityId>{sp}));
    const auto& d = b.sketch().bspline(b.entity(sp).geo.id);
    EXPECT_EQ(d.poles.front(), first);  // the kept end keeps its point
    expectPoint(b, d.poles.back(), 15, 0, 1e-9);
    EXPECT_NEAR(splineLength(b, sp), fullLength / 2, 1e-6);
    // The kept piece is the same curve: every point lies on the original.
    const auto [u0, u1] = splineRange(b, sp);
    for (int i = 0; i <= 10; ++i) EXPECT_LT(distanceToBezier(poles, splinePoint(b, sp, u0 + (u1 - u0) * i / 10.0)), 1e-9);
    // Inner poles keep their offsets from the kept end; the cut end slides along the cutter.
    EXPECT_EQ(b.solve().dof, 1);
    expectSatisfied(b);

    // Split: two verticals at x = 5 and x = 25 remove the middle piece of a second spline.
    BoundSketch b2;
    const auto sp2 = addBezier(b2, poles);
    b2.addLine(fixedPoint(b2, 5, -30), fixedPoint(b2, 5, 30));
    b2.addLine(fixedPoint(b2, 25, -30), fixedPoint(b2, 25, 30));
    auto split = trimEntity(b2, sp2, {15, 0});
    ASSERT_TRUE(split.ok()) << split.error().message;
    ASSERT_EQ(split.value().created.size(), 1u);
    const auto& d1 = b2.sketch().bspline(b2.entity(sp2).geo.id);
    const auto& d2 = b2.sketch().bspline(b2.entity(split.value().created[0]).geo.id);
    EXPECT_NEAR(b2.sketch().point(d1.poles.back()).x, 5, 1e-9);
    EXPECT_NEAR(b2.sketch().point(d2.poles.front()).x, 25, 1e-9);
    EXPECT_LT(distanceToBezier(poles, {b2.sketch().point(d1.poles.back()).x, b2.sketch().point(d1.poles.back()).y}), 1e-9);
    // Symmetric pieces: equal lengths.
    EXPECT_NEAR(splineLength(b2, sp2), splineLength(b2, split.value().created[0]), 1e-6);
    EXPECT_EQ(b2.solve().dof, 2);
    expectSatisfied(b2);
}

TEST(SketchTools, ExtendSplineToLine) {
    BoundSketch b;
    const std::array<Point2, 4> poles{Point2{0, 0}, Point2{5, 5}, Point2{10, 5}, Point2{15, 0}};
    const auto sp = addBezier(b, poles, false);
    const Id first = b.sketch().bspline(b.entity(sp).geo.id).poles.front();
    b.sketch().fix_point(first);
    b.addLine(fixedPoint(b, 25, -40), fixedPoint(b, 25, 40));
    auto e = extendEntity(b, sp, {15, 0});
    ASSERT_TRUE(e.ok()) << e.error().message;
    const auto& d = b.sketch().bspline(b.entity(sp).geo.id);
    EXPECT_EQ(d.poles.front(), first);
    EXPECT_NEAR(b.sketch().point(d.poles.back()).x, 25, 1e-9);  // ends on the line (point-on)
    // The original piece of the curve is kept: its points lie on the extended spline.
    const auto [u0, u1] = splineRange(b, sp);
    for (int i = 0; i <= 8; ++i) {
        const Point2 q = bezier(poles, i / 8.0);
        double best = 1e300;
        for (int k = 0; k <= 20000; ++k) {
            const Point2 x = splinePoint(b, sp, u0 + (u1 - u0) * k / 20000.0);
            best = std::min(best, std::hypot(x.x - q.x, x.y - q.y));
        }
        EXPECT_LT(best, 2e-3) << "t = " << i / 8.0;
    }
    expectSatisfied(b);
}

// ---- Offset ------------------------------------------------------------------------------------

namespace {

double entityLength(const BoundSketch& b, SketchEntityId id) {
    const auto& e = b.entity(id);
    const auto& s = b.sketch();
    switch (e.kind) {
        case BoundSketch::EntityKind::Line: {
            const auto p = s.point(e.start), q = s.point(e.end);
            return std::hypot(q.x - p.x, q.y - p.y);
        }
        case BoundSketch::EntityKind::Arc: return s.arc(e.arc).radius * s.arc_sweep(e.arc);
        case BoundSketch::EntityKind::Circle: return 2 * kPi * s.circle(e.circle).radius;
        default: return -1;
    }
}

double outerLoopArea(const BoundSketch& b) {
    auto curves = b.curves();
    if (!curves.ok()) return -1;
    auto profile = SketchProfile::build(xy(), curves.value());
    EXPECT_TRUE(profile.ok()) << (profile.ok() ? "" : profile.error().message);
    if (!profile.ok()) return -1;
    double area = 0;
    for (const auto& l : profile.value().loops()) area = std::max(area, l.area);
    return area;
}

int offsetDimensions(const BoundSketch& b) {
    int n = 0;
    for (Id c = 1; c <= static_cast<Id>(b.sketch().constraint_count()); ++c) {
        const auto& i = b.sketch().constraint(c);
        if (!i.removed && i.kind == bendcore::sketch2d::ConstraintKind::OffsetDistance && i.master == 0) ++n;
    }
    return n;
}

}  // namespace

TEST(SketchTools, OffsetCircleLengthAndAreaFollowTheDimension) {
    BoundSketch b;
    auto& s = b.sketch();
    const auto circle = b.addCircle(fixedPoint(b, 3, 4), 10);
    const Id radius = s.constrain_radius(b.entity(circle).circle, 10);
    OffsetOptions o;
    o.distance = -3;  // a circle runs counter-clockwise: the right side is outside
    auto r = offsetChain(b, {circle}, o);
    ASSERT_TRUE(r.ok()) << r.error().message;
    ASSERT_EQ(r.value().created.size(), 1u);
    const auto oc = r.value().created[0];
    EXPECT_EQ(b.entity(oc).center, b.entity(circle).center);
    EXPECT_NEAR(entityLength(b, oc), 2 * kPi * 13, 1e-9);
    EXPECT_NEAR(outerLoopArea(b), kPi * 169, 1e-6);
    ASSERT_NE(r.value().dimension, 0);
    auto rep = b.solve();
    EXPECT_EQ(rep.dof, 0) << rep.status;
    // Dimension 3 -> 5 and radius 10 -> 12: offset radius 17.
    s.set_constraint_value(r.value().dimension, 5);
    s.set_constraint_value(radius, 12);
    ASSERT_TRUE(b.solve().converged);
    EXPECT_NEAR(entityLength(b, oc), 2 * kPi * 17, 1e-8);
    EXPECT_NEAR(outerLoopArea(b), kPi * 289, 1e-6);
    // Both sides: radii 12 ± 2 from one dimension.
    BoundSketch b2;
    const auto c2 = b2.addCircle(fixedPoint(b2, 0, 0), 12);
    b2.sketch().constrain_radius(b2.entity(c2).circle, 12);
    OffsetOptions both;
    both.distance = 2;
    both.bothSides = true;
    auto r2 = offsetChain(b2, {c2}, both);
    ASSERT_TRUE(r2.ok()) << r2.error().message;
    ASSERT_EQ(r2.value().created.size(), 2u);
    EXPECT_NEAR(b2.sketch().circle_radius(b2.entity(r2.value().created[0]).circle), 10, 1e-12);
    EXPECT_NEAR(b2.sketch().circle_radius(b2.entity(r2.value().created[1]).circle), 14, 1e-12);
    EXPECT_EQ(offsetDimensions(b2), 1);
    b2.sketch().set_constraint_value(r2.value().dimension, 4);
    const auto rep2 = b2.solve();
    EXPECT_EQ(rep2.dof, 0) << rep2.status;
    EXPECT_NEAR(b2.sketch().circle_radius(b2.entity(r2.value().created[0]).circle), 8, 1e-9);
    EXPECT_NEAR(b2.sketch().circle_radius(b2.entity(r2.value().created[1]).circle), 16, 1e-9);
}

TEST(SketchTools, OffsetRectangleWithRoundCornersAgainstFormulas) {
    Rect r;
    ASSERT_EQ(r.b.solve().status, "определено");
    OffsetOptions o;
    o.distance = -5;  // outward
    o.corners = OffsetCorners::Round;
    auto res = offsetChain(r.b, {r.bottom, r.right, r.top, r.left}, o);
    ASSERT_TRUE(res.ok()) << res.error().message;
    ASSERT_EQ(res.value().created.size(), 8u);  // 4 lines + 4 corner arcs
    auto check = [&](double w, double h, double d) {
        double length = 0;
        for (SketchEntityId id : res.value().created) length += entityLength(r.b, id);
        EXPECT_NEAR(length, 2 * (w + h) + 2 * kPi * d, 1e-7);
        EXPECT_NEAR(outerLoopArea(r.b), w * h + 2 * d * (w + h) + kPi * d * d, 1e-6);
    };
    check(40, 20, 5);
    const auto rep = r.b.solve();
    EXPECT_EQ(rep.dof, 0) << rep.status;
    EXPECT_TRUE(rep.redundant.empty());
    EXPECT_EQ(offsetDimensions(r.b), 1);
    expectSatisfied(r.b);
    // Offset 5 -> 8 and width 40 -> 60: the offset follows.
    r.b.sketch().set_constraint_value(res.value().dimension, 8);
    r.b.sketch().set_constraint_value(r.width, 60);
    ASSERT_TRUE(r.b.solve().converged);
    check(60, 20, 8);
    expectSatisfied(r.b);
}

TEST(SketchTools, OffsetBothSidesWithExtendedCorners) {
    Rect r;
    ASSERT_EQ(r.b.solve().status, "определено");
    OffsetOptions o;
    o.distance = 2;
    o.bothSides = true;
    auto res = offsetChain(r.b, {r.bottom, r.right, r.top, r.left}, o);
    ASSERT_TRUE(res.ok()) << res.error().message;
    ASSERT_EQ(res.value().created.size(), 8u);
    const auto& inner = r.b.entity(res.value().created[0]);
    const auto& outer = r.b.entity(res.value().created[4]);
    expectPoint(r.b, inner.start, 2, 2);
    expectPoint(r.b, inner.end, 38, 2);
    expectPoint(r.b, outer.start, -2, -2);
    expectPoint(r.b, outer.end, 42, -2);
    const auto rep = r.b.solve();
    EXPECT_EQ(rep.dof, 0) << rep.status;
    EXPECT_TRUE(rep.redundant.empty());
    EXPECT_EQ(offsetDimensions(r.b), 1);
    r.b.sketch().set_constraint_value(res.value().dimension, 3);
    ASSERT_TRUE(r.b.solve().converged);
    expectPoint(r.b, inner.start, 3, 3, 1e-7);
    expectPoint(r.b, outer.end, 43, -3, 1e-7);
}

TEST(SketchTools, OffsetChainWithArcAndSpline) {
    BoundSketch b;
    // Line (0,0)-(10,0), then a spline from (10,0) tangent to the line.
    const Id p0 = fixedPoint(b, 0, 0), p1 = fixedPoint(b, 10, 0);
    const auto line = b.addLine(p0, p1);
    bendcore::sketch2d::BSplineData d;
    d.poles = {p1, fixedPoint(b, 15, 0), fixedPoint(b, 20, 5), fixedPoint(b, 25, 10)};
    d.degree = 3;
    d.knots = {0, 1};
    d.multiplicities = {4, 4};
    const auto sp = b.addBSpline(d);
    const std::array<Point2, 4> poles{Point2{10, 0}, Point2{15, 0}, Point2{20, 5}, Point2{25, 10}};
    OffsetOptions o;
    o.distance = 2;  // left: above the line
    auto res = offsetChain(b, {line, sp}, o);
    ASSERT_TRUE(res.ok()) << res.error().message;
    ASSERT_EQ(res.value().created.size(), 2u);
    const auto& ol = b.entity(res.value().created[0]);
    expectPoint(b, ol.start, 0, 2);
    expectPoint(b, ol.end, 10, 2);
    const auto os = res.value().created[1];
    EXPECT_EQ(b.sketch().bspline(b.entity(os).geo.id).poles.front(), ol.end);  // tangent joint shared
    const auto [u0, u1] = splineRange(b, os);
    for (int i = 0; i <= 20; ++i) {
        EXPECT_NEAR(distanceToBezier(poles, splinePoint(b, os, u0 + (u1 - u0) * i / 20.0)), 2, 1e-5) << i;
    }
    const auto rep = b.solve();
    EXPECT_TRUE(rep.converged);
    EXPECT_TRUE(rep.redundant.empty()) << rep.status;
    (void)line;
}

// ---- Mirror and patterns of ellipses and splines; circular pattern against the formula -------

TEST(SketchTools, MirrorAndPatternOfEllipsesFollowTheMinorRadius) {
    BoundSketch b;
    auto& s = b.sketch();
    const Id a0 = fixedPoint(b, 0, -10), a1 = fixedPoint(b, 0, 10);
    const auto axis = b.addLine(a0, a1, true);
    const auto el = b.addEllipse(fixedPoint(b, 10, 0), fixedPoint(b, 14, 3), 2);
    const Id minor = s.constrain_minor_radius(b.entity(el).geo, 2);
    auto m = mirrorEntities(b, {el}, axis);
    ASSERT_TRUE(m.ok()) << m.error().message;
    auto lp = linearPattern(b, {el}, {0, 20}, 2);
    ASSERT_TRUE(lp.ok()) << lp.error().message;
    auto rep = b.solve();
    EXPECT_EQ(rep.dof, 0) << rep.status;
    EXPECT_TRUE(rep.redundant.empty()) << rep.status;
    s.set_constraint_value(minor, 3);
    rep = b.solve();
    ASSERT_TRUE(rep.converged);
    for (SketchEntityId id : {m.value().created[0], lp.value().created[0]}) {
        EXPECT_NEAR(s.ellipse(b.entity(id).geo.id).minor_radius, 3, 1e-9);
        EXPECT_NEAR(s.ellipse_major_radius(b.entity(id).geo), std::sqrt(25.0 + 9.0), 1e-9);
    }
    expectPoint(b, b.entity(m.value().created[0]).focus, -14, 3);
    expectPoint(b, b.entity(lp.value().created[0]).focus, 14, 23);
}

TEST(SketchTools, CircularPatternCoordinatesByFormula) {
    BoundSketch b;
    auto& s = b.sketch();
    const Id o = fixedPoint(b, 5, -3);
    const Id p = s.add_point(25, -3);  // moved below by dimensions: polar (18, 30°) around o
    const auto c = b.addCircle(p, 2);
    s.constrain_radius(b.entity(c).circle, 2);
    const int n = 7;
    const double step = 360.0 / n;
    auto cp = circularPattern(b, {c}, o, n, step);
    ASSERT_TRUE(cp.ok()) << cp.error().message;
    ASSERT_EQ(cp.value().created.size(), static_cast<std::size_t>(n - 1));
    const auto guide = b.addLine(o, p, true);
    s.constrain_length(b.entity(guide).line, 18);
    const auto ref = b.addLine(o, fixedPoint(b, 15, -3), true);
    s.constrain_angle(b.entity(ref).line, b.entity(guide).line, 30);
    const auto rep = b.solve();
    ASSERT_TRUE(rep.converged);
    EXPECT_EQ(rep.dof, 0) << rep.status;
    for (int k = 1; k < n; ++k) {
        const double ang = (30 + k * step) * kPi / 180;
        const auto& e = b.entity(cp.value().created[static_cast<std::size_t>(k - 1)]);
        expectPoint(b, e.center, 5 + 18 * std::cos(ang), -3 + 18 * std::sin(ang), 1e-9);
        EXPECT_NEAR(s.circle_radius(e.circle), 2, 1e-12);
    }
}

// ---------------------------------------------------------------------------------------------
// Move, rotate, scale and copy (transformEntities, docs/modeling/SKETCH_TRANSFORM.md). The references
// are analytic: rigid motions by coordinates, scaling by the factor (lengths k, areas k²).
// ---------------------------------------------------------------------------------------------

namespace {

TransformOptions translateBy(double dx, double dy) {
    TransformOptions o;
    o.mode = TransformMode::Translate;
    o.vector = {dx, dy};
    return o;
}
TransformOptions rotateBy(double degrees, Point2 center = {0, 0}) {
    TransformOptions o;
    o.mode = TransformMode::Rotate;
    o.angleDegrees = degrees;
    o.center = center;
    return o;
}
TransformOptions scaleBy(double factor, Point2 center = {0, 0}) {
    TransformOptions o;
    o.mode = TransformMode::Scale;
    o.factor = factor;
    o.center = center;
    return o;
}

std::vector<SketchEntityId> sides(const Rect& r) { return {r.bottom, r.right, r.top, r.left}; }

}  // namespace

TEST(SketchTransform, MoveRectangleKeepsRelationsAndFollowsTheFixedCorner) {
    Rect r;
    ASSERT_EQ(r.b.solve().dof, 0);
    const auto before = r.b.solve();
    ASSERT_EQ(before.dof, 0) << before.status;
    auto m = transformEntities(r.b, sides(r), translateBy(15, -7));
    ASSERT_TRUE(m.ok()) << m.error().message;
    EXPECT_TRUE(m.value().dropped.empty());
    // exact positions: the fixed corner moved with the rectangle (its pin as well)
    expectPoint(r.b, r.p0, 15, -7);
    expectPoint(r.b, r.p1, 55, -7);
    expectPoint(r.b, r.p2, 55, 13);
    expectPoint(r.b, r.p3, 15, 13);
    EXPECT_NEAR(profileArea(r.b), 800.0, kTol);
    const auto after = r.b.solve();
    EXPECT_EQ(after.dof, 0) << after.status;
    EXPECT_TRUE(after.converged);
    expectPoint(r.b, r.p1, 55, -7);  // the solve keeps the new place
    expectPoint(r.b, r.p2, 55, 13);
    expectSatisfied(r.b);
}

TEST(SketchTransform, MoveWithoutRelationsDropsEveryConstraintOfTheEntities) {
    Rect r;
    ASSERT_EQ(r.b.solve().dof, 0);
    auto m = transformEntities(r.b, sides(r), [] { auto o = translateBy(15, -7); o.keepRelations = false; return o; }());
    ASSERT_TRUE(m.ok()) << m.error().message;
    EXPECT_EQ(m.value().dropped.size(), 6u);  // 2 distances, 2 horizontal, 2 vertical
    for (Id c : m.value().dropped) EXPECT_TRUE(r.b.sketch().constraint(c).removed);
    expectPoint(r.b, r.p1, 55, -7);
    expectPoint(r.b, r.p2, 55, 13);
    expectPoint(r.b, r.p3, 15, 13);
    EXPECT_NEAR(profileArea(r.b), 800.0, kTol);
    // only the pinned corner is left: three free points, six degrees of freedom
    EXPECT_EQ(r.b.solve().dof, 6);
}

TEST(SketchTransform, RotateRectangleBy30DegreesDropsHorizontalAndVertical) {
    Rect r;
    ASSERT_EQ(r.b.solve().dof, 0);
    auto m = transformEntities(r.b, sides(r), rotateBy(30));
    ASSERT_TRUE(m.ok()) << m.error().message;
    EXPECT_EQ(m.value().dropped.size(), 4u);  // H and V only; both distances stay
    const double c = std::cos(kPi / 6), sn = std::sin(kPi / 6);
    expectPoint(r.b, r.p0, 0, 0);
    expectPoint(r.b, r.p1, 40 * c, 40 * sn);
    expectPoint(r.b, r.p2, 40 * c - 20 * sn, 40 * sn + 20 * c);
    expectPoint(r.b, r.p3, -20 * sn, 20 * c);
    EXPECT_NEAR(profileArea(r.b), 800.0, 1e-7);
    expectPoint(r.b, r.p1, 34.641016151377546, 20.0);
    expectPoint(r.b, r.p2, 24.641016151377546, 37.32050807568877);
    const auto rep = r.b.solve();
    EXPECT_TRUE(rep.converged);
    expectSatisfied(r.b);
    EXPECT_NEAR(std::hypot(r.b.sketch().point(r.p1).x, r.b.sketch().point(r.p1).y), 40.0, 1e-7);
}

TEST(SketchTransform, RotateByQuarterTurnSwapsHorizontalAndVertical) {
    BoundSketch b;
    auto& s = b.sketch();
    const Id p = fixedPoint(b, 10, 0);
    const Id q = s.add_point(30.5, 0.2);
    const auto line = b.addLine(p, q);
    s.constrain_horizontal(p, q);
    s.constrain_length(b.entity(line).line, 20);
    s.set_point(q, 30, 0);
    auto m = transformEntities(b, {line}, rotateBy(90));
    ASSERT_TRUE(m.ok()) << m.error().message;
    EXPECT_TRUE(m.value().dropped.empty());
    ASSERT_EQ(m.value().constraints.size(), 1u);
    EXPECT_EQ(s.constraint(m.value().constraints[0]).kind, bendcore::sketch2d::ConstraintKind::Vertical);
    expectPoint(b, p, 0, 10);
    expectPoint(b, q, 0, 30);
    EXPECT_NEAR(std::hypot(s.point(q).x - s.point(p).x, s.point(q).y - s.point(p).y), 20.0, kTol);
    EXPECT_TRUE(b.solve().converged);
    expectPoint(b, q, 0, 30, 1e-7);
    // a half turn keeps horizontal as it is and negates nothing else
    BoundSketch c;
    auto& t = c.sketch();
    const Id a = fixedPoint(c, 10, 0);
    const Id e = t.add_point(30, 0);
    const auto l = c.addLine(a, e);
    t.constrain_horizontal(a, e);
    const Id dx = t.constrain_distance_x(a, e, 20);
    auto h = transformEntities(c, {l}, rotateBy(180));
    ASSERT_TRUE(h.ok()) << h.error().message;
    expectPoint(c, a, -10, 0);
    expectPoint(c, e, -30, 0);
    EXPECT_NEAR(t.constraint(dx).value, -20.0, kTol);  // dx follows the turn
    ASSERT_EQ(h.value().valueChanges.size(), 1u);
    EXPECT_NEAR(h.value().valueChanges[0].factor, -1.0, kTol);
    expectSatisfied(c);
}

TEST(SketchTransform, RotateChangesTheAngleToAnAxisByTheTurn) {
    BoundSketch b;
    auto& s = b.sketch();
    const Id p = fixedPoint(b, 0, 0);
    const Id q = s.add_point(20 * std::cos(kPi / 6), 20 * std::sin(kPi / 6));
    const auto line = b.addLine(p, q);
    const Id k = s.constrain_axis_angle(b.entity(line).line, 0, 30);
    auto m = transformEntities(b, {line}, rotateBy(100));
    ASSERT_TRUE(m.ok()) << m.error().message;
    EXPECT_NEAR(s.constraint(k).value, 130.0, kTol);
    // a turn past 180 degrees wraps into (-180, 180]
    auto m2 = transformEntities(b, {line}, rotateBy(70));
    ASSERT_TRUE(m2.ok());
    EXPECT_NEAR(s.constraint(k).value, -160.0, kTol);
    EXPECT_NEAR(std::atan2(s.point(q).y, s.point(q).x) * 180 / kPi, -160.0, 1e-7);
    expectSatisfied(b);
}

TEST(SketchTransform, ScaleMultipliesDimensionsOfTheEntities) {
    Rect r;
    ASSERT_EQ(r.b.solve().dof, 0);
    auto m = transformEntities(r.b, sides(r), scaleBy(1.5));
    ASSERT_TRUE(m.ok()) << m.error().message;
    EXPECT_TRUE(m.value().dropped.empty());
    EXPECT_EQ(m.value().valueChanges.size(), 2u);
    for (const auto& vc : m.value().valueChanges) EXPECT_NEAR(vc.factor, 1.5, kTol);
    expectPoint(r.b, r.p1, 60, 0);
    expectPoint(r.b, r.p2, 60, 30);
    expectPoint(r.b, r.p3, 0, 30);
    EXPECT_NEAR(r.b.sketch().constraint(r.width).value, 60.0, kTol);
    EXPECT_NEAR(profileArea(r.b), 800.0 * 1.5 * 1.5, 1e-7);
    const auto rep = r.b.solve();
    EXPECT_EQ(rep.dof, 0) << rep.status;
    expectPoint(r.b, r.p2, 60, 30, 1e-7);
}

TEST(SketchTransform, ScaleCircleEllipseAndPointAboutABasePoint) {
    BoundSketch b;
    auto& s = b.sketch();
    const Id c = s.add_point(50, 10);
    const auto circle = b.addCircle(c, 5);
    const Id rad = s.constrain_radius(b.entity(circle).circle, 5);
    auto m = transformEntities(b, {circle}, scaleBy(1.5, {10, 10}));
    ASSERT_TRUE(m.ok()) << m.error().message;
    expectPoint(b, c, 70, 10);  // 10 + 1.5 * (50 - 10)
    EXPECT_NEAR(s.circle_radius(b.entity(circle).circle), 7.5, kTol);
    EXPECT_NEAR(s.constraint(rad).value, 7.5, kTol);
    EXPECT_NEAR(profileArea(b), kPi * 7.5 * 7.5, 1e-9);
    const auto rep = b.solve();
    EXPECT_EQ(rep.dof, 2) << rep.status;  // the centre is free
    EXPECT_NEAR(s.circle_radius(b.entity(circle).circle), 7.5, 1e-9);

    // Ellipse a = 5, b = 4 (centre (0,0), focus (3,0)): scaled by 2 is a = 10, b = 8; turned by 90 degrees the focus is on +Y.
    BoundSketch e;
    auto& t = e.sketch();
    const Id oc = t.add_point(0, 0), of = t.add_point(3, 0);
    const auto ell = e.addEllipse(oc, of, 4);
    auto m2 = transformEntities(e, {ell}, scaleBy(2));
    ASSERT_TRUE(m2.ok()) << m2.error().message;
    expectPoint(e, of, 6, 0);
    EXPECT_NEAR(t.ellipse(e.entity(ell).geo.id).minor_radius, 8.0, kTol);
    EXPECT_NEAR(t.ellipse_major_radius(e.entity(ell).geo), 10.0, 1e-9);
    ASSERT_TRUE(transformEntities(e, {ell}, rotateBy(90)).ok());
    expectPoint(e, of, 0, 6);
    EXPECT_NEAR(t.ellipse_major_radius(e.entity(ell).geo), 10.0, 1e-9);
    EXPECT_NEAR(profileArea(e), kPi * 10 * 8, 1e-6);
}

TEST(SketchTransform, ArcAndSplineKeepTheirShapeUnderRotationAndScaleTheirSize) {
    BoundSketch b;
    auto& s = b.sketch();
    const Id c = s.add_point(10, 0), st = s.add_point(15, 0), en = s.add_point(10, 5);
    const auto arc = b.addArc(c, st, en, true);
    const double sweep0 = s.arc_sweep(b.entity(arc).arc), start0 = s.arc_start_angle(b.entity(arc).arc);
    ASSERT_TRUE(transformEntities(b, {arc}, rotateBy(90)).ok());
    expectPoint(b, c, 0, 10);
    expectPoint(b, st, 0, 15);
    expectPoint(b, en, -5, 10);
    EXPECT_NEAR(s.arc_sweep(b.entity(arc).arc), sweep0, 1e-9);
    EXPECT_NEAR(s.arc_start_angle(b.entity(arc).arc) - start0, kPi / 2, 1e-9);
    ASSERT_TRUE(transformEntities(b, {arc}, scaleBy(2)).ok());
    EXPECT_NEAR(s.curve_length(b.entity(arc).geo), 2 * 5 * kPi / 2, 1e-9);

    // Clamped cubic spline: the length is invariant under a rigid motion and k times larger when scaled.
    BoundSketch sp;
    auto& t = sp.sketch();
    bendcore::sketch2d::BSplineData d;
    for (auto [x, y] : std::array<std::array<double, 2>, 4>{{{0, 0}, {10, 30}, {30, 30}, {40, 0}}}) d.poles.push_back(t.add_point(x, y));
    d.degree = 3;
    d.knots = {0, 1};
    d.multiplicities = {4, 4};
    const auto curve = sp.addBSpline(d);
    const double len0 = t.curve_length(sp.entity(curve).geo);
    ASSERT_TRUE(transformEntities(sp, {curve}, rotateBy(37, {5, 5})).ok());
    EXPECT_NEAR(t.curve_length(sp.entity(curve).geo), len0, 1e-9);
    ASSERT_TRUE(transformEntities(sp, {curve}, translateBy(-12, 7)).ok());
    EXPECT_NEAR(t.curve_length(sp.entity(curve).geo), len0, 1e-9);
    ASSERT_TRUE(transformEntities(sp, {curve}, scaleBy(0.5, {3, 3})).ok());
    EXPECT_NEAR(t.curve_length(sp.entity(curve).geo), 0.5 * len0, 1e-9);
}

TEST(SketchTransform, CopiesAreFreeUnlessRelationsAreKept) {
    BoundSketch b;
    auto& s = b.sketch();
    const Id c = s.add_point(10, 5);
    const auto circle = b.addCircle(c, 5);
    s.constrain_radius(b.entity(circle).circle, 5);
    const std::size_t constraints0 = s.constraint_count();
    auto o = translateBy(30, 0);
    o.copy = true;
    o.copies = 3;
    o.keepRelations = false;
    auto m = transformEntities(b, {circle}, o);
    ASSERT_TRUE(m.ok()) << m.error().message;
    ASSERT_EQ(m.value().created.size(), 3u);
    for (int k = 1; k <= 3; ++k) {
        const auto& e = b.entity(m.value().created[static_cast<std::size_t>(k - 1)]);
        expectPoint(b, e.center, 10 + 30.0 * k, 5);
        EXPECT_NEAR(s.circle_radius(e.circle), 5.0, kTol);
    }
    expectPoint(b, c, 10, 5);  // the original stays
    EXPECT_EQ(s.constraint_count(), constraints0);  // no constraints on the copies
    EXPECT_TRUE(m.value().constraints.empty());

    // With the relations kept every copy repeats the radius dimension.
    BoundSketch k2;
    auto& t = k2.sketch();
    const auto c2 = k2.addCircle(t.add_point(10, 5), 5);
    t.constrain_radius(k2.entity(c2).circle, 5);
    o.keepRelations = true;
    auto m2 = transformEntities(k2, {c2}, o);
    ASSERT_TRUE(m2.ok());
    EXPECT_EQ(m2.value().constraints.size(), 3u);
    t.set_constraint_value(1, 7);  // the original's radius: the copies have their own
    for (Id cc : m2.value().constraints) {
        EXPECT_EQ(t.constraint(cc).kind, bendcore::sketch2d::ConstraintKind::Radius);
        EXPECT_NEAR(t.constraint(cc).value, 5.0, kTol);
    }
}

TEST(SketchTransform, CopyRotatedAndScaledByFormula) {
    Rect r;
    ASSERT_EQ(r.b.solve().dof, 0);
    TransformOptions o = rotateBy(30);
    o.copy = true;
    o.keepRelations = false;
    auto m = transformEntities(r.b, sides(r), o);
    ASSERT_TRUE(m.ok()) << m.error().message;
    ASSERT_EQ(m.value().created.size(), 4u);
    const double c = std::cos(kPi / 6), sn = std::sin(kPi / 6);
    const auto& bottom = r.b.entity(m.value().created[0]);
    expectPoint(r.b, bottom.start, 0, 0);
    expectPoint(r.b, bottom.end, 40 * c, 40 * sn);
    const auto& right = r.b.entity(m.value().created[1]);
    expectPoint(r.b, right.end, 40 * c - 20 * sn, 40 * sn + 20 * c);
    expectPoint(r.b, r.p1, 40, 0);  // the original is untouched
    // copy of the copy by the same machinery: scaled by 2 about the origin, area 4 * 800
    TransformOptions s2 = scaleBy(2);
    s2.copy = true;
    s2.keepRelations = false;
    auto big = transformEntities(r.b, {r.bottom, r.right, r.top, r.left}, s2);
    ASSERT_TRUE(big.ok()) << big.error().message;
    expectPoint(r.b, r.b.entity(big.value().created[1]).end, 80, 40);
}

TEST(SketchTransform, ScaledCopyOfAnEllipseAndKeptDimensions) {
    BoundSketch b;
    auto& s = b.sketch();
    const Id oc = s.add_point(0, 0), of = s.add_point(3, 0);
    const auto ell = b.addEllipse(oc, of, 4);
    TransformOptions o = scaleBy(2);
    o.copy = true;
    o.copies = 2;
    auto m = transformEntities(b, {ell}, o);
    ASSERT_TRUE(m.ok()) << m.error().message;
    ASSERT_EQ(m.value().created.size(), 2u);
    // copy k is scaled by 2^k: minor 8 and 16, focus 6 and 12
    EXPECT_NEAR(s.ellipse(b.entity(m.value().created[0]).geo.id).minor_radius, 8.0, kTol);
    EXPECT_NEAR(s.ellipse(b.entity(m.value().created[1]).geo.id).minor_radius, 16.0, kTol);
    expectPoint(b, b.entity(m.value().created[1]).focus, 12, 0);
    EXPECT_NEAR(s.ellipse_major_radius(b.entity(m.value().created[1]).geo), 20.0, 1e-9);
}

TEST(SketchTransform, ConstraintsToTheRestOfTheSketchStayOrGoWithTheRelationsOption) {
    // A polyline A - p - q with the second segment parallel to a free line E.
    auto build = [](BoundSketch& b, Id& tag, SketchEntityId& l2) {
        auto& s = b.sketch();
        const Id a = fixedPoint(b, 0, 0);
        const Id p = s.add_point(10, 0), q = s.add_point(30, 0);
        b.addLine(a, p);
        l2 = b.addLine(p, q);
        const auto e = b.addLine(s.add_point(0, 50), s.add_point(20, 50));
        tag = s.constrain_parallel(b.entity(l2).geo.id, b.entity(e).geo.id);
        return std::array<Id, 3>{a, p, q};
    };
    BoundSketch keep;
    Id tagKeep = 0;
    SketchEntityId l2Keep = 0;
    const auto pk = build(keep, tagKeep, l2Keep);
    auto mk = transformEntities(keep, {l2Keep}, translateBy(0, 5));
    ASSERT_TRUE(mk.ok()) << mk.error().message;
    EXPECT_TRUE(mk.value().dropped.empty());
    EXPECT_FALSE(keep.sketch().constraint(tagKeep).removed);
    // the shared point p moves with the line: the first segment stretches from the fixed A
    expectPoint(keep, pk[1], 10, 5);
    expectPoint(keep, pk[0], 0, 0);

    BoundSketch drop;
    Id tagDrop = 0;
    SketchEntityId l2Drop = 0;
    build(drop, tagDrop, l2Drop);
    TransformOptions o = translateBy(0, 5);
    o.keepRelations = false;
    auto md = transformEntities(drop, {l2Drop}, o);
    ASSERT_TRUE(md.ok());
    ASSERT_EQ(md.value().dropped.size(), 1u);
    EXPECT_EQ(md.value().dropped[0], tagDrop);
    EXPECT_TRUE(drop.sketch().constraint(tagDrop).removed);
}

TEST(SketchTransform, RejectsDegenerateInput) {
    BoundSketch b;
    auto& s = b.sketch();
    const auto line = b.addLine(s.add_point(0, 0), s.add_point(10, 0));
    EXPECT_FALSE(transformEntities(b, {}, translateBy(1, 0)).ok());
    EXPECT_FALSE(transformEntities(b, {line}, translateBy(0, 0)).ok());
    EXPECT_FALSE(transformEntities(b, {line}, rotateBy(360)).ok());
    EXPECT_FALSE(transformEntities(b, {line}, rotateBy(0)).ok());
    EXPECT_FALSE(transformEntities(b, {line}, scaleBy(1)).ok());
    EXPECT_FALSE(transformEntities(b, {line}, scaleBy(0)).ok());
    EXPECT_FALSE(transformEntities(b, {line}, scaleBy(-2)).ok());
    EXPECT_FALSE(transformEntities(b, {99}, translateBy(1, 0)).ok());
    auto o = translateBy(1, 0);
    o.copy = true;
    o.copies = 0;
    EXPECT_FALSE(transformEntities(b, {line}, o).ok());
    b.removeEntity(line);
    EXPECT_FALSE(transformEntities(b, {line}, translateBy(1, 0)).ok());
}

// ---------------------------------------------------------------------------------------------
// Split entities (E4.1). References are computed by formula: lengths of pieces, areas, arc lengths.
// ---------------------------------------------------------------------------------------------

namespace {

// Rectangle W x 20 with the fixed corner A at the origin; the top runs left to right (D -> C), so the
// first piece of a split of the top is measured from the left.
struct SplitRect {
    BoundSketch b;
    Id A, B, C, D;
    SketchEntityId bottom, right, top, left;
    Id width;
    SplitRect() {
        auto& s = b.sketch();
        A = fixedPoint(b, 0, 0);
        B = s.add_point(41, 1);
        C = s.add_point(39, 21);
        D = s.add_point(1, 19);
        bottom = b.addLine(A, B);
        right = b.addLine(B, C);
        top = b.addLine(D, C);
        left = b.addLine(A, D);
        s.constrain_horizontal(A, B);
        s.constrain_vertical(B, C);
        s.constrain_horizontal(D, C);
        s.constrain_vertical(A, D);
        width = s.constrain_distance(A, B, 40);
        s.constrain_distance(B, C, 20);
    }
};

double lengthOf(const BoundSketch& b, SketchEntityId id) { return b.sketch().curve_length(b.entity(id).geo); }

}  // namespace

TEST(SketchSplit, LineSplitsIntoTwoCollinearPiecesWithACommonPoint) {
    // Segment (0,0)-(40,0) cut at x = 15: lengths 15 and 25, sum 40, common point (15, 0).
    BoundSketch b;
    const Id p0 = fixedPoint(b, 0, 0), p1 = fixedPoint(b, 40, 0);
    const auto line = b.addLine(p0, p1);
    auto r = splitEntity(b, line, {{15, 3}});
    ASSERT_TRUE(r.ok()) << r.error().message;
    ASSERT_EQ(r.value().created.size(), 1u);
    const auto piece = r.value().created[0];
    EXPECT_EQ(r.value().modified, (std::vector<SketchEntityId>{line}));
    EXPECT_EQ(b.entity(line).start, p0);
    EXPECT_EQ(b.entity(piece).end, p1);
    EXPECT_EQ(b.entity(line).end, b.entity(piece).start);  // one shared point
    expectPoint(b, b.entity(line).end, 15, 0);
    EXPECT_NEAR(lengthOf(b, line), 15, kTol);
    EXPECT_NEAR(lengthOf(b, piece), 25, kTol);
    bool collinear = false;
    for (Id c : b.sketch().constraints_of(b.entity(piece).geo)) collinear |= b.sketch().constraint(c).kind == bendcore::sketch2d::ConstraintKind::Collinear;
    EXPECT_TRUE(collinear);
    const auto report = b.solve();
    EXPECT_TRUE(report.converged);
    EXPECT_TRUE(report.redundant.empty());
    EXPECT_TRUE(report.conflicting.empty());
    EXPECT_EQ(report.dof, 1);  // the division point slides along the line
    expectSatisfied(b);
}

TEST(SketchSplit, RectangleTopSplitKeepsTheAreaAndFollowsTheWidth) {
    // 40 x 20 rectangle, top split at x = 15: five curves, one region of area 800; width 50 -> 1000.
    SplitRect f;
    EXPECT_EQ(f.b.solve().dof, 0);  // the tools work on a solved sketch
    auto r = splitEntity(f.b, f.top, {{15, 20}});
    ASSERT_TRUE(r.ok()) << r.error().message;
    std::size_t live = 0;
    for (const auto& e : f.b.entities()) live += e.removed ? 0 : 1;
    EXPECT_EQ(live, 5u);
    EXPECT_NEAR(profileArea(f.b), 800, 1e-6);
    auto report = f.b.solve();
    EXPECT_EQ(report.dof, 1);  // the free division point
    EXPECT_TRUE(report.redundant.empty());
    f.b.sketch().set_constraint_value(f.width, 50);
    report = f.b.solve();
    ASSERT_TRUE(report.converged);
    EXPECT_NEAR(profileArea(f.b), 1000, 1e-6);
    EXPECT_NEAR(lengthOf(f.b, f.top) + lengthOf(f.b, r.value().created[0]), 50, 1e-6);
}

TEST(SketchSplit, DimensionKeepsTheFirstPieceAndTheDegreesOfFreedom) {
    // With the dimension: pieces 15 and 35 at width 50, the same number of degrees of freedom as before.
    SplitRect f;
    ASSERT_TRUE(f.b.solve().converged);
    auto r = splitEntity(f.b, f.top, {{15, 20}}, true);
    ASSERT_TRUE(r.ok()) << r.error().message;
    ASSERT_NE(r.value().dimension, 0);
    EXPECT_NEAR(f.b.sketch().constraint(r.value().dimension).value, 15, kTol);
    f.b.sketch().set_constraint_value(f.width, 50);
    const auto report = f.b.solve();
    ASSERT_TRUE(report.converged);
    EXPECT_EQ(report.dof, 0);
    EXPECT_TRUE(report.redundant.empty());
    EXPECT_NEAR(lengthOf(f.b, f.top), 15, 1e-6);
    EXPECT_NEAR(lengthOf(f.b, r.value().created[0]), 35, 1e-6);
    EXPECT_NEAR(profileArea(f.b), 1000, 1e-6);
}

TEST(SketchSplit, ArcSplitsIntoArcsWithACommonCentreAndEqualRadii) {
    // R10 arc of 90 degrees, cut 30 degrees from the start: lengths 10*pi/6 and 10*pi/3, sum 5*pi.
    BoundSketch b;
    auto& s = b.sketch();
    const Id c = fixedPoint(b, 0, 0), p0 = s.add_point(10, 0), p1 = s.add_point(0, 10);
    s.constrain_horizontal(c, p0);  // the ends stay on the axes, so the arc stays a quarter when R changes
    s.constrain_vertical(c, p1);
    const auto arc = b.addArc(c, p0, p1, true);
    const auto radius = s.constrain_radius_of(b.entity(arc).geo, 10);
    ASSERT_TRUE(b.solve().converged);
    const double a = 30 * kPi / 180;
    auto r = splitEntity(b, arc, {{12 * std::cos(a), 12 * std::sin(a)}});
    ASSERT_TRUE(r.ok()) << r.error().message;
    const auto piece = r.value().created.at(0);
    EXPECT_NEAR(lengthOf(b, arc), 10 * kPi / 6, 1e-8);
    EXPECT_NEAR(lengthOf(b, piece), 10 * kPi / 3, 1e-8);
    EXPECT_NEAR(lengthOf(b, arc) + lengthOf(b, piece), 5 * kPi, 1e-8);
    EXPECT_EQ(b.entity(arc).center, c);
    EXPECT_EQ(b.entity(piece).center, c);
    EXPECT_EQ(b.entity(arc).end, b.entity(piece).start);
    expectPoint(b, b.entity(arc).end, 10 * std::cos(a), 10 * std::sin(a));
    EXPECT_TRUE(b.entity(arc).counterClockwise);
    EXPECT_TRUE(b.entity(piece).counterClockwise);
    const auto report = b.solve();
    EXPECT_TRUE(report.converged);
    EXPECT_TRUE(report.redundant.empty());
    EXPECT_EQ(report.dof, 1);  // the division point slides along the circle
    s.set_constraint_value(radius, 12);
    ASSERT_TRUE(b.solve().converged);
    EXPECT_NEAR(lengthOf(b, arc) + lengthOf(b, piece), 12 * kPi / 2, 1e-6);
    EXPECT_NEAR(s.point(b.entity(arc).end).x * s.point(b.entity(arc).end).x + s.point(b.entity(arc).end).y * s.point(b.entity(arc).end).y, 144, 1e-6);
}

TEST(SketchSplit, CircleSplitsIntoTwoArcsAndTheRadiusStillDrivesThem) {
    // R10 circle cut at 0 and 90 degrees: arcs of 90 and 270 degrees, 5*pi and 15*pi, sum 20*pi; the region
    // is still pi*R^2, and radius 15 gives 225*pi.
    BoundSketch b;
    auto& s = b.sketch();
    const Id c = fixedPoint(b, 0, 0);
    const auto circle = b.addCircle(c, 10);
    s.constrain_radius_of(b.entity(circle).geo, 10);
    EXPECT_EQ(b.solve().dof, 0);
    auto r = splitEntity(b, circle, {{30, 0}, {0, 20}});  // picks are projected: angles 0 and 90 degrees
    ASSERT_TRUE(r.ok()) << r.error().message;
    ASSERT_EQ(r.value().created.size(), 2u);
    EXPECT_TRUE(b.entity(circle).removed);
    const auto a1 = r.value().created[0], a2 = r.value().created[1];
    EXPECT_NEAR(lengthOf(b, a1), 5 * kPi, 1e-8);
    EXPECT_NEAR(lengthOf(b, a2), 15 * kPi, 1e-8);
    EXPECT_NEAR(lengthOf(b, a1) + lengthOf(b, a2), 20 * kPi, 1e-8);
    EXPECT_EQ(b.entity(a1).start, b.entity(a2).end);
    EXPECT_EQ(b.entity(a1).end, b.entity(a2).start);
    EXPECT_NEAR(profileArea(b), 100 * kPi, 1e-6);
    const auto report = b.solve();
    EXPECT_TRUE(report.converged);
    EXPECT_TRUE(report.redundant.empty());
    EXPECT_TRUE(report.conflicting.empty());
    EXPECT_EQ(report.dof, 2);  // two free points on the circle
    // The radius dimension moved to the first arc and drives both.
    bool moved = false;
    for (Id t : s.constraints_of(b.entity(a1).geo)) {
        if (s.constraint(t).kind == bendcore::sketch2d::ConstraintKind::Radius) {
            s.set_constraint_value(t, 15);
            moved = true;
        }
    }
    ASSERT_TRUE(moved);
    ASSERT_TRUE(b.solve().converged);
    EXPECT_NEAR(profileArea(b), 225 * kPi, 1e-6);
    EXPECT_NEAR(lengthOf(b, a1) + lengthOf(b, a2), 30 * kPi, 1e-6);
}

TEST(SketchSplit, EllipseSplitsIntoTwoEllipticalArcsOfTheSamePerimeter) {
    // Ellipse a = 10, b = 5 cut at the end of the major axis and of the minor axis: quarter and three quarters;
    // the quarter is integrated independently (Simpson, integrand sqrt(a^2 sin^2 t + b^2 cos^2 t)).
    BoundSketch b;
    const Id c = fixedPoint(b, 0, 0), f = fixedPoint(b, std::sqrt(75.0), 0);
    const auto el = b.addEllipse(c, f, 5);
    b.sketch().constrain_minor_radius(b.entity(el).geo, 5);
    auto r = splitEntity(b, el, {{12, 0}, {0, 7}});
    ASSERT_TRUE(r.ok()) << r.error().message;
    ASSERT_EQ(r.value().created.size(), 2u);
    const int n = 2000;
    auto quarter = [&](double t0, double t1) {
        double sum = 0;
        for (int i = 0; i <= n; ++i) {
            const double t = t0 + (t1 - t0) * i / n;
            const double g = std::sqrt(100 * std::sin(t) * std::sin(t) + 25 * std::cos(t) * std::cos(t));
            sum += g * (i == 0 || i == n ? 1 : i % 2 ? 4 : 2);
        }
        return sum * (t1 - t0) / n / 3;
    };
    const double q = quarter(0, kPi / 2), all = quarter(0, 2 * kPi);
    EXPECT_NEAR(lengthOf(b, r.value().created[0]), q, 1e-6);
    EXPECT_NEAR(lengthOf(b, r.value().created[1]), all - q, 1e-6);
    EXPECT_NEAR(profileArea(b), 50 * kPi, 1e-5);  // pi * a * b
    const auto report = b.solve();
    EXPECT_TRUE(report.converged);
    EXPECT_TRUE(report.conflicting.empty());
}

TEST(SketchSplit, EllipticalArcKeepsCentreAndFocus) {
    BoundSketch b;
    const Id c = fixedPoint(b, 0, 0), f = fixedPoint(b, std::sqrt(75.0), 0);
    const Id s0 = fixedPoint(b, 10, 0), s1 = fixedPoint(b, -10, 0);
    const auto ea = b.addEllipticalArc(c, f, 5, s0, s1, true);  // the upper half
    auto r = splitEntity(b, ea, {{0, 9}});
    ASSERT_TRUE(r.ok()) << r.error().message;
    const auto piece = r.value().created.at(0);
    EXPECT_EQ(b.entity(piece).center, c);
    EXPECT_EQ(b.entity(piece).focus, f);
    expectPoint(b, b.entity(ea).end, 0, 5);
    EXPECT_NEAR(lengthOf(b, ea), lengthOf(b, piece), 1e-6);  // the two quarters are equal
    EXPECT_TRUE(b.solve().converged);
}

TEST(SketchSplit, SplineSplitsInTwoSplinesWithTheSameCurve) {
    // Cubic Bezier, cut at t = 0.3: the pieces lie on the original, their lengths add up to its length
    // (relative 1e-6), the common point has a common tangent.
    BoundSketch b;
    const std::array<Point2, 4> poles{Point2{0, 0}, Point2{10, 20}, Point2{20, -20}, Point2{30, 0}};
    const auto sp = addBezier(b, poles);
    const double full = splineLength(b, sp);
    const Point2 at = bezier(poles, 0.3);
    auto r = splitEntity(b, sp, {{at.x + 0.3, at.y + 0.2}});
    ASSERT_TRUE(r.ok()) << r.error().message;
    ASSERT_EQ(r.value().created.size(), 1u);
    const auto piece = r.value().created[0];
    EXPECT_NEAR((splineLength(b, sp) + splineLength(b, piece)) / full, 1.0, 1e-6);
    const auto& d1 = b.sketch().bspline(b.entity(sp).geo.id);
    const auto& d2 = b.sketch().bspline(b.entity(piece).geo.id);
    EXPECT_EQ(d1.poles.back(), d2.poles.front());
    EXPECT_LT(distanceToBezier(poles, {b.sketch().point(d1.poles.back()).x, b.sketch().point(d1.poles.back()).y}), 1e-6);
    for (const SketchEntityId id : {sp, piece}) {
        const auto [u0, u1] = splineRange(b, id);
        for (int i = 0; i <= 10; ++i) EXPECT_LT(distanceToBezier(poles, splinePoint(b, id, u0 + (u1 - u0) * i / 10.0)), 1e-8);
    }
    const auto t1 = b.sketch().bspline_point(b.entity(sp).geo.id, splineRange(b, sp).second).d1;
    const auto t2 = b.sketch().bspline_point(b.entity(piece).geo.id, splineRange(b, piece).first).d1;
    EXPECT_NEAR(t1.x * t2.y - t1.y * t2.x, 0, 1e-6 * std::hypot(t1.x, t1.y) * std::hypot(t2.x, t2.y));
    EXPECT_GT(t1.x * t2.x + t1.y * t2.y, 0);
    EXPECT_TRUE(b.solve().converged);
}

TEST(SketchSplit, EndBoundRelationsFollowTheEndOfTheSplitCurve) {
    // A line ends tangent to an arc at (0, 0). Cutting the line moves the tangency to the piece that keeps
    // that end; cutting the arc keeps it on the first piece (they share the start).
    auto build = [](BoundSketch& b, SketchEntityId& line, SketchEntityId& arc) {
        auto& s = b.sketch();
        const Id a = fixedPoint(b, -10, 0), o = s.add_point(0, 0), cc = fixedPoint(b, 0, 10), e = s.add_point(10, 10);
        line = b.addLine(a, o);
        arc = b.addArc(cc, o, e, true);
        s.constrain_tangent(b.entity(line).geo, b.entity(arc).geo);
    };
    auto tangentOwner = [](const BoundSketch& b, SketchEntityId arc) {
        for (Id t : b.sketch().constraints_of(b.entity(arc).geo)) {
            const auto& c = b.sketch().constraint(t);
            if (c.kind != bendcore::sketch2d::ConstraintKind::Tangent) continue;
            return b.entityOf(c.a == b.entity(arc).geo ? c.b : c.a).value_or(0);
        }
        return SketchEntityId{0};
    };
    {
        BoundSketch b;
        SketchEntityId line = 0, arc = 0;
        build(b, line, arc);
        auto r = splitEntity(b, line, {{-4, 1}});
        ASSERT_TRUE(r.ok()) << r.error().message;
        EXPECT_EQ(tangentOwner(b, arc), r.value().created[0]);
        EXPECT_TRUE(b.solve().converged);
        expectSatisfied(b);
    }
    {
        BoundSketch b;
        SketchEntityId line = 0, arc = 0;
        build(b, line, arc);
        const double a = 45 * kPi / 180;
        auto r = splitEntity(b, arc, {{10 * std::cos(a), 10 - 10 * std::sin(a)}});
        ASSERT_TRUE(r.ok()) << r.error().message;
        EXPECT_EQ(tangentOwner(b, line), arc);
        EXPECT_TRUE(b.solve().converged);
        expectSatisfied(b);
    }
}

TEST(SketchSplit, RejectsWhatItCannotCarryAndLeavesTheSketchUntouched) {
    BoundSketch b;
    auto& s = b.sketch();
    const Id p0 = fixedPoint(b, 0, 0), p1 = fixedPoint(b, 40, 0);
    const auto line = b.addLine(p0, p1);
    // A wrong number of points, a point outside, at an end.
    EXPECT_FALSE(splitEntity(b, line, {}).ok());
    EXPECT_FALSE(splitEntity(b, line, {{10, 0}, {20, 0}}).ok());
    EXPECT_FALSE(splitEntity(b, line, {{50, 0}}).ok());
    EXPECT_FALSE(splitEntity(b, line, {{-1, 0}}).ok());
    EXPECT_FALSE(splitEntity(b, line, {{0, 5}}).ok());
    EXPECT_FALSE(splitEntity(b, line, {{40, 5}}).ok());
    EXPECT_FALSE(splitEntity(b, 99, {{10, 0}}).ok());
    // An equal-length relation would stop meaning anything.
    const auto other = b.addLine(fixedPoint(b, 0, 5), fixedPoint(b, 40, 5));
    s.constrain_equal(b.entity(line).geo, b.entity(other).geo);
    const std::size_t entities = b.entities().size(), constraints = s.constraint_count();
    auto r = splitEntity(b, line, {{10, 0}});
    ASSERT_FALSE(r.ok());
    EXPECT_NE(r.error().message.find("equal"), std::string::npos) << r.error().message;
    EXPECT_EQ(b.entities().size(), entities);
    EXPECT_EQ(s.constraint_count(), constraints);
    EXPECT_EQ(b.entity(line).end, p1);
    // Circle and ellipse need two points; a curve needs one.
    BoundSketch c;
    const auto circle = c.addCircle(fixedPoint(c, 0, 0), 10);
    EXPECT_FALSE(splitEntity(c, circle, {{10, 0}}).ok());
    EXPECT_FALSE(splitEntity(c, circle, {{10, 0}, {20, 0}}).ok());  // the same point twice
    EXPECT_TRUE(c.entity(circle).removed == false);
    // An arc length dimension cannot be kept for the pieces.
    BoundSketch d;
    const auto arc = d.addArc(fixedPoint(d, 0, 0), fixedPoint(d, 10, 0), fixedPoint(d, 0, 10), true);
    d.sketch().constrain_arc_length(d.entity(arc).arc, 5 * kPi);
    auto ra = splitEntity(d, arc, {{7, 7}});
    ASSERT_FALSE(ra.ok());
    EXPECT_NE(ra.error().message.find("arc-length"), std::string::npos) << ra.error().message;
    // A spline cut at its end.
    BoundSketch e;
    const auto sp = addBezier(e, {Point2{0, 0}, Point2{10, 20}, Point2{20, -20}, Point2{30, 0}});
    EXPECT_FALSE(splitEntity(e, sp, {{0, 0}}).ok());
    EXPECT_FALSE(splitEntity(e, sp, {{30, 0}}).ok());
}

TEST(SketchSplit, ArcsOfOneCircleCloseAProfileAndOverlapsAreReported) {
    // Two arcs of the same circle that share both ends close a contour (the profile uses their own carrier
    // instead of the general intersector); arcs that cover a common part of the circle overlap.
    BoundSketch b;
    auto& s = b.sketch();
    const Id c = fixedPoint(b, 0, 0);
    const Id p = fixedPoint(b, 10, 0), q = fixedPoint(b, -10, 0);
    b.addArc(c, p, q, true);
    b.addArc(c, q, p, true);
    EXPECT_NEAR(profileArea(b), 100 * kPi, 1e-6);
    BoundSketch o;
    const Id oc = fixedPoint(o, 0, 0);
    o.addArc(oc, fixedPoint(o, 10, 0), fixedPoint(o, 0, 10), true);                        // 0 .. 90 degrees
    o.addArc(oc, fixedPoint(o, 7.0710678118654755, 7.0710678118654755), fixedPoint(o, -10, 0), true);  // 45 .. 180
    auto curves = o.curves();
    ASSERT_TRUE(curves.ok());
    const auto issues = checkSketchCurves(curves.value());
    bool overlap = false;
    for (const auto& i : issues) overlap |= i.kind == ProfileIssueKind::Overlap;
    EXPECT_TRUE(overlap);
    (void)s;
}

// ---------------------------------------------------------------------------------------------
// Stretch entities (E4.2).
// ---------------------------------------------------------------------------------------------

namespace {

double gap(const BoundSketch& b, Id p, Id q) {
    const auto a = b.sketch().point(p), c = b.sketch().point(q);
    return std::hypot(c.x - a.x, c.y - a.y);
}

}  // namespace

TEST(SketchStretch, RightSideOfARectangleStretchesAndTheWidthFollows) {
    // 40 x 20 rectangle, the right vertices move by (10, 0): 50 x 20, area 1000, the width dimension 40 -> 50,
    // still fully defined; the height 20 -> 30 then gives 50 * 30 = 1500.
    Rect f;
    ASSERT_TRUE(f.b.solve().converged);
    ASSERT_EQ(f.b.solve().dof, 0);
    auto r = stretchPoints(f.b, {f.p1, f.p2}, {10, 0});
    ASSERT_TRUE(r.ok()) << r.error().message;
    expectPoint(f.b, f.p0, 0, 0);
    expectPoint(f.b, f.p1, 50, 0);
    expectPoint(f.b, f.p2, 50, 20);
    expectPoint(f.b, f.p3, 0, 20);
    EXPECT_NEAR(profileArea(f.b), 1000, 1e-8);
    ASSERT_EQ(r.value().valueChanges.size(), 1u);  // only the width ties the moved part to the fixed one
    EXPECT_EQ(r.value().valueChanges[0].constraint, f.width);
    EXPECT_NEAR(f.b.sketch().constraint(f.width).value, 50, 1e-9);
    EXPECT_EQ(r.value().moved.size(), 2u);
    EXPECT_TRUE(r.value().dropped.empty());
    const auto report = f.b.solve();
    EXPECT_TRUE(report.converged);
    EXPECT_EQ(report.dof, 0);
    EXPECT_EQ(report.status, "определено");
    expectSatisfied(f.b);
    // The height is the second dimension (distance p1-p2 = 20).
    for (Id c = 1; c <= static_cast<Id>(f.b.sketch().constraint_count()); ++c) {
        const auto& info = f.b.sketch().constraint(c);
        if (info.kind == bendcore::sketch2d::ConstraintKind::Distance && c != f.width) f.b.sketch().set_constraint_value(c, 30);
    }
    ASSERT_TRUE(f.b.solve().converged);
    EXPECT_NEAR(profileArea(f.b), 1500, 1e-8);
}

TEST(SketchStretch, SelectingEveryVertexIsAMove) {
    // All four vertices by (7, -3): the shape moves as a whole, the dimensions stay, the area stays 800.
    Rect f;
    ASSERT_TRUE(f.b.solve().converged);
    auto r = stretchPoints(f.b, {f.p0, f.p1, f.p2, f.p3}, {7, -3});
    ASSERT_TRUE(r.ok()) << r.error().message;
    expectPoint(f.b, f.p0, 7, -3);
    expectPoint(f.b, f.p1, 47, -3);
    expectPoint(f.b, f.p2, 47, 17);
    expectPoint(f.b, f.p3, 7, 17);
    EXPECT_TRUE(r.value().valueChanges.empty());
    EXPECT_NEAR(profileArea(f.b), 800, 1e-8);
    EXPECT_EQ(f.b.solve().dof, 0);
    expectPoint(f.b, f.p0, 7, -3);  // the fixed corner moved with the rest
}

TEST(SketchStretch, TriangleApexStretchesTheHypotenuse) {
    // (0,0), (30,0), (0,40); the apex moves to (0,50): hypotenuse sqrt(30^2 + 50^2) = 58.310, area 0.5*30*50 = 750.
    BoundSketch b;
    auto& s = b.sketch();
    const Id p0 = fixedPoint(b, 0, 0), p1 = s.add_point(30, 0), p2 = s.add_point(0, 40);
    b.addLine(p0, p1);
    b.addLine(p1, p2);
    b.addLine(p2, p0);
    s.constrain_horizontal(p0, p1);
    s.constrain_vertical(p0, p2);
    s.constrain_distance(p0, p1, 30);
    const Id height = s.constrain_distance(p0, p2, 40);
    ASSERT_EQ(b.solve().dof, 0);
    auto r = stretchPoints(b, {p2}, {0, 10});
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(gap(b, p1, p2), std::sqrt(30.0 * 30.0 + 50.0 * 50.0), 1e-9);
    EXPECT_NEAR(profileArea(b), 750, 1e-8);
    EXPECT_NEAR(s.constraint(height).value, 50, 1e-9);
    ASSERT_EQ(r.value().valueChanges.size(), 1u);
    EXPECT_NEAR(r.value().valueChanges[0].offset, 10, 1e-9);
    EXPECT_NEAR(r.value().valueChanges[0].factor, 1.0, 0);
    EXPECT_EQ(b.solve().dof, 0);
    expectSatisfied(b);
}

TEST(SketchStretch, AnAngleDimensionTakesTheMeasuredValue) {
    // Lines (0,0)-(10,0) and (0,0)-(0,10) at 90 degrees; the end of the second moves by (10, 0): 45 degrees.
    BoundSketch b;
    auto& s = b.sketch();
    const Id o = fixedPoint(b, 0, 0), a = fixedPoint(b, 10, 0), c = s.add_point(0, 10);
    const auto l1 = b.addLine(o, a), l2 = b.addLine(o, c);
    const Id angle = s.constrain_angle(b.entity(l1).line, b.entity(l2).line, 90);
    ASSERT_TRUE(b.solve().converged);
    auto r = stretchPoints(b, {c}, {10, 0});
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(s.constraint(angle).value, 45, 1e-9);  // atan2(10, 10)
    ASSERT_EQ(r.value().valueChanges.size(), 1u);
    EXPECT_NEAR(r.value().valueChanges[0].offset, -45, 1e-9);
    EXPECT_TRUE(b.solve().converged);
    expectSatisfied(b);
}

TEST(SketchStretch, ARelationThatWouldBreakRejectsTheStretchAndLeavesTheSketch) {
    // A horizontal segment: moving an end up by 5 breaks `horizontal`. Rejected without changes; without
    // relations the relation is removed (counted) and the end moves.
    BoundSketch b;
    auto& s = b.sketch();
    const Id a = fixedPoint(b, 0, 0), e = s.add_point(20, 0);
    b.addLine(a, e);
    s.constrain_horizontal(a, e);
    s.constrain_distance(a, e, 20);
    ASSERT_TRUE(b.solve().converged);
    const std::size_t constraints = s.constraint_count();
    auto bad = stretchPoints(b, {e}, {0, 5});
    ASSERT_FALSE(bad.ok());
    EXPECT_NE(bad.error().message.find("horizontal"), std::string::npos) << bad.error().message;
    EXPECT_NE(bad.error().message.find("without relations"), std::string::npos) << bad.error().message;
    expectPoint(b, e, 20, 0);
    EXPECT_EQ(s.constraint_count(), constraints);
    auto ok = stretchPoints(b, {e}, {0, 5}, false);
    ASSERT_TRUE(ok.ok()) << ok.error().message;
    EXPECT_EQ(ok.value().dropped.size(), 2u);  // horizontal and the distance both touch the end
    expectPoint(b, e, 20, 5);
    std::size_t live = 0;
    for (Id c = 1; c <= static_cast<Id>(s.constraint_count()); ++c) live += s.constraint(c).removed ? 0 : 1;
    EXPECT_EQ(live, 0u);
}

TEST(SketchStretch, WithoutRelationsTheConstraintsOfTheSelectionAreRemoved) {
    // Rectangle, right vertices by (10, 0) without relations: the five constraints that touch p1 or p2 go
    // (horizontal p0-p1, vertical p1-p2, horizontal p2-p3, the two distances); only vertical p3-p0 is left.
    Rect f;
    ASSERT_TRUE(f.b.solve().converged);
    auto r = stretchPoints(f.b, {f.p1, f.p2}, {10, 0}, false);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value().dropped.size(), 5u);
    std::size_t live = 0;
    for (Id c = 1; c <= static_cast<Id>(f.b.sketch().constraint_count()); ++c) live += f.b.sketch().constraint(c).removed ? 0 : 1;
    EXPECT_EQ(live, 1u);
    EXPECT_NEAR(profileArea(f.b), 1000, 1e-8);
}

TEST(SketchStretch, ACircleWithOnlyItsCentreSelectedMoves) {
    // Centre (10, 5) by (20, 0): centre (30, 5), radius 5 (and its dimension) unchanged.
    BoundSketch b;
    auto& s = b.sketch();
    const Id c = s.add_point(10, 5);
    const auto circle = b.addCircle(c, 5);
    const Id radius = s.constrain_radius_of(b.entity(circle).geo, 5);
    s.constrain_fix(c);
    ASSERT_TRUE(b.solve().converged);
    auto r = stretchPoints(b, {c}, {20, 0});
    ASSERT_TRUE(r.ok()) << r.error().message;
    expectPoint(b, c, 30, 5);
    EXPECT_NEAR(s.circle(b.entity(circle).circle).radius, 5, 1e-12);
    EXPECT_NEAR(s.constraint(radius).value, 5, 1e-12);
    EXPECT_TRUE(r.value().valueChanges.empty());
    // The fixing follows the centre: solving keeps it there.
    ASSERT_TRUE(b.solve().converged);
    expectPoint(b, c, 30, 5);
}

TEST(SketchStretch, ArcsAreMovedWholeOrNotAtAll) {
    BoundSketch b;
    auto& s = b.sketch();
    const Id c = s.add_point(0, 0), p = s.add_point(10, 0), q = s.add_point(0, 10);
    const auto arc = b.addArc(c, p, q, true);
    auto partial = stretchPoints(b, {p}, {1, 0});
    ASSERT_FALSE(partial.ok());
    EXPECT_NE(partial.error().message.find("arc"), std::string::npos) << partial.error().message;
    expectPoint(b, p, 10, 0);
    auto whole = stretchPoints(b, {c, p, q}, {3, 4});
    ASSERT_TRUE(whole.ok()) << whole.error().message;
    expectPoint(b, p, 13, 4);
    EXPECT_NEAR(s.arc_sweep(b.entity(arc).arc), kPi / 2, 1e-12);
}

TEST(SketchStretch, SplinePolesStretchTheCurve) {
    // Moving the second pole of a cubic Bezier changes its length; the others stay.
    BoundSketch b;
    const std::array<Point2, 4> poles{Point2{0, 0}, Point2{10, 20}, Point2{20, -20}, Point2{30, 0}};
    const auto sp = addBezier(b, poles, false);
    const auto& d = b.sketch().bspline(b.entity(sp).geo.id);
    const double before = splineLength(b, sp);
    auto r = stretchPoints(b, {d.poles[1]}, {0, 10});
    ASSERT_TRUE(r.ok()) << r.error().message;
    expectPoint(b, d.poles[1], 10, 30);
    expectPoint(b, d.poles[0], 0, 0);
    const std::array<Point2, 4> moved{poles[0], Point2{10, 30}, poles[2], poles[3]};
    double expected = 0;
    Point2 prev = bezier(moved, 0);
    for (int i = 1; i <= 4000; ++i) {
        const Point2 x = bezier(moved, i / 4000.0);
        expected += std::hypot(x.x - prev.x, x.y - prev.y);
        prev = x;
    }
    EXPECT_NEAR(splineLength(b, sp), expected, 1e-4);
    EXPECT_GT(splineLength(b, sp), before);
    EXPECT_EQ(r.value().modified, (std::vector<SketchEntityId>{sp}));
}

TEST(SketchStretch, RejectsDegenerateInput) {
    Rect f;
    EXPECT_FALSE(stretchPoints(f.b, {}, {1, 0}).ok());
    EXPECT_FALSE(stretchPoints(f.b, {f.p1}, {0, 0}).ok());
    EXPECT_FALSE(stretchPoints(f.b, {f.p1}, {std::nan(""), 0}).ok());
    EXPECT_FALSE(stretchPoints(f.b, {99}, {1, 0}).ok());
    EXPECT_FALSE(stretchPoints(f.b, {-1}, {1, 0}).ok());
    f.b.sketch().remove_constraint(f.width);
    f.b.removeEntity(f.bottom);
    f.b.removeEntity(f.left);
    f.b.sketch().remove(bendcore::sketch2d::point_geo(f.p0));
    EXPECT_FALSE(stretchPoints(f.b, {f.p0}, {1, 0}).ok());
}

// ---------------------------------------------------------------------------------------------
// Merge points (E4.3).
// ---------------------------------------------------------------------------------------------

namespace {

std::size_t openContourIssues(const BoundSketch& b) {
    auto curves = b.curves();
    EXPECT_TRUE(curves.ok());
    std::size_t n = 0;
    for (const auto& i : checkSketchCurves(curves.value())) n += i.kind == ProfileIssueKind::OpenContour ? 1 : 0;
    return n;
}

// 40 x 20 rectangle of four lines; the left line ends 0.02 / 0.01 away from the end of the top line.
struct GappedRect {
    BoundSketch b;
    Id p0, p1, p2, p3, p3b;
    GappedRect() {
        p0 = fixedPoint(b, 0, 0);
        p1 = b.sketch().add_point(40, 0);
        p2 = b.sketch().add_point(40, 20);
        p3 = b.sketch().add_point(0, 20);
        p3b = b.sketch().add_point(0.02, 20.01);
        b.addLine(p0, p1);
        b.addLine(p1, p2);
        b.addLine(p2, p3);
        b.addLine(p3b, p0);
    }
};

}  // namespace

TEST(SketchMerge, GapInACornerIsClosedAndTheAreaIsTheRectangle) {
    // Open corner before (one OpenContour issue group, no material region), after the merge: the second point
    // lands on the first one, a coincident constraint holds them, the profile is the 40 x 20 rectangle = 800.
    GappedRect f;
    EXPECT_GT(openContourIssues(f.b), 0u);
    auto r = mergePoints(f.b, f.p3, f.p3b);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value().constraints.size(), 1u);
    EXPECT_EQ(r.value().moved, (std::vector<Id>{f.p3b}));
    EXPECT_EQ(f.b.sketch().constraint(r.value().constraints[0]).kind, bendcore::sketch2d::ConstraintKind::Coincident);
    ASSERT_TRUE(f.b.solve().converged);
    expectPoint(f.b, f.p3b, 0, 20);
    expectPoint(f.b, f.p3, 0, 20);
    EXPECT_EQ(openContourIssues(f.b), 0u);
    EXPECT_NEAR(profileArea(f.b), 800, 1e-8);
}

TEST(SketchMerge, AFixedSecondPointStaysAndTheFirstOneTravels) {
    GappedRect f;
    f.b.sketch().fix_point(f.p3b);
    auto r = mergePoints(f.b, f.p3, f.p3b);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value().moved, (std::vector<Id>{f.p3}));
    ASSERT_TRUE(f.b.solve().converged);
    expectPoint(f.b, f.p3, 0.02, 20.01);
    expectPoint(f.b, f.p3b, 0.02, 20.01);
    EXPECT_EQ(openContourIssues(f.b), 0u);
}

TEST(SketchMerge, PointsAtTheSamePlaceMoveNothing) {
    GappedRect f;
    const Id twin = f.b.sketch().add_point(0, 20);
    auto r = mergePoints(f.b, f.p3, twin);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_TRUE(r.value().moved.empty());
    EXPECT_EQ(r.value().constraints.size(), 1u);
}

TEST(SketchMerge, Rejections) {
    GappedRect f;
    const Id fixedA = fixedPoint(f.b, 5, 5), fixedB = fixedPoint(f.b, 6, 5), fixedC = fixedPoint(f.b, 5, 5);
    auto different = mergePoints(f.b, fixedA, fixedB);
    ASSERT_FALSE(different.ok());
    EXPECT_NE(different.error().message.find("different places"), std::string::npos);
    auto same = mergePoints(f.b, fixedA, fixedC);
    ASSERT_FALSE(same.ok());
    EXPECT_NE(same.error().message.find("nothing to merge"), std::string::npos);
    // Two ends of one line would collapse it.
    auto ends = mergePoints(f.b, f.p0, f.p1);
    ASSERT_FALSE(ends.ok());
    EXPECT_NE(ends.error().message.find("one curve"), std::string::npos);
    EXPECT_FALSE(mergePoints(f.b, f.p3, f.p3).ok());
    EXPECT_FALSE(mergePoints(f.b, f.p3, 99).ok());
    EXPECT_FALSE(mergePoints(f.b, -1, f.p3).ok());
    // Already coincident.
    ASSERT_TRUE(mergePoints(f.b, f.p3, f.p3b).ok());
    auto again = mergePoints(f.b, f.p3b, f.p3);
    ASSERT_FALSE(again.ok());
    EXPECT_NE(again.error().message.find("already coincident"), std::string::npos);
}

// ---------------------------------------------------------------------------------------------
// Repair sketch (E4.5).
// ---------------------------------------------------------------------------------------------

namespace {

using bendcore::sketch2d::ConstraintKind;

// 40 x 20 rectangle fully defined by dimensions (W = 40 between p0 and p1, H = 20 between p1 and p2); the left line
// starts at p3b, 0.02 / 0.01 away from the end p3 of the top line (the gap of a badly closed contour).
struct DimensionedGap {
    BoundSketch b;
    Id p0, p1, p2, p3, p3b;
    SketchEntityId bottom, right, top, left;
    Id width, height;
    explicit DimensionedGap(double gapX = 0.02, double gapY = 0.01) {
        auto& s = b.sketch();
        p0 = fixedPoint(b, 0, 0);
        p1 = s.add_point(40, 0);
        p2 = s.add_point(40, 20);
        p3 = s.add_point(0, 20);
        p3b = s.add_point(gapX, 20 + gapY);
        bottom = b.addLine(p0, p1);
        right = b.addLine(p1, p2);
        top = b.addLine(p2, p3);
        left = b.addLine(p3b, p0);
        s.constrain_horizontal(p0, p1);
        s.constrain_vertical(p1, p2);
        s.constrain_horizontal(p2, p3);
        width = s.constrain_distance(p0, p1, 40);
        height = s.constrain_distance(p1, p2, 20);
    }
};

std::size_t issuesOf(const BoundSketch& b, ProfileIssueKind kind) {
    auto curves = b.curves();
    EXPECT_TRUE(curves.ok());
    std::size_t n = 0;
    for (const auto& i : checkSketchCurves(curves.value())) n += i.kind == kind ? 1 : 0;
    return n;
}

}  // namespace

TEST(SketchRepair, GapAndZeroLengthLineAreRepairedAndTheAreaIsTheRectangle) {
    // Reference: the rectangle 40 x 20 has area 40 * 20 = 800. The stray line of zero length has its own two points.
    DimensionedGap f;
    const Id a = f.b.sketch().add_point(5, 5), c = f.b.sketch().add_point(5, 5);
    const auto stray = f.b.addLine(a, c);
    ASSERT_TRUE(f.b.solve().converged);
    EXPECT_EQ(issuesOf(f.b, ProfileIssueKind::Degenerate), 1u);
    EXPECT_GT(issuesOf(f.b, ProfileIssueKind::OpenContour), 0u);
    auto r = repairSketch(f.b);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value().degenerate, 1);
    EXPECT_EQ(r.value().merged, 0);
    EXPECT_EQ(r.value().closed, 1);
    EXPECT_EQ(r.value().removed, (std::vector<SketchEntityId>{stray}));
    EXPECT_TRUE(r.value().remaining.empty());
    EXPECT_TRUE(r.value().notes.empty());
    EXPECT_TRUE(f.b.sketch().is_removed(bendcore::sketch2d::point_geo(a)));
    EXPECT_TRUE(f.b.sketch().is_removed(bendcore::sketch2d::point_geo(c)));
    ASSERT_TRUE(f.b.solve().converged);
    expectPoint(f.b, f.p3b, 0, 20);
    EXPECT_NEAR(profileArea(f.b), 800, 1e-6 * 40);
    // Rebuild: the width dimension still drives the repaired contour (50 * 20 = 1000).
    f.b.sketch().set_constraint_value(f.width, 50);
    ASSERT_TRUE(f.b.solve().converged);
    EXPECT_NEAR(profileArea(f.b), 1000, 1e-6 * 50);
}

TEST(SketchRepair, ACurveOfZeroSizeBetweenTwoCornersKeepsTheNeighboursJoined) {
    // The corner (0, 20) of the top and the left line has a zero-length line between two of its own points; the
    // neighbours use those points, so after the removal they must stay joined (a coincident constraint replaces the line).
    BoundSketch b;
    auto& s = b.sketch();
    const Id p0 = fixedPoint(b, 0, 0), p1 = s.add_point(40, 0), p2 = s.add_point(40, 20);
    const Id a = s.add_point(0, 20), c = s.add_point(0, 20);
    b.addLine(p0, p1);
    b.addLine(p1, p2);
    b.addLine(p2, a);
    const auto tiny = b.addLine(a, c);
    b.addLine(c, p0);
    ASSERT_TRUE(b.solve().converged);
    auto r = repairSketch(b);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value().degenerate, 1);
    EXPECT_EQ(r.value().removed, (std::vector<SketchEntityId>{tiny}));
    ASSERT_EQ(r.value().constraints.size(), 1u);
    const auto& joint = b.sketch().constraint(r.value().constraints[0]);
    EXPECT_EQ(joint.kind, ConstraintKind::Coincident);
    EXPECT_TRUE((joint.a.id == a && joint.b.id == c) || (joint.a.id == c && joint.b.id == a));
    EXPECT_TRUE(r.value().remaining.empty());
    EXPECT_NEAR(profileArea(b), 800, 1e-6 * 40);
}

TEST(SketchRepair, ADuplicateLineIsRemovedAndTheAreaDoesNotChange) {
    // Two lines on the same ends (the second one is stored backwards with its own points): one of them goes.
    DimensionedGap f(0, 0);
    const Id q0 = f.b.sketch().add_point(40, 0), q1 = f.b.sketch().add_point(0, 0);
    const auto dup = f.b.addLine(q0, q1);
    f.b.sketch().constrain_coincident(f.p3, f.p3b);
    ASSERT_TRUE(f.b.solve().converged);
    EXPECT_GT(issuesOf(f.b, ProfileIssueKind::Overlap), 0u);
    auto r = repairSketch(f.b);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value().merged, 1);
    EXPECT_EQ(r.value().degenerate, 0);
    EXPECT_EQ(r.value().closed, 0);
    EXPECT_EQ(r.value().removed, (std::vector<SketchEntityId>{dup}));
    EXPECT_TRUE(r.value().dropped.empty());
    EXPECT_TRUE(f.b.sketch().is_removed(bendcore::sketch2d::point_geo(q0)));
    EXPECT_TRUE(r.value().remaining.empty());
    EXPECT_NEAR(profileArea(f.b), 800, 1e-6 * 40);
}

TEST(SketchRepair, TheDuplicateWithMoreConstraintsStaysAndEqualCirclesAreOne) {
    // The copy carries an equal-length constraint, so the original goes; its constraints (none) vanish, the copy's stay.
    DimensionedGap f(0, 0);
    f.b.sketch().constrain_coincident(f.p3, f.p3b);
    const Id q0 = f.b.sketch().add_point(40, 0), q1 = f.b.sketch().add_point(0, 0);
    const auto dup = f.b.addLine(q0, q1);
    const Id eq = f.b.sketch().constrain_equal_length(f.b.entity(dup).line, f.b.entity(f.top).line);
    // Two circles of radius 3 at the same place, outside the rectangle.
    const Id c1 = f.b.sketch().add_point(60, 10), c2 = f.b.sketch().add_point(60, 10);
    const auto k1 = f.b.addCircle(c1, 3);
    const auto k2 = f.b.addCircle(c2, 3);
    ASSERT_TRUE(f.b.solve().converged);
    auto r = repairSketch(f.b);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value().merged, 2);
    EXPECT_EQ(r.value().removed.size(), 2u);
    EXPECT_TRUE(f.b.entity(f.bottom).removed);
    EXPECT_FALSE(f.b.entity(dup).removed);
    EXPECT_FALSE(f.b.sketch().constraint(eq).removed);
    EXPECT_TRUE(f.b.entity(k2).removed);
    EXPECT_FALSE(f.b.entity(k1).removed);
}

TEST(SketchRepair, AGapBeyondTheToleranceIsReportedWithItsPlace) {
    // Gap 2 mm: with tolerance 0.1 nothing is closed, the open contour stays with the free end at (0, 20) ... (0, 22).
    DimensionedGap f(0, 2);
    ASSERT_TRUE(f.b.solve().converged);
    RepairOptions o;
    o.tolerance = 0.1;
    auto r = repairSketch(f.b, o);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value().closed, 0);
    EXPECT_NEAR(r.value().tolerance, 0.1, 1e-15);
    ASSERT_FALSE(r.value().remaining.empty());
    bool found = false;
    for (const auto& i : r.value().remaining) {
        if (i.kind == ProfileIssueKind::OpenContour && std::abs(i.location.x) < 1e-9 && (std::abs(i.location.y - 20) < 1e-9 || std::abs(i.location.y - 22) < 1e-9)) found = true;
    }
    EXPECT_TRUE(found);
    expectPoint(f.b, f.p3b, 0, 22);
    // The same gap closes when the tolerance allows 2 mm.
    o.tolerance = 2.0;
    EXPECT_FALSE(repairSketch(f.b, o).ok());  // above the limit of 1 mm
    o.tolerance = 1.0;
    auto none = repairSketch(f.b, o);
    ASSERT_TRUE(none.ok());
    EXPECT_EQ(none.value().closed, 0);
}

TEST(SketchRepair, TheDefaultToleranceFollowsTheSketchSizeAndIsCapped) {
    // Size 40: 1e-3 * 40 = 0.04; a gap 0.02 (length 0.0224) closes, a gap 0.06 does not.
    DimensionedGap small;
    ASSERT_TRUE(small.b.solve().converged);
    auto r = repairSketch(small.b);
    ASSERT_TRUE(r.ok());
    EXPECT_NEAR(r.value().tolerance, 0.04, 1e-12);
    EXPECT_EQ(r.value().closed, 1);
    DimensionedGap wide(0.06, 0.0);
    ASSERT_TRUE(wide.b.solve().converged);
    auto w = repairSketch(wide.b);
    ASSERT_TRUE(w.ok());
    EXPECT_EQ(w.value().closed, 0);
    // A sketch of size 1000: 1e-3 * 1000 = 1 is capped to 0.1.
    BoundSketch big;
    big.sketch().add_point(1000, 0);
    auto capped = repairSketch(big);
    ASSERT_TRUE(capped.ok());
    EXPECT_NEAR(capped.value().tolerance, 0.1, 1e-12);
}

TEST(SketchRepair, InvalidToleranceAndSwitchedOffStepsAreHonoured) {
    DimensionedGap f;
    ASSERT_TRUE(f.b.solve().converged);
    for (double bad : {-1.0, 1e-9, 1.5, std::nan("")}) {
        RepairOptions o;
        o.tolerance = bad;
        EXPECT_FALSE(repairSketch(f.b, o).ok()) << bad;
    }
    RepairOptions off;
    off.closeGaps = false;
    auto r = repairSketch(f.b, off);
    ASSERT_TRUE(r.ok());
    EXPECT_EQ(r.value().closed, 0);
    EXPECT_GT(issuesOf(f.b, ProfileIssueKind::OpenContour), 0u);
    // Degenerate and duplicate steps can be switched off separately.
    const Id a = f.b.sketch().add_point(5, 5), c = f.b.sketch().add_point(5, 5);
    f.b.addLine(a, c);
    RepairOptions keep;
    keep.dropDegenerate = false;
    keep.mergeDuplicates = false;
    auto k = repairSketch(f.b, keep);
    ASSERT_TRUE(k.ok());
    EXPECT_EQ(k.value().degenerate, 0);
    EXPECT_EQ(k.value().closed, 1);
    EXPECT_EQ(k.value().remaining.size(), 1u);
    EXPECT_EQ(k.value().remaining[0].kind, ProfileIssueKind::Degenerate);
}

TEST(SketchRepair, ProtectedCurvesAndPointsAreLeftAlone) {
    DimensionedGap f;
    const Id a = f.b.sketch().add_point(5, 5), c = f.b.sketch().add_point(5, 5);
    const auto stray = f.b.addLine(a, c);
    ASSERT_TRUE(f.b.solve().converged);
    RepairOptions o;
    o.protectedEntities.insert(stray);
    o.protectedPoints.insert(f.p3);  // the gap may only close by moving the other end
    auto r = repairSketch(f.b, o);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value().degenerate, 0);
    EXPECT_FALSE(f.b.entity(stray).removed);
    EXPECT_EQ(r.value().closed, 1);
    EXPECT_EQ(r.value().moved, (std::vector<Id>{f.p3b}));
    // Both ends protected: the gap is not closed and the note says why.
    DimensionedGap g;
    RepairOptions both;
    both.protectedPoints = {g.p3, g.p3b};
    ASSERT_TRUE(g.b.solve().converged);
    auto n = repairSketch(g.b, both);
    ASSERT_TRUE(n.ok());
    EXPECT_EQ(n.value().closed, 0);
    EXPECT_EQ(n.value().notes.size(), 1u);
}

TEST(SketchRepair, ConflictingConstraintsRejectTheRepairAndLeaveTheSketchUnchanged) {
    // p3 and p3b are held at different distances from p0 (20 and the measured 20.0100...): one coincident point cannot
    // satisfy both, so the repair is rejected and nothing changes.
    DimensionedGap f;
    f.b.sketch().constrain_distance(f.p0, f.p3, 20);
    f.b.sketch().constrain_distance(f.p0, f.p3b, std::hypot(0.02, 20.01));
    ASSERT_TRUE(f.b.solve().converged);
    const auto before = f.b.sketch().point(f.p3b);
    const std::size_t constraintsBefore = f.b.sketch().constraint_count();
    auto r = repairSketch(f.b);
    ASSERT_FALSE(r.ok());
    EXPECT_NE(r.error().message.find("conflict"), std::string::npos) << r.error().message;
    EXPECT_EQ(f.b.sketch().constraint_count(), constraintsBefore);
    expectPoint(f.b, f.p3b, before.x, before.y, 1e-12);
    EXPECT_GT(issuesOf(f.b, ProfileIssueKind::OpenContour), 0u);
}

TEST(SketchRepair, ACleanSketchChangesNothing) {
    Rect f;
    ASSERT_TRUE(f.b.solve().converged);
    auto r = repairSketch(f.b);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value().degenerate + r.value().merged + r.value().closed, 0);
    EXPECT_TRUE(r.value().removed.empty());
    EXPECT_TRUE(r.value().constraints.empty());
    EXPECT_TRUE(r.value().remaining.empty());
    EXPECT_NEAR(profileArea(f.b), 800, 1e-6 * 40);
}

TEST(SketchRepair, ArcEndsAreClosedAndTheSolverSettlesTheArc) {
    // A quarter arc (centre (0,0), radius 10, from (10,0) to (0,10)) and a line from (0.005, 10) to the centre;
    // The line starts 0.005 away from the arc end (default tolerance 1e-3 * 10 = 0.01): after the repair both share the place and the arc keeps its radius.
    BoundSketch b;
    auto& s = b.sketch();
    const Id c = fixedPoint(b, 0, 0), st = s.add_point(10, 0), en = s.add_point(0, 10), ls = s.add_point(0.005, 10);
    const auto arc = b.addArc(c, st, en, true);
    b.addLine(ls, c);
    b.addLine(c, st);
    s.constrain_radius_of(b.entity(arc).geo, 10);
    s.constrain_horizontal(c, st);
    ASSERT_TRUE(b.solve().converged);
    auto r = repairSketch(b);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value().closed, 1);
    EXPECT_TRUE(r.value().remaining.empty()) << r.value().remaining.size();
    // Quarter disc: area pi * 10^2 / 4.
    EXPECT_NEAR(profileArea(b), std::numbers::pi * 100 / 4, 1e-6 * 10);
}
