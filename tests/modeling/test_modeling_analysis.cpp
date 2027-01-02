// Geometry analysis (PART_LEVEL2_PLAN B6): every result against a formula or a body built by hand.

#include <bendcore/modeling/geometry_analysis.hpp>

#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepOffsetAPI_ThruSections.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <BRep_Builder.hxx>
#include <TopoDS_Compound.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <GeomAbs_SurfaceType.hxx>
#include <gp_Circ.hxx>
#include <gp_Pln.hxx>
#include <gp_Trsf.hxx>

#include <gtest/gtest.h>

#include <cmath>

using namespace bendcore::modeling::analysis;
namespace k = bendcore::kernel;

namespace {

constexpr double kPi = 3.14159265358979323846;

TopoDS_Shape box(double x, double y, double z, double dx, double dy, double dz) {
    return BRepPrimAPI_MakeBox(gp_Pnt(x, y, z), dx, dy, dz).Shape();
}

// Square frustum: bottom side a at z = 0, height h, walls leaning in by `deg`.
TopoDS_Shape frustum(double a, double h, double deg) {
    const double inset = h * std::tan(deg * kPi / 180.0);
    auto square = [](double half, double z) {
        BRepBuilderAPI_MakePolygon p;
        p.Add(gp_Pnt(-half, -half, z));
        p.Add(gp_Pnt(half, -half, z));
        p.Add(gp_Pnt(half, half, z));
        p.Add(gp_Pnt(-half, half, z));
        p.Close();
        return p.Wire();
    };
    BRepOffsetAPI_ThruSections loft(true, true);
    loft.AddWire(square(a / 2, 0.0));
    loft.AddWire(square(a / 2 - inset, h));
    loft.Build();
    return loft.Shape();
}

template <class T>
T ok(k::Result<T> r) {
    EXPECT_TRUE(r.ok()) << (r.ok() ? "" : r.error().message);
    return r.ok() ? std::move(r.value()) : T{};
}

}  // namespace

TEST(AnalysisDraft, TaperedPrismHasTheKnownAngle) {
    const TopoDS_Shape s = frustum(40.0, 20.0, 3.0);
    DraftParams p;
    p.pull = {0, 0, 1};
    p.thresholdDeg = 2.0;
    const DraftResult r = ok(analyzeDraft(s, p));
    ASSERT_EQ(r.faces.size(), 6u);
    std::size_t walls = 0;
    for (const DraftFace& f : r.faces) {
        if (std::fabs(f.minAngle - 3.0) < 1e-6 && std::fabs(f.maxAngle - 3.0) < 1e-6) {
            ++walls;
            EXPECT_EQ(f.cls, DraftClass::Positive);
        }
    }
    EXPECT_EQ(walls, 4u);
    EXPECT_EQ(r.faceCount[static_cast<int>(DraftClass::Negative)], 1u);   // the bottom looks against the pull
    EXPECT_EQ(r.faceCount[static_cast<int>(DraftClass::Positive)], 5u);   // four walls and the top
    // The same walls with a threshold of 5 degrees need more draft.
    p.thresholdDeg = 5.0;
    const DraftResult r2 = ok(analyzeDraft(s, p));
    EXPECT_EQ(r2.faceCount[static_cast<int>(DraftClass::Insufficient)], 4u);
    // Pulled the other way round every wall has -3 degrees.
    p.pull = {0, 0, -1};
    p.thresholdDeg = 2.0;
    const DraftResult r3 = ok(analyzeDraft(s, p));
    EXPECT_EQ(r3.faceCount[static_cast<int>(DraftClass::Negative)], 5u);
}

TEST(AnalysisDraft, StraightWallsAreVerticalAndAreaIsKept) {
    const TopoDS_Shape s = box(0, 0, 0, 10, 20, 30);
    DraftParams p;
    const DraftResult r = ok(analyzeDraft(s, p));
    EXPECT_EQ(r.faceCount[static_cast<int>(DraftClass::Vertical)], 4u);
    double total = 0;
    for (double a : r.area) total += a;
    EXPECT_NEAR(total, 2 * (10 * 20 + 10 * 30 + 20 * 30), 1e-6);
    EXPECT_FALSE(analyzeDraft(s, DraftParams{{0, 0, 0}}).ok());
}

