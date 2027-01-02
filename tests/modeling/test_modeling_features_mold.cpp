// Injection moulds (PART_LEVEL2_PLAN D1, docs/modeling/MOLDS.md). References are formulas, not the code under
// test: the volume of a body scaled by (1+sx)(1+sy)(1+sz), the circles of the silhouette of a cylinder, the
// bottom contour of a drafted box, the areas of the ring and the patch of the parting surface, the balance
// blank = matrix + punch + part (+ signs), the volume of a sign.

#include "features_test_util.hpp"

#include <bendcore/modeling/mold.hpp>
#include <bendcore/modeling/surfaces.hpp>

#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepOffsetAPI_ThruSections.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <Bnd_Box.hxx>
#include <BRep_Builder.hxx>
#include <TopoDS_Compound.hxx>
#include <gtest/gtest.h>

using namespace ft;

namespace {

constexpr double kPi = 3.14159265358979323846;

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

double length(const TopoDS_Shape& e) {
    GProp_GProps p;
    BRepGProp::LinearProperties(e, p);
    return p.Mass();
}


gp_Pnt edgeCentre(const TopoDS_Edge& e) {
    GProp_GProps p;
    BRepGProp::LinearProperties(e, p);
    return p.CentreOfMass();
}

TopoDS_Wire rectangleWire(double half, double z) {
    BRepBuilderAPI_MakePolygon poly;
    poly.Add(gp_Pnt(-half, -half, z));
    poly.Add(gp_Pnt(half, -half, z));
    poly.Add(gp_Pnt(half, half, z));
    poly.Add(gp_Pnt(-half, half, z));
    poly.Close();
    return poly.Wire();
}

// Truncated pyramid: a square of half-side a at z = 0 and of half-side b at z = h (a ruled loft).
TopoDS_Shape frustum(double a, double b, double h) {
    BRepOffsetAPI_ThruSections loft(true, true);
    loft.AddWire(rectangleWire(a, 0));
    loft.AddWire(rectangleWire(b, h));
    loft.Build();
    return loft.Shape();
}

// Two frusta glued at the widest section: half-side a at the ends, A in the middle, height 2 h.
TopoDS_Shape pillow(double a, double wide, double h) {
    BRepOffsetAPI_ThruSections loft(true, true);
    loft.AddWire(rectangleWire(a, 0));
    loft.AddWire(rectangleWire(wide, h));
    loft.AddWire(rectangleWire(a, 2 * h));
    loft.Build();
    return loft.Shape();
}

double frustumVolume(double a, double b, double h) {
    const double s0 = 4 * a * a, s1 = 4 * b * b;
    return h / 3.0 * (s0 + s1 + std::sqrt(s0 * s1));
}

TopoDS_Shape cylinderZ(double r, double h) { return BRepPrimAPI_MakeCylinder(r, h).Shape(); }

TopoDS_Shape compound(const std::vector<TopoDS_Shape>& parts) {
    TopoDS_Compound c;
    BRep_Builder b;
    b.MakeCompound(c);
    for (const auto& p : parts) b.Add(c, p);
    return c;
}

PartingLineParams lineParams(PartingVertical v = PartingVertical::Both) {
    PartingLineParams p;
    p.vertical = v;
    return p;
}

Bnd_Box boxOf(const TopoDS_Shape& s) {
    Bnd_Box b;
    BRepBndLib::Add(s, b);
    return b;
}

}  // namespace

// ---------------------------------------------------------------- shrinkage

TEST(MoldScale, UniformShrinkageScalesTheVolumeByTheCube) {
    const TopoDS_Shape body = BRepPrimAPI_MakeBox(10, 20, 30).Shape();
    MoldShrink s;
    s.all = 0.6;
    auto r = moldScale(body, s, gp_Pnt(0, 0, 0));
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(solidsVolume(r.value().shape), 6000.0 * std::pow(1.006, 3), 1e-6 * 6000);
}

TEST(MoldScale, AxesShrinkageScalesTheVolumeByTheProduct) {
    const TopoDS_Shape body = cylinderZ(5, 10);
    MoldShrink s;
    s.perAxis = true;
    s.x = 1.0;
    s.y = 2.0;
    s.z = 3.0;
    auto r = moldScale(body, s, gp_Pnt(0, 0, 0));
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(solidsVolume(r.value().shape), kPi * 25 * 10 * 1.01 * 1.02 * 1.03, 1e-5 * kPi * 250);
    const Bnd_Box b = boxOf(r.value().shape);
    EXPECT_NEAR(b.CornerMax().Z(), 10 * 1.03, 1e-6);
}

