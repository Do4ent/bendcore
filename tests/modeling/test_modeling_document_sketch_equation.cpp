// Curve by an equation in a sketch (E5a): y = f(x), x(t) and y(t), r(t) sampled into a spline through points.
// References are independent formulas: the arc length of a parabola, the Archimedes segment, the area of a circle,
// the arc length of an Archimedean spiral, a Simpson integral of a sine; every analytic value is computed here
// from the formula, not by the code under test. docs/modeling/SKETCH_EQUATION_CURVE.md.

#include "modeling_document_test_util.hpp"

#include <bendcore/formula.hpp>
#include <bendcore/modeling/sketch_equation.hpp>

#include <GCPnts_AbscissaPoint.hxx>
#include <Geom2dAPI_ProjectPointOnCurve.hxx>
#include <Geom2dAdaptor_Curve.hxx>
#include <Geom2d_BSplineCurve.hxx>
#include <NCollection_Array1.hxx>

#include <chrono>
#include <cmath>
#include <functional>
#include <map>
#include <numbers>

using namespace bendcore::modeling;
using namespace bendcore::modeling::testutil;

namespace {

FeatureSpec sketchOn(const std::string& id, SketchData data) {
    FeatureSpec s;
    s.type = "Sketch";
    s.id = id;
    s.options = {{"plane", "XY"}};
    s.sketch = std::move(data);
    return s;
}

FeatureSpec extrudeOf(const std::string& id, const std::string& sketch, std::string distance) {
    FeatureSpec s;
    s.type = "Extrude";
    s.id = id;
    s.parameters = {{"distance", std::move(distance)}};
    s.links = {{"sketch", sketch}};
    return s;
}

occ::handle<Geom2d_BSplineCurve> occt(const BSpline2d& b) {
    const int n = static_cast<int>(b.poles.size());
    NCollection_Array1<gp_Pnt2d> poles(1, n);
    for (int i = 0; i < n; ++i) poles.SetValue(i + 1, gp_Pnt2d(b.poles[i].x, b.poles[i].y));
    const int nk = static_cast<int>(b.knots.size());
    NCollection_Array1<double> knots(1, nk);
    NCollection_Array1<int> mults(1, nk);
    for (int i = 0; i < nk; ++i) {
        knots.SetValue(i + 1, b.knots[i]);
        mults.SetValue(i + 1, b.multiplicities[i]);
    }
    return new Geom2d_BSplineCurve(poles, knots, mults, b.degree);
}

const SketchCurve& curveOf(const SketchResult& r, SketchEntityId id) {
    for (const auto& c : r.curves) {
        if (c.id == id) return c;
    }
    throw std::out_of_range("no curve " + std::to_string(id));
}

double splineLength(const occ::handle<Geom2d_BSplineCurve>& c) {
    Geom2dAdaptor_Curve a(c);
    return GCPnts_AbscissaPoint::Length(a);
}

// Composite Simpson rule of f on [a, b] with n (even) intervals.
double simpson(const std::function<double(double)>& f, double a, double b, int n = 20000) {
    const double h = (b - a) / n;
    double s = f(a) + f(b);
    for (int i = 1; i < n; ++i) s += f(a + i * h) * (i % 2 ? 4.0 : 2.0);
    return s * h / 3.0;
}

// Largest distance from points of the analytic curve P(t) (count + 1 of them) to the spline.
double maxDeviation(const occ::handle<Geom2d_BSplineCurve>& c, const std::function<gp_Pnt2d(double)>& P, double t0, double t1, int count) {
    double worst = 0;
    for (int i = 0; i <= count; ++i) {
        const gp_Pnt2d p = P(t0 + (t1 - t0) * i / count);
        Geom2dAPI_ProjectPointOnCurve proj(p, c);
        double d = std::min(p.Distance(c->Value(c->FirstParameter())), p.Distance(c->Value(c->LastParameter())));
        if (proj.NbPoints() > 0) d = std::min(d, proj.LowerDistance());
        worst = std::max(worst, d);
    }
    return worst;
}

EquationCurveInput cartesian(const std::string& y, double x0, double x1, double tol = 1e-3) {
    EquationCurveInput in;
    in.mode = EquationMode::Cartesian;
    in.y = y;
    in.t0 = x0;
    in.t1 = x1;
    in.tolerance = tol;
    return in;
}

EquationCurveInput parametric(const std::string& x, const std::string& y, double t0, double t1, double tol = 1e-3) {
    EquationCurveInput in;
    in.mode = EquationMode::Parametric;
    in.x = x;
    in.y = y;
    in.t0 = t0;
    in.t1 = t1;
    in.tolerance = tol;
    return in;
}

// A document with the sketch `data` and an extrusion of `depth`; returns the area (volume / depth).
struct Built {
    PartDocument doc{partRegistry()};
    double area = 0;
    FeatureInfo sketch;
};

std::unique_ptr<Built> build(const SketchData& data, double depth, const std::map<std::string, double>& variables = {}) {
    auto b = std::make_unique<Built>();
    for (const auto& [name, value] : variables) setVar(b->doc, name, value);
    add(b->doc, sketchOn("S", data));
    add(b->doc, extrudeOf("Body", "S", num(depth)));
    b->doc.rebuild();
    b->sketch = info(b->doc, "S");
    EXPECT_EQ(b->sketch.state, FeatureState::Ok) << messages(b->sketch);
    const FeatureInfo body = info(b->doc, "Body");
    EXPECT_EQ(body.state, FeatureState::Ok) << messages(body);
    b->area = body.state == FeatureState::Ok ? volume(b->doc.finalShape().shape()) / depth : -1;
    return b;
}

SketchEquationResult added(const SketchData& data, const EquationCurveInput& in) {
    auto r = addEquationCurve(data, in);
    EXPECT_TRUE(r) << (r ? "" : r.error().message);
    return r ? r.value() : SketchEquationResult{};
}

std::string refusal(const EquationCurveInput& in) {
    auto r = sampleEquationCurve(in);
    EXPECT_FALSE(r) << "accepted: " << in.x << " | " << in.y << " | " << in.r;
    return r ? std::string() : r.error().message;
}

}  // namespace

