// Sketch level 2 (B1): constraints on splines and curvature, collinearity, curve length, angle to
// an axis, distance to a quadrant, midpoint by length. References are independent of the solver:
// analytic geometry of Bezier curves, OCCT evaluation (Geom2dAPI_ProjectPointOnCurve,
// Geom2dLProp_CLProps2d, GCPnts_AbscissaPoint, Geom2dAPI_Interpolate). docs/modeling/SKETCH.md.

#include <bendcore/sketch2d.hpp>

#include <gtest/gtest.h>

#include <Geom2dAPI_Interpolate.hxx>
#include <Geom2dAPI_ProjectPointOnCurve.hxx>
#include <Geom2dAdaptor_Curve.hxx>
#include <GeomLProp_CLProps.hxx>
#include <Geom2d_BSplineCurve.hxx>
#include <Geom2d_Ellipse.hxx>
#include <Geom2d_TrimmedCurve.hxx>
#include <GCPnts_AbscissaPoint.hxx>
#include <NCollection_Array1.hxx>
#include <NCollection_HArray1.hxx>
#include <gp_Elips2d.hxx>

#include <cmath>
#include <numbers>

using namespace bendcore::sketch2d;

namespace {

constexpr double kPi = std::numbers::pi;

Id fixed(Sketch& s, double x, double y) {
    const Id p = s.add_point(x, y);
    s.fix_point(p);
    return p;
}

void expectAllSatisfied(const Sketch& s, double tol = 1e-8) {
    for (Id c = 1; c <= static_cast<Id>(s.constraint_count()); ++c) {
        if (s.constraint(c).removed) continue;
        EXPECT_LT(s.residual(c), tol) << "constraint " << c << " (" << to_string(s.constraint(c).kind) << ")";
    }
}

BSplineData bezier(std::vector<Id> poles) {
    BSplineData d;
    d.degree = static_cast<int>(poles.size()) - 1;
    d.poles = std::move(poles);
    d.knots = {0.0, 1.0};
    d.multiplicities = {d.degree + 1, d.degree + 1};
    return d;
}

// The OCCT curve of a solved sketch spline (independent evaluation).
occ::handle<Geom2d_BSplineCurve> occtSpline(const Sketch& s, Id id) {
    const BSplineData& d = s.bspline(id);
    const int n = static_cast<int>(d.poles.size());
    NCollection_Array1<gp_Pnt2d> poles(1, n);
    for (int i = 0; i < n; ++i) poles.SetValue(i + 1, gp_Pnt2d(s.point(d.poles[i]).x, s.point(d.poles[i]).y));
    const int nk = static_cast<int>(d.knots.size());
    NCollection_Array1<double> knots(1, nk);
    NCollection_Array1<int> mults(1, nk);
    for (int i = 0; i < nk; ++i) {
        knots.SetValue(i + 1, d.knots[i]);
        mults.SetValue(i + 1, d.multiplicities[i]);
    }
    if (d.weights.empty()) return new Geom2d_BSplineCurve(poles, knots, mults, d.degree);
    NCollection_Array1<double> w(1, n);
    for (int i = 0; i < n; ++i) w.SetValue(i + 1, d.weights[i]);
    return new Geom2d_BSplineCurve(poles, w, knots, mults, d.degree);
}

double occtDistance(const occ::handle<Geom2d_Curve>& c, Point2 p) {
    Geom2dAPI_ProjectPointOnCurve proj(gp_Pnt2d(p.x, p.y), c);
    double d = 1e300;
    if (proj.NbPoints() > 0) d = proj.LowerDistance();
    // Ends are not always among the orthogonal projections.
    d = std::min(d, c->Value(c->FirstParameter()).Distance(gp_Pnt2d(p.x, p.y)));
    d = std::min(d, c->Value(c->LastParameter()).Distance(gp_Pnt2d(p.x, p.y)));
    return d;
}

double occtCurvature(const occ::handle<Geom2d_Curve>& c, double u) {
    GeomLProp_CLProps2d props(c, u, 2, 1e-9);
    return props.Curvature();
}

}  // namespace