TEST(MoldScale, RelativeToAPointKeepsThePoint) {
    const TopoDS_Shape body = BRepPrimAPI_MakeBox(gp_Pnt(10, 10, 10), gp_Pnt(20, 20, 20)).Shape();
    MoldShrink s;
    s.all = 10.0;
    auto r = moldScale(body, s, gp_Pnt(10, 10, 10));
    ASSERT_TRUE(r.ok());
    const Bnd_Box b = boxOf(r.value().shape);
    EXPECT_NEAR(b.CornerMin().X(), 10.0, 1e-6);
    EXPECT_NEAR(b.CornerMax().X(), 21.0, 1e-6);
}

TEST(MoldScale, Errors) {
    const TopoDS_Shape body = BRepPrimAPI_MakeBox(10, 20, 30).Shape();
    MoldShrink zero;
    EXPECT_FALSE(moldScale(body, zero, gp_Pnt()).ok());
    MoldShrink big;
    big.all = 80.0;
    EXPECT_FALSE(moldScale(body, big, gp_Pnt()).ok());
    MoldShrink nan;
    nan.all = std::nan("");
    EXPECT_FALSE(shrinkFactors(nan).ok());
}

// ---------------------------------------------------------------- parting line

TEST(PartingLine, CylinderAlongThePullHasTwoCircles) {
    const double r = 5, h = 10;
    auto line = findPartingLine(cylinderZ(r, h), lineParams());
    ASSERT_TRUE(line.ok()) << line.error().message;
    ASSERT_EQ(line.value().edges.size(), 2u);
    std::vector<double> zs;
    for (const auto& e : line.value().edges) {
        EXPECT_NEAR(length(e), 2 * kPi * r, 1e-6);
        zs.push_back(edgeCentre(e).Z());
    }
    std::sort(zs.begin(), zs.end());
    EXPECT_NEAR(zs[0], 0.0, 1e-6);
    EXPECT_NEAR(zs[1], h, 1e-6);
}

TEST(PartingLine, CylinderLowerAndUpperKeepOneCircle) {
    auto lower = findPartingLine(cylinderZ(5, 10), lineParams(PartingVertical::Lower));
    ASSERT_TRUE(lower.ok());
    ASSERT_EQ(lower.value().edges.size(), 1u);
    EXPECT_NEAR(edgeCentre(lower.value().edges[0]).Z(), 0.0, 1e-6);
    auto upper = findPartingLine(cylinderZ(5, 10), lineParams(PartingVertical::Upper));
    ASSERT_TRUE(upper.ok());
    ASSERT_EQ(upper.value().edges.size(), 1u);
    EXPECT_NEAR(edgeCentre(upper.value().edges[0]).Z(), 10.0, 1e-6);
    EXPECT_FALSE(findPartingLine(cylinderZ(5, 10), lineParams(PartingVertical::None)).ok()) << "no true sign change on a vertical wall";
}

TEST(PartingLine, DraftedBoxHasTheBottomContour) {
    const double a = 10, h = 20, alpha = 3.0 * kPi / 180.0;
    const double b = a - h * std::tan(alpha);
    auto line = findPartingLine(frustum(a, b, h), lineParams());
    ASSERT_TRUE(line.ok()) << line.error().message;
    ASSERT_EQ(line.value().edges.size(), 4u);
    double total = 0.0;
    for (const auto& e : line.value().edges) {
        total += length(e);
        EXPECT_NEAR(edgeCentre(e).Z(), 0.0, 1e-9);
    }
    EXPECT_NEAR(total, 8 * a, 1e-9) << "the bottom square of side 2a";
    // Against the pull the walls and the top face both look against it: the sign changes at the bottom again.
    PartingLineParams down = lineParams();
    down.pull = gp_Dir(0, 0, -1);
    auto top = findPartingLine(frustum(a, b, h), down);
    ASSERT_TRUE(top.ok());
    double len = 0.0;
    for (const auto& e : top.value().edges) len += length(e);
    EXPECT_NEAR(len, 8 * a, 1e-9);
}