// Parabola y = x^2/20 over [-10, 10]: the arc length is 2 * 5 * (sqrt 2 + asinh 1); closed by the chord y = 5 the
// segment has the area 2/3 * 20 * 5 (Archimedes); extruded by 10 the volume is 666.67.
TEST(SketchEquation, ParabolaLengthAndArchimedesSegment) {
    const double tol = 1e-3;
    const SketchEquationResult r = added({}, [&] {
        auto in = cartesian("x^2/20", -10, 10, tol);
        in.closed = true;
        return in;
    }());
    EXPECT_NE(r.closingLine, 0u);
    EXPECT_FALSE(r.sample.closedByCurve);
    EXPECT_LE(r.sample.deviation, tol);
    const double length = 10.0 * (std::sqrt(2.0) + std::asinh(1.0));
    EXPECT_NEAR(length, 22.9559, 1e-4);
    EXPECT_NEAR(r.sample.length, length, length * tol);

    auto b = build(r.data, 10);
    const auto curve = occt(std::get<BSpline2d>(curveOf(*b->sketch.sketchResult, r.curve).geometry));
    EXPECT_NEAR(splineLength(curve), length, length * tol);
    // |A - A_exact| <= L * tolerance (the curve stays within tolerance of the parabola).
    EXPECT_NEAR(b->area, 2.0 / 3.0 * 20.0 * 5.0, (length + 20.0) * tol);
    EXPECT_NEAR(volume(b->doc.finalShape().shape()), 666.667, 10 * (length + 20.0) * tol);
    // The points are fixed numbers: nothing is left to the solver.
    EXPECT_EQ(b->sketch.sketchResult->dof, 0);
    EXPECT_EQ(b->sketch.sketchResult->definition, "fully-defined");
    // The solved spline stays within the tolerance of the parabola.
    EXPECT_LE(maxDeviation(curve, [](double x) { return gp_Pnt2d(x, x * x / 20); }, -10, 10, 2000), tol * 1.01);
}

// The ends are bound to the analytic direction: the slope of y = x^2/20 at x = -10 is -1 (-45 degrees).
TEST(SketchEquation, EndsFollowTheAnalyticDirection) {
    EquationCurveInput in = cartesian("x^2/20", -10, 10);
    in.closed = true;
    const SketchEquationResult r = added({}, in);
    ASSERT_EQ(r.data.geometry.size(), 2u);
    ASSERT_EQ(r.data.geometry[0].tangents.size(), 2u);
    EXPECT_NEAR(std::stod(r.data.geometry[0].tangents[0].angle), -45.0, 1e-5);
    EXPECT_NEAR(std::stod(r.data.geometry[0].tangents[1].angle), 45.0, 1e-5);
    auto b = build(r.data, 1);
    const auto curve = occt(std::get<BSpline2d>(curveOf(*b->sketch.sketchResult, r.curve).geometry));
    gp_Pnt2d p;
    gp_Vec2d d1;
    curve->D1(curve->FirstParameter(), p, d1);
    EXPECT_NEAR(std::atan2(d1.Y(), d1.X()) * 180 / kPi, -45.0, 1e-5);
    EXPECT_NEAR(p.X(), -10, 1e-7);
    EXPECT_NEAR(p.Y(), 5, 1e-7);
}

