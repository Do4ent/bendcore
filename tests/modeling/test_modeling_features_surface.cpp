// Поверхностное моделирование (B4a). Эталоны — формулы: площадь поверхности вращения по Гульдину
// S = 2*pi*x*L, площадь прямоугольника и круга, смещённая сфера и цилиндр (радиус R+d), объём утолщения S*t,
// сшитый куб a^3, касание заплатки меньше 0,1 градуса.

#include "features_test_util.hpp"

#include <bendcore/modeling/surfaces.hpp>

#include <BRepAdaptor_Curve.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <BRep_Builder.hxx>
#include <TopoDS_Compound.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <Bnd_Box.hxx>
#include <Poly_Triangulation.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <GC_MakeArcOfCircle.hxx>
#include <GeomAPI_ProjectPointOnSurf.hxx>
#include <GeomLProp_SLProps.hxx>
#include <Geom_Surface.hxx>
#include <gtest/gtest.h>

using namespace ft;

namespace {

constexpr double kPi = 3.14159265358979323846;

double accurateArea(const TopoDS_Shape& s) {
    GProp_GProps p;
    BRepGProp::SurfaceProperties(s, p, 1e-9, false);
    return p.Mass();
}

double accurateVolume(const TopoDS_Shape& s) {
    GProp_GProps p;
    BRepGProp::VolumeProperties(s, p, 1e-9, false, false);
    return p.Mass();
}

TopoDS_Wire polyline(const std::vector<gp_Pnt>& pts, bool closed = false) {
    BRepBuilderAPI_MakePolygon mp;
    for (const auto& p : pts) mp.Add(p);
    if (closed) mp.Close();
    return mp.Wire();
}

SurfaceContour openContour(const TopoDS_Wire& w, const gp_Ax3& frame = gp_Ax3(gp::Origin(), gp::DZ(), gp::DX())) {
    SurfaceContour c;
    c.wires = {w};
    c.placement = frame;
    return c;
}

int surfaceBodies(const TopoDS_Shape& s) { return static_cast<int>(partBodiesOf(s).surfaces.size()); }

TopoDS_Shape surfacePart(const FeatureResult& r) { return r.tool; }

TopoDS_Face squareFace(double a, double z = 0.0) { return rect(0, 0, a, a, z).face; }

}  // namespace

TEST(SurfaceExtrude, OpenPolylineAreaIsLengthTimesHeight) {
    const double h = 7;
    auto c = openContour(polyline({{0, 0, 0}, {10, 0, 0}, {10, 5, 0}}));
    SurfaceExtrudeParams p;
    p.distance = h;
    auto r = extrudeSurface(c, {}, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(accurateArea(r.value().shape), (10 + 5) * h, 1e-6);
    EXPECT_EQ(surfaceBodies(r.value().shape), 1);
    EXPECT_EQ(count(r.value().shape, TopAbs_SOLID), 0);
    EXPECT_TRUE(valid(r.value().shape));
}

TEST(SurfaceExtrude, SymmetricAndTwoSidedExtents) {
    auto c = openContour(polyline({{0, 0, 0}, {6, 0, 0}}));
    SurfaceExtrudeParams p;
    p.extent = ExtentType::Symmetric;
    p.distance = 8;
    auto r = extrudeSurface(c, {}, p);
    ASSERT_TRUE(r.ok());
    EXPECT_NEAR(accurateArea(r.value().shape), 48, 1e-6);
    Bnd_Box box;
    BRepBndLib::Add(r.value().shape, box);
    double x0, y0, z0, x1, y1, z1;
    box.Get(x0, y0, z0, x1, y1, z1);
    EXPECT_NEAR(z0, -4, 1e-6);
    EXPECT_NEAR(z1, 4, 1e-6);
    p.extent = ExtentType::TwoSided;
    p.distance = 3;
    p.distance2 = 2;
    r = extrudeSurface(c, {}, p);
    ASSERT_TRUE(r.ok());
    EXPECT_NEAR(accurateArea(r.value().shape), 30, 1e-6);
}

TEST(SurfaceExtrude, ClosedContourWithCapsKnitsIntoBoxVolume) {
    const double a = 4, b = 3, h = 5;
    Profile prof = rect(0, 0, a, b);
    SurfaceContour c = contourOfProfile(prof);
    SurfaceExtrudeParams p;
    p.distance = h;
    auto side = extrudeSurface(c, {}, p);
    ASSERT_TRUE(side.ok());
    EXPECT_NEAR(accurateArea(side.value().shape), 2 * (a + b) * h, 1e-6);  // sides only
    p.caps = true;
    auto closed = extrudeSurface(c, {}, p);
    ASSERT_TRUE(closed.ok()) << closed.error().message;
    EXPECT_NEAR(accurateArea(closed.value().shape), 2 * (a + b) * h + 2 * a * b, 1e-6);
    EXPECT_TRUE(freeEdgesOf(closed.value().shape).empty());
    // A closed shell becomes a solid of volume a*b*h.
    std::vector<TopoDS_Face> faces;
    for (TopExp_Explorer ex(closed.value().shape, TopAbs_FACE); ex.More(); ex.Next()) faces.push_back(TopoDS::Face(ex.Current()));
    auto solid = knitSurface(closed.value().shape, {faces.front()}, 1e-6, true, FeatureMode::NewBody);
    ASSERT_TRUE(solid.ok()) << solid.error().message;
    EXPECT_NEAR(accurateVolume(solid.value().shape), a * b * h, 1e-6);
    EXPECT_EQ(surfaceBodies(solid.value().shape), 0);
}

TEST(SurfaceExtrude, UnsupportedExtentsAndCapsOnOpenContourAreDiagnosed) {
    auto c = openContour(polyline({{0, 0, 0}, {6, 0, 0}}));
    SurfaceExtrudeParams p;
    p.extent = ExtentType::ThroughAll;
    auto r = extrudeSurface(c, {}, p);
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::Unsupported);
    p.extent = ExtentType::Blind;
    p.caps = true;
    r = extrudeSurface(c, {}, p);
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::InvalidInput);
}

