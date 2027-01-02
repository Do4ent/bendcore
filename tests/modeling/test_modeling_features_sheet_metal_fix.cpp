// SM-FIX of the sheet metal plan (docs/plans/sheetmetal_annot/SM-FIX.md): tab next to rounded contours,
// choice of a bend by a side B face with any parameter range, thickness measured at many points, walls
// that are not thin enough to be a sheet. Reference values are hand formulas.

#include "features_test_util.hpp"

#include <bendcore/modeling/sheet_metal.hpp>

#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepPrimAPI_MakeCone.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepTools.hxx>
#include <ShapeUpgrade_UnifySameDomain.hxx>
#include <gtest/gtest.h>

using namespace ft;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kS = 2.0, kR = 3.0, kK = 0.44;

// Profile in the plane z = z0 from a closed chain of edges, optionally with a circular hole.
Profile profileOf(const std::vector<TopoDS_Edge>& edges, double z0, double holeR = 0.0, double hx = 0.0, double hy = 0.0) {
    BRepBuilderAPI_MakeWire mw;
    for (const auto& e : edges) mw.Add(e);
    const gp_Pln pln(gp_Pnt(0, 0, z0), gp::DZ());
    BRepBuilderAPI_MakeFace mf(pln, mw.Wire(), true);
    if (holeR > 0.0) {
        TopoDS_Wire w = BRepBuilderAPI_MakeWire(BRepBuilderAPI_MakeEdge(gp_Circ(gp_Ax2(gp_Pnt(hx, hy, z0), gp::DZ()), holeR)));
        w.Reverse();
        mf.Add(w);
    }
    return Profile{mf.Face(), gp_Ax3(gp_Pnt(0, 0, z0), gp::DZ(), gp::DX())};
}

TopoDS_Edge line(double x0, double y0, double x1, double y1, double z) {
    return BRepBuilderAPI_MakeEdge(gp_Pnt(x0, y0, z), gp_Pnt(x1, y1, z));
}

// Quarter arc of radius r around (cx, cy), counter-clockwise from angle a (radians).
TopoDS_Edge quarter(double cx, double cy, double r, double a, double z) {
    return BRepBuilderAPI_MakeEdge(gp_Circ(gp_Ax2(gp_Pnt(cx, cy, z), gp::DZ(), gp::DX()), r), a, a + kPi / 2);
}

// 20 x 20 ear at x = x0 (adjoining or overlapping the sheet), far corners rounded with R5.
// Area = 400 - 2·25·(1 - π/4).
Profile roundedEar(double x0, double y0, double z, double holeR = 0.0) {
    const double x1 = x0 + 20, y1 = y0 + 20;
    return profileOf({line(x0, y0, x1 - 5, y0, z), quarter(x1 - 5, y0 + 5, 5, -kPi / 2, z), line(x1, y0 + 5, x1, y1 - 5, z),
                      quarter(x1 - 5, y1 - 5, 5, 0, z), line(x1 - 5, y1, x0, y1, z), line(x0, y1, x0, y0, z)},
                     z, holeR, x0 + 10, y0 + 10);
}
const double kEarArea = 400.0 - 2.0 * 25.0 * (1.0 - kPi / 4.0);

TopoDS_Face topFace(const TopoDS_Shape& s, double z) { return planeFaceAt(s, 2, z); }

// Bent sheet: walls of 20 mm along the tangents of an arc from angle a0 over 90 degrees, extruded 30 along Z.
// The arc edges are built with the parameters a0..a0+90, so that the cylinder faces keep this range.
TopoDS_Shape bentStrip(double a0) {
    const double a1 = a0 + kPi / 2, r = kR, R = kR + kS, L = 20.0;
    auto P = [](double rad, double a) { return gp_Pnt(rad * std::cos(a), rad * std::sin(a), 0); };
    auto T = [](double a) { return gp_Vec(-std::sin(a), std::cos(a), 0); };
    const gp_Ax2 axes(gp::Origin(), gp::DZ(), gp::DX());
    auto arc = [&](double rad) -> TopoDS_Edge { return BRepBuilderAPI_MakeEdge(gp_Circ(axes, rad), a0, a1); };
    auto seg = [](const gp_Pnt& a, const gp_Pnt& b) -> TopoDS_Edge { return BRepBuilderAPI_MakeEdge(a, b); };
    const gp_Pnt o0 = P(R, a0), o1 = P(R, a1), i0 = P(r, a0), i1 = P(r, a1);
    const gp_Pnt so = o0.Translated(-T(a0) * L), si = i0.Translated(-T(a0) * L);
    const gp_Pnt eo = o1.Translated(T(a1) * L), ei = i1.Translated(T(a1) * L);
    BRepBuilderAPI_MakeWire mw;
    for (const TopoDS_Edge& e : {seg(so, o0), arc(R), seg(o1, eo), seg(eo, ei), seg(ei, i1), arc(r), seg(i0, si), seg(si, so)}) mw.Add(e);
    const TopoDS_Face f = BRepBuilderAPI_MakeFace(gp_Pln(gp::Origin(), gp::DZ()), mw.Wire(), true).Face();
    return BRepPrimAPI_MakePrism(f, gp_Vec(0, 0, 30)).Shape();
}

