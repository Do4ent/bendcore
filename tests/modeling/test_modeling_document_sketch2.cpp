// Sketch level 2 in the part document (B1): splines through points, conics and parabolas, block
// instances, derived curves (section, silhouette, offset of face edges), level-2 constraints and
// reference dimensions; rebuild after dimension changes keeps the dependent features, format v7
// round trip. Independent references: Geom2dAPI_Interpolate, the conic equation, analytic areas,
// lengths and positions. docs/modeling/SKETCH.md.

#include "modeling_document_test_util.hpp"

#include <bendcore/modeling/sketch_system.hpp>

#include <nlohmann/json.hpp>

#include <Geom2dAPI_Interpolate.hxx>
#include <Geom2dAPI_ProjectPointOnCurve.hxx>
#include <Geom2d_BSplineCurve.hxx>
#include <Geom2dAdaptor_Curve.hxx>
#include <GCPnts_AbscissaPoint.hxx>
#include <NCollection_Array1.hxx>
#include <NCollection_HArray1.hxx>

#include <functional>

#include <BRepAdaptor_Curve.hxx>
#include <BRep_Tool.hxx>
#include <GeomAbs_CurveType.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <Eigen/Dense>

using namespace bendcore::modeling;
using namespace bendcore::modeling::testutil;

namespace {

FeatureSpec sketchOn(const std::string& id, const std::string& plane, SketchData data) {
    FeatureSpec s;
    s.type = "Sketch";
    s.id = id;
    s.options = {{"plane", plane}};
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
    if (b.weights.empty()) return new Geom2d_BSplineCurve(poles, knots, mults, b.degree);
    NCollection_Array1<double> w(1, n);
    for (int i = 0; i < n; ++i) w.SetValue(i + 1, b.weights[i]);
    return new Geom2d_BSplineCurve(poles, w, knots, mults, b.degree);
}

const SketchCurve& curveOf(const SketchResult& r, SketchEntityId id) {
    for (const auto& c : r.curves) {
        if (c.id == id) return c;
    }
    throw std::out_of_range("no curve " + std::to_string(id));
}

// Area enclosed between a curve over the X axis and the axis, ∫|y| dx (the curve may cross the
// axis: each lobe is a region of its own); x must be monotonic along the curve. Trapezoids split
// at sign changes, 200000 samples.
double areaUnder(const occ::handle<Geom2d_Curve>& c) {
    const int n = 200000;
    double a = 0;
    const double u0 = c->FirstParameter(), u1 = c->LastParameter();
    gp_Pnt2d prev = c->Value(u0);
    for (int i = 1; i <= n; ++i) {
        const gp_Pnt2d p = c->Value(u0 + (u1 - u0) * i / n);
        const double dx = p.X() - prev.X(), y0 = prev.Y(), y1 = p.Y();
        if (y0 * y1 >= 0) {
            a += 0.5 * (std::abs(y0) + std::abs(y1)) * std::abs(dx);
        } else {
            const double t = y0 / (y0 - y1);
            a += 0.5 * (std::abs(y0) * t + std::abs(y1) * (1 - t)) * std::abs(dx);
        }
        prev = p;
    }
    return a;
}

double curveLength(const Curve2d& c) {
    if (const auto* l = std::get_if<LineSegment2d>(&c)) return std::hypot(l->end.x - l->start.x, l->end.y - l->start.y);
    if (const auto* a = std::get_if<CircularArc2d>(&c)) {
        const double r = std::hypot(a->start.x - a->center.x, a->start.y - a->center.y);
        double s = std::atan2(a->end.y - a->center.y, a->end.x - a->center.x) - std::atan2(a->start.y - a->center.y, a->start.x - a->center.x);
        if (a->counterClockwise) {
            while (s <= 0) s += 2 * kPi;
        } else {
            while (s >= 0) s -= 2 * kPi;
        }
        return r * std::abs(s);
    }
    if (const auto* ci = std::get_if<Circle2d>(&c)) return 2 * kPi * ci->radius;
    throw std::invalid_argument("curve kind");
}

// The curved (not straight) edge of the body at height z: the top edge of the extruded curve.
TopoDS_Shape curvedEdgeAt(const TopoDS_Shape& shape, double z) {
    for (TopExp_Explorer ex(shape, TopAbs_EDGE); ex.More(); ex.Next()) {
        const TopoDS_Edge e = TopoDS::Edge(ex.Current());
        BRepAdaptor_Curve c(e);
        if (c.GetType() == GeomAbs_Line) continue;
        if (std::abs(c.Value(c.FirstParameter()).Z() - z) < 1e-9 && std::abs(c.Value(c.LastParameter()).Z() - z) < 1e-9) return e;
    }
    return {};
}

}  // namespace