TEST(AnalysisDirection, FromFacesEdgesAndAxes) {
    const TopoDS_Shape cyl = BRepPrimAPI_MakeCylinder(5.0, 10.0).Shape();
    auto topo = k::TopologyIndex::build(k::Shape(cyl));
    ASSERT_TRUE(topo.ok());
    int planes = 0, cylinders = 0;
    for (const auto& f : topo.value().faces()) {
        auto d = directionOfFace(f.face);
        ASSERT_TRUE(d.ok());
        EXPECT_NEAR(std::fabs(d.value()[2]), 1.0, 1e-12);
        (f.surface == k::SurfaceType::Plane ? planes : cylinders)++;
    }
    EXPECT_EQ(planes, 2);
    EXPECT_EQ(cylinders, 1);
    auto a = axisDirection("-y");
    ASSERT_TRUE(a.ok());
    EXPECT_EQ(a.value()[1], -1.0);
    EXPECT_FALSE(axisDirection("W").ok());
    EXPECT_FALSE(normalized({0, 0, 0}).ok());
}

TEST(AnalysisThickness, PlateAndSphericalShell) {
    const double t = 2.5;
    const TopoDS_Shape plate = box(0, 0, 0, 100, 60, t);
    ThicknessParams p;
    // The large faces of the plate (the faces looking along z).
    auto topo = k::TopologyIndex::build(k::Shape(plate));
    for (std::uint32_t i = 0; i < topo.value().faces().size(); ++i) {
        BRepAdaptor_Surface s(topo.value().faces()[i].face, false);
        if (s.GetType() == GeomAbs_Plane && std::fabs(s.Plane().Axis().Direction().Z()) > 0.5) p.faces.push_back(i);
    }
    ASSERT_EQ(p.faces.size(), 2u);
    ThicknessResult r = ok(analyzeThickness(plate, p));
    EXPECT_NEAR(r.minThickness, t, 1e-6);
    EXPECT_NEAR(r.maxThickness, t, 1e-6);
    // All faces: the thinnest place is still the plate thickness, the side faces measure the extent.
    p.faces.clear();
    p.thinBelow = 3.0;
    r = ok(analyzeThickness(plate, p));
    EXPECT_NEAR(r.minThickness, t, 1e-6);
    EXPECT_NEAR(r.maxThickness, 100.0, 1e-6);
    EXPECT_GT(r.thin, 0u);
    EXPECT_EQ(r.thinFaces.size(), 2u);

    const TopoDS_Shape shell = BRepAlgoAPI_Cut(BRepPrimAPI_MakeSphere(10.0).Shape(), BRepPrimAPI_MakeSphere(8.0).Shape()).Shape();
    ThicknessParams q;
    const ThicknessResult s = ok(analyzeThickness(shell, q));
    EXPECT_NEAR(s.minThickness, 2.0, 1e-6);
    EXPECT_NEAR(s.maxThickness, 2.0, 1e-6);
    ThicknessParams bad;
    bad.faces = {99};
    EXPECT_FALSE(analyzeThickness(plate, bad).ok());
}

TEST(AnalysisCurvature, SphereCylinderPlane) {
    const double R = 5.0;
    CurvatureParams p;
    const CurvatureResult sph = ok(analyzeCurvature(BRepPrimAPI_MakeSphere(R).Shape(), p));
    EXPECT_NEAR(sph.minGaussian, 1.0 / (R * R), 1e-9);
    EXPECT_NEAR(sph.maxGaussian, 1.0 / (R * R), 1e-9);
    EXPECT_NEAR(sph.minMean, 1.0 / R, 1e-9);
    EXPECT_NEAR(sph.maxMean, 1.0 / R, 1e-9);

    const double r = 3.0;
    const CurvatureResult cyl = ok(analyzeCurvature(BRepPrimAPI_MakeCylinder(r, 10.0).Shape(), p));
    EXPECT_NEAR(cyl.minGaussian, 0.0, 1e-9);
    EXPECT_NEAR(cyl.maxGaussian, 0.0, 1e-9);
    EXPECT_NEAR(cyl.maxMean, 1.0 / (2 * r), 1e-9);
    EXPECT_NEAR(cyl.minMean, 0.0, 1e-9);  // the two plane caps

    const CurvatureResult pl = ok(analyzeCurvature(box(0, 0, 0, 4, 5, 6), p));
    EXPECT_EQ(pl.minGaussian, 0.0);
    EXPECT_EQ(pl.maxMean, 0.0);
    // A concave surface (the wall of a hole) is negative.
    const TopoDS_Shape holed = BRepAlgoAPI_Cut(box(-10, -10, 0, 20, 20, 10), BRepPrimAPI_MakeCylinder(r, 10.0).Shape()).Shape();
    const CurvatureResult h = ok(analyzeCurvature(holed, p));
    EXPECT_NEAR(h.minMean, -1.0 / (2 * r), 1e-9);
}

