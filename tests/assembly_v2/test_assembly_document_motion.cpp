// Motion study of an assembly (C2): laws of the motors, the crank-slider mechanism against x = r cos(t) +
// sqrt(l^2 - r^2 sin^2(t)) and its derivatives, a gear train from one motor, the trajectory as a sketch spline,
// collisions along the motion, the keyframe animation, format v19.
// References are analytic formulas.

#include "assembly_document_helpers.hpp"

#include <bendcore/assembly_v2/history.hpp>
#include <bendcore/assembly_v2/motion.hpp>

#include "../modeling/modeling_document_test_util.hpp"

#include <bendcore/modeling/part_features.hpp>

#include <BRepAdaptor_Curve.hxx>
#include <GeomAbs_CurveType.hxx>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <set>
#include <string>
#include <tuple>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;
using bendcore::kernel::ErrorCode;

namespace {

constexpr double kDeg = kPi / 180.0;

std::uint32_t planeFace(const TopoDS_Shape& shape, int axis, double level, double sign) {
    auto i = findFace(shape, [&](const BRepAdaptor_Surface& s, const TopoDS_Face& f) {
        if (s.GetType() != GeomAbs_Plane) return false;
        const gp_Ax3 a = s.Plane().Position();
        gp_Dir n = a.XDirection().Crossed(a.YDirection());
        if (f.Orientation() == TopAbs_REVERSED) n.Reverse();
        const double comps[3] = {n.X(), n.Y(), n.Z()};
        const double loc[3] = {a.Location().X(), a.Location().Y(), a.Location().Z()};
        return std::abs(comps[axis] - sign) < 1e-9 && std::abs(loc[axis] - level) < 1e-9;
    });
    EXPECT_TRUE(i.has_value()) << "no plane face axis " << axis << " level " << level;
    return i.value_or(0);
}

GeometryRef edgeRef(OccurrenceId occ, std::uint32_t index) { return {{occ}, ElementRef::edge(index), EntityUse::Auto}; }

// Straight edge along the axis `axis` through the point (u, v) of the other two axes.
std::uint32_t lineEdge(const TopoDS_Shape& shape, int axis, double u, double v) {
    auto index = bendcore::kernel::TopologyIndex::build(bendcore::kernel::Shape(shape));
    EXPECT_TRUE(index.ok());
    const auto& edges = index.value().edges();
    for (std::uint32_t i = 0; i < edges.size(); ++i) {
        BRepAdaptor_Curve c(edges[i].edge);
        if (c.GetType() != GeomAbs_Line) continue;
        const gp_Lin l = c.Line();
        const double d[3] = {l.Direction().X(), l.Direction().Y(), l.Direction().Z()};
        const double p[3] = {l.Location().X(), l.Location().Y(), l.Location().Z()};
        const int a1 = (axis + 1) % 3, a2 = (axis + 2) % 3;
        if (std::abs(std::abs(d[axis]) - 1.0) < 1e-9 && std::abs(p[a1] - u) < 1e-9 && std::abs(p[a2] - v) < 1e-9) return i;
    }
    ADD_FAILURE() << "no line edge";
    return 0;
}

double angleAboutZ(const Transform& t) { return 2.0 * std::atan2(t.rotation.z(), t.rotation.w()); }
double wrapPi(double a) { return std::remainder(a, 2.0 * kPi); }

// Crank-slider mechanism: crank r, rod l, a slider on the line y = 0, the crank turned by an oriented angle motor.
struct CrankSlider {
    AssemblyDocument doc{"CrankSlider"};
    double r = 30.0, l = 100.0;
    TopoDS_Shape groundShape, railShape, crankShape, rodShape, sliderShape;
    OccurrenceId ground = 0, rail = 0, crank = 0, rod = 0, slider = 0;
    MateId angleMate = 0;

