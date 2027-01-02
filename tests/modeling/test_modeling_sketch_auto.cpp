// Sketch level 2 (B1): regular polygons, automatic constraints, automatic dimensions.
// References: analytic vertex coordinates of regular polygons (circumradius R: R·(cos, sin) of
// the vertex angles; inradius r: R = r / cos(pi/n)), side length 2R·sin(pi/n), area n/2·R²·sin(2pi/n);
// degrees of freedom counted by hand. docs/modeling/SKETCH.md.

#include <bendcore/modeling/sketch_auto.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>

using namespace bendcore::modeling;
namespace s2 = bendcore::sketch2d;

namespace {
constexpr double kPi = std::numbers::pi;

std::vector<Point2> vertices(const BoundSketch& bs, const SketchEditResult& r) {
    std::vector<Point2> out;
    for (std::size_t i = 1; i < r.points.size(); ++i) {
        const auto p = bs.sketch().point(r.points[i]);
        out.push_back({p.x, p.y});
    }
    return out;
}
}  // namespace

TEST(SketchAuto, InscribedPolygonHasAnalyticVertices) {
    for (int n : {3, 4, 5, 6, 8, 12}) {
        BoundSketch bs;
        PolygonOptions o;
        o.sides = n;
        o.center = {10, -5};
        o.radius = 7.0;
        o.rotationDegrees = 20.0;
        auto r = addPolygon(bs, o);
        ASSERT_TRUE(r) << r.error().message;
        const auto rep = bs.sketch().solve();
        ASSERT_TRUE(rep.converged);
        EXPECT_TRUE(rep.conflicting.empty());
        EXPECT_TRUE(rep.redundant.empty());
        EXPECT_EQ(rep.dof, 4) << "centre (2) + radius + rotation, n = " << n;
        const auto v = vertices(bs, r.value());
        ASSERT_EQ(static_cast<int>(v.size()), n);
        for (int k = 0; k < n; ++k) {
            const double a = (20.0 + 360.0 * k / n) * kPi / 180.0;
            EXPECT_NEAR(v[k].x, 10 + 7 * std::cos(a), 1e-9) << "n=" << n << " k=" << k;
            EXPECT_NEAR(v[k].y, -5 + 7 * std::sin(a), 1e-9);
        }
        // Side length and area from the closed formulas.
        const double side = 2 * 7.0 * std::sin(kPi / n);
        double area = 0;
        for (int k = 0; k < n; ++k) {
            const auto &a = v[k], &b = v[(k + 1) % n];
            EXPECT_NEAR(std::hypot(b.x - a.x, b.y - a.y), side, 1e-9);
            area += a.x * b.y - b.x * a.y;
        }
        EXPECT_NEAR(std::abs(area) / 2, n / 2.0 * 49.0 * std::sin(2 * kPi / n), 1e-8);
    }
}

TEST(SketchAuto, CircumscribedPolygonHasAnalyticVertices) {
    for (int n : {3, 4, 6, 7, 8}) {
        BoundSketch bs;
        PolygonOptions o;
        o.sides = n;
        o.rotationDegrees = 20.0;  // generic: not a symmetric position of the solver
        o.radius = 5.0;  // inradius
        o.kind = PolygonKind::Circumscribed;
        auto r = addPolygon(bs, o);
        ASSERT_TRUE(r) << r.error().message;
        const auto rep = bs.sketch().solve();
        ASSERT_TRUE(rep.converged);
        EXPECT_TRUE(rep.conflicting.empty());
        EXPECT_EQ(rep.dof, 4);
        const auto v = vertices(bs, r.value());
        const double R = 5.0 / std::cos(kPi / n);
        for (int k = 0; k < n; ++k) {
            const double a = 20.0 * kPi / 180.0 + (2.0 * k - 1.0) * kPi / n;
            EXPECT_NEAR(v[k].x, R * std::cos(a), 1e-9);
            EXPECT_NEAR(v[k].y, R * std::sin(a), 1e-9);
        }
        // Every side is at distance r from the centre (tangent to the construction circle).
        for (int k = 0; k < n; ++k) {
            const auto &a = v[k], &b = v[(k + 1) % n];
            const double h = std::abs(a.x * b.y - a.y * b.x) / std::hypot(b.x - a.x, b.y - a.y);
            EXPECT_NEAR(h, 5.0, 1e-9);
        }
    }
}