// A point constrained on a spline lies on the OCCT curve of the solved poles (< 1e-7), also
// after the spline changes shape; the constraint removes one degree of freedom.
TEST(SketchLevel2, PointOnSplineFollowsTheCurve) {
    Sketch s;
    const Id p0 = fixed(s, 0, 0), p1 = fixed(s, 10, 20), p2 = fixed(s, 30, -10), p3 = fixed(s, 40, 5);
    const Id sp = s.add_bspline(bezier({p0, p1, p2, p3}));
    const Id q = s.add_point(18, 9);
    auto free = s.solve();
    EXPECT_EQ(free.dof, 2);
    s.constrain_point_on(q, bspline_geo(sp));
    auto r = s.solve();
    ASSERT_TRUE(r.converged);
    EXPECT_EQ(r.dof, 1);
    EXPECT_LT(occtDistance(occtSpline(s, sp), s.point(q)), 1e-7);
    s.constrain_distance_x(p0, q, 25.0);
    r = s.solve();
    ASSERT_TRUE(r.converged);
    EXPECT_EQ(r.dof, 0);
    EXPECT_NEAR(s.point(q).x, 25.0, 1e-9);
    EXPECT_LT(occtDistance(occtSpline(s, sp), s.point(q)), 1e-7);
    s.set_point(p1, 10, 35);
    r = s.solve();
    ASSERT_TRUE(r.converged);
    EXPECT_LT(occtDistance(occtSpline(s, sp), s.point(q)), 1e-7);
    expectAllSatisfied(s);
}

// Symmetric cubic Bezier (0,10) (15,y) (30,y) (45,10): its lowest point is (20 + 6y)/8. Tangent to
// the line y = 0 anywhere: y = −10/3; to the circle centre (22.5, −30), r 10 from above: y = −30.
TEST(SketchLevel2, SplineTangentAnywhereToLineAndCircle) {
    for (int target = 0; target < 2; ++target) {
        Sketch s;
        const Id p0 = fixed(s, 0, 10), p3 = fixed(s, 45, 10);
        const Id p1 = s.add_point(15, -2), p2 = s.add_point(30, -2);
        s.constrain_distance_x(p0, p1, 15);
        s.constrain_distance_x(p0, p2, 30);
        s.constrain_horizontal(p1, p2);
        const Id sp = s.add_bspline(bezier({p0, p1, p2, p3}));
        Geo other;
        if (target == 0) {
            other = line_geo(s.add_line(fixed(s, -10, 0), fixed(s, 60, 0)));
        } else {
            const Id c = fixed(s, 22.5, -30);
            other = circle_geo(s.add_circle(c, 10));
            s.constrain_radius(other.id, 10);
            s.set_point(p1, 15, -25);
            s.set_point(p2, 30, -25);
        }
        s.constrain_tangent(bspline_geo(sp), other);
        const auto r = s.solve();
        ASSERT_TRUE(r.converged) << target;
        EXPECT_EQ(r.dof, 0) << target;
        const double y = target == 0 ? -10.0 / 3.0 : -30.0;
        EXPECT_NEAR(s.point(p1).y, y, 1e-8);
        // OCCT: the contact point (u = 0.5) is on the other curve and the tangent is horizontal.
        const auto c = occtSpline(s, sp);
        gp_Pnt2d m;
        gp_Vec2d d1;
        c->D1(0.5, m, d1);
        EXPECT_NEAR(d1.Y(), 0.0, 1e-9);
        EXPECT_NEAR(m.Y(), target == 0 ? 0.0 : -20.0, 1e-8);
        expectAllSatisfied(s);
    }
}