TopoDS_Face cylinderOfRadius(const TopoDS_Shape& s, double radius) {
    return findFace(s, [&](const TopoDS_Face& f) {
        BRepAdaptor_Surface a(f, false);
        return a.GetType() == GeomAbs_Cylinder && std::abs(a.Cylinder().Radius() - radius) < 1e-6;
    });
}

// Planar face of the first wall of bentStrip on the side of radius rad.
TopoDS_Face firstWall(const TopoDS_Shape& s, double a0, double rad) {
    const gp_Pnt p(rad * std::cos(a0) + 10 * std::sin(a0), rad * std::sin(a0) - 10 * std::cos(a0), 15);
    return findFace(s, [&](const TopoDS_Face& f) {
        return BRepAdaptor_Surface(f, false).GetType() == GeomAbs_Plane && faceCentroid(f).Distance(p) < 1e-6;
    });
}

TopoDS_Shape fuse(const TopoDS_Shape& a, const TopoDS_Shape& b) {
    BRepAlgoAPI_Fuse f(a, b);
    ShapeUpgrade_UnifySameDomain u(f.Shape(), true, true, true);
    u.Build();
    return u.Shape();
}

TopoDS_Shape boxAt(double x, double y, double z, double dx, double dy, double dz) {
    return BRepPrimAPI_MakeBox(gp_Pnt(x, y, z), dx, dy, dz).Shape();
}

// Sharp L of walls of thickness s: base 100 x 50 in z = 0..s, wall of height 40 at x = 0..s.
TopoDS_Shape sharpL(double s = kS) { return fuse(boxAt(0, 0, 0, 100, 50, s), boxAt(0, 0, 0, s, 50, 40)); }

// The outer corner edge x = 0, z = 0 (along Y) of sharpL.
TopoDS_Edge outerCorner(const TopoDS_Shape& body, double width = 50) {
    return edgeThrough(body, gp_Pnt(0, 0, 0), gp_Pnt(0, width, 0));
}

bool has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }

}  // namespace

// ---------------------------------------------------------------- 1. tab

TEST(SheetMetalFixTab, RoundedEarOnFlatPlateIsAccepted) {
    const TopoDS_Shape plate = box(100, 60, kS);
    auto r = sheetTab(plate, topFace(plate, kS), roundedEar(100, 10, kS), kS);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_TRUE(valid(r.value().shape));
    EXPECT_NEAR(volume(r.value().shape), (100.0 * 60.0 + kEarArea) * kS, 1e-6);
}

TEST(SheetMetalFixTab, EarWithHoleAndSecondTabOnRoundedContour) {
    const TopoDS_Shape plate = box(100, 60, kS);
    auto r = sheetTab(plate, topFace(plate, kS), roundedEar(100, 10, kS, 3.0), kS);
    ASSERT_TRUE(r.ok()) << r.error().message;
    const double v1 = (100.0 * 60.0 + kEarArea - kPi * 9.0) * kS;
    EXPECT_NEAR(volume(r.value().shape), v1, 1e-6);
    // A second rounded ear on the other side of a plate that already has cylindrical end faces.
    const TopoDS_Shape body = r.value().shape;
    auto r2 = sheetTab(body, topFace(body, kS), roundedEar(100, 35, kS), kS);
    ASSERT_TRUE(r2.ok()) << r2.error().message;
    EXPECT_NEAR(volume(r2.value().shape), v1 + kEarArea * kS, 1e-6);
}

TEST(SheetMetalFixTab, TabOverHoleFillsIt) {
    const TopoDS_Shape plate = BRepAlgoAPI_Cut(box(100, 60, kS), BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(50, 30, -1), gp::DZ()), 3, 4).Shape()).Shape();
    auto r = sheetTab(plate, topFace(plate, kS), rect(40, 20, 60, 40, kS), kS);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_TRUE(valid(r.value().shape));
    EXPECT_NEAR(volume(r.value().shape), 100.0 * 60.0 * kS, 1e-6);
}