// One half wave of y = 5 sin x (x in mm, the argument of sin in degrees) over [0, 180] closed by the chord y = 0:
// area 5 * 2 * 180 / pi; the length is the Simpson integral of sqrt(1 + y'^2).
TEST(SketchEquation, SineHalfWaveAreaAndLength) {
    const double tol = 1e-3;
    EquationCurveInput in = cartesian("5*sin(x)", 0, 180, tol);
    in.closed = true;
    const SketchEquationResult r = added({}, in);
    const double k = kPi / 180.0;
    const double length = simpson([&](double x) { return std::sqrt(1.0 + std::pow(5.0 * k * std::cos(x * k), 2)); }, 0, 180);
    EXPECT_NEAR(r.sample.length, length, length * tol);
    auto b = build(r.data, 4);
    EXPECT_NEAR(b->area, 5.0 * 2.0 * 180.0 / kPi, (length + 180.0) * tol);
    EXPECT_NEAR(volume(b->doc.finalShape().shape()), 4 * 5.0 * 2.0 * 180.0 / kPi, 4 * (length + 180.0) * tol);

    // A full period has the same length twice; without `closed` there is no line and no region, only the spline.
    const SketchEquationResult full = added({}, cartesian("5*sin(x)", 0, 360, tol));
    EXPECT_EQ(full.closingLine, 0u);
    EXPECT_NEAR(full.sample.length, 2 * length, 2 * length * tol);
}

// Circle x = 10 cos t, y = 10 sin t over [0, 360], closed by the curve itself: area pi R^2 and perimeter 2 pi R
// within L * tolerance; extruded by 10 the volume is 3141.59.
TEST(SketchEquation, ParametricCircleClosedBySpline) {
    const double tol = 1e-3, R = 10;
    EquationCurveInput in = parametric("10*cos(t)", "10*sin(t)", 0, 360, tol);
    in.closed = true;
    const SketchEquationResult r = added({}, in);
    EXPECT_TRUE(r.sample.closedByCurve);
    EXPECT_EQ(r.closingLine, 0u);
    EXPECT_EQ(r.data.geometry.size(), 1u);
    // The spline starts and ends at the same point (one point is used twice).
    EXPECT_EQ(r.data.geometry[0].poles.front(), r.data.geometry[0].poles.back());
    const double perimeter = 2 * kPi * R;
    EXPECT_NEAR(r.sample.length, perimeter, perimeter * tol);
    auto b = build(r.data, 10);
    EXPECT_NEAR(b->area, kPi * R * R, perimeter * tol);
    EXPECT_NEAR(volume(b->doc.finalShape().shape()), 10 * kPi * R * R, 10 * perimeter * tol);
    const auto curve = occt(std::get<BSpline2d>(curveOf(*b->sketch.sketchResult, r.curve).geometry));
    EXPECT_NEAR(splineLength(curve), perimeter, perimeter * tol);
    EXPECT_LE(maxDeviation(curve, [&](double t) { return gp_Pnt2d(R * std::cos(t * kPi / 180), R * std::sin(t * kPi / 180)); }, 0, 360, 3600), tol * 1.01);
    // Smooth join: the tangent at the end equals the tangent at the start.
    gp_Pnt2d p0, p1;
    gp_Vec2d d0, d1;
    curve->D1(curve->FirstParameter(), p0, d0);
    curve->D1(curve->LastParameter(), p1, d1);
    EXPECT_NEAR(p0.Distance(p1), 0, 1e-9);
    EXPECT_NEAR(d0.Angle(d1), 0, 1e-6);
}

// The polar form r = 10 of the same circle and the circle of a different radius by a variable of the document.
TEST(SketchEquation, PolarCircleAndDocumentVariables) {
    EquationCurveInput in;
    in.mode = EquationMode::Polar;
    in.r = "R";
    in.variables = {{"R", 15.0}};
    in.t0 = 0;
    in.t1 = 360;
    in.tolerance = 1e-3;
    in.closed = true;
    const SketchEquationResult r = added({}, in);
    EXPECT_TRUE(r.sample.closedByCurve);
    EXPECT_NEAR(r.sample.length, 30 * kPi, 30 * kPi * 1e-3);
    auto b = build(r.data, 10, {{"R", 15.0}});
    EXPECT_NEAR(b->area, kPi * 225, 30 * kPi * 1e-3);
    // The parameter wins over a variable of the same name: x is the parameter, not 99.
    EquationCurveInput shadow = cartesian("x", 0, 10);
    shadow.variables = {{"x", 99.0}};
    const auto s = sampleEquationCurve(shadow);
    ASSERT_TRUE(s);
    EXPECT_NEAR(s.value().points.back().y, 10.0, 1e-12);
}