TEST(AnalysisComb, ArcHasTheCurvatureOfItsRadius) {
    const double R = 12.0;
    const TopoDS_Edge arc = BRepBuilderAPI_MakeEdge(gp_Circ(gp_Ax2(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)), R), 0.0, kPi / 2).Edge();
    CombParams p;
    p.scale = 30.0;
    p.density = 20;
    const CombResult c = ok(curvatureComb(arc, {}, p));
    ASSERT_EQ(c.edges.size(), 1u);
    ASSERT_EQ(c.edges[0].hairs.size(), 20u);
    for (const CombHair& h : c.edges[0].hairs) {
        EXPECT_NEAR(h.curvature, 1.0 / R, 1e-12);
        const double len = std::sqrt(std::pow(h.tip[0] - h.base[0], 2) + std::pow(h.tip[1] - h.base[1], 2) + std::pow(h.tip[2] - h.base[2], 2));
        EXPECT_NEAR(len, p.scale / R, 1e-9);
        // The hair points away from the centre (the origin).
        const double outward = h.base[0] * (h.tip[0] - h.base[0]) + h.base[1] * (h.tip[1] - h.base[1]);
        EXPECT_GT(outward, 0.0);
    }
    EXPECT_NEAR(c.edges[0].minRadius, R, 1e-9);
    const TopoDS_Edge line = BRepBuilderAPI_MakeEdge(gp_Pnt(0, 0, 0), gp_Pnt(10, 0, 0)).Edge();
    const CombResult l = ok(curvatureComb(line, {}, p));
    EXPECT_EQ(l.maxCurvature, 0.0);
    CombParams bad;
    bad.density = 1;
    EXPECT_FALSE(curvatureComb(arc, {}, bad).ok());
    EXPECT_FALSE(curvatureComb(arc, {7}, p).ok());
}

TEST(AnalysisCheck, SoundBodyHasNoFindings) {
    CheckParams p;
    const CheckResult r = ok(checkGeometry(box(0, 0, 0, 10, 10, 10), p));
    EXPECT_TRUE(r.valid);
    EXPECT_TRUE(r.items.empty());
}

TEST(AnalysisCheck, FindsTheSmallEdgeOfKnownLength) {
    // A prism of a polygon with one short side of 0.02 mm.
    BRepBuilderAPI_MakePolygon poly;
    poly.Add(gp_Pnt(0, 0, 0));
    poly.Add(gp_Pnt(10, 0, 0));
    poly.Add(gp_Pnt(10, 10, 0));
    poly.Add(gp_Pnt(10, 10.02, 0));
    poly.Add(gp_Pnt(0, 10.02, 0));
    poly.Close();
    const TopoDS_Shape prism = BRepPrimAPI_MakePrism(BRepBuilderAPI_MakeFace(poly.Wire()).Face(), gp_Vec(0, 0, 5)).Shape();
    CheckParams p;
    p.smallEdge = 0.05;
    const CheckResult r = ok(checkGeometry(prism, p));
    // The polygon has collinear points: the edges of 0.02 mm are the short side on the bottom and on the top.
    std::size_t small = 0;
    for (const CheckItem& i : r.items)
        if (i.category == CheckCategory::SmallEdge) {
            ++small;
            EXPECT_NEAR(i.value, 0.02, 1e-9);
        }
    EXPECT_EQ(small, 2u);
    EXPECT_EQ(r.count(CheckCategory::Gap), 0u);
}

TEST(AnalysisCheck, FindsTheGapOfKnownWidth) {
    const double g = 0.05;
    BRep_Builder b;
    TopoDS_Compound c;
    b.MakeCompound(c);
    b.Add(c, BRepBuilderAPI_MakeFace(gp_Pln(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)), 0, 10, 0, 10).Face());
    b.Add(c, BRepBuilderAPI_MakeFace(gp_Pln(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)), 10 + g, 20 + g, 0, 10).Face());
    CheckParams p;
    p.gapTolerance = 0.1;
    p.smallEdge = 0.0;
    const CheckResult r = ok(checkGeometry(c, p));
    EXPECT_EQ(r.count(CheckCategory::FreeEdge), 8u);
    ASSERT_GE(r.count(CheckCategory::Gap), 1u);
    for (const CheckItem& i : r.items)
        if (i.category == CheckCategory::Gap) EXPECT_NEAR(i.value, g, 1e-9);
    p.gapTolerance = 0.01;  // narrower than the gap: not a gap for this tolerance
    EXPECT_EQ(ok(checkGeometry(c, p)).count(CheckCategory::Gap), 0u);
}