TEST(SketchAuto, PolygonStaysRegularWhenRadiusIsDimensionedAndOneVertexDragged) {
    BoundSketch bs;
    PolygonOptions o;
    o.sides = 5;
    o.radius = 4.0;
    auto r = addPolygon(bs, o);
    ASSERT_TRUE(r);
    auto& s = bs.sketch();
    const auto circle = bs.entity(r.value().created[0]);
    s.constrain_radius_of(circle.geo, 9.0);
    ASSERT_TRUE(s.solve().converged);
    const auto v = vertices(bs, r.value());
    const auto c0 = s.point(r.value().points[0]);
    for (const auto& p : v) EXPECT_NEAR(std::hypot(p.x - c0.x, p.y - c0.y), 9.0, 1e-7);
    const double side = 2 * 9.0 * std::sin(kPi / 5);
    for (int k = 0; k < 5; ++k) {
        EXPECT_NEAR(std::hypot(v[(k + 1) % 5].x - v[k].x, v[(k + 1) % 5].y - v[k].y), side, 1e-7);
    }
}

TEST(SketchAuto, UnsupportedPolygonInputIsDiagnosed) {
    BoundSketch bs;
    PolygonOptions o;
    o.sides = 2;
    EXPECT_FALSE(addPolygon(bs, o));
    o.sides = 5;
    o.radius = 0;
    auto r = addPolygon(bs, o);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code, ErrorCode::InvalidInput);
    EXPECT_NE(r.error().message.find("radius"), std::string::npos);
}

TEST(SketchAuto, AutoConstrainFindsTheRelationsOfAnAlmostRectangle) {
    BoundSketch bs;
    auto& s = bs.sketch();
    // Rectangle 40 x 20 with 0.001-level errors, an equal-length pair and a point at the midpoint.
    const auto a = s.add_point(0, 0), b = s.add_point(40.001, 0.002), c = s.add_point(40.0, 20.001),
               d = s.add_point(0.001, 20.0);
    const auto l1 = bs.addLine(a, b), l2 = bs.addLine(b, c), l3 = bs.addLine(c, d), l4 = bs.addLine(d, a);
    const auto m = s.add_point(20.0005, 0.001);
    auto r = autoConstrain(bs);
    ASSERT_TRUE(r) << r.error().message;
    const auto rep = s.solve();
    ASSERT_TRUE(rep.converged);
    EXPECT_TRUE(rep.conflicting.empty());
    EXPECT_TRUE(rep.redundant.empty());
    // Horizontal and vertical sides, parallel opposite sides (kept as horizontal/vertical, so the
    // only added relations are H/V and the midpoint); the figure is an exact rectangle now.
    auto pt = [&](s2::Id id) { return s.point(id); };
    EXPECT_NEAR(pt(a).y, pt(b).y, 1e-9);
    EXPECT_NEAR(pt(c).y, pt(d).y, 1e-9);
    EXPECT_NEAR(pt(b).x, pt(c).x, 1e-9);
    EXPECT_NEAR(pt(a).x, pt(d).x, 1e-9);
    EXPECT_NEAR(pt(m).x, (pt(a).x + pt(b).x) / 2, 1e-9);
    EXPECT_NEAR(pt(m).y, pt(a).y, 1e-9);
    bool mid = false;
    for (auto& [name, n] : r.value().kinds) mid = mid || (name == "midpoint" && n == 1);
    EXPECT_TRUE(mid);
    (void)l1; (void)l2; (void)l3; (void)l4;
}

TEST(SketchAuto, AutoConstrainDoesNotInventRelations) {
    BoundSketch bs;
    auto& s = bs.sketch();
    const auto a = s.add_point(0, 0), b = s.add_point(10, 3), c = s.add_point(4, 11);
    bs.addLine(a, b);
    bs.addLine(b, c);
    auto r = autoConstrain(bs);
    ASSERT_TRUE(r);
    EXPECT_TRUE(r.value().constraints.empty());
    EXPECT_NEAR(s.point(b).x, 10, 1e-12);
}