// Spline through four points with a tangent at the first: the solved curve passes through the
// points (< 1e-7, Geom2dAPI_ProjectPointOnCurve), equals a fresh Geom2dAPI_Interpolate at the
// solved points, starts at 60° with |C'| = 1.2; the extruded area matches the curve; after the
// height H changes, the fillet on the edge between the spline face and the base stays exact.
TEST(ModelingDocumentSketch2, SplineThroughPointsFollowsDimensions) {
    PartDocument doc(partRegistry());
    setVar(doc, "H", 8);
    SketchBuilder b;
    const int p0 = b.point("0", "0", true), p1 = b.point("10", "H", true), p2 = b.point("25", "5", true), p3 = b.point("40", "0", true);
    b.interpolated({p0, p1, p2, p3}, {{0, "60", "1.2"}});
    b.line(p3, p0);
    add(doc, sketchOn("S", "XY", b.build()));
    add(doc, extrudeOf("Body", "S", "5"));
    doc.rebuild();
    for (double h : {8.0, 12.0, 6.0}) {
        setVar(doc, "H", h);
        doc.rebuild();
        const FeatureInfo si = info(doc, "S");
        ASSERT_EQ(si.state, FeatureState::Ok) << messages(si);
        const auto& spline = std::get<BSpline2d>(curveOf(*si.sketchResult, 1).geometry);
        const auto curve = occt(spline);
        const std::vector<gp_Pnt2d> pts = {{0, 0}, {10, h}, {25, 5}, {40, 0}};
        for (const auto& p : pts) {
            Geom2dAPI_ProjectPointOnCurve proj(p, curve);
            double d = p.Distance(curve->Value(curve->FirstParameter()));
            d = std::min(d, p.Distance(curve->Value(curve->LastParameter())));
            if (proj.NbPoints() > 0) d = std::min(d, proj.LowerDistance());
            EXPECT_LT(d, 1e-7) << h;
        }
        // Independent interpolation with chord-length parameters and the same tangent.
        auto hp = new NCollection_HArray1<gp_Pnt2d>(1, 4);
        auto hu = new NCollection_HArray1<double>(1, 4);
        double u = 0;
        for (int i = 0; i < 4; ++i) {
            if (i > 0) u += pts[i].Distance(pts[i - 1]);
            hp->SetValue(i + 1, pts[i]);
            hu->SetValue(i + 1, u);
        }
        Geom2dAPI_Interpolate interp(hp, hu, false, 1e-9);
        NCollection_Array1<gp_Vec2d> tv(1, 4);
        occ::handle<NCollection_HArray1<bool>> flags = new NCollection_HArray1<bool>(1, 4);
        for (int i = 1; i <= 4; ++i) {
            tv.SetValue(i, gp_Vec2d(1, 0));
            flags->SetValue(i, i == 1);
        }
        tv.SetValue(1, gp_Vec2d(1.2 * std::cos(kPi / 3), 1.2 * std::sin(kPi / 3)));
        interp.Load(tv, flags, false);
        interp.Perform();
        ASSERT_TRUE(interp.IsDone());
        const auto ref = interp.Curve();
        ASSERT_EQ(ref->NbPoles(), static_cast<int>(spline.poles.size()));
        for (int i = 1; i <= ref->NbPoles(); ++i) {
            EXPECT_NEAR(spline.poles[i - 1].x, ref->Pole(i).X(), 1e-7);
            EXPECT_NEAR(spline.poles[i - 1].y, ref->Pole(i).Y(), 1e-7);
        }
        gp_Pnt2d p;
        gp_Vec2d d1;
        curve->D1(curve->FirstParameter(), p, d1);
        EXPECT_NEAR(d1.Magnitude(), 1.2, 1e-8);
        EXPECT_NEAR(std::atan2(d1.Y(), d1.X()), kPi / 3, 1e-9);
        EXPECT_NEAR(volume(doc.finalShape().shape()), areaUnder(ref) * 5, 1e-3 * areaUnder(ref));
    }
    // Fillet on the vertical edge at the start of the spline (x = 0, y = 0): exact after changes.
    NamedShape s = doc.finalShape();
    add(doc, {"Fillet", "Round", "", {{"radius", "0.5"}}, {{"edges", {refTo(s, singleLine(s.shape(), 2, 40, 0))}}}, {}, false});
    for (double h : {9.0, 7.0}) {
        setVar(doc, "H", h);
        doc.rebuild();
        const FeatureInfo fi = info(doc, "Round");
        ASSERT_EQ(fi.state, FeatureState::Ok) << messages(fi);
        EXPECT_EQ(fi.referenceReports.at(0).resolution.method, ResolveMethod::Exact);
    }
}