TEST(PartingLine, PillowHasTheWidestSection) {
    auto line = findPartingLine(pillow(8, 10, 10), lineParams());
    ASSERT_TRUE(line.ok()) << line.error().message;
    ASSERT_EQ(line.value().edges.size(), 4u);
    for (const auto& e : line.value().edges) EXPECT_NEAR(edgeCentre(e).Z(), 10.0, 1e-9);
}

TEST(PartingLine, ManualEditsAddAndExcludeEdges) {
    const TopoDS_Shape body = cylinderZ(5, 10);
    auto base = findPartingLine(body, lineParams());
    ASSERT_TRUE(base.ok());
    PartingLineParams p = lineParams();
    p.exclude = {base.value().edges[0]};
    auto one = findPartingLine(body, p);
    ASSERT_TRUE(one.ok());
    EXPECT_EQ(one.value().edges.size(), 1u);
    EXPECT_EQ(one.value().automatic.size(), 2u);
    PartingLineParams q = lineParams(PartingVertical::None);  // nothing found automatically
    q.include = {base.value().edges[1]};
    auto added = findPartingLine(body, q);
    ASSERT_TRUE(added.ok()) << added.error().message;
    EXPECT_EQ(added.value().edges.size(), 1u);
    PartingLineParams foreign = lineParams();
    foreign.include = {TopoDS::Edge(BRepBuilderAPI_MakeEdge(gp_Pnt(0, 0, 0), gp_Pnt(1, 1, 1)).Edge())};
    EXPECT_FALSE(findPartingLine(body, foreign).ok());
}

TEST(PartingLine, SphereFacesAreReportedAsCrossedBySilhouette) {
    const TopoDS_Shape ball = BRepPrimAPI_MakeSphere(5).Shape();
    auto line = findPartingLine(ball, lineParams());
    EXPECT_FALSE(line.ok());
}

// ---------------------------------------------------------------- parting surface

TEST(PartingSurface, RingAroundTheLowerCircleHasTheAreaOfTheAnnulus) {
    const double r = 5, w = 3;
    const TopoDS_Shape body = cylinderZ(r, 10);
    auto line = findPartingLine(body, lineParams(PartingVertical::Lower));
    ASSERT_TRUE(line.ok());
    PartingSurfaceParams p;
    p.width = w;
    auto res = partingSurface(body, line.value().edges, p);
    ASSERT_TRUE(res.ok()) << res.error().message;
    const PartBodies pb = partBodiesOf(res.value().shape);
    ASSERT_EQ(pb.surfaces.size(), 1u);
    EXPECT_NEAR(area(pb.surfaces[0]), kPi * ((r + w) * (r + w) - r * r), 1e-6);
    EXPECT_EQ(pb.solids.size(), 1u);
}

TEST(PartingSurface, ThroughHoleGetsAShutOffPatch) {
    // A plate 40 x 40 x 10 with a hole of radius 4 along Z; the parting line is the lower contour and the lower
    // circle of the hole.
    const TopoDS_Shape plate = BRepPrimAPI_MakeBox(gp_Pnt(-20, -20, 0), gp_Pnt(20, 20, 10)).Shape();
    const TopoDS_Shape hole = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, -1), gp_Dir(0, 0, 1)), 4, 12).Shape();
    const TopoDS_Shape body = BRepAlgoAPI_Cut(plate, hole).Shape();
    auto line = findPartingLine(body, lineParams(PartingVertical::Lower));
    ASSERT_TRUE(line.ok()) << line.error().message;
    EXPECT_EQ(line.value().edges.size(), 5u) << "four edges of the contour and the circle of the hole";
    PartingSurfaceParams p;
    p.width = 6;
    auto res = partingSurface(body, line.value().edges, p);
    ASSERT_TRUE(res.ok()) << res.error().message;
    double ring = 0.0, patch = 0.0;
    int faces = 0;
    for (const auto& s : partBodiesOf(res.value().shape).surfaces) {
        for (TopExp_Explorer ex(s, TopAbs_FACE); ex.More(); ex.Next()) {
            ++faces;
            const double a = area(ex.Current());
            (std::abs(a - kPi * 16) < 1e-6 ? patch : ring) += a;
        }
    }
    EXPECT_EQ(faces, 2);
    EXPECT_NEAR(patch, kPi * 16, 1e-6);
    // Ring: the square of half-side 20 + 6 with mitred corners, minus the square of half-side 20.
    EXPECT_NEAR(ring, 52.0 * 52.0 - 40.0 * 40.0, 1e-6);
    PartingSurfaceParams off = p;
    off.shutoff = false;
    auto without = partingSurface(body, line.value().edges, off);
    ASSERT_TRUE(without.ok());
    EXPECT_EQ(count(compound(partBodiesOf(without.value().shape).surfaces), TopAbs_FACE), 1);
}