    explicit CrankSlider(double crankRadius = 30.0, double rodLength = 100.0) : r(crankRadius), l(rodLength) {
        groundShape = fuse(box(-60, -60, -10, 400, 120, 10), cylinder(0, 0, 0, 4.8, 3.5));
        railShape = box(-60, 0, -30, 400, 5, 10);
        crankShape = fuse(cut(box(-6, -6, 0, r + 12, 12, 4), cylinder(0, 0, -1, 5, 6)), cylinder(r, 0, 4, 4.8, 8));
        rodShape = cut(cut(box(-6, -6, 4, l + 12, 12, 4), cylinder(0, 0, 3, 5, 6)), cylinder(l, 0, 3, 5, 6));
        sliderShape = fuse(box(r + l - 10, -8, 0, 20, 16, 4), cylinder(r + l, 0, 4, 4.8, 8));
        auto occ = [&](const char* name, const TopoDS_Shape& s, const Transform& t) {
            return doc.addOccurrence(doc.addPart(name, {s, nullptr}).value(), t).value();
        };
        ground = occ("Ground", groundShape, Transform::identity());
        rail = occ("Rail", railShape, Transform::identity());
        crank = occ("Crank", crankShape, Transform::identity());
        rod = occ("Rod", rodShape, Transform::fromTranslation({r, 0, 0}));
        slider = occ("Slider", sliderShape, Transform::identity());
        EXPECT_TRUE(doc.setFixed(ground, true).ok());
        EXPECT_TRUE(doc.setFixed(rail, true).ok());
        const GeometryRef groundTop = faceRef(ground, planeFace(groundShape, 2, 0, 1));
        auto hinge = [&](GeometryRef axisA, GeometryRef planeA, GeometryRef axisB, GeometryRef planeB) {
            auto m = doc.addMate(MateSpec::hinge(axisA, planeA, axisB, planeB, Alignment::Aligned));
            EXPECT_TRUE(m.ok()) << (m ? "" : m.error().message);
        };
        hinge(faceRef(ground, cylinderFace(groundShape, 4.8)), groundTop, faceRef(crank, cylinderFace(crankShape, 5)),
              faceRef(crank, planeFace(crankShape, 2, 0, -1)));
        hinge(faceRef(crank, cylinderFace(crankShape, 4.8, r, 0)), faceRef(crank, planeFace(crankShape, 2, 4, 1)),
              faceRef(rod, cylinderFace(rodShape, 5, 0, 0)), faceRef(rod, planeFace(rodShape, 2, 4, -1)));
        hinge(faceRef(slider, cylinderFace(sliderShape, 4.8, r + l, 0)), faceRef(slider, planeFace(sliderShape, 2, 4, 1)),
              faceRef(rod, cylinderFace(rodShape, 5, l, 0)), faceRef(rod, planeFace(rodShape, 2, 4, -1)));
        auto slot = doc.addMate(MateSpec::slot(faceRef(slider, cylinderFace(sliderShape, 4.8, r + l, 0)), {edgeRef(rail, lineEdge(railShape, 0, 0, -30))}));
        EXPECT_TRUE(slot.ok()) << (slot ? "" : slot.error().message);
        auto perp = doc.addMate(MateSpec::perpendicular(faceRef(slider, planeFace(sliderShape, 1, 8, 1)), edgeRef(rail, lineEdge(railShape, 0, 0, -30))));
        EXPECT_TRUE(perp.ok()) << (perp ? "" : perp.error().message);
        auto angle = doc.addMate(MateSpec::orientedAngle(edgeRef(rail, lineEdge(railShape, 0, 0, -30)), edgeRef(crank, lineEdge(crankShape, 0, -6, 0)), groundTop, 0.0,
                                                          Alignment::Aligned));
        EXPECT_TRUE(angle.ok()) << (angle ? "" : angle.error().message);
        angleMate = angle ? angle.value() : 0;
        // The pose is consistent at the start (the mates were built from it), the angle mate takes the current value.
        auto solved = doc.solve();
        EXPECT_TRUE(solved.ok() && solved.value().success);
    }

    // Analytic stroke and its derivatives for the crank angle theta(t) = omega t (rad).
    double x(double th) const { return r * std::cos(th) + std::sqrt(l * l - r * r * std::sin(th) * std::sin(th)); }
    double v(double th, double w) const {
        const double s = std::sin(th), c = std::cos(th), q = std::sqrt(l * l - r * r * s * s);
        return w * (-r * s - r * r * s * c / q);
    }
    double a(double th, double w) const {
        const double s = std::sin(th), c = std::cos(th), q = std::sqrt(l * l - r * r * s * s);
        return w * w * (-r * c - r * r * ((c * c - s * s) / q + r * r * s * s * c * c / (q * q * q)));
    }

    MotionProbe sliderProbe() const {
        MotionProbe p;
        p.id = "P1";
        p.name = "Slider pin";
        p.path = {slider};
        p.point = Vec3(r + l, 0, 0);
        return p;
    }
    MotionProbe crankPinProbe() const {
        MotionProbe p;
        p.id = "P2";
        p.name = "Crank pin";
        p.path = {crank};
        p.point = Vec3(r, 0, 0);
        return p;
    }

    void addMotor(double speedDegPerSecond) {
        auto start = measureMate(doc, angleMate);
        ASSERT_TRUE(start.ok()) << start.error().message;
        AssemblyMotor m;
        m.mate = angleMate;
        m.law.kind = MotionLawKind::Constant;
        m.law.start = start.value();
        m.law.speed = speedDegPerSecond;
        auto id = doc.addMotor(m);
        ASSERT_TRUE(id.ok()) << id.error().message;
    }
};

}  // namespace

// ------------------------------------------------------------------ laws

TEST(AssemblyMotionLaw, ConstantTableAndExpression) {
    MotionLaw c;
    c.start = 10.0;
    c.speed = -4.0;
    EXPECT_NEAR(evaluateLaw(c, 2.5).value(), 10.0 - 10.0, 1e-14);

    MotionLaw table;
    table.kind = MotionLawKind::Table;
    table.table = {{0, 0}, {1, 10}, {3, 10}, {4, 0}};
    EXPECT_NEAR(evaluateLaw(table, -5).value(), 0.0, 1e-14);   // held before the first point
    EXPECT_NEAR(evaluateLaw(table, 0.5).value(), 5.0, 1e-14);
    EXPECT_NEAR(evaluateLaw(table, 2.0).value(), 10.0, 1e-14);
    EXPECT_NEAR(evaluateLaw(table, 3.5).value(), 5.0, 1e-14);
    EXPECT_NEAR(evaluateLaw(table, 9).value(), 0.0, 1e-14);    // held after the last point
    // A smooth table passes through its points, a line stays a line, and the slope is continuous at a point.
    table.smooth = true;
    for (const auto& p : table.table) EXPECT_NEAR(evaluateLaw(table, p.time).value(), p.value, 1e-12);
    MotionLaw ramp;
    ramp.kind = MotionLawKind::Table;
    ramp.smooth = true;
    ramp.table = {{0, 0}, {1, 3}, {2, 6}, {4, 12}};
    for (double t : {0.3, 1.5, 2.9, 3.7}) EXPECT_NEAR(evaluateLaw(ramp, t).value(), 3.0 * t, 1e-12);
    const double at1 = evaluateLaw(table, 1.0).value();
    const double left = (at1 - evaluateLaw(table, 1.0 - 1e-6).value()) / 1e-6, right = (evaluateLaw(table, 1.0 + 1e-6).value() - at1) / 1e-6;
    EXPECT_NEAR(left, right, 1e-4);

    // The expression engine: sin takes degrees, $t is the time, pi is available.
    MotionLaw e;
    e.kind = MotionLawKind::Expression;
    e.expression = "40 * sin(90 * $t) + if($t > 1, 5, 0) + pi";
    EXPECT_NEAR(evaluateLaw(e, 0.5).value(), 40.0 * std::sin(45.0 * kDeg) + kPi, 1e-12);
    EXPECT_NEAR(evaluateLaw(e, 2.0).value(), 40.0 * std::sin(180.0 * kDeg) + 5.0 + kPi, 1e-12);

    MotionLaw bad = e;
    bad.expression = "2 * $x";
    EXPECT_FALSE(validateLaw(bad).ok());
    bad.expression = "2 * (";
    EXPECT_FALSE(validateLaw(bad).ok());
    bad.expression = "1 / ($t - 1)";
    EXPECT_TRUE(validateLaw(bad).ok());
    EXPECT_FALSE(evaluateLaw(bad, 1.0).ok());  // not finite at t = 1
    MotionLaw unordered;
    unordered.kind = MotionLawKind::Table;
    unordered.table = {{0, 0}, {1, 1}, {1, 2}};
    EXPECT_FALSE(validateLaw(unordered).ok());
    unordered.table.clear();
    EXPECT_FALSE(validateLaw(unordered).ok());
}