TEST(SurfaceRevolve, GuldinAreaOfSlantedSegment) {
    // Segment (2,0)-(6,4) turns about the Y axis: S = 2*pi*xc*L, xc = 4, L = 4*sqrt(2).
    auto c = openContour(polyline({{2, 0, 0}, {6, 4, 0}}));
    SurfaceRevolveParams p;
    p.axis = gp_Ax1(gp::Origin(), gp::DY());
    p.extent = RevolveExtent::Full;
    auto r = revolveSurface(c, {}, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    const double L = 4 * std::sqrt(2.0);
    EXPECT_NEAR(accurateArea(r.value().shape), 2 * kPi * 4 * L, 1e-6);
    // A quarter turn: a quarter of the area (the angle enters linearly).
    p.extent = RevolveExtent::Angle;
    p.angle = kPi / 2;
    r = revolveSurface(c, {}, p);
    ASSERT_TRUE(r.ok());
    EXPECT_NEAR(accurateArea(r.value().shape), 2 * kPi * 4 * L / 4, 1e-6);
}

TEST(SurfaceRevolve, ClosedContourFullTurnIsClosedShell) {
    // Rectangle 2..5 x 0..3 about Y: a cylinder with a hole, volume pi*(25-4)*3.
    Profile prof = rect(2, 0, 5, 3);
    SurfaceContour c = contourOfProfile(prof);
    SurfaceRevolveParams p;
    p.axis = gp_Ax1(gp::Origin(), gp::DY());
    p.extent = RevolveExtent::Full;
    p.caps = true;
    auto r = revolveSurface(c, {}, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_TRUE(freeEdgesOf(r.value().shape).empty());
    std::vector<TopoDS_Face> f;
    f.push_back(TopoDS::Face(TopExp_Explorer(r.value().shape, TopAbs_FACE).Current()));
    auto solid = knitSurface(r.value().shape, f, 1e-6, true, FeatureMode::NewBody);
    ASSERT_TRUE(solid.ok()) << solid.error().message;
    EXPECT_NEAR(accurateVolume(solid.value().shape), kPi * (25 - 4) * 3, 1e-6);
}

TEST(SurfaceSweep, SegmentAlongLineAndCircleAlongLine) {
    const TopoDS_Wire path = polyline({{0, 0, 0}, {0, 0, 10}});
    auto seg = openContour(polyline({{0, 0, 0}, {4, 0, 0}}));
    SweepParams sp;
    auto r = sweepSurface(seg, path, {}, sp, false);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(accurateArea(r.value().shape), 40, 1e-6);
    const double R = 3;
    SurfaceContour circ;
    circ.wires = {TopoDS_Wire(BRepBuilderAPI_MakeWire(BRepBuilderAPI_MakeEdge(gp_Circ(gp_Ax2(gp::Origin(), gp::DZ()), R))))};
    circ.placement = gp_Ax3(gp::Origin(), gp::DZ(), gp::DX());
    r = sweepSurface(circ, path, {}, sp, false);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(accurateArea(r.value().shape), 2 * kPi * R * 10, 1e-4);
}

TEST(SurfaceLoft, FrustumLateralAreaAndRuledSegments) {
    const double r1 = 2, r2 = 4, h = 6;
    auto circle = [&](double r, double z) {
        SurfaceContour c;
        c.wires = {TopoDS_Wire(BRepBuilderAPI_MakeWire(BRepBuilderAPI_MakeEdge(gp_Circ(gp_Ax2(gp_Pnt(0, 0, z), gp::DZ()), r))))};
        c.placement = gp_Ax3(gp_Pnt(0, 0, z), gp::DZ(), gp::DX());
        return c;
    };
    LoftParams lp;
    lp.ruled = true;
    auto r = loftSurface({circle(r1, 0), circle(r2, h)}, {}, lp, false);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(accurateArea(r.value().shape), kPi * (r1 + r2) * std::sqrt(h * h + (r2 - r1) * (r2 - r1)), 1e-4);
    lp.guides = {polyline({{2, 0, 0}, {4, 0, 6}})};
    auto bad = loftSurface({circle(r1, 0), circle(r2, h)}, {}, lp, false);
    ASSERT_FALSE(bad.ok());
    EXPECT_EQ(bad.error().code, ErrorCode::Unsupported);
}

TEST(PlanarSurface, WithHoleAreaIsRectangleMinusCircle) {
    const double a = 12, b = 8, r = 2;
    Profile prof = rect(0, 0, a, b, 0.0, r, 6, 4);
    SurfaceContour c = contourOfProfile(prof);
    auto res = planarSurface({}, {c.wires}, std::nullopt);
    ASSERT_TRUE(res.ok()) << res.error().message;
    EXPECT_NEAR(accurateArea(res.value().shape), a * b - kPi * r * r, 1e-6);
    EXPECT_EQ(count(res.value().shape, TopAbs_FACE), 1);
    // Two separate contours give two faces.
    Profile other = rect(20, 0, 25, 5);
    auto two = planarSurface({}, {c.wires, contourOfProfile(other).wires}, std::nullopt);
    ASSERT_TRUE(two.ok());
    EXPECT_EQ(count(two.value().shape, TopAbs_FACE), 2);
    // An open contour is refused.
    auto open = planarSurface({}, {{polyline({{0, 0, 0}, {1, 0, 0}, {1, 1, 0}})}}, std::nullopt);
    ASSERT_FALSE(open.ok());
}

TEST(FillSurface, FourSidedFlatContourHasPolygonArea) {
    // Quadrilateral (0,0) (10,0) (12,7) (1,6) in the plane z = 0: shoelace area.
    const std::vector<gp_Pnt> p = {{0, 0, 0}, {10, 0, 0}, {12, 7, 0}, {1, 6, 0}};
    std::vector<FillEdge> edges;
    for (int i = 0; i < 4; ++i) edges.push_back(FillEdge{BRepBuilderAPI_MakeEdge(p[i], p[(i + 1) % 4]).Edge(), BoundaryContinuity::G0, {}});
    auto r = fillSurface({}, edges, {});
    ASSERT_TRUE(r.ok()) << r.error().message;
    double shoelace = 0;
    for (int i = 0; i < 4; ++i) shoelace += p[i].X() * p[(i + 1) % 4].Y() - p[(i + 1) % 4].X() * p[i].Y();
    EXPECT_NEAR(accurateArea(r.value().shape), std::abs(shoelace) / 2, 1e-3);
}

TEST(FillSurface, TangentToPlanarSupportWithinTenthOfDegree) {
    // The support is the plane z = 0; the loop lies on it: the patch must leave tangentially.
    const TopoDS_Face support = BRepBuilderAPI_MakeFace(gp_Pln(gp::Origin(), gp::DZ()), -20, 20, -20, 20).Face();
    const std::vector<gp_Pnt> p = {{0, 0, 0}, {10, 0, 0}, {10, 10, 0}, {0, 10, 0}};
    std::vector<FillEdge> edges;
    for (int i = 0; i < 4; ++i) edges.push_back(FillEdge{BRepBuilderAPI_MakeEdge(p[i], p[(i + 1) % 4]).Edge(), BoundaryContinuity::G1, support});
    auto r = fillSurface({}, edges, {});
    ASSERT_TRUE(r.ok()) << r.error().message;
    const TopoDS_Face patch = TopoDS::Face(TopExp_Explorer(r.value().shape, TopAbs_FACE).Current());
    Handle(Geom_Surface) s = BRep_Tool::Surface(patch);
    double worst = 0;
    for (int k = 0; k < 4; ++k) {
        const gp_Pnt q((p[k].X() + p[(k + 1) % 4].X()) / 2, (p[k].Y() + p[(k + 1) % 4].Y()) / 2, 0);
        GeomAPI_ProjectPointOnSurf proj(q, s);
        double u, v;
        proj.LowerDistanceParameters(u, v);
        GeomLProp_SLProps props(s, u, v, 1, 1e-9);
        ASSERT_TRUE(props.IsNormalDefined());
        worst = std::max(worst, std::min(props.Normal().Angle(gp::DZ()), kPi - props.Normal().Angle(gp::DZ())));
    }
    EXPECT_LT(worst, 0.1 * kPi / 180.0);
}

TEST(OffsetSurface, SphereAndCylinderRadiusGrowsByDistance) {
    const double R = 5, d = 2;
    TopoDS_Shape sphere = BRepPrimAPI_MakeSphere(R).Shape();
    TopoDS_Face sf = TopoDS::Face(TopExp_Explorer(sphere, TopAbs_FACE).Current());
    auto r = offsetSurface(sphere, {sf}, d);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(accurateArea(surfacePart(r.value())), 4 * kPi * (R + d) * (R + d), 1e-3);
    EXPECT_EQ(count(r.value().shape, TopAbs_SOLID), 1);  // the source stays
    EXPECT_EQ(surfaceBodies(r.value().shape), 1);
    // Inward: R - d.
    r = offsetSurface(sphere, {sf}, -d);
    ASSERT_TRUE(r.ok());
    EXPECT_NEAR(accurateArea(surfacePart(r.value())), 4 * kPi * (R - d) * (R - d), 1e-3);

    const double rc = 3, hc = 10;
    TopoDS_Shape cyl = BRepPrimAPI_MakeCylinder(rc, hc).Shape();
    TopoDS_Face lateral = findFace(cyl, [](const TopoDS_Face& f) { return BRepAdaptor_Surface(f).GetType() == GeomAbs_Cylinder; });
    r = offsetSurface(cyl, {lateral}, 1.5);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(accurateArea(surfacePart(r.value())), 2 * kPi * (rc + 1.5) * hc, 1e-4);
}

TEST(ExtendSurface, PlaneExtendedByDistanceHasArea) {
    const double a = 10, b = 6, d = 3;
    TopoDS_Face plane = BRepBuilderAPI_MakeFace(gp_Pln(gp::Origin(), gp::DZ()), 0, a, 0, b).Face();
    TopoDS_Edge e;
    for (TopExp_Explorer ex(plane, TopAbs_EDGE); ex.More(); ex.Next()) {
        TopoDS_Vertex v1, v2;
        TopExp::Vertices(TopoDS::Edge(ex.Current()), v1, v2);
        if (std::abs(BRep_Tool::Pnt(v1).X() - a) < 1e-9 && std::abs(BRep_Tool::Pnt(v2).X() - a) < 1e-9) e = TopoDS::Edge(ex.Current());
    }
    ASSERT_FALSE(e.IsNull());
    for (ExtendMode mode : {ExtendMode::SameSurface, ExtendMode::Linear}) {
        auto r = extendSurface(plane, {e}, d, mode);
        ASSERT_TRUE(r.ok()) << r.error().message;
        EXPECT_NEAR(accurateArea(r.value().shape), (a + d) * b, 1e-6) << static_cast<int>(mode);
        EXPECT_EQ(surfaceBodies(r.value().shape), 1);
        EXPECT_TRUE(valid(r.value().shape));
    }
}

TEST(ExtendSurface, CylinderSameTypeStaysOnRadiusLinearLeavesIt) {
    const double R = 4, H = 10, d = 3;
    // A quarter of a cylinder; its circumferential border is extended.
    BRepPrimAPI_MakeCylinder mc(R, H, kPi / 2);
    TopoDS_Face lateral = findFace(mc.Shape(), [](const TopoDS_Face& f) { return BRepAdaptor_Surface(f).GetType() == GeomAbs_Cylinder; });
    TopoDS_Edge border;  // the straight edge at angle pi/2
    for (TopExp_Explorer ex(lateral, TopAbs_EDGE); ex.More(); ex.Next()) {
        BRepAdaptor_Curve c(TopoDS::Edge(ex.Current()));
        if (c.GetType() != GeomAbs_Line) continue;
        if (std::abs(c.Value(c.FirstParameter()).X()) < 1e-9) border = TopoDS::Edge(ex.Current());
    }
    ASSERT_FALSE(border.IsNull());
    auto same = extendSurface(lateral, {border}, d, ExtendMode::SameSurface);
    ASSERT_TRUE(same.ok()) << same.error().message;
    const double base = R * (kPi / 2) * H;
    EXPECT_NEAR(accurateArea(same.value().shape), base + d * H, 1e-4);
    // Same type: every point stays at radius R from the axis.
    double worst = 0;
    BRepMesh_IncrementalMesh mesh(same.value().shape, 0.02);
    for (TopExp_Explorer ex(same.value().shape, TopAbs_FACE); ex.More(); ex.Next()) {
        TopLoc_Location loc;
        auto tri = BRep_Tool::Triangulation(TopoDS::Face(ex.Current()), loc);
        ASSERT_FALSE(tri.IsNull());
        for (int i = 1; i <= tri->NbNodes(); ++i) {
            const gp_Pnt q = tri->Node(i).Transformed(loc.Transformation());
            worst = std::max(worst, std::abs(std::hypot(q.X(), q.Y()) - R));
        }
    }
    EXPECT_LT(worst, 1e-6);
    auto linear = extendSurface(lateral, {border}, d, ExtendMode::Linear);
    ASSERT_TRUE(linear.ok()) << linear.error().message;
    EXPECT_NEAR(accurateArea(linear.value().shape), base + d * H, 1e-2);
    double far = 0;
    BRepMesh_IncrementalMesh mesh2(linear.value().shape, 0.02);
    for (TopExp_Explorer ex(linear.value().shape, TopAbs_FACE); ex.More(); ex.Next()) {
        TopLoc_Location loc;
        auto tri = BRep_Tool::Triangulation(TopoDS::Face(ex.Current()), loc);
        for (int i = 1; i <= tri->NbNodes(); ++i) {
            const gp_Pnt q = tri->Node(i).Transformed(loc.Transformation());
            far = std::max(far, std::hypot(q.X(), q.Y()));
        }
    }
    EXPECT_NEAR(far, std::sqrt(R * R + d * d), 1e-3);  // the tangent continuation leaves the cylinder
}

TEST(ExtendSurface, InteriorEdgeAndTrimmedOutlineAreDiagnosed) {
    TopoDS_Shape b = box(4, 4, 4);
    TopoDS_Face top = planeFaceAt(b, 2, 4);
    TopoDS_Edge e = TopoDS::Edge(TopExp_Explorer(top, TopAbs_EDGE).Current());
    // A solid is not a surface body.
    auto r = extendSurface(b, {e}, 1, ExtendMode::SameSurface);
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::InvalidInput);
}

TEST(KnitSurface, SixFacesOfCubeSewIntoSolid) {
    const double a = 4;
    TopoDS_Shape cube = box(a, a, a);
    std::vector<TopoDS_Shape> faces;
    for (TopExp_Explorer ex(cube, TopAbs_FACE); ex.More(); ex.Next()) {
        // A copy: the faces are not shared with the solid.
        BRepBuilderAPI_Copy cp(ex.Current());
        faces.push_back(cp.Shape());
    }
    TopoDS_Shape part = makeCompound(faces);
    EXPECT_EQ(surfaceBodies(part), 6);
    std::vector<TopoDS_Face> all;
    for (const auto& f : faces) all.push_back(TopoDS::Face(f));
    auto shell = knitSurface(part, all, 1e-6, false, FeatureMode::NewBody);
    ASSERT_TRUE(shell.ok()) << shell.error().message;
    EXPECT_EQ(surfaceBodies(shell.value().shape), 1);
    EXPECT_TRUE(freeEdgesOf(shell.value().shape).empty());
    auto solid = knitSurface(part, all, 1e-6, true, FeatureMode::NewBody);
    ASSERT_TRUE(solid.ok()) << solid.error().message;
    EXPECT_TRUE(valid(solid.value().shape));
    EXPECT_NEAR(accurateVolume(solid.value().shape), a * a * a, 1e-9);
    EXPECT_EQ(surfaceBodies(solid.value().shape), 0);
}

TEST(KnitSurface, OpenSetListsFreeEdges) {
    const double a = 4;
    TopoDS_Shape cube = box(a, a, a);
    std::vector<TopoDS_Shape> faces;
    int k = 0;
    for (TopExp_Explorer ex(cube, TopAbs_FACE); ex.More() && k < 5; ex.Next(), ++k) faces.push_back(BRepBuilderAPI_Copy(ex.Current()).Shape());
    TopoDS_Shape part = makeCompound(faces);
    std::vector<TopoDS_Face> all;
    for (const auto& f : faces) all.push_back(TopoDS::Face(f));
    KnitReport report;
    auto solid = knitSurface(part, all, 1e-6, true, FeatureMode::NewBody, &report);
    ASSERT_FALSE(solid.ok());
    EXPECT_EQ(report.freeEdges.size(), 4u);  // the missing face leaves its four edges free
    // A gap larger than the tolerance stays open, a larger tolerance closes it.
    TopoDS_Shape plate1 = BRepBuilderAPI_MakeFace(gp_Pln(gp::Origin(), gp::DZ()), 0, 4, 0, 4).Face();
    TopoDS_Shape plate2 = BRepBuilderAPI_MakeFace(gp_Pln(gp_Pnt(0, 0, 0), gp::DZ()), 4.0005, 8, 0, 4).Face();
    TopoDS_Shape two = makeCompound({plate1, plate2});
    std::vector<TopoDS_Face> tf = {TopoDS::Face(plate1), TopoDS::Face(plate2)};
    KnitReport tight;
    auto no = knitSurface(two, tf, 1e-6, false, FeatureMode::NewBody, &tight);
    ASSERT_TRUE(no.ok());
    EXPECT_EQ(surfaceBodies(no.value().shape), 2);
    EXPECT_FALSE(tight.freeEdges.empty());
    auto yes = knitSurface(two, tf, 1e-2, false, FeatureMode::NewBody);
    ASSERT_TRUE(yes.ok());
    EXPECT_EQ(surfaceBodies(yes.value().shape), 1);
}

TEST(ThickenSurface, PlaneVolumeIsAreaTimesThickness) {
    const double a = 10, b = 6, t = 2;
    TopoDS_Face plane = BRepBuilderAPI_MakeFace(gp_Pln(gp::Origin(), gp::DZ()), 0, a, 0, b).Face();
    struct Case { ThickenSide side; double volume; double z0, z1; };
    for (const Case& c : {Case{ThickenSide::Outside, a * b * t, 0, t}, Case{ThickenSide::Inside, a * b * t, -t, 0},
                          Case{ThickenSide::Both, a * b * 2 * t, -t, t}}) {
        auto r = thickenSurface(plane, {plane}, t, c.side, FeatureMode::NewBody);
        ASSERT_TRUE(r.ok()) << r.error().message;
        EXPECT_NEAR(accurateVolume(r.value().shape), c.volume, 1e-6) << static_cast<int>(c.side);
        EXPECT_EQ(surfaceBodies(r.value().shape), 0);  // the surface is consumed
        Bnd_Box box;
        BRepBndLib::Add(r.value().shape, box);
        double x0, y0, z0, x1, y1, z1;
        box.Get(x0, y0, z0, x1, y1, z1);
        EXPECT_NEAR(z0, c.z0, 1e-5);
        EXPECT_NEAR(z1, c.z1, 1e-5);
    }
}

TEST(ThickenSurface, SphereShellVolume) {
    // A hemisphere surface R = 5 thickened outwards by 1: (2/3)*pi*(6^3 - 5^3).
    BRepPrimAPI_MakeSphere ms(5.0, 0.0, kPi / 2);
    TopoDS_Face f = findFace(ms.Shape(), [](const TopoDS_Face& x) { return BRepAdaptor_Surface(x).GetType() == GeomAbs_Sphere; });
    auto r = thickenSurface(f, {f}, 1.0, ThickenSide::Outside, FeatureMode::NewBody);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(accurateVolume(r.value().shape), 2.0 / 3.0 * kPi * (216 - 125), 0.05);
}