TEST(SheetMetalFixTab, TabOnBentSheetRefusesOnlyTheBendZone) {
    // Bend angle -90..0 degrees around the origin: the first wall lies in y = -R..-r for x < 0.
    const TopoDS_Shape body = bentStrip(-kPi / 2);
    const double v0 = volume(body);
    // Its outer face is the plane y = -R, the sketch lies in it; the ear sticks out along +Z from z = 30.
    auto earAt = [&](double y, double x0, double x1, double z0, double z1) {
        auto seg = [&](double ax, double az, double bx, double bz) -> TopoDS_Edge {
            return BRepBuilderAPI_MakeEdge(gp_Pnt(ax, y, az), gp_Pnt(bx, y, bz));
        };
        BRepBuilderAPI_MakeWire mw;
        for (const TopoDS_Edge& e : {seg(x0, z0, x1, z0), seg(x1, z0, x1, z1), seg(x1, z1, x0, z1), seg(x0, z1, x0, z0)}) mw.Add(e);
        const gp_Pln pln(gp_Pnt(0, y, 0), gp::DY());
        return Profile{BRepBuilderAPI_MakeFace(pln, mw.Wire(), true).Face(), gp_Ax3(gp_Pnt(0, y, 0), gp::DY(), gp::DZ())};
    };
    auto earOnWallAt = [&](double x0, double x1, double z0, double z1) { return earAt(-(kR + kS), x0, x1, z0, z1); };
    auto earOnWall = [&](double x0, double x1) { return earOnWallAt(x0, x1, 30, 40); };
    const TopoDS_Face wall = firstWall(body, -kPi / 2, kR + kS);
    ASSERT_FALSE(wall.IsNull());
    auto ok = sheetTab(body, wall, earOnWall(-15, -5), kS);
    ASSERT_TRUE(ok.ok()) << ok.error().message;
    EXPECT_NEAR(volume(ok.value().shape), v0 + 10.0 * 10.0 * kS, 1e-6);
    // Up to the tangent line of the bend (x = 0): still the flat part.
    auto edge = sheetTab(body, wall, earOnWall(-10, 0), kS);
    ASSERT_TRUE(edge.ok()) << edge.error().message;
    // The ear past the end of the bend (z > 30) still joins the bend there, so it is a refusal too.
    auto bad = sheetTab(body, wall, earOnWall(-10, 4), kS);
    ASSERT_FALSE(bad.ok());
    EXPECT_TRUE(has(bad.error().message, "reaches a bend zone")) << bad.error().message;
    // The same bend with a wall of 20 mm: a plate with a bend, the ear runs over the bend.
    auto over = sheetTab(body, wall, earOnWallAt(-15, 4, 20, 35), kS);
    ASSERT_FALSE(over.ok());
    EXPECT_TRUE(has(over.error().message, "reaches a bend zone")) << over.error().message;
    // From the inner side of the sheet, where the bend turns towards the normal of the face.
    const TopoDS_Face inner = firstWall(body, -kPi / 2, kR);
    ASSERT_FALSE(inner.IsNull());
    EXPECT_TRUE(sheetTab(body, inner, earAt(-kR, -10, 0, 30, 40), kS).ok());
    auto overInner = sheetTab(body, inner, earAt(-kR, -15, 2, 20, 35), kS);
    ASSERT_FALSE(overInner.ok());
    EXPECT_TRUE(has(overInner.error().message, "reaches a bend zone")) << overInner.error().message;
}

// ---------------------------------------------------------------- 2. side B face of a bend

TEST(SheetMetalFixBendSelection, SideBFaceWithAnyParameterRange) {
    const double ba = kPi / 2 * (kR + kK * kS);
    // a0 = -30 deg: the face range is [5.76, 7.33] and the middle of the side B face is at u = 15 deg.
    for (double a0 : {-kPi / 4, -kPi / 6, -0.1, -kPi / 3, -kPi / 2, kPi * 0.9}) {
        const TopoDS_Shape body = bentStrip(a0);
        ASSERT_TRUE(valid(body));
        for (const auto& [fixedRad, otherRad] : {std::pair{kR + kS, kR}, std::pair{kR, kR + kS}}) {
            const TopoDS_Face fixed = firstWall(body, a0, fixedRad);
            const TopoDS_Face sideB = cylinderOfRadius(body, otherRad);
            ASSERT_FALSE(fixed.IsNull());
            ASSERT_FALSE(sideB.IsNull());
            SheetAnalysisOptions options{0.0, kK};
            options.bendsToUnfold = {sideB};
            auto flat = unfoldSheet(body, fixed, options);
            ASSERT_TRUE(flat.ok()) << "a0 = " << a0 << " r = " << otherRad << ": " << flat.error().message;
            ASSERT_EQ(flat.value().bends.size(), 1u);
            EXPECT_NEAR(flat.value().area, 30.0 * (40.0 + ba), 1e-4) << "a0 = " << a0;
        }
    }
}