// Conic by rho: five points of the curve determine a second-order curve, a sixth lies on it;
// its discriminant is < 0 (rho 0.3, ellipse), = 0 (0.5, parabola), > 0 (0.7, hyperbola). The
// parabola segment over a chord of 40 with control height 20 has area 2/3·40·10.
TEST(ModelingDocumentSketch2, ConicSatisfiesSecondOrderEquation) {
    PartDocument doc(partRegistry());
    setVar(doc, "RHO", 0.5);
    SketchBuilder b;
    const int a = b.point("0", "0", true), c = b.point("20", "20", true), e = b.point("40", "0", true);
    b.conic(a, c, e, "RHO");
    b.line(e, a);
    add(doc, sketchOn("S", "XY", b.build()));
    add(doc, extrudeOf("Body", "S", "3"));
    for (double rho : {0.3, 0.5, 0.7}) {
        setVar(doc, "RHO", rho);
        doc.rebuild();
        const FeatureInfo si = info(doc, "S");
        ASSERT_EQ(si.state, FeatureState::Ok) << messages(si);
        const auto curve = occt(std::get<BSpline2d>(curveOf(*si.sketchResult, 1).geometry));
        Eigen::Matrix<double, 6, 6> m;
        for (int i = 0; i < 6; ++i) {
            const gp_Pnt2d p = curve->Value(0.07 + 0.17 * i);
            const double x = p.X() / 20, y = p.Y() / 20;
            m.row(i) << x * x, x * y, y * y, x, y, 1;
        }
        EXPECT_NEAR(m.determinant(), 0.0, 1e-12) << "six points on one conic, rho " << rho;
        // Coefficients from the null space of the first five rows.
        Eigen::JacobiSVD<Eigen::Matrix<double, 5, 6>> svd(m.topRows<5>(), Eigen::ComputeFullV);
        const Eigen::Matrix<double, 6, 1> k = svd.matrixV().col(5);
        const double disc = k(1) * k(1) - 4 * k(0) * k(2);
        const double scale = k.head<3>().squaredNorm();
        if (rho < 0.5) EXPECT_LT(disc / scale, -1e-3);
        if (rho == 0.5) EXPECT_NEAR(disc / scale, 0.0, 1e-9);
        if (rho > 0.5) EXPECT_GT(disc / scale, 1e-3);
    }
    setVar(doc, "RHO", 0.5);
    doc.rebuild();
    EXPECT_NEAR(volume(doc.finalShape().shape()), 2.0 / 3.0 * 40 * 10 * 3, 1e-6);
    // The parabola type is the same curve.
    PartDocument doc2(partRegistry());
    SketchBuilder p;
    const int a2 = p.point("0", "0", true), c2 = p.point("20", "20", true), e2 = p.point("40", "0", true);
    p.parabola(a2, c2, e2);
    p.line(e2, a2);
    add(doc2, sketchOn("S", "XY", p.build()));
    add(doc2, extrudeOf("Body", "S", "3"));
    doc2.rebuild();
    EXPECT_NEAR(volume(doc2.finalShape().shape()), 800.0, 1e-6);
    // Unsupported input is diagnosed.
    setVar(doc, "RHO", 1.2);
    doc.rebuild();
    EXPECT_NE(messages(info(doc, "S")).find("rho must be in (0, 1)"), std::string::npos) << messages(info(doc, "S"));
}