// Two splines tangent anywhere: a symmetric "cup" over a fixed symmetric "cap".
TEST(SketchLevel2, SplineSplineTangentAnywhere) {
    Sketch s;
    const Id a0 = fixed(s, 0, 0), a1 = fixed(s, 10, 20), a2 = fixed(s, 20, 20), a3 = fixed(s, 30, 0);
    const Id cap = s.add_bspline(bezier({a0, a1, a2, a3}));  // top at (15, 15)
    const Id b0 = fixed(s, 0, 30), b3 = fixed(s, 30, 30);
    const Id b1 = s.add_point(10, 18), b2 = s.add_point(20, 18);
    s.constrain_distance_x(b0, b1, 10);
    s.constrain_distance_x(b0, b2, 20);
    s.constrain_horizontal(b1, b2);
    const Id cup = s.add_bspline(bezier({b0, b1, b2, b3}));
    s.constrain_tangent(bspline_geo(cup), bspline_geo(cap));
    const auto r = s.solve();
    ASSERT_TRUE(r.converged);
    EXPECT_EQ(r.dof, 0);
    // Bottom of the cup (60 + 6y)/8 = 15 -> y = 10.
    EXPECT_NEAR(s.point(b1).y, 10.0, 1e-7);
    expectAllSatisfied(s, 1e-7);
}

// G2 between the arc centre (0,0), R10 from (10,0) to (0,10) and a cubic spline from (0,10): the
// spline starts along the arc tangent (y = 10) with curvature 2/3·h/a² = 1/10 (h = 5) ->
// a = sqrt(100/3). Both curvatures are checked with Geom2dLProp_CLProps2d.
TEST(SketchLevel2, CurvatureContinuityArcSpline) {
    Sketch s;
    const Id c = fixed(s, 0, 0), a0 = fixed(s, 10, 0), a1 = fixed(s, 0, 10);
    const Id arc = s.add_arc(c, a0, a1, true);
    const Id p1 = s.add_point(-4, 11);
    const Id p2 = fixed(s, -20, 5), p3 = fixed(s, -30, -5);
    const Id sp = s.add_bspline(bezier({a1, p1, p2, p3}));
    const Id g2 = s.constrain_curvature_continuous(arc_geo(arc), bspline_geo(sp));
    const auto r = s.solve();
    ASSERT_TRUE(r.converged);
    EXPECT_EQ(r.dof, 0);
    EXPECT_NEAR(s.point(p1).y, 10.0, 1e-9);
    EXPECT_NEAR(s.point(p1).x, -std::sqrt(100.0 / 3.0), 1e-8);
    const auto curve = occtSpline(s, sp);
    EXPECT_NEAR(std::abs(occtCurvature(curve, 0.0)), 0.1, 1e-9);
    EXPECT_NEAR(s.end_curvature(bspline_geo(sp), a1), -s.end_curvature(arc_geo(arc), a1), 1e-9);
    EXPECT_LT(s.residual(g2), 1e-8);
    expectAllSatisfied(s);
}

// Equal curvature alone (with a separate tangency) between two splines at a shared end: the
// curvatures at the joint (OCCT) are equal.
TEST(SketchLevel2, EqualCurvatureSplineSpline) {
    Sketch s;
    const Id a0 = fixed(s, -30, 0), a1 = fixed(s, -20, 8), a2 = fixed(s, -10, 12), j = fixed(s, 0, 12);
    const Id sa = s.add_bspline(bezier({a0, a1, a2, j}));
    const Id b1 = fixed(s, 10, 12);
    const Id b2 = s.add_point(20, 9), b3 = fixed(s, 30, 0);
    s.constrain_distance_x(j, b2, 20);
    const Id sb = s.add_bspline(bezier({j, b1, b2, b3}));
    s.constrain_tangent(bspline_geo(sa), bspline_geo(sb));
    s.constrain_equal_curvature(bspline_geo(sa), bspline_geo(sb));
    const auto r = s.solve();
    ASSERT_TRUE(r.converged);
    EXPECT_EQ(r.dof, 0);
    const double ka = occtCurvature(occtSpline(s, sa), 1.0), kb = occtCurvature(occtSpline(s, sb), 0.0);
    EXPECT_NEAR(ka, kb, 1e-9);
    // Analytic: end curvature of a cubic 2/3·h/a²; a = 10 both sides, h_a = 4 -> b2.y = 8.
    EXPECT_NEAR(s.point(b2).y, 8.0, 1e-8);
    expectAllSatisfied(s);
}