// Archimedes' spiral r = theta (theta in radians, the parameter in degrees): r = t * pi / 180 over [0, 360] degrees has
// the length 0.5 * (a sqrt(1 + a^2) + asinh a) for a = 2 pi.
TEST(SketchEquation, ArchimedeanSpiralLength) {
    const double tol = 1e-3;
    EquationCurveInput in;
    in.mode = EquationMode::Polar;
    in.r = "t*pi/180";
    in.t0 = 0;
    in.t1 = 360;
    in.tolerance = tol;
    in.closed = true;  // the chord from the end (2 pi, 0) to the origin makes a region that extrudes
    const SketchEquationResult r = added({}, in);
    const double a = 2 * kPi;
    const double length = 0.5 * (a * std::sqrt(1 + a * a) + std::asinh(a));
    EXPECT_NEAR(length, 21.2553, 1e-3);
    EXPECT_NEAR(r.sample.length, length, length * tol);
    auto b = build(r.data, 1);
    const auto curve = occt(std::get<BSpline2d>(curveOf(*b->sketch.sketchResult, r.curve).geometry));
    EXPECT_NEAR(splineLength(curve), length, length * tol);
}

// The expression of a parametric curve can use if(), min(), the constant pi and the variables; the curve is within
// the tolerance of the analytic one also for an oscillating function (the number of segments doubles).
TEST(SketchEquation, RefinementDoublesTheSegmentsUntilTheToleranceHolds) {
    EquationCurveInput in = cartesian("3*sin(8*x)", 0, 360, 1e-3);
    in.segments = 4;
    auto r = sampleEquationCurve(in);
    ASSERT_TRUE(r) << r.error().message;
    EXPECT_GT(r.value().segments, 4);
    EXPECT_LE(r.value().deviation, 1e-3);
    // A looser tolerance needs fewer segments.
    in.tolerance = 0.2;
    auto loose = sampleEquationCurve(in);
    ASSERT_TRUE(loose);
    EXPECT_LT(loose.value().segments, r.value().segments);
    // Every sample lies on the analytic curve exactly.
    for (const Point2& p : r.value().points) EXPECT_NEAR(p.y, 3 * std::sin(8 * p.x * kPi / 180), 1e-12);
}

// Changing a dimension of the sketch: a hole of radius R (a variable) inside the parabolic segment; the extrusion
// follows, the curve stays as it is (its points are numbers). Area of the segment 66.667 minus pi R^2.
TEST(SketchEquation, ChangingADimensionRebuildsTheDependentOperations) {
    SketchBuilder sb;
    const int c = sb.point("0", "2.5", true);
    sb.circle(c, "R");
    EquationCurveInput in = cartesian("x^2/20", -10, 10);
    in.closed = true;
    const SketchEquationResult r = added(sb.build(), in);

    PartDocument doc(partRegistry());
    setVar(doc, "R", 1.0);
    add(doc, sketchOn("S", r.data));
    add(doc, extrudeOf("Body", "S", "10"));
    doc.rebuild();
    for (double radius : {1.0, 1.5, 0.5}) {
        setVar(doc, "R", radius);
        doc.rebuild();
        ASSERT_EQ(info(doc, "S").state, FeatureState::Ok) << messages(info(doc, "S"));
        ASSERT_EQ(info(doc, "Body").state, FeatureState::Ok) << messages(info(doc, "Body"));
        const double expected = (2.0 / 3.0 * 20.0 * 5.0 - kPi * radius * radius) * 10;
        EXPECT_NEAR(volume(doc.finalShape().shape()), expected, 0.6) << radius;
    }
    // Save and load: the points and the spline come back, the equation does not exist in the file.
    const std::string text = doc.toJson().value();
    EXPECT_EQ(text.find("x^2/20"), std::string::npos);
    auto loaded = PartDocument::fromJson(text, partRegistry());
    ASSERT_TRUE(loaded) << loaded.error().message;
    loaded.value().rebuild();
    EXPECT_NEAR(volume(loaded.value().finalShape().shape()), (2.0 / 3.0 * 20.0 * 5.0 - kPi * 0.25) * 10, 0.6);
    EXPECT_EQ(loaded.value().toJson().value(), text);
}