// Block: square 10 × 10 around its origin; two instances in a plate 100 × 50. Plate area minus the
// holes for scale 1 and 1.5 and rotation 30°; a constraint on an instance point moves it; the
// fillet on a hole edge stays exact when the angle changes; round trip of format v7.
TEST(ModelingDocumentSketch2, BlockInstancesAreRigidAndNamed) {
    PartDocument doc(partRegistry());
    setVar(doc, "A", 0);
    setVar(doc, "K", 1);
    SketchBuilder b;
    b.fixedPolygon({{"0", "0"}, {"100", "0"}, {"100", "50"}, {"0", "50"}});  // entities 1..4, points 0..3
    SketchBlockDef sq;
    sq.name = "square";
    sq.points = {{"-5", "-5"}, {"5", "-5"}, {"5", "5"}, {"-5", "5"}};
    for (int i = 0; i < 4; ++i) {
        SketchGeometryDef g;
        g.type = SketchGeometryType::Line;
        g.start = i;
        g.end = (i + 1) % 4;
        sq.geometry.push_back(g);
    }
    const int blk = b.block(sq);
    const int o1 = b.point("20", "25", true), o2 = b.point("70", "20");
    b.blockInstance(blk, o1, "A", "K");             // entity 5
    const auto inst2 = b.blockInstance(blk, o2, "A", "K");  // entity 6
    // Second instance: its point 0 (lower-left corner) at (60, 20) by two dimensions from point 0.
    const int corner = static_cast<int>(inst2) * kSketchGroupBase + 0;
    b.constrain(SketchConstraintType::DistanceX, 0, corner, "60");
    b.constrain(SketchConstraintType::DistanceY, 0, corner, "20");
    add(doc, sketchOn("S", "XY", b.build()));
    add(doc, extrudeOf("Body", "S", "4"));
    doc.rebuild();
    FeatureInfo si = info(doc, "S");
    ASSERT_EQ(si.state, FeatureState::Ok) << messages(si);
    EXPECT_EQ(si.sketchResult->dof, 0);
    EXPECT_NEAR(volume(doc.finalShape().shape()), (5000 - 200) * 4, 1e-6);

    NamedShape s = doc.finalShape();
    const TopoDS_Shape holeEdge = singleLine(s.shape(), 2, 60, 20);  // lower-left corner of instance 2
    auto idx = s.indexOf(ElementKind::Edge, holeEdge);
    ASSERT_TRUE(idx.has_value());
    const std::string edgeName = s.record(ElementKind::Edge, *idx).name;
    EXPECT_NE(edgeName.find(std::to_string(6 * kSketchGroupBase + 1)), std::string::npos) << edgeName;
    EXPECT_NE(edgeName.find(std::to_string(6 * kSketchGroupBase + 4)), std::string::npos) << edgeName;
    add(doc, {"Fillet", "Round", "", {{"radius", "1"}}, {{"edges", {refTo(s, holeEdge)}}}, {}, false});
    doc.rebuild();
    ASSERT_EQ(info(doc, "Round").state, FeatureState::Ok) << messages(info(doc, "Round"));

    setVar(doc, "K", 1.5);
    doc.rebuild();
    EXPECT_NEAR(volume(info(doc, "Body").output->shape()), (5000 - 2 * 225) * 4, 1e-6);
    setVar(doc, "A", 30);
    doc.rebuild();
    EXPECT_NEAR(volume(info(doc, "Body").output->shape()), (5000 - 2 * 225) * 4, 1e-6) << "rotation keeps the area";
    const FeatureInfo fi = info(doc, "Round");
    ASSERT_EQ(fi.state, FeatureState::Ok) << messages(fi);
    EXPECT_EQ(fi.referenceReports.at(0).resolution.method, ResolveMethod::Exact);
    // Corner of instance 2 stays at (60, 20); its neighbour corner is at 15·(cos30, sin30) from it.
    si = info(doc, "S");
    const auto& l = std::get<LineSegment2d>(curveOf(*si.sketchResult, 6 * kSketchGroupBase + 1).geometry);
    EXPECT_NEAR(l.start.x, 60, 1e-9);
    EXPECT_NEAR(l.start.y, 20, 1e-9);
    EXPECT_NEAR(l.end.x, 60 + 15 * std::cos(kPi / 6), 1e-9);
    EXPECT_NEAR(l.end.y, 20 + 15 * std::sin(kPi / 6), 1e-9);

    const std::string text = doc.toJson().value();
    EXPECT_EQ(nlohmann::json::parse(text).at("version"), 9);
    auto loaded = PartDocument::fromJson(text, partRegistry());
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    loaded.value().rebuild();
    EXPECT_NEAR(volume(loaded.value().finalShape().shape()), volume(doc.finalShape().shape()), 1e-6);
    EXPECT_EQ(loaded.value().toJson().value(), text);
}