// ------------------------------------------------------------------ crank-slider

TEST(AssemblyMotion, CrankSliderStrokeVelocityAndAcceleration) {
    CrankSlider m;
    m.addMotor(360.0);  // one revolution per second
    MotionStudySettings study;
    study.duration = 1.0;
    study.steps = 120;
    study.probes = {m.sliderProbe(), m.crankPinProbe()};
    ASSERT_TRUE(m.doc.setMotionStudy(study).ok());
    const std::string before = m.doc.toJson().value();

    auto run = runMotion(m.doc);
    ASSERT_TRUE(run.ok()) << run.error().message;
    const MotionResult& res = run.value();
    ASSERT_TRUE(res.completed) << res.failure;
    ASSERT_EQ(res.samples.size(), 121u);
    EXPECT_EQ(m.doc.toJson().value(), before) << "the study must not change the document";

    const double w = 2.0 * kPi;
    const double stroke = 2.0 * m.r;
    double worstX = 0, worstV = 0, worstA = 0, worstCrank = 0;
    for (const MotionSample& s : res.samples) {
        const double th = w * s.time;
        EXPECT_EQ(s.dof, 0) << "t = " << s.time;
        EXPECT_LT(s.residual, 1e-9);
        worstX = std::max(worstX, std::abs(s.probes[0].position.x() - m.x(th)));
        worstV = std::max(worstV, std::abs(s.probes[0].velocity.x() - m.v(th, w)));
        worstA = std::max(worstA, std::abs(s.probes[0].acceleration.x() - m.a(th, w)));
        EXPECT_NEAR(s.probes[0].position.y(), 0.0, 1e-8);
        EXPECT_NEAR(s.probes[0].velocity.y(), 0.0, 1e-4);
        EXPECT_TRUE(s.probes[0].derivativesOk) << "t = " << s.time;
        // The crank pin moves on the circle with the velocity w r.
        worstCrank = std::max(worstCrank, std::abs(s.probes[1].position.head<2>().norm() - m.r));
        EXPECT_NEAR(s.probes[1].velocity.norm(), w * m.r, 2e-4);
    }
    EXPECT_LT(worstX, 1e-6 * stroke);                 // the deviation from the stroke
    EXPECT_LT(worstV, 1e-6 * stroke);                 // velocity (mm/s): the derivative of the same formula
    EXPECT_LT(worstA, 1e-5 * w * w * m.r * 10);
    EXPECT_LT(worstCrank, 1e-8);
    // The stroke between the dead points is 2 r.
    double lo = 1e9, hi = -1e9;
    for (const MotionSample& s : res.samples) {
        lo = std::min(lo, s.probes[0].position.x());
        hi = std::max(hi, s.probes[0].position.x());
    }
    EXPECT_NEAR(hi - lo, stroke, 1e-6);
    EXPECT_NEAR(res.samples.front().motorValues[0] - res.samples.back().motorValues[0], -360.0, 1e-9);
    // The last sample is a full turn: the mechanism is back in the initial pose.
    EXPECT_NEAR((res.samples.back().probes[0].position - res.samples.front().probes[0].position).norm(), 0.0, 1e-7);
}