TEST(AnalysisCheck, FindsOverlappingSolids) {
    BRep_Builder b;
    TopoDS_Compound c;
    b.MakeCompound(c);
    b.Add(c, box(0, 0, 0, 10, 10, 10));
    b.Add(c, box(5, 5, 5, 10, 10, 10));
    const CheckResult r = ok(checkGeometry(c, CheckParams{}));
    EXPECT_GE(r.count(CheckCategory::SelfIntersection), 1u);
    CheckParams off;
    off.selfIntersection = false;
    EXPECT_EQ(ok(checkGeometry(c, off)).count(CheckCategory::SelfIntersection), 0u);
}

TEST(AnalysisCompare, ShiftedCubeDeviatesByTheShift) {
    const double a = 10.0, d = 0.7;
    const TopoDS_Shape cube = box(0, 0, 0, a, a, a);
    const TopoDS_Shape shifted = box(d, 0, 0, a, a, a);
    CompareParams p;
    p.twoSided = true;
    const CompareResult r = ok(compareShapes(shifted, cube, p));
    EXPECT_NEAR(r.maxDeviation, d, 1e-9);
    EXPECT_NEAR(r.reverseMax, d, 1e-9);
    // Half of the vertices are on the displaced faces (distance d), half lie in the faces of the cube.
    EXPECT_NEAR(r.meanDeviation, d / 2, 1e-9);
    EXPECT_NEAR(r.maxSigned, d, 1e-9);
    EXPECT_TRUE(r.isSigned);
    std::size_t total = 0;
    for (std::size_t h : r.histogram) total += h;
    EXPECT_EQ(total, 24u);  // 6 faces with 4 vertices each: half of them on the far side
    EXPECT_EQ(r.histogram.front(), 12u);
    EXPECT_EQ(r.histogram.back(), 12u);
    // The same body: no deviation.
    EXPECT_NEAR(ok(compareShapes(cube, cube, CompareParams{})).maxDeviation, 0.0, 1e-9);
}

TEST(AnalysisCompare, LargerCubeCornersAreFarthest) {
    const double a = 10.0, d = 1.5;
    const CompareResult r = ok(compareShapes(box(0, 0, 0, a + d, a + d, a + d), box(0, 0, 0, a, a, a), CompareParams{}));
    EXPECT_NEAR(r.maxDeviation, std::sqrt(3.0) * d, 1e-9);
    EXPECT_GT(r.minSigned, -1e-9);  // material added only
    // The smaller cube lies inside the larger one: negative.
    const CompareResult in = ok(compareShapes(box(0, 0, 0, a, a, a), box(0, 0, 0, a + d, a + d, a + d), CompareParams{}));
    EXPECT_LT(in.minSigned, 0.0);
}

TEST(AnalysisUndercut, SlotInTheWallIsFoundAndSmoothPrismIsClean) {
    const TopoDS_Shape block = box(0, 0, 0, 100, 100, 50);
    UndercutParams p;
    EXPECT_FALSE(ok(analyzeUndercut(block, p)).any());
    // A groove 5 mm deep in the wall x = 0, between z = 20 and z = 30, along the whole wall.
    const TopoDS_Shape grooved = BRepAlgoAPI_Cut(block, box(-1, -1, 20, 6, 102, 10)).Shape();
    const UndercutResult r = ok(analyzeUndercut(grooved, p));
    ASSERT_TRUE(r.any());
    EXPECT_EQ(r.faces.size(), 3u);  // the roof, the floor and the back of the groove
    for (const UndercutFace& f : r.faces) EXPECT_NEAR(f.blockedRatio, 1.0, 1e-9);
    EXPECT_NEAR(r.boxMax[0] - r.boxMin[0], 5.0, 1e-6);   // depth into the wall
    EXPECT_NEAR(r.boxMax[2] - r.boxMin[2], 10.0, 1e-6);  // height of the groove
    EXPECT_NEAR(r.blockedArea, 100.0 * 5 * 2 + 100.0 * 10, 1e-6);
    // One tool along the pull direction only: the bottom of the block now looks against it as well.
    p.bothSides = false;
    const UndercutResult one = ok(analyzeUndercut(block, p));
    EXPECT_TRUE(one.any());
}