// Section of a vertical cylinder by the XZ plane: four lines (two generatrices, two cap chords),
// total length 2·20 + 2·2R; silhouette seen along Y: two generatrices x = ±R; offset of the top
// face of a box 40 × 20 by 5: rounded rectangle of length 2(40 + 20) + 2π·5 and area
// 800 + 5·120 + 25π, by −5: 30 × 10.
TEST(ModelingDocumentSketch2, DerivedCurvesFollowTheModel) {
    PartDocument doc(partRegistry());
    setVar(doc, "R", 10);
    add(doc, {"Cylinder", "Post", "", {{"radius", "R"}, {"height", "20"}}, {}, {}, false});
    doc.rebuild();
    NamedShape s = doc.finalShape();
    std::vector<TopoReference> faces;
    for (std::size_t i = 0; i < s.count(ElementKind::Face); ++i) faces.push_back(refTo(s, s.element(ElementKind::Face, i)));
    SketchBuilder b;
    b.derived("section", {0, 1, 2});
    FeatureSpec sec = sketchOn("Sec", "XZ", b.build());
    sec.references["derived"] = faces;
    add(doc, sec);
    SketchBuilder b2;
    std::vector<int> all;
    for (int i = 0; i < static_cast<int>(faces.size()); ++i) all.push_back(i);
    b2.derived("silhouette", all);
    FeatureSpec sil = sketchOn("Sil", "XZ", b2.build());
    sil.parameters = {{"offset", "40"}};
    sil.references["derived"] = faces;
    add(doc, sil);
    for (double r : {10.0, 15.0}) {
        setVar(doc, "R", r);
        doc.rebuild();
        FeatureInfo si = info(doc, "Sec");
        ASSERT_EQ(si.state, FeatureState::Ok) << messages(si);
        double total = 0;
        for (const auto& c : si.sketchResult->curves) total += curveLength(c.geometry);
        EXPECT_EQ(si.sketchResult->curves.size(), 4u);
        EXPECT_NEAR(total, 40 + 4 * r, 1e-6);
        si = info(doc, "Sil");
        ASSERT_EQ(si.state, FeatureState::Ok) << messages(si);
        double xs = 0;
        for (const auto& c : si.sketchResult->curves) {
            const auto& l = std::get<LineSegment2d>(c.geometry);
            EXPECT_NEAR(l.start.x, l.end.x, 1e-7);
            EXPECT_NEAR(std::abs(l.start.x), r, 1e-6);
            xs += std::abs(l.end.y - l.start.y);
        }
        EXPECT_NEAR(xs, 2 * 20, 1e-6) << "two generatrices of height 20";
    }

    PartDocument box(partRegistry());
    setVar(box, "D", 5);
    add(box, {"Box", "Block", "", {{"length", "40"}, {"width", "20"}, {"height", "10"}}, {}, {}, false});
    box.rebuild();
    NamedShape bs = box.finalShape();
    SketchBuilder b3;
    b3.derived("offset", {0}, "D", false);
    FeatureSpec off = sketchOn("Off", "XY", b3.build());
    off.parameters = {{"offset", "10"}};
    off.references["derived"] = {refTo(bs, planarFace(bs.shape(), gp::DZ(), 10))};
    add(box, off);
    for (double d : {5.0, -5.0}) {
        setVar(box, "D", d);
        box.rebuild();
        const FeatureInfo si = info(box, "Off");
        ASSERT_EQ(si.state, FeatureState::Ok) << messages(si);
        double total = 0;
        for (const auto& c : si.sketchResult->curves) total += curveLength(c.geometry);
        if (d > 0) {
            EXPECT_NEAR(total, 120 + 2 * kPi * 5, 1e-6);
            EXPECT_NEAR(si.sketchResult->profile->regions().at(si.sketchResult->regions.at(0)).area, 800 + 600 + 25 * kPi, 1e-6);
        } else {
            EXPECT_NEAR(total, 80, 1e-6);
            EXPECT_NEAR(si.sketchResult->profile->regions().at(si.sketchResult->regions.at(0)).area, 300, 1e-6);
        }
    }
}