// Every refusal leaves the sketch as it was and names the cause.
TEST(SketchEquation, RefusalsNameTheCause) {
    EXPECT_NE(refusal(cartesian("x", 5, 5)).find("t0 < t1"), std::string::npos);
    EXPECT_NE(refusal(cartesian("x", 5, 1)).find("t0 < t1"), std::string::npos);
    EXPECT_NE(refusal(cartesian("x", std::nan(""), 1)).find("finite"), std::string::npos);
    EXPECT_NE(refusal(cartesian("x*", 0, 1)).find("y(x)"), std::string::npos);
    EXPECT_NE(refusal(cartesian("", 0, 1)).find("empty"), std::string::npos);
    EXPECT_NE(refusal(cartesian("foo(x)", 0, 1)).find("foo"), std::string::npos);
    EXPECT_NE(refusal(cartesian("t^2", 0, 1)).find("unknown name 't'"), std::string::npos);
    EXPECT_NE(refusal(cartesian("k*x", 0, 1)).find("unknown name 'k'"), std::string::npos);
    EXPECT_NE(refusal(parametric("x", "t", 0, 1)).find("unknown name 'x'"), std::string::npos);
    EXPECT_NE(refusal(parametric("cos(t)", "", 0, 1)).find("y(t)"), std::string::npos);
    // not finite: square root of a negative number, division by zero, overflow
    EXPECT_NE(refusal(cartesian("sqrt(x)", -1, 1)).find("x = "), std::string::npos);
    EXPECT_NE(refusal(cartesian("1/x", 0, 1)).find("x = 0"), std::string::npos);
    EXPECT_NE(refusal(cartesian("pow(10, 400)", 0, 1)).find("finite"), std::string::npos);
    EXPECT_NE(refusal(cartesian("ln(x)", 0, 1)).find("x = 0"), std::string::npos);
    // a point far away
    EXPECT_NE(refusal(cartesian("2000000*x", 0, 1)).find("farther"), std::string::npos);
    // the curve stands still
    EXPECT_NE(refusal(parametric("5", "5", 0, 1)).find("stands still"), std::string::npos);
    // tolerance and number of segments
    EXPECT_NE(refusal(cartesian("x", 0, 1, 1e-9)).find("tolerance"), std::string::npos);
    EXPECT_NE(refusal(cartesian("x", 0, 1, -1)).find("tolerance"), std::string::npos);
    EquationCurveInput few = cartesian("x", 0, 1);
    few.segments = 2;
    EXPECT_NE(refusal(few).find("segments"), std::string::npos);
    few.segments = 5000;
    EXPECT_NE(refusal(few).find("segments"), std::string::npos);
    EquationCurveInput spiral;
    spiral.mode = EquationMode::Polar;
    spiral.r = "t";
    spiral.t1 = 7200;
    EXPECT_NE(refusal(spiral).find("3600"), std::string::npos);
    // the tolerance cannot be reached with the largest number of segments: the best deviation is named
    const std::string tight = refusal(cartesian("50*sin(x*100)", 0, 3600, 1e-6));
    EXPECT_NE(tight.find("256"), std::string::npos) << tight;
    EXPECT_NE(tight.find("best deviation"), std::string::npos) << tight;
}

// The text is checked before it is evaluated: length, characters, nesting, table references, assignments, names of
// files or commands are not part of the language.
TEST(SketchEquation, UnsafeTextIsRefused) {
    EXPECT_NE(refusal(cartesian(std::string(600, '1'), 0, 1)).find("longer"), std::string::npos);
    EXPECT_NE(refusal(cartesian("(" + std::string(40, '(') + "x" + std::string(41, ')'), 0, 1)).find("nests"), std::string::npos);
    EXPECT_NE(refusal(cartesian(std::string(400, '-') + "x", 0, 1)).size(), 0u);
    EXPECT_NE(refusal(cartesian("x\n+1", 0, 1)).find("character"), std::string::npos);
    EXPECT_NE(refusal(cartesian("x\xd0\x96", 0, 1)).find("character"), std::string::npos);
    EXPECT_NE(refusal(cartesian("=BOM.B5", 0, 1)).size(), 0u);
    EXPECT_NE(refusal(cartesian("x = 3", 0, 1)).find("comparisons"), std::string::npos);
    EXPECT_NE(refusal(cartesian("system(x)", 0, 1)).size(), 0u);
    EXPECT_NE(refusal(cartesian("x; 1", 0, 1)).size(), 0u);
    EXPECT_NE(refusal(cartesian("__import__(x)", 0, 1)).size(), 0u);
    EXPECT_NE(refusal(cartesian("x) + (1", 0, 1)).size(), 0u);
    // A long but valid expression is accepted; more than kEquationNodeLimit terms are refused.
    std::string sum = "x";
    while (sum.size() < 200) sum += "+x";
    auto ok = sampleEquationCurve(cartesian(sum, 0, 1));
    EXPECT_TRUE(ok) << (ok ? "" : ok.error().message);
    std::string many = "x";
    while (many.size() < 400) many += "+x";
    EXPECT_NE(refusal(cartesian(many, 0, 1)).find("terms"), std::string::npos);
}