TEST(PartingSurface, Errors) {
    const TopoDS_Shape body = cylinderZ(5, 10);
    auto line = findPartingLine(body, lineParams(PartingVertical::Lower));
    ASSERT_TRUE(line.ok());
    PartingSurfaceParams bad;
    bad.width = 0.0;
    EXPECT_FALSE(partingSurface(body, line.value().edges, bad).ok());
    // A loop inclined to the pull direction.
    PartingSurfaceParams side;
    side.pull = gp_Dir(1, 0, 0);
    EXPECT_FALSE(partingSurface(body, line.value().edges, side).ok());
    // An open chain: one edge of a box contour.
    const TopoDS_Shape box = BRepPrimAPI_MakeBox(10, 10, 10).Shape();
    auto boxLine = findPartingLine(box, lineParams(PartingVertical::Lower));
    ASSERT_TRUE(boxLine.ok());
    std::vector<TopoDS_Edge> one = {boxLine.value().edges[0]};
    EXPECT_FALSE(partingSurface(box, one, PartingSurfaceParams{}).ok());
}

// ---------------------------------------------------------------- split

namespace {

struct Split {
    TopoDS_Shape shape;
    MoldSplitInfo info;
};

// The part, its parting surface (loops of the line) and the split.
Result<Split> splitPart(const TopoDS_Shape& body, PartingVertical vertical, double width, MoldSplitParams p,
                        std::optional<double> onlyLevel = std::nullopt) {
    auto line = findPartingLine(body, lineParams(vertical));
    if (!line) return Error{line.error().code, line.error().message};
    std::vector<TopoDS_Edge> edges;
    for (const auto& e : line.value().edges)
        if (!onlyLevel || std::abs(edgeCentre(e).Z() - *onlyLevel) < 1e-6) edges.push_back(e);
    PartingSurfaceParams sp;
    sp.width = width;
    auto surf = partingSurface(body, edges, sp);
    if (!surf) return Error{surf.error().code, surf.error().message};
    Split out;
    auto res = moldSplit(surf.value().shape, p, &out.info);
    if (!res) return Error{res.error().code, res.error().message};
    out.shape = res.value().shape;
    return out;
}

}  // namespace

TEST(MoldSplit, CylinderGivesMatrixAndPunchWithTheVolumeBalance) {
    const double r = 5, h = 10, m = 5;
    const TopoDS_Shape body = cylinderZ(r, h);
    MoldSplitParams p;
    p.marginX = p.marginY = p.marginZ = m;
    auto s = splitPart(body, PartingVertical::Lower, 8.0, p);
    ASSERT_TRUE(s.ok()) << s.error().message;
    const double blank = (2 * r + 2 * m) * (2 * r + 2 * m) * (h + 2 * m);
    const double cyl = kPi * r * r * h;
    EXPECT_NEAR(s.value().info.blankVolume, blank, 1e-9);
    // Parting at z = 0 (the bottom of the cylinder): the punch is the slab under it, the matrix the rest.
    EXPECT_NEAR(s.value().info.punchVolume, (2 * r + 2 * m) * (2 * r + 2 * m) * m, 1e-6);
    EXPECT_NEAR(s.value().info.matrixVolume, blank - cyl - s.value().info.punchVolume, 1e-6);
    EXPECT_NEAR(s.value().info.matrixVolume + s.value().info.punchVolume + cyl, blank, 1e-6 * blank);
    const PartBodies pb = partBodiesOf(s.value().shape);
    EXPECT_EQ(pb.solids.size(), 2u);
    EXPECT_TRUE(pb.surfaces.empty());
    EXPECT_NEAR(solidsVolume(s.value().shape), blank - cyl, 1e-6 * blank);
}