// Level-2 constraints in the document: a point on the spline (< 1e-7 from the OCCT curve), G2
// between an arc and a spline, angle to the axis, a reference curve length and quadrant distance
// (measured, do not move the geometry), errors for unsupported operands.
TEST(ModelingDocumentSketch2, ConstraintsAndReferenceDimensions) {
    PartDocument doc(partRegistry());
    SketchBuilder b;
    const int c = b.point("0", "0", true), a0 = b.point("10", "0", true), a1 = b.point("0", "10", true);
    const auto arc = b.arc(c, a0, a1, true, true);           // entity 1 (construction: an open wire)
    const int p1 = b.point("-4", "11"), p2 = b.point("-20", "5", true), p3 = b.point("-30", "-5", true);
    const auto sp = b.bspline({a1, p1, p2, p3}, 3, {0, 1}, {4, 4}, {}, false, true);  // entity 2
    b.constrain(SketchConstraintType::CurvatureContinuous, static_cast<int>(arc), static_cast<int>(sp));
    const int q = b.point("-15", "6");
    b.constrain(SketchConstraintType::PointOn, q, static_cast<int>(sp));
    b.constrain(SketchConstraintType::DistanceX, c, q, "-15");
    const int l0 = b.point("50", "0", true), l1 = b.point("58", "5");
    const auto line = b.line(l0, l1, true);                  // entity 3 (construction)
    b.constrain(SketchConstraintType::AxisAngle, static_cast<int>(line), 0, "30");
    b.constrain(SketchConstraintType::Distance, l0, l1, "10");
    const int lenRef = b.reference(SketchConstraintType::CurveLength, static_cast<int>(sp));
    const int quadRef = b.reference(SketchConstraintType::QuadrantDistance, l0, static_cast<int>(arc), 2);
    add(doc, sketchOn("S", "XY", b.build()));
    doc.rebuild();
    const FeatureInfo si = info(doc, "S");
    ASSERT_EQ(si.state, FeatureState::Ok) << messages(si);
    EXPECT_EQ(si.sketchResult->dof, 0);
    const auto& r = *si.sketchResult;
    EXPECT_NEAR(r.points[p1].y, 10.0, 1e-8);
    EXPECT_NEAR(r.points[p1].x, -std::sqrt(100.0 / 3.0), 1e-7);
    const auto curve = occt(std::get<BSpline2d>(curveOf(r, 2).geometry));
    Geom2dAPI_ProjectPointOnCurve proj(gp_Pnt2d(r.points[q].x, r.points[q].y), curve);
    ASSERT_GT(proj.NbPoints(), 0);
    EXPECT_LT(proj.LowerDistance(), 1e-7);
    EXPECT_NEAR(r.points[l1].x, 50 + 10 * std::cos(kPi / 6), 1e-9);
    EXPECT_NEAR(r.points[l1].y, 5, 1e-9);
    // Reference values: length by OCCT, quadrant −X of the arc's circle at x = −10: −10 − 50 = −60.
    Geom2dAdaptor_Curve ad(curve);
    EXPECT_NEAR(r.constraintValues[lenRef - 1], GCPnts_AbscissaPoint::Length(ad, 1e-12), 1e-7);
    EXPECT_NEAR(r.constraintValues[quadRef - 1], -60.0, 1e-9);

    // The same sketch without the reference dimensions solves to the same points.
    SketchData without = info(doc, "S").sketch.value();
    without.constraints.resize(without.constraints.size() - 2);
    ASSERT_TRUE(doc.setSketch("S", without).ok());
    doc.rebuild();
    const auto& r2 = *info(doc, "S").sketchResult;
    for (std::size_t k = 0; k < r.points.size(); ++k) {
        EXPECT_NEAR(r2.points[k].x, r.points[k].x, 1e-12);
        EXPECT_NEAR(r2.points[k].y, r.points[k].y, 1e-12);
    }

    // Unsupported operands: curve length of a circle is diagnosed with the constraint number.
    SketchBuilder e;
    const auto ci = e.circle(e.point("0", "0", true), "5");
    e.constrain(SketchConstraintType::CurveLength, static_cast<int>(ci), -1, "10");
    PartDocument bad(partRegistry());
    add(bad, sketchOn("S", "XY", e.build()));
    bad.rebuild();
    EXPECT_NE(messages(info(bad, "S")).find("sketch constraint 1 (curve-length)"), std::string::npos) << messages(info(bad, "S"));
}