// A closed request for a curve whose ends do not meet adds the chord; a curve whose ends meet within the tolerance
// is closed by itself; neither happens without `closed`.
TEST(SketchEquation, ClosingRules) {
    EquationCurveInput open = parametric("10*cos(t)", "10*sin(t)", 0, 180);
    open.closed = true;
    const SketchEquationResult half = added({}, open);
    EXPECT_FALSE(half.sample.closedByCurve);
    EXPECT_NE(half.closingLine, 0u);
    auto b = build(half.data, 1);
    EXPECT_NEAR(b->area, kPi * 100 / 2, 20 * kPi * 1e-3);

    EquationCurveInput circle = parametric("10*cos(t)", "10*sin(t)", 0, 360);
    const SketchEquationResult plain = added({}, circle);
    EXPECT_FALSE(plain.sample.closedByCurve);
    EXPECT_EQ(plain.closingLine, 0u);
    EXPECT_NE(plain.data.geometry[0].poles.front(), plain.data.geometry[0].poles.back());

    // The new entities follow the existing ones; the data that was there is untouched.
    SketchBuilder sb;
    const int a = sb.point("0", "0", true), c = sb.point("5", "0", true);
    sb.line(a, c);
    const SketchData base = sb.build();
    const SketchEquationResult r = added(base, open);
    EXPECT_EQ(r.curve, 2u);
    EXPECT_EQ(r.closingLine, 3u);
    EXPECT_EQ(r.data.points.size(), base.points.size() + r.points.size());
    EXPECT_EQ(r.points.front(), static_cast<int>(base.points.size()));
}

// The largest curve: 256 segments (257 fixed points) solve and extrude in a few seconds.
TEST(SketchEquation, LargestCurveSolves) {
    EquationCurveInput in = cartesian("20*sin(x)", 0, 180, 1e-2);
    in.segments = kEquationMaxSegments;
    in.closed = true;
    const auto t0 = std::chrono::steady_clock::now();
    const SketchEquationResult r = added({}, in);
    EXPECT_EQ(r.sample.segments, 256);
    EXPECT_EQ(r.points.size(), 257u);
    auto b = build(r.data, 1);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    EXPECT_LT(seconds, 30.0);
    EXPECT_EQ(b->sketch.sketchResult->dof, 0);
    // One half wave over the chord y = 0: area 20 * 2 * 180 / pi, within (length + width) * tolerance.
    const double k = kPi / 180.0;
    const double length = simpson([&](double x) { return std::sqrt(1.0 + std::pow(20.0 * k * std::cos(x * k), 2)); }, 0, 180);
    EXPECT_NEAR(b->area, 20.0 * 2.0 * 180.0 / kPi, (length + 180.0) * 1e-2);
}

// ------------------------------------------------------------------------------------------ E5b: document variables

namespace {

// Value of an expression of a sketch by the formula language with the given variables (what the rebuild does).
double evalExpr(const std::string& text, const std::map<std::string, double>& vars) {
    bendcore::formula::EvaluationContext ctx;
    ctx.variables["pi"] = kPi;
    ctx.variables["$pi"] = kPi;
    for (const auto& [n, v] : vars) {
        ctx.variables[n] = v;
        ctx.variables["$" + n] = v;
    }
    return bendcore::formula::FormulaEvaluator::evaluate(bendcore::formula::FormulaParser::parse(text), ctx);
}

EquationCurveInput parabolaK(double k) {
    EquationCurveInput in = cartesian("x^2/k", -10, 10);
    in.closed = true;
    in.variables = {{"k", k}};
    return in;
}

// Arc length of y = x^2/k over [-10, 10]: 2 * (k/4) * (u sqrt(1 + u^2) + asinh u), u = 20/k (independent formula).
double parabolaLength(double k) {
    const double u = 20.0 / k;
    return 2.0 * (k / 4.0) * (u * std::sqrt(1 + u * u) + std::asinh(u));
}

}  // namespace

// The parameter is replaced token by token: `tan`, `max`, `tt`, `t2` keep their text, the function call `t(` is not a
// parameter, `$t` is the parameter, the parts of numbers stay.
TEST(SketchEquationVariables, SubstitutionWorksOnTokens) {
    EXPECT_EQ(substituteParameter("t*tan(t)+max(t,1)+tt+$t+t2+2*t+1.5*t", "t", "5"), "(5)*tan((5))+max((5),1)+tt+(5)+t2+2*(5)+1.5*(5)");
    EXPECT_EQ(substituteParameter("x^2/k+xk+ax", "x", "-2.5"), "(-2.5)^2/k+xk+ax");
    // A variable of the document with the name of the parameter does not survive: the parameter wins.
    EXPECT_EQ(substituteParameter("x + R", "x", "3"), "(3) + R");
    EXPECT_EQ(substituteParameter("R", "t", "3"), "R");
    EXPECT_EQ(substituteParameter("t (1)", "t", "3"), "t (1)");  // a function call with a space before the bracket
}

