// Surface modelling, part 2 (B4b): trim, cut with a surface, replace face, ruled surface, delete face with a
// patch, mid surface. References are formulas, not the code under test: the areas of the parts of a rectangle cut
// by a plane, a cube cut in the middle a^3/2, a cube whose top face is replaced by an inclined plane (a prism:
// the mean height), a strip L*w, a rectangle with a hole patched back to a*b, the mid surface of a plate a*b at
// the height t/2 and of a tube 2*pi*(R+r)/2*h.

#include "features_test_util.hpp"

#include <bendcore/modeling/surfaces.hpp>

#include <BRepAlgoAPI_Cut.hxx>
#include <BRepBndLib.hxx>
#include <BRepTools.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRep_Builder.hxx>
#include <Bnd_Box.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Shell.hxx>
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

double solidsVolume(const TopoDS_Shape& s) {
    double v = 0.0;
    for (TopExp_Explorer ex(s, TopAbs_SOLID); ex.More(); ex.Next()) v += accurateVolume(ex.Current());
    return v;
}

TopoDS_Shape compound(const std::vector<TopoDS_Shape>& parts) {
    TopoDS_Compound c;
    BRep_Builder b;
    b.MakeCompound(c);
    for (const auto& p : parts) b.Add(c, p);
    return c;
}

TopoDS_Face planeFace(const gp_Pnt& at, const gp_Dir& normal, double half = 100.0) {
    return BRepBuilderAPI_MakeFace(gp_Pln(at, normal), -half, half, -half, half).Face();
}

Bnd_Box boxOf(const TopoDS_Shape& s) {
    Bnd_Box b;
    BRepBndLib::Add(s, b);
    return b;
}

int surfaceCount(const TopoDS_Shape& s) { return static_cast<int>(partBodiesOf(s).surfaces.size()); }
int solidCount(const TopoDS_Shape& s) { return static_cast<int>(partBodiesOf(s).solids.size()); }

double surfacesArea(const TopoDS_Shape& s) {
    double a = 0.0;
    for (const auto& b : partBodiesOf(s).surfaces) a += accurateArea(b);
    return a;
}

}  // namespace

// ---------------------------------------------------------------- trim