TEST(AssemblyMotion, CrankSliderTrajectoryIsAClosedCircleUsableInASketch) {
    CrankSlider m;
    m.addMotor(360.0);
    MotionStudySettings study;
    study.duration = 1.0;
    study.steps = 72;
    study.probes = {m.crankPinProbe()};
    ASSERT_TRUE(m.doc.setMotionStudy(study).ok());
    MotionOptions o;
    o.derivatives = false;
    auto run = runMotion(m.doc, o);
    ASSERT_TRUE(run.ok() && run.value().completed);
    const MotionTrace trace = motionTrace(run.value(), 0);
    ASSERT_EQ(trace.points.size(), 73u);
    EXPECT_TRUE(trace.closed);
    EXPECT_NEAR(trace.length, 2.0 * kPi * m.r, 0.5);  // 72-gon of radius r: slightly shorter than the circle
    for (const Vec3& p : trace.points) EXPECT_NEAR(p.head<2>().norm(), m.r, 1e-7);

    auto sketch = traceToSketch(trace, Vec3(0, 0, 0), Vec3::UnitX(), Vec3::UnitZ(), 0.15);
    ASSERT_TRUE(sketch.ok()) << sketch.error().message;
    EXPECT_LT(sketch.value().planeDeviation, 1e-8);
    EXPECT_TRUE(sketch.value().closed);
    EXPECT_LT(sketch.value().points.size(), trace.points.size());  // reduced
    EXPECT_GE(sketch.value().points.size(), 8u);
    EXPECT_EQ(sketch.value().points.front(), sketch.value().points.back());
    for (const auto& p : sketch.value().points) EXPECT_NEAR(std::hypot(p[0], p[1]), m.r, 1e-7);
    // The reduction stays within the tolerance of the full polyline: every dropped point is close to the kept polyline.
    const auto& kept = sketch.value().points;
    for (const Vec3& q : trace.points) {
        double best = 1e9;
        for (std::size_t i = 0; i + 1 < kept.size(); ++i) {
            const double ax = kept[i][0], ay = kept[i][1], bx = kept[i + 1][0], by = kept[i + 1][1];
            const double dx = bx - ax, dy = by - ay;
            const double u = std::clamp(((q.x() - ax) * dx + (q.y() - ay) * dy) / (dx * dx + dy * dy), 0.0, 1.0);
            best = std::min(best, std::hypot(q.x() - ax - u * dx, q.y() - ay - u * dy));
        }
        EXPECT_LE(best, 0.15 + 1e-9);
    }
    // A tilted plane through the same trace: points projected, the distance from the plane reported.
    auto tilted = traceToSketch(trace, Vec3(0, 0, 0), Vec3::UnitX(), Vec3(0, std::sin(0.1), std::cos(0.1)), 0.0);
    ASSERT_TRUE(tilted.ok());
    EXPECT_GT(tilted.value().planeDeviation, 1.0);
    EXPECT_FALSE(traceToSketch(trace, Vec3::Zero(), Vec3::UnitZ(), Vec3::UnitZ(), 0.1).ok());
}

TEST(AssemblyMotion, ExpressionAndTableLawsDriveTheSameMechanism) {
    // theta(t) = 90 sin(180 t / 2) degrees (swing over the +-90 range, period 4 s): the table of the same function.
    CrankSlider m;
    auto start = measureMate(m.doc, m.angleMate);
    ASSERT_TRUE(start.ok());
    AssemblyMotor motor;
    motor.mate = m.angleMate;
    motor.law.kind = MotionLawKind::Expression;
    motor.law.expression = std::to_string(start.value()) + " + 60 * sin(90 * $t)";
    ASSERT_TRUE(m.doc.addMotor(motor).ok());
    MotionStudySettings study;
    study.duration = 2.0;
    study.steps = 40;
    study.probes = {m.sliderProbe()};
    ASSERT_TRUE(m.doc.setMotionStudy(study).ok());
    MotionOptions o;
    o.derivatives = false;
    auto run = runMotion(m.doc, o);
    ASSERT_TRUE(run.ok() && run.value().completed) << (run.ok() ? run.value().failure : run.error().message);
    for (const MotionSample& s : run.value().samples) {
        const double th = 60.0 * std::sin(90.0 * s.time * kDeg) * kDeg;
        EXPECT_NEAR(s.probes[0].position.x(), m.x(th), 1e-6) << "t = " << s.time;
    }
    // A table law: dwell, ramp, return.
    AssemblyMotor table = motor;
    table.law = MotionLaw{};
    table.law.kind = MotionLawKind::Table;
    const double s0 = start.value();
    table.law.table = {{0, s0}, {0.5, s0}, {1.5, s0 + 90}, {2.0, s0 + 90}};
    ASSERT_TRUE(m.doc.editMotor("Motor001", table).ok());
    auto run2 = runMotion(m.doc, o);
    ASSERT_TRUE(run2.ok() && run2.value().completed);
    for (const MotionSample& s : run2.value().samples) {
        const double th = (s.time <= 0.5 ? 0.0 : (s.time >= 1.5 ? 90.0 : 90.0 * (s.time - 0.5))) * kDeg;
        EXPECT_NEAR(s.probes[0].position.x(), m.x(th), 1e-6) << "t = " << s.time;
    }
}

TEST(AssemblyMotion, ADeadPointStopsTheStudyWithTheTimeAndTheReason) {
    // The rod is shorter than the sum r + l is not reachable beyond |theta| where r sin theta > l: r = 80, l = 70.
    CrankSlider m(80.0, 70.0);
    m.addMotor(90.0);  // 90 deg/s: the slider mechanism locks at asin(70/80) = 61 deg
    MotionStudySettings study;
    study.duration = 2.0;
    study.steps = 40;
    study.probes = {m.sliderProbe()};
    ASSERT_TRUE(m.doc.setMotionStudy(study).ok());
    MotionOptions o;
    o.derivatives = false;
    auto run = runMotion(m.doc, o);
    ASSERT_TRUE(run.ok()) << run.error().message;
    EXPECT_FALSE(run.value().completed);
    EXPECT_FALSE(run.value().failure.empty());
    EXPECT_GT(run.value().failedAt, std::asin(70.0 / 80.0) / kDeg / 90.0 - 0.05);
    EXPECT_LT(run.value().samples.size(), 41u);
    EXPECT_GE(run.value().samples.size(), 10u);
}

// ------------------------------------------------------------------ gear train