TEST(SketchLevel2, CollinearLines) {
    Sketch s;
    const Id o = fixed(s, 0, 0), e = fixed(s, 10, 5);
    const Id l1 = s.add_line(o, e);
    const Id q0 = s.add_point(20, 13), q1 = s.add_point(30, 14);
    const Id l2 = s.add_line(q0, q1);
    s.constrain_collinear(l1, l2);
    s.constrain_distance_x(o, q0, 20);
    s.constrain_distance_x(o, q1, 30);
    const auto r = s.solve();
    ASSERT_TRUE(r.converged);
    EXPECT_EQ(r.dof, 0);
    EXPECT_NEAR(s.point(q0).y, 10.0, 1e-9);
    EXPECT_NEAR(s.point(q1).y, 15.0, 1e-9);
}

// Spline length: OCCT GCPnts_AbscissaPoint of the solved curve equals the dimension; the reference
// (driven) length measures without moving anything.
TEST(SketchLevel2, CurveLengthOfSplineAndEllipticalArc) {
    Sketch s;
    const Id p0 = fixed(s, 0, 0), p3 = fixed(s, 30, 0);
    const Id p1 = s.add_point(10, 5), p2 = s.add_point(20, 5);
    s.constrain_distance_x(p0, p1, 10);
    s.constrain_distance_x(p0, p2, 20);
    s.constrain_horizontal(p1, p2);
    const Id sp = s.add_bspline(bezier({p0, p1, p2, p3}));
    const Id len = s.constrain_curve_length(bspline_geo(sp), 50.0);
    auto r = s.solve();
    ASSERT_TRUE(r.converged);
    EXPECT_EQ(r.dof, 0);
    Geom2dAdaptor_Curve ad(occtSpline(s, sp));
    EXPECT_NEAR(GCPnts_AbscissaPoint::Length(ad, 1e-12), 50.0, 1e-7);

    // Half ellipse with free minor radius: length of a half ellipse a = 20 equals 45.
    Sketch e;
    const Id c = fixed(e, 0, 0), f = e.add_point(15, 0);
    const Id st = fixed(e, 20, 0), en = fixed(e, -20, 0);
    const Id ea = e.add_ellipse_arc(c, f, 10, st, en, true);
    e.constrain_point_on(f, line_geo(e.add_line(fixed(e, -40, 0), fixed(e, 40, 0))));
    e.constrain_curve_length(ellipse_arc_geo(ea), 45.0);
    r = e.solve();
    ASSERT_TRUE(r.converged);
    const double a = e.ellipse_major_radius(ellipse_arc_geo(ea)), b = e.ellipse_arc(ea).minor_radius;
    occ::handle<Geom2d_Ellipse> el = new Geom2d_Ellipse(gp_Elips2d(gp_Ax2d(gp_Pnt2d(0, 0), gp_Dir2d(1, 0)), a, b));
    Geom2dAdaptor_Curve ae(el, 0.0, kPi);
    EXPECT_NEAR(GCPnts_AbscissaPoint::Length(ae, 1e-12), 45.0, 1e-7);

    // Driven length: no change of geometry, measured value = OCCT length.
    const Point2 before = s.point(p1);
    s.set_driving(len, false);
    s.set_point(p1, 10, 12);
    s.set_point(p2, 20, 12);
    s.constrain_distance_y(p0, p1, 12);
    r = s.solve();
    ASSERT_TRUE(r.converged);
    EXPECT_NE(s.point(p1).y, before.y);
    Geom2dAdaptor_Curve ad2(occtSpline(s, sp));
    EXPECT_NEAR(s.constraint_value(len), GCPnts_AbscissaPoint::Length(ad2, 1e-12), 1e-8);
}