TEST(MoldSplit, PillowSplitsInTheMiddleAndTheBalanceHolds) {
    const double a = 8, wide = 10, h = 10, m = 4;
    const TopoDS_Shape body = pillow(a, wide, h);
    MoldSplitParams p;
    p.marginX = p.marginY = p.marginZ = m;
    auto s = splitPart(body, PartingVertical::Both, 12.0, p);
    ASSERT_TRUE(s.ok()) << s.error().message;
    const double part = 2 * frustumVolume(a, wide, h);
    const double blank = (2 * wide + 2 * m) * (2 * wide + 2 * m) * (2 * h + 2 * m);
    EXPECT_NEAR(s.value().info.detailVolume, part, 1e-6 * part);
    EXPECT_NEAR(s.value().info.matrixVolume + s.value().info.punchVolume + part, blank, 1e-6 * blank);
    // Symmetric part, symmetric blank: the halves have equal volumes.
    EXPECT_NEAR(s.value().info.matrixVolume, s.value().info.punchVolume, 1e-6 * blank);
    EXPECT_NEAR(s.value().info.partingLevel, 0.0, 1e-6) << "the centre of the part is the middle section";
}

TEST(MoldSplit, KeepingThePartAddsABody) {
    MoldSplitParams p;
    p.keepDetail = true;
    auto s = splitPart(cylinderZ(5, 10), PartingVertical::Lower, 8.0, p);
    ASSERT_TRUE(s.ok()) << s.error().message;
    EXPECT_EQ(partBodiesOf(s.value().shape).solids.size(), 3u);
    EXPECT_NEAR(solidsVolume(s.value().shape), s.value().info.blankVolume, 1e-6 * s.value().info.blankVolume);
}

TEST(MoldSplit, ASurfaceThatIsTooNarrowIsAnErrorUnlessExtended) {
    MoldSplitParams p;
    p.extend = false;
    auto narrow = splitPart(cylinderZ(5, 10), PartingVertical::Lower, 1.0, p);
    ASSERT_FALSE(narrow.ok());
    EXPECT_NE(narrow.error().message.find("widen"), std::string::npos) << narrow.error().message;
    // A ring wide enough to reach the corners of the blank (half-diagonal 10 * sqrt(2) from the axis).
    auto wide = splitPart(cylinderZ(5, 10), PartingVertical::Lower, 12.0, p);
    ASSERT_TRUE(wide.ok()) << wide.error().message;
    EXPECT_NEAR(wide.value().info.matrixVolume + wide.value().info.punchVolume + wide.value().info.detailVolume, wide.value().info.blankVolume,
                1e-6 * wide.value().info.blankVolume);
}

TEST(MoldSplit, SideSignIsTakenOutOfTheHalvesAndItsVolumeIsAnalytic) {
    // A box 40 x 30 x 10 with a pocket 3 deep in the +X wall (y 10..20, z 2..8): an undercut for the pull along Z.
    const double a = 40, b = 30, c = 10, depth = 3, m = 5;
    const TopoDS_Shape box = BRepPrimAPI_MakeBox(a, b, c).Shape();
    const TopoDS_Shape pocket = BRepPrimAPI_MakeBox(gp_Pnt(a - depth, 10, 2), gp_Pnt(a + 1, 20, 8)).Shape();
    const TopoDS_Shape body = BRepAlgoAPI_Cut(box, pocket).Shape();
    // The floor of the pocket: the planar face at x = a - depth with the normal +X.
    TopoDS_Face floorFace;
    for (TopExp_Explorer ex(body, TopAbs_FACE); ex.More(); ex.Next()) {
        BRepAdaptor_Surface s(TopoDS::Face(ex.Current()));
        if (s.GetType() != GeomAbs_Plane) continue;
        if (std::abs(faceCentroid(ex.Current()).X() - (a - depth)) < 1e-9) floorFace = TopoDS::Face(ex.Current());
    }
    ASSERT_FALSE(floorFace.IsNull());
    MoldSplitParams p;
    p.marginX = p.marginY = p.marginZ = m;
    MoldSign side;
    side.faces = {floorFace};
    side.direction = gp_Dir(1, 0, 0);
    p.signs = {side};
    auto s = splitPart(body, PartingVertical::Lower, 40.0, p, 0.0);
    ASSERT_TRUE(s.ok()) << s.error().message;
    // The sign fills the pocket and runs through the margin: (depth + m) * 10 * 6.
    EXPECT_NEAR(s.value().info.signVolume, (depth + m) * 10 * 6, 1e-6);
    EXPECT_EQ(s.value().info.signSolids, 1);
    const double part = a * b * c - depth * 10 * 6;
    const double blank = (a + 2 * m) * (b + 2 * m) * (c + 2 * m);
    EXPECT_NEAR(s.value().info.matrixVolume + s.value().info.punchVolume + s.value().info.signVolume + part, blank, 1e-6 * blank);
    EXPECT_EQ(partBodiesOf(s.value().shape).solids.size(), 3u);
}