TEST(AssemblyMotion, GearTrainFromOneMotorFollowsTheRatios) {
    AssemblyDocument doc("Gears");
    const double rA = 20.0, rB = 40.0, rC = 60.0;
    const double xB = rA + rB, xC = xB + rB + rC;  // centre distances of the meshes
    const TopoDS_Shape housingShape = [&] {
        TopoDS_Shape s = box(-40, -80, -10, 300, 160, 10);
        for (double x : {0.0, xB, xC}) s = fuse(s, cylinder(x, 0, 0, 4.8, 3.5));
        return s;
    }();
    auto gearShape = [&](double R, bool key) {
        TopoDS_Shape s = cut(cylinder(0, 0, 0, R, 6), cylinder(0, 0, -1, 5, 8));
        return key ? fuse(s, box(R - 2, -2, 0, 6, 4, 6)) : s;
    };
    const TopoDS_Shape shapeA = gearShape(rA, true), shapeB = gearShape(rB, false), shapeC = gearShape(rC, false);
    auto occ = [&](const char* name, const TopoDS_Shape& s, const Transform& t) { return doc.addOccurrence(doc.addPart(name, {s, nullptr}).value(), t).value(); };
    const OccurrenceId housing = occ("Housing", housingShape, Transform::identity());
    const OccurrenceId a = occ("A", shapeA, Transform::identity());
    const OccurrenceId b = occ("B", shapeB, Transform::fromTranslation({xB, 0, 0}));
    const OccurrenceId c = occ("C", shapeC, Transform::fromTranslation({xC, 0, 0}));
    ASSERT_TRUE(doc.setFixed(housing, true).ok());
    const GeometryRef top = faceRef(housing, planeFace(housingShape, 2, 0, 1));
    for (auto [gear, shape, x] : {std::tuple{a, shapeA, 0.0}, std::tuple{b, shapeB, xB}, std::tuple{c, shapeC, xC}}) {
        auto h = doc.addMate(MateSpec::hinge(faceRef(housing, cylinderFace(housingShape, 4.8, x, 0)), top, faceRef(gear, cylinderFace(shape, 5)),
                                             faceRef(gear, planeFace(shape, 2, 0, -1)), Alignment::Aligned));
        ASSERT_TRUE(h.ok()) << h.error().message;
    }
    ASSERT_TRUE(doc.addMate(MateSpec::gear(faceRef(a, cylinderFace(shapeA, rA)), faceRef(b, cylinderFace(shapeB, rB)), rB / rA)).ok());
    ASSERT_TRUE(doc.addMate(MateSpec::gear(faceRef(b, cylinderFace(shapeB, rB)), faceRef(c, cylinderFace(shapeC, rC)), rC / rB)).ok());
    const std::uint32_t housingEdge = lineEdge(housingShape, 0, -80, 0);
    auto angle = doc.addMate(MateSpec::orientedAngle(edgeRef(housing, housingEdge), edgeRef(a, lineEdge(shapeA, 0, -2, 0)), top, 0.0, Alignment::Aligned));
    ASSERT_TRUE(angle.ok()) << angle.error().message;
    auto solved = doc.solve();
    ASSERT_TRUE(solved.ok() && solved.value().success);
    EXPECT_EQ(solved.value().totalDof, 0) << "three hinges, two meshes and the angle of the first gear";

    AssemblyMotor motor;
    motor.mate = angle.value();
    motor.law.start = measureMate(doc, angle.value()).value();
    motor.law.speed = 120.0;  // deg/s of the first gear
    ASSERT_TRUE(doc.addMotor(motor).ok());
    MotionStudySettings study;
    study.duration = 2.0;
    study.steps = 40;
    ASSERT_TRUE(doc.setMotionStudy(study).ok());
    MotionOptions o;
    o.derivatives = false;
    auto run = runMotion(doc, o);
    ASSERT_TRUE(run.ok()) << run.error().message;
    ASSERT_TRUE(run.value().completed) << run.value().failure << " at t = " << run.value().failedAt << ", samples " << run.value().samples.size();
    const MotionResult& res = run.value();
    std::size_t ia = 0, ib = 0, ic = 0;
    for (std::size_t i = 0; i < res.parts.size(); ++i) {
        if (res.parts[i] == OccurrencePath{a}) ia = i;
        if (res.parts[i] == OccurrencePath{b}) ib = i;
        if (res.parts[i] == OccurrencePath{c}) ic = i;
    }
    ASSERT_NE(ia, ib);
    double worstB = 0, worstC = 0;
    for (const MotionSample& s : res.samples) {
        const double thA = angleAboutZ(s.poses[ia]), thB = angleAboutZ(s.poses[ib]), thC = angleAboutZ(s.poses[ic]);
        EXPECT_NEAR(wrapPi(thA - 120.0 * kDeg * s.time), 0.0, 1e-8);
        // Meshing gears turn in opposite directions with the ratio of the pitch radii: thB = -(rA/rB) thA, thC = (rA/rC) thA.
        worstB = std::max(worstB, std::abs(wrapPi(thB + (rA / rB) * thA)));
        worstC = std::max(worstC, std::abs(wrapPi(thC - (rA / rC) * thA)));
        EXPECT_EQ(s.dof, 0);
    }
    EXPECT_LT(worstB, 1e-8);
    EXPECT_LT(worstC, 1e-8);
}

// ------------------------------------------------------------------ collisions along the motion