TEST(SketchLevel2, AngleToAxisAndQuadrantDistance) {
    Sketch s;
    const Id o = fixed(s, 0, 0), e = s.add_point(9, 4);
    const Id l = s.add_line(o, e);
    s.constrain_length(l, 10);
    const Id ang = s.constrain_axis_angle(l, 0, 30);
    auto r = s.solve();
    ASSERT_TRUE(r.converged);
    EXPECT_EQ(r.dof, 0);
    EXPECT_NEAR(s.point(e).x, 10 * std::cos(kPi / 6), 1e-9);
    EXPECT_NEAR(s.point(e).y, 5.0, 1e-9);
    // 30° from the Y axis: direction 120°.
    Sketch s2;
    const Id o2 = fixed(s2, 0, 0), e2 = s2.add_point(-4, 9);
    const Id l2 = s2.add_line(o2, e2);
    s2.constrain_length(l2, 10);
    s2.constrain_axis_angle(l2, 1, 30);
    r = s2.solve();
    ASSERT_TRUE(r.converged);
    EXPECT_NEAR(s2.point(e2).x, -5.0, 1e-9);
    EXPECT_NEAR(s2.point(e2).y, 10 * std::cos(kPi / 6), 1e-9);
    // Driven angle measures.
    s.set_driving(ang, false);
    s.set_point(e, 0, 10);
    s.constrain_distance_x(o, e, 0);
    r = s.solve();
    EXPECT_NEAR(s.constraint_value(ang), 90.0, 1e-9);

    // Quadrant +X of the circle centre (10, 0) at distance 25 from (0, 0): radius 15.
    Sketch q;
    const Id p = fixed(q, 0, 0), c = fixed(q, 10, 0);
    const Id ci = q.add_circle(c, 4);
    q.constrain_quadrant_distance(p, circle_geo(ci), 0, 25);
    r = q.solve();
    ASSERT_TRUE(r.converged);
    EXPECT_EQ(r.dof, 0);
    EXPECT_NEAR(q.circle(ci).radius, 15.0, 1e-9);
    // Quadrant −Y: point (0, −40) -> −Y quadrant at y = −15 -> distance 25.
    const Id p2 = fixed(q, 0, -40);
    const Id d = q.constrain_quadrant_distance(p2, circle_geo(ci), 3, 0);
    q.set_driving(d, false);
    q.solve();
    EXPECT_NEAR(q.constraint_value(d), 25.0, 1e-9);
}

// Midpoint by length: symmetric Bezier -> (15, 3h/4); half ellipse a 20, b 10 -> (0, 10).
TEST(SketchLevel2, MidpointOfSplineAndEllipticalArc) {
    Sketch s;
    const Id sp = s.add_bspline(bezier({fixed(s, 0, 0), fixed(s, 5, 8), fixed(s, 25, 8), fixed(s, 30, 0)}));
    const Id m = s.add_point(12, 3);
    s.constrain_midpoint(m, bspline_geo(sp));
    auto r = s.solve();
    ASSERT_TRUE(r.converged);
    EXPECT_EQ(r.dof, 0);
    EXPECT_NEAR(s.point(m).x, 15.0, 1e-8);
    EXPECT_NEAR(s.point(m).y, 6.0, 1e-8);

    Sketch e;
    const Id c = fixed(e, 0, 0), f = fixed(e, std::sqrt(300.0), 0);
    const Id st = fixed(e, 20, 0), en = fixed(e, -20, 0);
    const Id ea = e.add_ellipse_arc(c, f, 10, st, en, true);
    const Id q = e.add_point(3, 9);
    e.constrain_midpoint(q, ellipse_arc_geo(ea));
    r = e.solve();
    ASSERT_TRUE(r.converged);
    EXPECT_NEAR(e.point(q).x, 0.0, 1e-8);
    EXPECT_NEAR(e.point(q).y, 10.0, 1e-8);
}