// Circle R cos t, R sin t with R = 10, then 15: area pi R^2 (314.16 -> 706.86), extruded by 10 the volume is 7068.6.
// The points are expressions of R, the curve is rebuilt after the variable changes; no extra degrees of freedom.
TEST(SketchEquationVariables, ParametricCircleFollowsTheVariable) {
    EquationCurveInput in = parametric("R*cos(t)", "R*sin(t)", 0, 360, 1e-3);
    in.closed = true;
    in.variables = {{"R", 10.0}};
    const SketchEquationResult r = added({}, in);
    ASSERT_TRUE(r.sample.linked);
    EXPECT_EQ(r.sample.variablesUsed, std::vector<std::string>{"R"});
    EXPECT_TRUE(r.sample.closedByCurve);
    // The expression of a point keeps the name and carries the value of the parameter: point 1 is at t = 360 / n.
    ASSERT_EQ(r.data.points.size(), static_cast<std::size_t>(r.sample.segments));
    const double t1 = 360.0 / r.sample.segments;
    EXPECT_NEAR(evalExpr(r.data.points[1].x, {{"R", 10.0}}), 10 * std::cos(t1 * kPi / 180), 1e-9);
    EXPECT_NE(r.data.points[1].x.find("R"), std::string::npos);
    EXPECT_NE(r.data.points[1].x.find("cos"), std::string::npos);
    EXPECT_EQ(r.data.points[1].x.find("t"), std::string::npos) << r.data.points[1].x;  // the parameter is gone

    auto b = build(r.data, 10, {{"R", 10.0}});
    EXPECT_NEAR(b->area, kPi * 100, 2 * kPi * 10 * 1e-3);
    EXPECT_EQ(b->sketch.sketchResult->dof, 0);
    EXPECT_NEAR(volume(b->doc.finalShape().shape()), 3141.59, 10 * 2 * kPi * 10 * 1e-3);
    for (double radius : {15.0, 10.0, 5.0}) {
        setVar(b->doc, "R", radius);
        b->doc.rebuild();
        ASSERT_EQ(info(b->doc, "S").state, FeatureState::Ok) << messages(info(b->doc, "S"));
        ASSERT_EQ(info(b->doc, "Body").state, FeatureState::Ok) << messages(info(b->doc, "Body"));
        // |A - pi R^2| <= L * tolerance, the deviation scales with R (the sampling is similar).
        const double L = 2 * kPi * radius;
        EXPECT_NEAR(volume(b->doc.finalShape().shape()), 10 * kPi * radius * radius, 10 * L * 1e-3 * radius / 10 + 1e-6) << radius;
    }
    setVar(b->doc, "R", 15.0);
    b->doc.rebuild();
    EXPECT_NEAR(volume(b->doc.finalShape().shape()), 7068.58, 10 * 2 * kPi * 15 * 1e-3 * 1.5);
}

// Polar circle r = R is linked as well: the point is (R) * cos(t), (R) * sin(t).
TEST(SketchEquationVariables, PolarPointsCarryTheRadius) {
    EquationCurveInput in;
    in.mode = EquationMode::Polar;
    in.r = "R";
    in.t0 = 0;
    in.t1 = 360;
    in.tolerance = 1e-3;
    in.closed = true;
    in.variables = {{"R", 10.0}};
    const SketchEquationResult r = added({}, in);
    ASSERT_TRUE(r.sample.linked);
    const double t = r.sample.parameters[3];
    EXPECT_NEAR(evalExpr(r.data.points[3].x, {{"R", 7.0}}), 7.0 * std::cos(t * kPi / 180), 1e-9);
    EXPECT_NEAR(evalExpr(r.data.points[3].y, {{"R", 7.0}}), 7.0 * std::sin(t * kPi / 180), 1e-9);
}

// Parabola y = x^2/k closed by the chord: the segment area (2/3) * 20 * (100 / k) (Archimedes), the length by the formula
// above; k = 20 then 40 and 50 after the change of the variable. The end tangents are expressions and follow k too.
TEST(SketchEquationVariables, ParabolaWithParameterK) {
    const SketchEquationResult r = added({}, parabolaK(20));
    ASSERT_TRUE(r.sample.linked);
    EXPECT_EQ(r.sample.variablesUsed, std::vector<std::string>{"k"});
    ASSERT_EQ(r.data.geometry[0].tangents.size(), 2u);
    for (double k : {20.0, 40.0, 50.0}) {
        // y' = 2x/k: the start direction atan(-20/k), the end direction atan(20/k).
        EXPECT_NEAR(evalExpr(r.data.geometry[0].tangents[0].angle, {{"k", k}}), -std::atan(20.0 / k) * 180 / kPi, 1e-4) << k;
        EXPECT_NEAR(evalExpr(r.data.geometry[0].tangents[1].angle, {{"k", k}}), std::atan(20.0 / k) * 180 / kPi, 1e-4) << k;
    }
    auto b = build(r.data, 10, {{"k", 20.0}});
    EXPECT_NEAR(volume(b->doc.finalShape().shape()), 666.667, 0.1);
    for (double k : {40.0, 50.0}) {
        setVar(b->doc, "k", k);
        b->doc.rebuild();
        ASSERT_EQ(info(b->doc, "S").state, FeatureState::Ok) << messages(info(b->doc, "S"));
        ASSERT_EQ(info(b->doc, "Body").state, FeatureState::Ok) << messages(info(b->doc, "Body"));
        const double height = 100.0 / k;
        EXPECT_NEAR(volume(b->doc.finalShape().shape()), 10.0 * (2.0 / 3.0) * 20.0 * height, 0.1) << k;
        const auto curve = occt(std::get<BSpline2d>(curveOf(*info(b->doc, "S").sketchResult, r.curve).geometry));
        EXPECT_NEAR(splineLength(curve), parabolaLength(k), parabolaLength(k) * 1e-3) << k;
        EXPECT_LE(maxDeviation(curve, [k](double x) { return gp_Pnt2d(x, x * x / k); }, -10, 10, 1000), 2e-3) << k;
    }
    EXPECT_NEAR(parabolaLength(20), 22.9559, 1e-4);
}