TEST(AssemblyMotion, CollisionReportGivesTimeAndPair) {
    // A block slides along -x at 10 mm/s toward a fixed obstacle: the faces meet when the gap closes.
    AssemblyDocument doc("Slide");
    const TopoDS_Shape wallShape = box(0, -20, -20, 10, 40, 40);       // x in [0, 10]
    const TopoDS_Shape blockShape = box(0, -10, -10, 20, 20, 20);      // 20 mm long
    const TopoDS_Shape postShape = box(-100, 40, -20, 10, 10, 40);     // far from the path
    auto occ = [&](const char* name, const TopoDS_Shape& s, const Transform& t) { return doc.addOccurrence(doc.addPart(name, {s, nullptr}).value(), t).value(); };
    const OccurrenceId wall = occ("Wall", wallShape, Transform::identity());
    const OccurrenceId post = occ("Post", postShape, Transform::identity());
    const OccurrenceId block = occ("Block", blockShape, Transform::fromTranslation({60, 0, 0}));  // x in [60, 80]
    ASSERT_TRUE(doc.setFixed(wall, true).ok());
    ASSERT_TRUE(doc.setFixed(post, true).ok());
    // Distance between the block's -x face (x = 0 locally) and the wall's +x face: the gap of the faces, 50 mm now.
    auto gap = doc.addMate(MateSpec::distance(faceRef(block, planeFace(blockShape, 0, 0, -1)), faceRef(wall, planeFace(wallShape, 0, 10, 1)), 50.0));
    ASSERT_TRUE(gap.ok()) << gap.error().message;
    auto solved = doc.solve();
    ASSERT_TRUE(solved.ok() && solved.value().success);
    AssemblyMotor motor;
    motor.mate = gap.value();
    motor.law.start = measureMate(doc, gap.value()).value();
    EXPECT_NEAR(motor.law.start, 50.0, 1e-9);
    motor.law.speed = -10.0;  // mm/s
    ASSERT_TRUE(doc.addMotor(motor).ok());
    EXPECT_EQ(motorKindOf(doc.findMate(gap.value())->spec), MotorKind::Linear);
    MotionStudySettings study;
    study.duration = 8.0;
    study.steps = 16;
    ASSERT_TRUE(doc.setMotionStudy(study).ok());
    MotionOptions o;
    o.derivatives = false;
    o.collisions = true;
    o.collision.deflection = 0.01;
    auto run = runMotion(doc, o);
    ASSERT_TRUE(run.ok()) << run.error().message;
    ASSERT_TRUE(run.value().completed) << run.value().failure;
    ASSERT_EQ(run.value().collisions.size(), 1u);
    const MotionCollisionEvent& e = run.value().collisions[0];
    // The faces meet at t = 5 s (gap 0) and the block penetrates the wall (10 mm thick) until the gap is -10 - 20 = ... the
    // block leaves the wall at gap = -(10 + 20) = -30, beyond the 8 s: the collision stays open.
    EXPECT_NEAR(e.start, 5.0, 1e-3);
    EXPECT_TRUE(e.open);
    EXPECT_FALSE(e.atStart);
    EXPECT_NEAR(e.end, 8.0, 1e-9);
    EXPECT_TRUE((e.nameA.rfind("Wall", 0) == 0 && e.nameB.rfind("Block", 0) == 0) || (e.nameA.rfind("Block", 0) == 0 && e.nameB.rfind("Wall", 0) == 0))
        << e.nameA << " / " << e.nameB;

    // Without the motion into the wall: no event. A shorter study ends before the contact.
    o.duration = 4.0;
    auto early = runMotion(doc, o);
    ASSERT_TRUE(early.ok() && early.value().completed);
    EXPECT_TRUE(early.value().collisions.empty());
}

TEST(AssemblyMotion, CollisionBeginsAndEndsWhenTheBlockPassesThrough) {
    AssemblyDocument doc("Pass");
    const TopoDS_Shape wallShape = box(0, -20, -20, 10, 40, 40);
    const TopoDS_Shape blockShape = box(0, -10, -10, 20, 20, 20);
    auto occ = [&](const char* name, const TopoDS_Shape& s, const Transform& t) { return doc.addOccurrence(doc.addPart(name, {s, nullptr}).value(), t).value(); };
    const OccurrenceId wall = occ("Wall", wallShape, Transform::identity());
    const OccurrenceId block = occ("Block", blockShape, Transform::fromTranslation({60, 0, 0}));
    ASSERT_TRUE(doc.setFixed(wall, true).ok());
    auto gap = doc.addMate(MateSpec::distance(faceRef(block, planeFace(blockShape, 0, 0, -1)), faceRef(wall, planeFace(wallShape, 0, 10, 1)), 50.0));
    ASSERT_TRUE(gap.ok());
    ASSERT_TRUE(doc.solve().ok());
    AssemblyMotor motor;
    motor.mate = gap.value();
    motor.law.kind = MotionLawKind::Table;
    motor.law.table = {{0, 50}, {10, -50}};  // 10 mm/s: contact at t = 5 (gap 0), clear at gap -30, t = 8
    ASSERT_TRUE(doc.addMotor(motor).ok());
    MotionStudySettings study;
    study.duration = 10.0;
    study.steps = 20;
    ASSERT_TRUE(doc.setMotionStudy(study).ok());
    MotionOptions o;
    o.derivatives = false;
    o.collisions = true;
    auto run = runMotion(doc, o);
    ASSERT_TRUE(run.ok() && run.value().completed);
    ASSERT_EQ(run.value().collisions.size(), 1u);
    const MotionCollisionEvent& e = run.value().collisions[0];
    EXPECT_NEAR(e.start, 5.0, 2e-3);
    EXPECT_NEAR(e.end, 8.0, 2e-3);
    EXPECT_FALSE(e.open);
}