// Operations refer to edges that the new curves produce: the top edge of an extruded spline
// through points, conic and parabola is filleted; after the control height changes the reference
// still resolves exactly, the fillet takes the volume of the sharp edge away, and the volume of
// the body before the fillet matches the analytic area: parabola segment 2/3·b·(h/2) of a chord b
// with control height h; conic by the weights of a rational quadratic segment.
TEST(ModelingDocumentSketch2, EdgesOfNewCurvesAreStableReferences) {
    struct Case {
        const char* name;
        std::function<void(SketchBuilder&, int, int, int)> curve;
        std::function<double(double)> area;
    };
    const std::vector<Case> cases = {
        {"parabola", [](SketchBuilder& b, int a, int c, int e) { b.parabola(a, c, e); },
         [](double h) { return 2.0 / 3.0 * 40.0 * (h / 2.0); }},
        {"conic-ellipse", [](SketchBuilder& b, int a, int c, int e) { b.conic(a, c, e, "0.3"); },
         [](double h) {
             // Rational quadratic Bezier (1, w, 1), w = rho / (1 - rho); the area of the closed figure
             // (curve and chord) by Green's formula over the rational parametrisation, 200000 steps.
             const double w = 0.3 / 0.7;
             auto pt = [&](double t) {
                 const double b0 = (1 - t) * (1 - t), b1 = 2 * w * t * (1 - t), b2 = t * t, d = b0 + b1 + b2;
                 return std::pair{(b1 * 20 + b2 * 40) / d, (b1 * h) / d};
             };
             double a = 0;
             auto prev = pt(0);
             for (int i = 1; i <= 200000; ++i) {
                 const auto q = pt(i / 200000.0);
                 a += prev.first * q.second - q.first * prev.second;
                 prev = q;
             }
             a += prev.first * 0 - 0 * prev.second;  // chord back to the start (0, 0)
             return std::abs(a) / 2;
         }},
    };
    for (const Case& cs : cases) {
        SCOPED_TRACE(cs.name);
        PartDocument doc(partRegistry());
        setVar(doc, "H", 20);
        SketchBuilder b;
        const int a = b.point("0", "0", true), c = b.point("20", "H", true), e = b.point("40", "0", true);
        cs.curve(b, a, c, e);
        b.line(e, a);
        add(doc, sketchOn("S", "XY", b.build()));
        add(doc, extrudeOf("Body", "S", "5"));
        doc.rebuild();
        ASSERT_EQ(info(doc, "Body").state, FeatureState::Ok) << messages(info(doc, "Body"));
        const double v0 = volume(doc.finalShape().shape());
        const double expected = cs.area(20.0);
        if (expected > 0) EXPECT_NEAR(v0, expected * 5, 1e-6 * expected * 5);
        NamedShape s = doc.finalShape();
        const TopoDS_Shape top = curvedEdgeAt(s.shape(), 5.0);
        ASSERT_FALSE(top.IsNull());
        add(doc, {"Fillet", "Round", "", {{"radius", "0.4"}}, {{"edges", {refTo(s, top)}}}, {}, false});
        doc.rebuild();
        ASSERT_EQ(info(doc, "Round").state, FeatureState::Ok) << messages(info(doc, "Round"));
        const double filleted = volume(info(doc, "Round").output->shape());
        EXPECT_LT(filleted, v0);
        for (double h : {30.0, 14.0}) {
            setVar(doc, "H", h);
            doc.rebuild();
            const FeatureInfo fi = info(doc, "Round");
            ASSERT_EQ(fi.state, FeatureState::Ok) << messages(fi);
            EXPECT_EQ(fi.referenceReports.at(0).resolution.method, ResolveMethod::Exact) << h;
            const double sharp = volume(info(doc, "Body").output->shape());
            if (expected > 0) EXPECT_NEAR(sharp, cs.area(h) * 5, 1e-6 * cs.area(h) * 5);
            EXPECT_LT(volume(fi.output->shape()), sharp);
        }
    }
}