TEST(MoldSplit, Errors) {
    const TopoDS_Shape body = cylinderZ(5, 10);
    MoldSplitParams p;
    EXPECT_FALSE(moldSplit(body, p).ok()) << "no parting surface";
    MoldSplitParams bad;
    bad.marginX = 0.0;
    EXPECT_FALSE(splitPart(body, PartingVertical::Lower, 8.0, bad).ok());
    // A surface that does not touch the part: a plane far above it.
    auto line = findPartingLine(body, lineParams(PartingVertical::Lower));
    ASSERT_TRUE(line.ok());
    PartingSurfaceParams sp;
    sp.width = 5;
    auto surf = partingSurface(body, line.value().edges, sp);
    ASSERT_TRUE(surf.ok());
    MoldSplitParams q;
    MoldSign sign;
    sign.faces = {TopoDS::Face(BRepBuilderAPI_MakeFace(gp_Pln(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)), -1, 1, -1, 1).Face())};
    q.signs = {sign};
    EXPECT_FALSE(moldSplit(surf.value().shape, q).ok()) << "a sign face that is not a face of the part";
}

// ---------------------------------------------------------------- check

TEST(MoldCheck, DraftBelowTheThresholdIsListed) {
    const double a = 10, h = 20, alpha = 3.0 * kPi / 180.0;
    const TopoDS_Shape body = frustum(a, a - h * std::tan(alpha), h);
    MoldCheckParams ok;
    ok.thresholdDeg = 2.0;
    ok.undercuts = false;
    auto good = checkMold(body, ok);
    ASSERT_TRUE(good.ok()) << good.error().message;
    EXPECT_TRUE(good.value().lowDraft.empty());
    MoldCheckParams strict = ok;
    strict.thresholdDeg = 5.0;
    auto bad = checkMold(body, strict);
    ASSERT_TRUE(bad.ok());
    EXPECT_EQ(bad.value().lowDraft.size(), 4u) << "the four walls with 3 degrees";
    EXPECT_NEAR(bad.value().lowDraftArea, 4 * h / std::cos(alpha) * (a + (a - h * std::tan(alpha))), 1e-6 * 800);
    // A box: vertical walls are below any threshold.
    auto vertical = checkMold(BRepPrimAPI_MakeBox(10, 10, 10).Shape(), ok);
    ASSERT_TRUE(vertical.ok());
    EXPECT_EQ(vertical.value().lowDraft.size(), 4u);
    EXPECT_NEAR(vertical.value().lowDraftArea, 400.0, 1e-6);
}

TEST(MoldCheck, SideHoleIsAnUndercut) {
    const TopoDS_Shape box = BRepPrimAPI_MakeBox(40, 30, 20).Shape();
    const TopoDS_Shape hole = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(-1, 15, 10), gp_Dir(1, 0, 0)), 4, 42).Shape();
    MoldCheckParams p;
    p.thresholdDeg = 1.0;
    auto plain = checkMold(box, p);
    ASSERT_TRUE(plain.ok());
    EXPECT_TRUE(plain.value().undercuts.empty());
    auto drilled = checkMold(BRepAlgoAPI_Cut(box, hole).Shape(), p);
    ASSERT_TRUE(drilled.ok()) << drilled.error().message;
    EXPECT_FALSE(drilled.value().undercuts.empty());
    EXPECT_GT(drilled.value().undercutArea, 0.0);
}