// The sketch data of a trace is accepted by a part document: the sketch solves and the curve passes through the points.
TEST(AssemblyMotion, TraceSketchDataIsAcceptedByAPartDocument) {
    namespace mt = bendcore::modeling;
    // A closed trace (an ellipse 40 x 25 sampled every 10 degrees) and an open one (a quarter of it).
    std::vector<Vec3> ring, arc;
    for (int k = 0; k <= 36; ++k) {
        const Vec3 p(40.0 * std::cos(k * 10.0 * kDeg), 25.0 * std::sin(k * 10.0 * kDeg), 0.0);
        ring.push_back(p);
        if (k <= 9) arc.push_back(p);
    }
    for (const auto& points : {ring, arc}) {
        const MotionTrace trace = traceFromPoints({}, points);
        EXPECT_EQ(trace.closed, points.size() == ring.size());
        auto sketch = traceToSketch(trace, Vec3::Zero(), Vec3::UnitX(), Vec3::UnitZ(), 0.0);
        ASSERT_TRUE(sketch.ok()) << sketch.error().message;
        const mt::SketchData data = traceSketchData(sketch.value());
        EXPECT_EQ(data.geometry.size(), trace.closed ? 2u : 1u);
        for (const auto& g : data.geometry) {
            EXPECT_EQ(g.type, mt::SketchGeometryType::InterpolatedSpline);
            EXPECT_EQ(g.construction, !trace.closed);  // an open curve is a guide, a closed one is a profile
        }
        mt::PartDocument doc(mt::partRegistry());
        mt::FeatureSpec spec;
        spec.type = "Sketch";
        spec.id = "Trace";
        spec.options = {{"plane", "XY"}};
        spec.sketch = data;
        mt::testutil::add(doc, spec);
        doc.rebuild();
        const mt::FeatureInfo info = mt::testutil::info(doc, "Trace");
        EXPECT_EQ(info.state, mt::FeatureState::Ok) << mt::testutil::messages(info);
        ASSERT_TRUE(info.sketchResult != nullptr);
        EXPECT_GE(info.sketchResult->curves.size(), data.geometry.size());
        if (trace.closed) {
            // The two splines meet at two points: the loop is closed (a region).
            EXPECT_EQ(data.geometry[0].poles.front(), data.geometry[1].poles.back());
            EXPECT_EQ(data.geometry[0].poles.back(), data.geometry[1].poles.front());
        }
    }
}

// ------------------------------------------------------------------ keyframe animation

TEST(AssemblyMotion, KeyframeAnimationInterpolatesPositionVisibilityCameraAndExplode) {
    AssemblyDocument doc("Keys");
    const OccurrenceId a = doc.addOccurrence(doc.addPart("A", {box(0, 0, 0, 10, 10, 10), nullptr}).value(), Transform::identity()).value();
    const OccurrenceId b = doc.addOccurrence(doc.addPart("B", {box(0, 0, 0, 5, 5, 5), nullptr}).value(), Transform::identity()).value();
    AssemblyAnimation an;
    an.fps = 25.0;
    AnimationKeyframe k0, k1, k2;
    k0.time = 0.0;
    k0.placements = {{a, Transform::identity()}};
    k0.visibility = {{b, true}};
    k0.camera = AnimationCamera{Vec3(0, 0, 100), Vec3::Zero(), Vec3::UnitY(), 40.0};
    k0.explode = AnimationExplode{0, 0.0};
    k1.time = 2.0;
    k1.placements = {{a, Transform::fromAxisAngle(Vec3::UnitZ(), kPi / 2, {20, 0, 0})}};
    k1.visibility = {{b, false}};
    k1.camera = AnimationCamera{Vec3(100, 0, 0), Vec3::Zero(), Vec3::UnitY(), 60.0};
    k1.explode = AnimationExplode{0, 1.0};
    k2.time = 3.0;
    k2.ease = AnimationEase::Smooth;
    k2.placements = {{a, Transform::fromTranslation({20, 0, 0})}};
    an.keyframes = {k0, k1, k2};
    ASSERT_TRUE(doc.setAnimation(an).ok());

    const AnimationFrame f = sampleAnimation(doc.animation(), 1.0);
    ASSERT_EQ(f.placements.size(), 1u);
    EXPECT_NEAR(f.placements[0].second.position.x(), 10.0, 1e-12);
    EXPECT_NEAR(angleAboutZ(f.placements[0].second), kPi / 4, 1e-12);
    ASSERT_EQ(f.visibility.size(), 1u);
    EXPECT_TRUE(f.visibility[0].second);                           // held until the next keyframe that sets it
    EXPECT_FALSE(sampleAnimation(doc.animation(), 2.0).visibility[0].second);
    EXPECT_FALSE(sampleAnimation(doc.animation(), 9.0).visibility[0].second);
    ASSERT_TRUE(f.camera.has_value());
    EXPECT_NEAR(f.camera->position.x(), 50.0, 1e-12);
    EXPECT_NEAR(f.camera->position.z(), 50.0, 1e-12);
    EXPECT_NEAR(f.camera->fov, 50.0, 1e-12);
    ASSERT_TRUE(f.explode.has_value());
    EXPECT_NEAR(f.explode->progress, 0.5, 1e-12);
    // The last interval: from the rotated pose back to the plain one, held after the end.
    EXPECT_NEAR(sampleAnimation(doc.animation(), 2.5).placements[0].second.position.x(), 20.0, 1e-12);
    EXPECT_NEAR(angleAboutZ(sampleAnimation(doc.animation(), 2.5).placements[0].second), kPi / 4, 1e-12);  // linear (k1 is linear)
    EXPECT_NEAR(angleAboutZ(sampleAnimation(doc.animation(), 9.0).placements[0].second), 0.0, 1e-12);
    EXPECT_NEAR(animationDuration(doc.animation()), 3.0, 1e-15);
    EXPECT_NEAR(easeSmooth(0.25), 0.15625, 1e-15);
    // Before the first keyframe the state is held.
    EXPECT_NEAR(sampleAnimation(doc.animation(), -1.0).placements[0].second.position.x(), 0.0, 1e-15);

    AssemblyAnimation bad = an;
    bad.keyframes[1].time = 0.0;
    EXPECT_FALSE(doc.setAnimation(bad).ok());
    bad = an;
    bad.keyframes[0].placements = {{999, Transform::identity()}};
    EXPECT_FALSE(doc.setAnimation(bad).ok());
    bad = an;
    bad.fps = 0.0;
    EXPECT_FALSE(doc.setAnimation(bad).ok());
}

// ------------------------------------------------------------------ the document: validation, history, format v19