// ---------------------------------------------------------------- 3. constant thickness

TEST(SheetMetalFixThickness, PlainSharpCornerIsAccepted) {
    const TopoDS_Shape body = sharpL();
    auto r = insertBends(body, {outerCorner(body)}, kR);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(r.value().thickness, kS, 1e-9);
}

TEST(SheetMetalFixThickness, LocalBossAwayFromTheEdgeIsRefused) {
    // Boss 10 x 10 x 3 in the far corner of the base: on the inner side, on the outer side, and on the wall.
    const TopoDS_Shape bossed[] = {fuse(sharpL(), boxAt(90, 40, kS, 10, 10, 3)), fuse(sharpL(), boxAt(90, 40, -3, 10, 10, 3)),
                                   fuse(sharpL(), boxAt(kS, 40, 30, 3, 10, 10))};
    for (const TopoDS_Shape& body : bossed) {
        ASSERT_TRUE(valid(body));
        const TopoDS_Edge e = outerCorner(body);
        ASSERT_FALSE(e.IsNull());
        auto r = insertBends(body, {e}, kR);
        ASSERT_FALSE(r.ok());
        EXPECT_TRUE(has(r.error().message, "differ in thickness")) << r.error().message;
        auto rip = ripCorners(body, {e}, 1.0);
        ASSERT_FALSE(rip.ok());
        EXPECT_TRUE(has(rip.error().message, "differ in thickness")) << rip.error().message;
    }
}

TEST(SheetMetalFixThickness, HolesCountersinksAndChamfersAreNotAThickening) {
    // A through hole and a countersunk hole in the base.
    TopoDS_Shape body = sharpL();
    body = BRepAlgoAPI_Cut(body, BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(50, 25, -1), gp::DZ()), 4, 5).Shape()).Shape();
    body = BRepAlgoAPI_Cut(body, BRepPrimAPI_MakeCone(gp_Ax2(gp_Pnt(75, 25, 0.5), gp::DZ()), 2.0, 5.0, 1.5).Shape()).Shape();
    body = BRepAlgoAPI_Cut(body, BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(75, 25, -1), gp::DZ()), 2, 4).Shape()).Shape();
    ASSERT_TRUE(valid(body));
    const TopoDS_Edge e = outerCorner(body);
    ASSERT_FALSE(e.IsNull());
    auto r = ripCorners(body, {e}, 1.0);
    ASSERT_TRUE(r.ok()) << r.error().message;
}

// ---------------------------------------------------------------- 4. a bar is not a sheet

TEST(SheetMetalFixThickness, SquareBarIsRefused) {
    const TopoDS_Shape bar = box(10, 10, 100);
    const TopoDS_Edge e = edgeThrough(bar, gp_Pnt(0, 0, 0), gp_Pnt(0, 0, 100));
    ASSERT_FALSE(e.IsNull());
    auto rip = ripCorners(bar, {e}, 1.0);
    ASSERT_FALSE(rip.ok());
    EXPECT_TRUE(has(rip.error().message, "too thick for a sheet")) << rip.error().message;
    auto ins = insertBends(bar, {e}, 1.0);
    ASSERT_FALSE(ins.ok());
    EXPECT_TRUE(has(ins.error().message, "too thick for a sheet")) << ins.error().message;
}

TEST(SheetMetalFixThickness, WallOfThreeThicknessesIsTheLimit) {
    // Base 100 x W, thickness 3: W = 9 (= 3 s) is a sheet, W = 8.9 is not.
    for (const double w : {9.0, 8.9}) {
        const TopoDS_Shape body = fuse(boxAt(0, 0, 0, 100, w, 3), boxAt(0, 0, 0, 3, w, 40));
        const TopoDS_Edge e = outerCorner(body, w);
        ASSERT_FALSE(e.IsNull());
        auto r = ripCorners(body, {e}, 1.0);
        EXPECT_EQ(r.ok(), w >= 9.0) << w << (r.ok() ? "" : r.error().message);
    }
}