TEST(SketchAuto, AutoConstrainTangentLineToCircleAndEqualRadii) {
    BoundSketch bs;
    auto& s = bs.sketch();
    const auto o1 = s.add_point(0, 0), o2 = s.add_point(30, 0);
    const auto c1 = bs.addCircle(o1, 5.0), c2 = bs.addCircle(o2, 5.00001);
    const auto p = s.add_point(-20, 5.0), q = s.add_point(40, 5.0);
    const auto l = bs.addLine(p, q);
    auto r = autoConstrain(bs);
    ASSERT_TRUE(r) << r.error().message;
    int tangents = 0, equals = 0;
    for (auto& [name, n] : r.value().kinds) {
        if (name == "tangent") tangents = n;
        if (name == "equal") equals = n;
    }
    EXPECT_EQ(tangents, 2);  // the line touches both circles
    EXPECT_EQ(equals, 1);
    EXPECT_TRUE(s.solve().converged);
    // Tangent: distance of each centre to the line equals its radius.
    const auto pp = s.point(p), qq = s.point(q);
    for (auto [o, rad] : {std::pair{o1, s.circle(bs.entity(c1).circle).radius}, std::pair{o2, s.circle(bs.entity(c2).circle).radius}}) {
        const auto c = s.point(o);
        const double h = std::abs((c.x - pp.x) * (qq.y - pp.y) - (c.y - pp.y) * (qq.x - pp.x)) / std::hypot(qq.x - pp.x, qq.y - pp.y);
        EXPECT_NEAR(h, rad, 1e-7);
    }
    EXPECT_NEAR(s.circle(bs.entity(c1).circle).radius, s.circle(bs.entity(c2).circle).radius, 1e-9);
    (void)l;
}

TEST(SketchAuto, AutoDimensionMakesATriangleFullyDefinedWithoutMovingIt) {
    BoundSketch bs;
    auto& s = bs.sketch();
    const auto a = s.add_point(3, 4), b = s.add_point(23, 9), c = s.add_point(11, 31);
    bs.addLine(a, b);
    bs.addLine(b, c);
    bs.addLine(c, a);
    auto before = s.solve();
    EXPECT_EQ(before.dof, 6);
    auto r = autoDimension(bs);
    ASSERT_TRUE(r) << r.error().message;
    EXPECT_EQ(r.value().dof, 0);
    EXPECT_EQ(r.value().definition, "fully-defined");
    const auto rep = s.solve();
    EXPECT_EQ(rep.dof, 0);
    EXPECT_TRUE(rep.redundant.empty());
    EXPECT_TRUE(rep.conflicting.empty());
    // The geometry is the same (dimensions took the measured values).
    EXPECT_NEAR(s.point(a).x, 3, 1e-7);
    EXPECT_NEAR(s.point(b).y, 9, 1e-7);
    EXPECT_NEAR(s.point(c).x, 11, 1e-7);
    EXPECT_NEAR(s.point(c).y, 31, 1e-7);
    // A triangle in the plane: 6 dof removed by the minimal number of dimensions.
    EXPECT_EQ(r.value().constraints.size(), 6u + 0u);
}

TEST(SketchAuto, AutoDimensionCircleAndConstrainedRectangle) {
    BoundSketch bs;
    auto& s = bs.sketch();
    const auto o = s.add_point(12, 7);
    bs.addCircle(o, 3.5);
    const auto a = s.add_point(0, 0), b = s.add_point(30, 0), c = s.add_point(30, 10), d = s.add_point(0, 10);
    bs.addLine(a, b);
    bs.addLine(b, c);
    bs.addLine(c, d);
    bs.addLine(d, a);
    s.constrain_horizontal(a, b);
    s.constrain_vertical(b, c);
    s.constrain_horizontal(c, d);
    s.constrain_vertical(d, a);
    auto r = autoDimension(bs);
    ASSERT_TRUE(r) << r.error().message;
    EXPECT_EQ(r.value().dof, 0);
    // Rectangle: 2 sizes + 2 position; circle: radius + 2 position = 7 dimensions.
    EXPECT_EQ(r.value().constraints.size(), 7u);
    EXPECT_NEAR(s.circle(0).radius, 3.5, 1e-9);
}

TEST(SketchAuto, AutoDimensionOfAFullyDefinedSketchAddsNothing) {
    BoundSketch bs;
    auto& s = bs.sketch();
    const auto a = s.add_point(0, 0), b = s.add_point(5, 0);
    bs.addLine(a, b);
    s.constrain_fix(a);
    s.constrain_horizontal(a, b);
    s.constrain_distance(a, b, 5);
    auto r = autoDimension(bs);
    ASSERT_TRUE(r);
    EXPECT_TRUE(r.value().constraints.empty());
    EXPECT_EQ(r.value().dof, 0);
}

TEST(SketchAuto, AutoToolsRefuseAConflictingSketch) {
    BoundSketch bs;
    auto& s = bs.sketch();
    const auto a = s.add_point(0, 0), b = s.add_point(5, 0);
    bs.addLine(a, b);
    s.constrain_distance(a, b, 5);
    s.constrain_distance(a, b, 6);
    EXPECT_FALSE(autoConstrain(bs));
    EXPECT_FALSE(autoDimension(bs));
}