TEST(AssemblyMotionDocument, MotorValidationAndFormatRoundTrip) {
    CrankSlider m;
    EXPECT_GE(AssemblyDocument::kFormatVersion, 19);
    // The mates that cannot be driven are refused; one motor per mate; a missing mate.
    AssemblyMotor bad;
    bad.mate = 9999;
    EXPECT_FALSE(m.doc.addMotor(bad).ok());
    for (const DocumentMate& mate : m.doc.mates())
        if (mate.id != m.angleMate) {
            bad.mate = mate.id;
            EXPECT_FALSE(m.doc.addMotor(bad).ok()) << toString(mate.spec.type);
        }
    m.addMotor(45.0);
    AssemblyMotor second;
    second.mate = m.angleMate;
    EXPECT_FALSE(m.doc.addMotor(second).ok());
    EXPECT_EQ(m.doc.motors().size(), 1u);
    EXPECT_EQ(motorKindOf(m.doc.findMate(m.angleMate)->spec), MotorKind::Rotary);

    MotionStudySettings study;
    study.duration = 3.0;
    study.steps = 30;
    study.probes = {m.sliderProbe(), m.crankPinProbe()};
    study.probes[1].id.clear();
    ASSERT_TRUE(m.doc.setMotionStudy(study).ok());
    EXPECT_EQ(m.doc.motionStudy().probes[1].id, "Probe001");
    MotionStudySettings badStudy = study;
    badStudy.steps = 0;
    EXPECT_FALSE(m.doc.setMotionStudy(badStudy).ok());
    badStudy = study;
    badStudy.probes[0].path = {4242};
    EXPECT_FALSE(m.doc.setMotionStudy(badStudy).ok());

    AssemblyAnimation an;
    AnimationKeyframe k;
    k.time = 0.5;
    k.label = "start";
    k.placements = {{m.crank, Transform::fromAxisAngle(Vec3::UnitZ(), 0.3, {1, 2, 3})}};
    k.visibility = {{m.rod, false}};
    k.camera = AnimationCamera{Vec3(10, 20, 30), Vec3(1, 2, 3), Vec3::UnitZ(), 35.0};
    k.explode = AnimationExplode{-1, 0.25};
    k.ease = AnimationEase::Smooth;
    an.keyframes = {k};
    an.fps = 24.0;
    ASSERT_TRUE(m.doc.setAnimation(an).ok());

    const std::string text = m.doc.toJson().value();
    const auto json = nlohmann::json::parse(text);
    EXPECT_GE(json.at("version").get<int>(), 19);
    ASSERT_TRUE(json.contains("motors"));
    EXPECT_EQ(json.at("motors")[0].at("law").at("kind"), "constant");
    auto loaded = AssemblyDocument::fromJson(text, {});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    const AssemblyDocument& back = loaded.value().document;
    ASSERT_EQ(back.motors().size(), 1u);
    EXPECT_EQ(back.motors()[0], m.doc.motors()[0]);
    EXPECT_EQ(back.motionStudy(), m.doc.motionStudy());
    EXPECT_EQ(back.animation(), m.doc.animation());
    EXPECT_EQ(back.toJson().value(), text);  // byte-for-byte after the second save
    // The loaded document runs the same study.
    MotionOptions o;
    o.derivatives = false;
    o.steps = 6;
    auto r1 = runMotion(m.doc, o), r2 = runMotion(back, o);
    ASSERT_TRUE(r1.ok() && r2.ok());
    ASSERT_EQ(r1.value().samples.size(), r2.value().samples.size());
    for (std::size_t i = 0; i < r1.value().samples.size(); ++i)
        EXPECT_NEAR((r1.value().samples[i].probes[0].position - r2.value().samples[i].probes[0].position).norm(), 0.0, 1e-9);

    // A file older than v19 has none of the fields; one that carries them is refused.
    auto old = nlohmann::json::parse(text);
    old["version"] = 18;
    EXPECT_FALSE(AssemblyDocument::fromJson(old.dump(), {}).ok());
    old.erase("motors");
    old.erase("motionStudy");
    old.erase("animation");
    EXPECT_TRUE(AssemblyDocument::fromJson(old.dump(), {}).ok());
    auto newer = nlohmann::json::parse(text);
    newer["version"] = AssemblyDocument::kFormatVersion + 1;
    EXPECT_FALSE(AssemblyDocument::fromJson(newer.dump(), {}).ok());

    // Removing the mate removes its motor; undo brings both back.
    AssemblyHistory history(m.doc);
    ASSERT_TRUE(history.removeMate(m.angleMate).ok());
    EXPECT_TRUE(history.document().motors().empty());
    ASSERT_TRUE(history.undo().ok());
    EXPECT_EQ(history.document().motors().size(), 1u);
}

TEST(AssemblyMotionDocument, StudyNeedsAMotorAndRejectsADanglingProbe) {
    CrankSlider m;
    auto none = runMotion(m.doc);
    ASSERT_FALSE(none.ok());
    EXPECT_EQ(none.error().code, ErrorCode::InvalidInput);
    m.addMotor(30.0);
    AssemblyMotor off = m.doc.motors()[0];
    off.enabled = false;
    ASSERT_TRUE(m.doc.editMotor("Motor001", off).ok());
    EXPECT_FALSE(runMotion(m.doc).ok());
    // A mate of the motor that is suppressed is refused with the reason.
    off.enabled = true;
    ASSERT_TRUE(m.doc.editMotor("Motor001", off).ok());
    ASSERT_TRUE(m.doc.setMateSuppressed(m.angleMate, true).ok());
    auto suppressed = runMotion(m.doc);
    ASSERT_FALSE(suppressed.ok());
    EXPECT_NE(suppressed.error().message.find("suppressed"), std::string::npos);
}