// Interpolation constraints reproduce Geom2dAPI_Interpolate: the poles of a spline constrained
// through 4 points (and one end tangent) equal the poles of the OCCT interpolation.
TEST(SketchLevel2, SplineThroughPointsMatchesOcctInterpolation) {
    const std::vector<Point2> pts = {{0, 0}, {10, 8}, {25, 5}, {40, 12}};
    std::vector<double> params = {0};
    for (std::size_t i = 1; i < pts.size(); ++i) params.push_back(params.back() + std::hypot(pts[i].x - pts[i - 1].x, pts[i].y - pts[i - 1].y));
    auto hp = new NCollection_HArray1<gp_Pnt2d>(1, 4);
    auto hu = new NCollection_HArray1<double>(1, 4);
    for (int i = 0; i < 4; ++i) {
        hp->SetValue(i + 1, gp_Pnt2d(pts[i].x, pts[i].y));
        hu->SetValue(i + 1, params[i]);
    }
    Geom2dAPI_Interpolate interp(hp, hu, false, 1e-9);
    const double ang = 60.0, mag = 1.3;
    interp.Load(gp_Vec2d(mag * std::cos(ang * kPi / 180), mag * std::sin(ang * kPi / 180)),
                gp_Vec2d(1, 0), false);
    interp.Perform();
    ASSERT_TRUE(interp.IsDone());
    const auto ref = interp.Curve();

    Sketch s;
    std::vector<Id> through, poles;
    for (const auto& p : pts) through.push_back(fixed(s, p.x, p.y));
    for (int i = 1; i <= ref->NbPoles(); ++i) poles.push_back(s.add_point(pts[0].x + i, pts[0].y));
    BSplineData d;
    d.degree = ref->Degree();
    d.poles = poles;
    for (int i = 1; i <= ref->NbKnots(); ++i) {
        d.knots.push_back(ref->Knot(i));
        d.multiplicities.push_back(ref->Multiplicity(i));
    }
    const Id sp = s.add_bspline(d);
    for (std::size_t i = 0; i < pts.size(); ++i) s.constrain_spline_through(through[i], sp, params[i]);
    s.constrain_spline_derivative(sp, params.front(), ang, mag);
    s.constrain_spline_derivative(sp, params.back(), 0.0, 1.0);
    const auto r = s.solve();
    ASSERT_TRUE(r.converged);
    EXPECT_EQ(r.dof, 0);
    EXPECT_TRUE(r.redundant.empty());
    for (int i = 1; i <= ref->NbPoles(); ++i) {
        EXPECT_NEAR(s.point(poles[i - 1]).x, ref->Pole(i).X(), 1e-8) << i;
        EXPECT_NEAR(s.point(poles[i - 1]).y, ref->Pole(i).Y(), 1e-8) << i;
    }
}

TEST(SketchLevel2, ConcentricEllipseAndCircle) {
    Sketch s;
    const Id c1 = s.add_point(1, 2), f = s.add_point(9, 2);
    const Id e = s.add_ellipse(c1, f, 4);
    const Id c2 = fixed(s, 5, 5);
    const Id ci = s.add_circle(c2, 3);
    s.constrain_concentric(ellipse_geo(e), circle_geo(ci));
    const auto r = s.solve();
    ASSERT_TRUE(r.converged);
    EXPECT_NEAR(s.point(c1).x, 5.0, 1e-9);
    EXPECT_NEAR(s.point(c1).y, 5.0, 1e-9);
}

TEST(SketchLevel2, UnsupportedInputIsDiagnosed) {
    Sketch s;
    std::vector<Id> poles;
    for (int i = 0; i < 4; ++i) poles.push_back(s.add_point(std::cos(i * kPi / 2), std::sin(i * kPi / 2)));
    BSplineData d;
    d.degree = 2;
    d.poles = poles;
    d.knots = {0, 1, 2, 3, 4};
    d.multiplicities = {1, 1, 1, 1, 1};
    d.periodic = true;
    const Id closed = s.add_bspline(d);
    const Id q = s.add_point(0, 0);
    EXPECT_THROW(s.constrain_point_on(q, bspline_geo(closed)), std::invalid_argument);
    EXPECT_THROW(s.constrain_curve_length(bspline_geo(closed), 5), std::invalid_argument);
    const Id l1 = s.add_line(s.add_point(0, 0), s.add_point(1, 0));
    const Id l2 = s.add_line(s.add_point(0, 1), s.add_point(1, 1));
    EXPECT_THROW(s.constrain_equal_curvature(line_geo(l1), line_geo(l2)), std::invalid_argument);
    EXPECT_THROW(s.constrain_axis_angle(l1, 2, 10), std::invalid_argument);
    // Curvature without a shared end: diagnosed at solve.
    Sketch t;
    const Id tc = t.add_point(0, 0), ts = t.add_point(1, 0), te = t.add_point(0, 1);
    const Id a = t.add_arc(tc, ts, te);
    const Id b = t.add_bspline(bezier({t.add_point(5, 5), t.add_point(6, 6), t.add_point(7, 5)}));
    t.constrain_curvature_continuous(arc_geo(a), bspline_geo(b));
    EXPECT_THROW(t.solve(), std::logic_error);
}