// Files without level-2 content keep their old version (3 here: no table, meshes or sections), so
// older readers still open them; level-2 files are version 9 and read back to the same model.
TEST(ModelingDocumentSketch2, OldFilesStillLoadAndLevelTwoFilesAreVersionSeven) {
    PartDocument plain(partRegistry());
    SketchBuilder r;
    r.fixedPolygon({{"0", "0"}, {"30", "0"}, {"30", "20"}, {"0", "20"}});
    add(plain, sketchOn("S", "XY", r.build()));
    add(plain, extrudeOf("Body", "S", "4"));
    plain.rebuild();
    const std::string old = plain.toJson().value();
    EXPECT_EQ(nlohmann::json::parse(old).at("version"), 3);
    auto back = PartDocument::fromJson(old, partRegistry());
    ASSERT_TRUE(back.ok()) << back.error().message;
    back.value().rebuild();
    EXPECT_NEAR(volume(back.value().finalShape().shape()), 30 * 20 * 4, 1e-9);

    // A file of a newer version than this reader is refused with the versions named.
    nlohmann::json j = nlohmann::json::parse(old);
    j["version"] = PartDocument::kFormatVersion + 1;
    auto future = PartDocument::fromJson(j.dump(), partRegistry());
    ASSERT_FALSE(future.ok());
    EXPECT_NE(future.error().message.find(std::to_string(PartDocument::kFormatVersion + 1)), std::string::npos) << future.error().message;

    // Adding one level-2 element makes the file version 9 and it reads back identically.
    SketchBuilder b;
    const int a = b.point("0", "0", true), c = b.point("20", "10", true), e = b.point("40", "0", true);
    b.parabola(a, c, e);
    b.line(e, a);
    PartDocument l2(partRegistry());
    add(l2, sketchOn("S", "XY", b.build()));
    add(l2, extrudeOf("Body", "S", "4"));
    l2.rebuild();
    const std::string text = l2.toJson().value();
    EXPECT_EQ(nlohmann::json::parse(text).at("version"), 9);
    auto again = PartDocument::fromJson(text, partRegistry());
    ASSERT_TRUE(again.ok()) << again.error().message;
    again.value().rebuild();
    EXPECT_NEAR(volume(again.value().finalShape().shape()), 2.0 / 3.0 * 40 * 5 * 4, 1e-6);
    EXPECT_EQ(again.value().toJson().value(), text);
}