TEST(SurfaceTrim, PlaneTrimsARectangleIntoTheAreasOfItsParts) {
    const double a = 10, b = 6, c = 4;
    const TopoDS_Face rectangle = rect(0, 0, a, b).face;
    const TopoDS_Face tool = planeFace(gp_Pnt(c, 0, 0), gp::DX());  // normal +X
    TrimParams p;
    p.faces = {rectangle};
    p.tools = {tool};
    p.keep = SurfaceSide::Positive;
    auto r = trimSurface(rectangle, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(surfacesArea(r.value().shape), (a - c) * b, 1e-6);
    EXPECT_TRUE(valid(r.value().shape));
    p.keep = SurfaceSide::Negative;
    r = trimSurface(rectangle, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(surfacesArea(r.value().shape), c * b, 1e-6);
    p.keep = SurfaceSide::All;
    r = trimSurface(rectangle, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(surfacesArea(r.value().shape), a * b, 1e-6);
    EXPECT_EQ(surfaceCount(r.value().shape), 1) << "the parts share the cut edge: one shell";
    EXPECT_EQ(count(r.value().shape, TopAbs_FACE), 2);
}

TEST(SurfaceTrim, ToolThatMissesTheSurfaceIsDiagnosed) {
    const TopoDS_Face rectangle = rect(0, 0, 10, 6).face;
    TrimParams p;
    p.faces = {rectangle};
    p.tools = {planeFace(gp_Pnt(50, 0, 0), gp::DX())};
    auto r = trimSurface(rectangle, p);
    ASSERT_FALSE(r.ok());
    EXPECT_NE(r.error().message.find("intersect"), std::string::npos) << r.error().message;
}

TEST(SurfaceTrim, MutualTrimOfTwoCrossingRectangles) {
    const TopoDS_Face a = rect(0, 0, 10, 10).face;  // z = 0
    // The second rectangle stands in the plane y = 5: x in [-5, 15], z in [-5, 5]; its normal is +Y.
    const TopoDS_Face b = BRepBuilderAPI_MakeFace(gp_Pln(gp_Ax3(gp_Pnt(0, 5, 0), gp::DY(), gp::DX())), -5, 15, -5, 5).Face();
    const TopoDS_Shape part = compound({a, b});
    TrimParams p;
    p.faces = {a};
    p.tools = {b};
    p.mutual = true;
    p.extend = true;  // each surface continues past its edge to divide the other
    p.keep = SurfaceSide::All;
    p.keepTool = SurfaceSide::All;
    auto r = trimSurface(part, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(count(r.value().shape, TopAbs_FACE), 4);
    EXPECT_NEAR(surfacesArea(r.value().shape), 100.0 + 200.0, 1e-6);
    p.keep = SurfaceSide::Positive;
    p.keepTool = SurfaceSide::Positive;
    r = trimSurface(part, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(surfaceCount(r.value().shape), 2);
    EXPECT_NEAR(surfacesArea(r.value().shape), 50.0 + 100.0, 1e-6);
    // The kept part of the first rectangle is on the side y > 5.
    const Bnd_Box box = boxOf(r.value().shape);
    double x0, y0, z0, x1, y1, z1;
    box.Get(x0, y0, z0, x1, y1, z1);
    EXPECT_GE(y1, 10 - 1e-6);
}

TEST(SurfaceTrim, SurfaceCannotBeTrimmedByItself) {
    const TopoDS_Face rectangle = rect(0, 0, 10, 6).face;
    TrimParams p;
    p.faces = {rectangle};
    p.tools = {rectangle};
    auto r = trimSurface(rectangle, p);
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::InvalidInput);
}

// ---------------------------------------------------------------- cut with a surface

TEST(SurfaceCut, CubeCutByAMiddlePlaneKeepsHalfTheVolume) {
    const double a = 10;
    const TopoDS_Shape cube = box(a, a, a);
    const TopoDS_Face tool = planeFace(gp_Pnt(0, 0, a / 2), gp::DZ());
    const TopoDS_Shape part = compound({cube, tool});
    CutParams p;
    p.tools = {tool};
    auto r = cutWithSurface(part, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(solidsVolume(r.value().shape), a * a * a / 2, 1e-6);
    EXPECT_TRUE(valid(r.value().shape));
    // The default removes the material on the side of the normal: the lower half stays.
    double x0, y0, z0, x1, y1, z1;
    boxOf(partBodiesOf(r.value().shape).solids.front()).Get(x0, y0, z0, x1, y1, z1);
    EXPECT_NEAR(z1, a / 2, 1e-6);
    EXPECT_EQ(surfaceCount(r.value().shape), 1) << "the tool surface stays";
    p.flip = true;
    r = cutWithSurface(part, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(solidsVolume(r.value().shape), a * a * a / 2, 1e-6);
    boxOf(partBodiesOf(r.value().shape).solids.front()).Get(x0, y0, z0, x1, y1, z1);
    EXPECT_NEAR(z0, a / 2, 1e-6);
    p.keepSurface = false;
    r = cutWithSurface(part, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(surfaceCount(r.value().shape), 0);
}

TEST(SurfaceCut, InclinedPlaneGivesThePrismVolume) {
    const double a = 10;
    const TopoDS_Shape cube = box(a, a, a);
    // z = a - x/2: the heights a and a/2 at the two sides.
    const gp_Dir n(0.5, 0, 1);
    const TopoDS_Face tool = planeFace(gp_Pnt(0, 0, a), n);
    CutParams p;
    p.tools = {tool};
    auto r = cutWithSurface(compound({cube, tool}), p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(solidsVolume(r.value().shape), a * a * (a + a / 2) / 2, 1e-6);
}

TEST(SurfaceCut, SurfaceThatDoesNotReachThroughNeedsExtension) {
    const double a = 10;
    const TopoDS_Shape cube = box(a, a, a);
    const TopoDS_Face small = BRepBuilderAPI_MakeFace(gp_Pln(gp_Pnt(0, 0, 5), gp::DZ()), 2, 4, 2, 4).Face();
    CutParams p;
    p.tools = {small};
    auto r = cutWithSurface(compound({cube, small}), p);
    ASSERT_FALSE(r.ok());
    p.extend = true;
    r = cutWithSurface(compound({cube, small}), p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(solidsVolume(r.value().shape), a * a * a / 2, 1e-6);
}

// ---------------------------------------------------------------- replace face

namespace {
TopoDS_Face topFace(const TopoDS_Shape& cube, double z) { return planeFaceAt(cube, 2, z); }
}  // namespace

TEST(SurfaceReplaceFace, TopFaceReplacedByInclinedPlaneGivesTheMeanHeightPrism) {
    const double a = 10;
    const TopoDS_Shape cube = box(a, a, a);
    const TopoDS_Face top = topFace(cube, a);
    ASSERT_FALSE(top.IsNull());
    struct Case {
        gp_Pnt at;
        gp_Dir n;
        double volume;
    };
    // z = a - x/2 cuts (mean height 7.5), z = a + x/2 grows (12.5), z = a + (x - 5)/2 does both (10).
    const Case cases[] = {{gp_Pnt(0, 0, a), gp_Dir(0.5, 0, 1), a * a * 7.5},
                          {gp_Pnt(0, 0, a), gp_Dir(-0.5, 0, 1), a * a * 12.5},
                          {gp_Pnt(5, 0, a), gp_Dir(-0.5, 0, 1), a * a * 10.0}};
    for (const Case& c : cases) {
        const TopoDS_Face surface = planeFace(c.at, c.n);
        auto r = replaceFace(compound({cube, surface}), {top}, {surface}, false);
        ASSERT_TRUE(r.ok()) << r.error().message;
        EXPECT_NEAR(solidsVolume(r.value().shape), c.volume, 1e-6 * c.volume);
        EXPECT_TRUE(valid(r.value().shape));
        EXPECT_EQ(solidCount(r.value().shape), 1);
        EXPECT_EQ(surfaceCount(r.value().shape), 0) << "the surface is consumed";
    }
}

TEST(SurfaceReplaceFace, KeepSurfaceLeavesTheSurfaceBody) {
    const double a = 10;
    const TopoDS_Shape cube = box(a, a, a);
    const TopoDS_Face surface = planeFace(gp_Pnt(0, 0, 8), gp::DZ());
    auto r = replaceFace(compound({cube, surface}), {topFace(cube, a)}, {surface}, true);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(solidsVolume(r.value().shape), a * a * 8, 1e-6);
    EXPECT_EQ(surfaceCount(r.value().shape), 1);
}

TEST(SurfaceReplaceFace, SurfaceThatDoesNotOverlapTheFaceNamesTheFace) {
    const double a = 10;
    const TopoDS_Shape cube = box(a, a, a);
    const TopoDS_Face top = topFace(cube, a);
    const TopoDS_Face far = BRepBuilderAPI_MakeFace(gp_Pln(gp_Pnt(50, 50, 9), gp::DZ()), 0, 5, 0, 5).Face();
    FaceReport report;
    auto r = replaceFace(compound({cube, far}), {top}, {far}, false, &report);
    ASSERT_FALSE(r.ok());
    ASSERT_EQ(report.faces.size(), 1u);
    EXPECT_TRUE(report.faces.front().IsSame(top));
}

TEST(SurfaceReplaceFace, FaceOfASurfaceBodyIsRejected) {
    const TopoDS_Shape cube = box(10, 10, 10);
    const TopoDS_Face surface = planeFace(gp_Pnt(0, 0, 8), gp::DZ());
    auto r = replaceFace(compound({cube, surface}), {surface}, {surface}, false);
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::InvalidInput);
}

// ---------------------------------------------------------------- ruled surface

TEST(SurfaceRuled, NormalRulingsFromAnEdgeGiveLengthTimesWidth) {
    const double L = 10, W = 6, H = 4, w = 3;
    const TopoDS_Shape block = box(L, W, H);
    const TopoDS_Face top = topFace(block, H);
    const TopoDS_Edge edge = edgeThrough(block, gp_Pnt(0, 0, H), gp_Pnt(L, 0, H));
    ASSERT_FALSE(edge.IsNull());
    RuledParams p;
    p.type = RuledType::Normal;
    p.length = w;
    p.supports = {top};
    auto r = ruledSurface(block, {edge}, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(surfacesArea(r.value().shape), L * w, 1e-6);
    double x0, y0, z0, x1, y1, z1;
    boxOf(partBodiesOf(r.value().shape).surfaces.front()).Get(x0, y0, z0, x1, y1, z1);
    EXPECT_NEAR(z0, H, 1e-6);
    EXPECT_NEAR(z1, H + w, 1e-6) << "along the outward normal of the face";
    p.flip = true;
    r = ruledSurface(block, {edge}, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    boxOf(partBodiesOf(r.value().shape).surfaces.front()).Get(x0, y0, z0, x1, y1, z1);
    EXPECT_NEAR(z0, H - w, 1e-6);
}

TEST(SurfaceRuled, TangentAndAngledRulingsContinueTheFaceOutwards) {
    const double L = 10, W = 6, H = 4, w = 3;
    const TopoDS_Shape block = box(L, W, H);
    const TopoDS_Face top = topFace(block, H);
    const TopoDS_Edge edge = edgeThrough(block, gp_Pnt(0, 0, H), gp_Pnt(L, 0, H));
    RuledParams p;
    p.type = RuledType::Tangent;
    p.length = w;
    p.supports = {top};
    auto r = ruledSurface(block, {edge}, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(surfacesArea(r.value().shape), L * w, 1e-6);
    double x0, y0, z0, x1, y1, z1;
    boxOf(partBodiesOf(r.value().shape).surfaces.front()).Get(x0, y0, z0, x1, y1, z1);
    EXPECT_NEAR(y0, -w, 1e-6) << "away from the face, in its plane";
    EXPECT_NEAR(y1, 0.0, 1e-6);
    EXPECT_NEAR(z0, H, 1e-6);
    EXPECT_NEAR(z1, H, 1e-6);
    p.type = RuledType::Angle;
    p.angle = kPi / 4;
    r = ruledSurface(block, {edge}, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(surfacesArea(r.value().shape), L * w, 1e-6);
    boxOf(partBodiesOf(r.value().shape).surfaces.front()).Get(x0, y0, z0, x1, y1, z1);
    EXPECT_NEAR(y0, -w * std::sqrt(0.5), 1e-6);
    EXPECT_NEAR(z1, H + w * std::sqrt(0.5), 1e-6);
}

TEST(SurfaceRuled, TangentRulingsFromACircleMakeAnAnnulus) {
    const double R = 5, h = 8, w = 3;
    const TopoDS_Shape cylinder = BRepPrimAPI_MakeCylinder(R, h).Shape();
    const TopoDS_Face top = topFace(cylinder, h);
    TopoDS_Edge circle;
    for (TopExp_Explorer ex(top, TopAbs_EDGE); ex.More(); ex.Next()) circle = TopoDS::Edge(ex.Current());
    RuledParams p;
    p.type = RuledType::Tangent;
    p.length = w;
    p.supports = {top};
    auto r = ruledSurface(cylinder, {circle}, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    const double expected = kPi * ((R + w) * (R + w) - R * R);
    EXPECT_NEAR(surfacesArea(r.value().shape), expected, 1e-4 * expected);
    p.type = RuledType::Normal;
    r = ruledSurface(cylinder, {circle}, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(surfacesArea(r.value().shape), 2 * kPi * R * w, 1e-6 * 2 * kPi * R * w);
}

TEST(SurfaceRuled, EdgeOfASolidWithoutASupportingFaceIsDiagnosed) {
    const TopoDS_Shape block = box(10, 6, 4);
    const TopoDS_Edge edge = edgeThrough(block, gp_Pnt(0, 0, 4), gp_Pnt(10, 0, 4));
    RuledParams p;
    auto r = ruledSurface(block, {edge}, p);
    ASSERT_FALSE(r.ok());
    EXPECT_NE(r.error().message.find("supports"), std::string::npos) << r.error().message;
    p.length = 0;
    r = ruledSurface(block, {edge}, p);
    ASSERT_FALSE(r.ok());
}

// ---------------------------------------------------------------- delete face

TEST(SurfaceDeleteFace, TopOfABoxIsPatchedBackOrLeftOpen) {
    const double a = 10, b = 6, c = 4;
    const TopoDS_Shape block = box(a, b, c);
    const TopoDS_Face top = topFace(block, c);
    auto r = deleteFace(block, {top}, PatchMode::Patch);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(solidCount(r.value().shape), 1);
    EXPECT_NEAR(solidsVolume(r.value().shape), a * b * c, 1e-6);
    EXPECT_NEAR(accurateArea(r.value().shape), 2 * (a * b + a * c + b * c), 1e-6);
    EXPECT_TRUE(valid(r.value().shape));
    r = deleteFace(block, {top}, PatchMode::Open);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(solidCount(r.value().shape), 0);
    ASSERT_EQ(surfaceCount(r.value().shape), 1);
    EXPECT_NEAR(accurateArea(r.value().shape), 2 * (a * b + a * c + b * c) - a * b, 1e-6);
    EXPECT_EQ(freeEdgesOf(r.value().shape).size(), 4u);
}

TEST(SurfaceDeleteFace, DiscInARectangleWithAHoleIsPatchedToTheWholeRectangle) {
    const double a = 20, b = 12, r0 = 3;
    const TopoDS_Face plate = rect(0, 0, a, b, 0.0, r0, 8, 6).face;
    TopoDS_Wire hole;
    for (TopExp_Explorer ex(plate, TopAbs_WIRE); ex.More(); ex.Next())
        if (!ex.Current().IsSame(BRepTools::OuterWire(plate))) hole = TopoDS::Wire(ex.Current());
    ASSERT_FALSE(hole.IsNull());
    const TopoDS_Face disc = BRepBuilderAPI_MakeFace(gp_Pln(gp_Pnt(0, 0, 0), gp::DZ()), TopoDS::Wire(hole.Reversed())).Face();
    TopoDS_Shell shell;
    BRep_Builder bb;
    bb.MakeShell(shell);
    bb.Add(shell, plate);
    bb.Add(shell, disc);
    EXPECT_NEAR(accurateArea(shell), a * b, 1e-6);
    ASSERT_EQ(freeEdgesOf(shell).size(), 4u) << "the disc closes the hole";
    auto r = deleteFace(shell, {disc}, PatchMode::Patch);
    ASSERT_TRUE(r.ok()) << r.error().message;
    ASSERT_EQ(surfaceCount(r.value().shape), 1);
    EXPECT_NEAR(accurateArea(r.value().shape), a * b, 1e-6);
    EXPECT_EQ(freeEdgesOf(r.value().shape).size(), 4u);
    EXPECT_TRUE(valid(r.value().shape));
    r = deleteFace(shell, {disc}, PatchMode::Open);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(accurateArea(r.value().shape), a * b - kPi * r0 * r0, 1e-6);
}

TEST(SurfaceDeleteFace, TangentPatchOfACylinderTopIsADomeOverTheDisc) {
    const double R = 5, h = 10;
    const TopoDS_Shape cylinder = BRepPrimAPI_MakeCylinder(R, h).Shape();
    const TopoDS_Face top = topFace(cylinder, h);
    auto r = deleteFace(cylinder, {top}, PatchMode::Patch, BoundaryContinuity::G1);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(solidCount(r.value().shape), 1);
    EXPECT_GT(solidsVolume(r.value().shape), kPi * R * R * h);
    EXPECT_TRUE(valid(r.value().shape));
}

TEST(SurfaceDeleteFace, EveryFaceChosenOrNoFaceIsDiagnosed) {
    const TopoDS_Face f = rect(0, 0, 4, 4).face;
    auto r = deleteFace(f, {f}, PatchMode::Patch);
    ASSERT_FALSE(r.ok());
    r = deleteFace(f, {}, PatchMode::Patch);
    ASSERT_FALSE(r.ok());
}

// ---------------------------------------------------------------- mid surface

TEST(SurfaceMid, PlateGivesItsMiddlePlane) {
    const double a = 40, b = 30, t = 2;
    const TopoDS_Shape plate = box(a, b, t);
    auto found = findMidSurfacePairs(plate, {}, 5.0);
    ASSERT_TRUE(found.ok()) << found.error().message;
    ASSERT_EQ(found.value().size(), 1u);
    EXPECT_NEAR(found.value().front().thickness, t, 1e-9);
    auto r = midSurface(plate, {{found.value().front().first, found.value().front().second}});
    ASSERT_TRUE(r.ok()) << r.error().message;
    ASSERT_EQ(surfaceCount(r.value().shape), 1);
    EXPECT_NEAR(surfacesArea(r.value().shape), a * b, 1e-6);
    double x0, y0, z0, x1, y1, z1;
    boxOf(partBodiesOf(r.value().shape).surfaces.front()).Get(x0, y0, z0, x1, y1, z1);
    EXPECT_NEAR(z0, t / 2, 1e-6);
    EXPECT_NEAR(z1, t / 2, 1e-6);
    EXPECT_EQ(solidCount(r.value().shape), 1) << "the solid stays";
    // Below the threshold nothing is found.
    found = findMidSurfacePairs(plate, {}, 1.0);
    ASSERT_TRUE(found.ok());
    EXPECT_TRUE(found.value().empty());
}

TEST(SurfaceMid, TubeGivesTheMeanCylinder) {
    const double R = 10, r = 8, h = 20;
    const TopoDS_Shape tube = BRepAlgoAPI_Cut(BRepPrimAPI_MakeCylinder(R, h).Shape(), BRepPrimAPI_MakeCylinder(r, h).Shape()).Shape();
    auto found = findMidSurfacePairs(tube, {}, 3.0);
    ASSERT_TRUE(found.ok()) << found.error().message;
    ASSERT_EQ(found.value().size(), 1u) << "the wall pair; the rings are not offsets of each other at this threshold";
    EXPECT_NEAR(found.value().front().thickness, R - r, 1e-7);
    auto m = midSurface(tube, {{found.value().front().first, found.value().front().second}});
    ASSERT_TRUE(m.ok()) << m.error().message;
    const double expected = 2 * kPi * (R + r) / 2 * h;
    EXPECT_NEAR(surfacesArea(m.value().shape), expected, 1e-5 * expected);
}

TEST(SurfaceMid, FacesThatAreNoOffsetPairAreNamed) {
    const TopoDS_Shape block = box(40, 30, 2);
    const TopoDS_Face top = topFace(block, 2);
    const TopoDS_Face side = planeFaceAt(block, 0, 0.0);
    ASSERT_FALSE(side.IsNull());
    FaceReport report;
    auto r = midSurface(block, {{top, side}}, &report);
    ASSERT_FALSE(r.ok());
    ASSERT_EQ(report.faces.size(), 2u);
    r = midSurface(block, {});
    ASSERT_FALSE(r.ok());
}