// Closing does not matter: the open parabola follows k as well (the analytic length), and the tool keeps the refusal of
// the name that is neither the parameter nor a variable.
TEST(SketchEquationVariables, LinkOffKeepsNumbersAndUnusedVariablesChangeNothing) {
    EquationCurveInput off = parabolaK(20);
    off.linkVariables = false;
    const SketchEquationResult n = added({}, off);
    EXPECT_FALSE(n.sample.linked);
    EXPECT_EQ(n.sample.variablesUsed, std::vector<std::string>{"k"});  // reported even when it is not linked
    for (const auto& p : n.data.points) {
        EXPECT_EQ(p.x.find("k"), std::string::npos);
        EXPECT_EQ(p.y.find("k"), std::string::npos);
    }
    // No variable in the equation: numbers, whatever the flag says (the file stays what E5a wrote).
    EquationCurveInput plain = cartesian("x^2/20", -10, 10);
    plain.variables = {{"k", 20.0}};
    const SketchEquationResult q = added({}, plain);
    EXPECT_FALSE(q.sample.linked);
    EXPECT_TRUE(q.sample.variablesUsed.empty());
    // A variable with the name of the parameter is not used: the parameter wins.
    EquationCurveInput shadow = cartesian("x", 0, 10);
    shadow.variables = {{"x", 99.0}};
    EXPECT_FALSE(added({}, shadow).sample.linked);
    // Linked or not, the sampling is the same.
    const SketchEquationResult l = added({}, parabolaK(20));
    ASSERT_EQ(l.data.points.size(), n.data.points.size());
    for (std::size_t i = 0; i < l.data.points.size(); ++i) {
        EXPECT_NEAR(evalExpr(l.data.points[i].y, {{"k", 20.0}}), evalExpr(n.data.points[i].y, {}), 1e-9) << i;
    }
}

// Saved and loaded: the expressions stay in the file (the variable is in the text, the equation is not), the rebuilt
// body is the same; the format version is the one of E5a (no new field).
TEST(SketchEquationVariables, SavedFileKeepsTheExpressions) {
    const SketchEquationResult r = added({}, parabolaK(20));
    auto b = build(r.data, 10, {{"k", 20.0}});
    const std::string text = b->doc.toJson().value();
    EXPECT_EQ(text.find("x^2/k"), std::string::npos);
    EXPECT_NE(text.find("atan2"), std::string::npos);
    auto loaded = PartDocument::fromJson(text, partRegistry());
    ASSERT_TRUE(loaded) << loaded.error().message;
    setVar(loaded.value(), "k", 40.0);
    loaded.value().rebuild();
    EXPECT_NEAR(volume(loaded.value().finalShape().shape()), 10.0 * (2.0 / 3.0) * 20.0 * 2.5, 0.1);
    EXPECT_EQ(PartDocument::fromJson(text, partRegistry()).value().toJson().value(), text);
}

// A value of the variable for which the expression is not defined gives a failed sketch with a reason, not a crash.
TEST(SketchEquationVariables, AVariableThatBreaksTheEquationFailsTheSketch) {
    EquationCurveInput in = cartesian("10/k*x^2", 1, 10);
    in.closed = true;
    in.variables = {{"k", 2.0}};
    const SketchEquationResult r = added({}, in);
    ASSERT_TRUE(r.sample.linked);
    auto b = build(r.data, 1, {{"k", 2.0}});
    setVar(b->doc, "k", 0.0);
    b->doc.rebuild();
    EXPECT_EQ(info(b->doc, "S").state, FeatureState::Error);
    setVar(b->doc, "k", 4.0);
    b->doc.rebuild();
    EXPECT_EQ(info(b->doc, "S").state, FeatureState::Ok) << messages(info(b->doc, "S"));
}
