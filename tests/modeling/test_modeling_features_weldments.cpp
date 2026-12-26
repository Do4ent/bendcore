// Weldments (docs/modeling/FRAMES.md, stage C2b): end caps, gussets, plates and welds against formulas.
// References: cap mass = contour area x t x density; gusset volume a*b*t/2; plate volume L*W*t; fillet weld volume
// k^2*L/2; seam length over a contact = perimeter 2(a+b).

#include <bendcore/modeling/weldments.hpp>

#include <BRepAlgoAPI_Common.hxx>
#include <BRepBndLib.hxx>
#include <BRepGProp.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <gtest/gtest.h>

#include <cmath>
#include <numbers>

using namespace bendcore::modeling;

namespace {

constexpr double kPi = std::numbers::pi;
constexpr double kRho = 7850e-9;  // kg/mm^3

double vol(const TopoDS_Shape& s) {
    GProp_GProps p;
    BRepGProp::VolumeProperties(s, p);
    return std::abs(p.Mass());
}

FrameSettings profile(const std::string& std_, const std::string& des) {
    FrameSettings s;
    s.profile.standard = std_;
    s.profile.designation = des;
    s.joint = "butt";
    return s;
}

FrameResult tube() {
    auto r = buildFrame({{gp_Pnt(0, 0, 0), gp_Pnt(0, 0, 500)}}, profile("GOST 30245", "40x40x3"));
    EXPECT_TRUE(r);
    return r.value();
}

// Outer contour of a square tube b x t with R = 2t: b^2 - (4 - pi) R^2; inner: side b - 2t, R = t.
double outerArea() { return 1600.0 - (4.0 - kPi) * 36.0; }
double innerArea() { return 34.0 * 34.0 - (4.0 - kPi) * 9.0; }

}  // namespace

TEST(WeldCap, MassIsContourAreaTimesThicknessTimesDensity) {
    auto f = tube();
    EndCapSpec s;
    s.end = "end";
    s.thickness = 5;
    auto cap = makeEndCap(f.members[0], f.members[0].solid, s);
    ASSERT_TRUE(cap) << cap.error().message;
    EXPECT_NEAR(cap.value().area, outerArea(), 1e-3);
    EXPECT_NEAR(cap.value().mass, outerArea() * 5 * kRho, 1e-6);
    EXPECT_NEAR(vol(cap.value().solid), outerArea() * 5, 1e-3);
    // The cap stands on the end of the member: z from 500 to 505.
    Bnd_Box b;
    BRepBndLib::Add(cap.value().solid, b);
    double x0, y0, z0, x1, y1, z1;
    b.Get(x0, y0, z0, x1, y1, z1);
    EXPECT_NEAR(z0, 500, 1e-5);
    EXPECT_NEAR(z1, 505, 1e-5);
    s.end = "start";
    auto cap0 = makeEndCap(f.members[0], f.members[0].solid, s);
    ASSERT_TRUE(cap0) << cap0.error().message;
    Bnd_Box b0;
    BRepBndLib::Add(cap0.value().solid, b0);
    b0.Get(x0, y0, z0, x1, y1, z1);
    EXPECT_NEAR(z0, -5, 1e-5);
    EXPECT_NEAR(z1, 0, 1e-5);
}

TEST(WeldCap, InnerContourIsAPlugInsideTheTube) {
    auto f = tube();
    EndCapSpec s;
    s.contour = "inner";
    s.thickness = 4;
    auto cap = makeEndCap(f.members[0], f.members[0].solid, s);
    ASSERT_TRUE(cap) << cap.error().message;
    EXPECT_NEAR(cap.value().area, innerArea(), 1e-3);
    EXPECT_NEAR(vol(cap.value().solid), innerArea() * 4, 1e-3);
    Bnd_Box b;
    BRepBndLib::Add(cap.value().solid, b);
    double x0, y0, z0, x1, y1, z1;
    b.Get(x0, y0, z0, x1, y1, z1);
    EXPECT_NEAR(z0, 496, 1e-5);
    EXPECT_NEAR(z1, 500, 1e-5);
}

TEST(WeldCap, InsetShrinksTheContourAndChamferFollowsTheFormula) {
    // A flat bar 40 x 4 has a rectangular section: the references are rectangles.
    auto r = buildFrame({{gp_Pnt(0, 0, 0), gp_Pnt(0, 0, 300)}}, profile("GOST 103", "40x4"));
    ASSERT_TRUE(r);
    const auto& m = r.value().members[0];
    EndCapSpec s;
    s.thickness = 6;
    s.inset = 1;
    auto a = makeEndCap(m, m.solid, s);
    ASSERT_TRUE(a) << a.error().message;
    EXPECT_NEAR(a.value().area, 38.0 * 2.0, 1e-6);
    s.inset = 0;
    s.chamfer = 0.5;
    auto c = makeEndCap(m, m.solid, s);
    ASSERT_TRUE(c) << c.error().message;
    // Chamfer c on the free face of a box a x b x t: V = a b t - (a + b) c^2 + 4 c^3 / 3.
    const double cc = 0.5, expected = 40 * 4 * 6.0 - 44.0 * cc * cc + 4.0 * cc * cc * cc / 3.0;
    EXPECT_NEAR(vol(c.value().solid), expected, 1e-4);
    s.chamfer = 6;
    EXPECT_FALSE(makeEndCap(m, m.solid, s));
    s.chamfer = 0;
    s.thickness = 0;
    EXPECT_FALSE(makeEndCap(m, m.solid, s));
}

TEST(WeldCap, SolidProfileHasNoInnerContour) {
    auto r = buildFrame({{gp_Pnt(0, 0, 0), gp_Pnt(0, 0, 300)}}, profile("GOST 103", "40x4"));
    ASSERT_TRUE(r);
    EndCapSpec s;
    s.contour = "inner";
    auto cap = makeEndCap(r.value().members[0], r.value().members[0].solid, s);
    ASSERT_FALSE(cap);
    EXPECT_NE(cap.error().message.find("no inner contour"), std::string::npos);
}

TEST(WeldGusset, VolumeIsHalfProductOfLegsAndThickness) {
    auto r = buildFrame({{gp_Pnt(0, 0, 0), gp_Pnt(500, 0, 0)}, {gp_Pnt(500, 0, 0), gp_Pnt(500, 300, 0)}}, profile("GOST 30245", "40x40x3"));
    ASSERT_TRUE(r) << r.error().message;
    const auto& ms = r.value().members;
    GussetSpec s;
    s.legA = 100;
    s.legB = 80;
    s.thickness = 6;
    auto g = makeGusset(ms[0], ms[1], s);
    ASSERT_TRUE(g) << g.error().message;
    EXPECT_NEAR(vol(g.value().solid), 100 * 80 * 6 / 2.0, 1e-4);
    EXPECT_NEAR(g.value().area, 4000, 1e-9);
    s.chamfer = 10;
    auto c = makeGusset(ms[0], ms[1], s);
    ASSERT_TRUE(c) << c.error().message;
    EXPECT_NEAR(vol(c.value().solid), (100 * 80 - 100.0) * 6 / 2.0, 1e-4);
    // The legs run from the joint (500, 0, 0) along the members: towards -x and +y; the plane z = 0 is the middle.
    Bnd_Box b;
    BRepBndLib::Add(g.value().solid, b);
    double x0, y0, z0, x1, y1, z1;
    b.Get(x0, y0, z0, x1, y1, z1);
    EXPECT_NEAR(x0, 400, 1e-5);
    EXPECT_NEAR(x1, 500, 1e-5);
    EXPECT_NEAR(y0, 0, 1e-5);
    EXPECT_NEAR(y1, 80, 1e-5);
    EXPECT_NEAR(z0, -3, 1e-5);
    EXPECT_NEAR(z1, 3, 1e-5);
    s.position = "edge";
    s.chamfer = 0;
    auto e = makeGusset(ms[0], ms[1], s);
    ASSERT_TRUE(e);
    Bnd_Box be;
    BRepBndLib::Add(e.value().solid, be);
    be.Get(x0, y0, z0, x1, y1, z1);
    EXPECT_NEAR(std::min(std::abs(z0), std::abs(z1)), 0.0, 1e-5);
    EXPECT_NEAR(std::max(std::abs(z0), std::abs(z1)), 6.0, 1e-5);
}

TEST(WeldGusset, MembersThatDoNotMeetAreAnError) {
    auto r = buildFrame({{gp_Pnt(0, 0, 0), gp_Pnt(500, 0, 0)}, {gp_Pnt(0, 100, 0), gp_Pnt(0, 400, 0)}}, profile("GOST 30245", "40x40x3"));
    ASSERT_TRUE(r) << r.error().message;
    auto g = makeGusset(r.value().members[0], r.value().members[1], GussetSpec{});
    ASSERT_FALSE(g);
    EXPECT_NE(g.error().message.find("do not meet"), std::string::npos);
}

TEST(WeldPlate, VolumeAndPlacementOnAFace) {
    auto r = buildFrame({{gp_Pnt(0, 0, 0), gp_Pnt(0, 0, 500)}}, profile("GOST 30245", "100x100x4"));
    ASSERT_TRUE(r) << r.error().message;
    const auto& m = r.value().members[0];
    PlateSpec s;
    s.face = "+x";
    s.length = 60;
    s.width = 40;
    s.thickness = 5;
    s.offsetStart = 100;
    auto p = makePlate(m, m.solid, s);
    ASSERT_TRUE(p) << p.error().message;
    EXPECT_NEAR(vol(p.value().solid), 60 * 40 * 5, 1e-4);
    EXPECT_NEAR(p.value().mass, 60 * 40 * 5 * kRho, 1e-9);
    Bnd_Box b;
    BRepBndLib::Add(p.value().solid, b);
    double x0, y0, z0, x1, y1, z1;
    b.Get(x0, y0, z0, x1, y1, z1);
    const double xs = std::abs(x0) > std::abs(x1) ? x0 : x1;
    EXPECT_NEAR(std::abs(xs), 55.0, 1e-5);       // face at 50 plus the thickness
    EXPECT_NEAR(z1 - z0, 60.0, 1e-5);
    EXPECT_NEAR(std::min(z0, z1), 100.0, 1e-5);
    s.length = 600;
    auto big = makePlate(m, m.solid, s);
    ASSERT_FALSE(big);
    EXPECT_NE(big.error().message.find("leaves the face"), std::string::npos);
    s.length = 60;
    s.face = "+z";
    EXPECT_FALSE(makePlate(m, m.solid, s));
}

TEST(WeldSeam, FilletVolumeIsHalfLegSquaredTimesLength) {
    auto r = buildFrame({{gp_Pnt(0, 0, 0), gp_Pnt(0, 0, 500)}}, profile("GOST 30245", "100x100x4"));
    ASSERT_TRUE(r);
    const auto& m = r.value().members[0];
    PlateSpec ps;
    ps.face = "+x";
    ps.length = 60;
    ps.width = 40;
    ps.offsetStart = 100;
    auto plate = makePlate(m, m.solid, ps);
    ASSERT_TRUE(plate) << plate.error().message;
    WeldSpec w;
    w.leg = 4;
    w.designation = "T1";
    auto weld = makeWeld(m.solid, plate.value().solid, w);
    ASSERT_TRUE(weld) << weld.error().message;
    const auto& seam = weld.value().seam;
    EXPECT_EQ(seam.edgeCount, 4);
    EXPECT_NEAR(seam.length, 2 * (60 + 40), 1e-6);
    EXPECT_NEAR(seam.volume, 4.0 * 4.0 * 200.0 / 2.0, 1e-4);
    EXPECT_NEAR(seam.mass, seam.volume * kRho, 1e-9);
    EXPECT_EQ(weld.value().solids.size(), 4u);
    // The weld is outside the bodies: it does not overlap them.
    for (const auto& s : weld.value().solids) {
        BRepAlgoAPI_Common c1(s, m.solid), c2(s, plate.value().solid);
        EXPECT_LT(vol(c1.Shape()), 1e-4);
        EXPECT_LT(vol(c2.Shape()), 1e-4);
    }
    EXPECT_EQ(seam.designation, "\xD0\xA2" "1");
}

TEST(WeldSeam, IntermittentSeamCountsDashes) {
    auto r = buildFrame({{gp_Pnt(0, 0, 0), gp_Pnt(0, 0, 500)}}, profile("GOST 30245", "100x100x4"));
    ASSERT_TRUE(r);
    const auto& m = r.value().members[0];
    PlateSpec ps;
    ps.face = "+x";
    ps.length = 60;
    ps.width = 40;
    ps.offsetStart = 100;
    auto plate = makePlate(m, m.solid, ps);
    ASSERT_TRUE(plate);
    WeldSpec w;
    w.leg = 3;
    w.dash = 20;
    w.pitch = 50;
    auto weld = makeWeld(m.solid, plate.value().solid, w);
    ASSERT_TRUE(weld) << weld.error().message;
    // Edges of 60: dashes [0,20] and [50,60]; edges of 40: [0,20]: 2*30 + 2*20.
    EXPECT_NEAR(weld.value().seam.length, 100.0, 1e-6);
    EXPECT_NEAR(weld.value().seam.volume, 9.0 * 100.0 / 2.0, 1e-4);
    w.pitch = 10;
    EXPECT_FALSE(makeWeld(m.solid, plate.value().solid, w));
}

TEST(WeldSeam, CosmeticSeamAroundACapIsThePerimeterOfTheSection) {
    auto r = buildFrame({{gp_Pnt(0, 0, 0), gp_Pnt(0, 0, 300)}}, profile("GOST 103", "40x4"));
    ASSERT_TRUE(r);
    const auto& m = r.value().members[0];
    EndCapSpec cs;
    cs.thickness = 5;
    auto cap = makeEndCap(m, m.solid, cs);
    ASSERT_TRUE(cap);
    WeldSpec w;
    w.kind = "cosmetic";
    w.designation = "\xD0\xA3" "4";
    w.standard = "GOST 14771";
    w.contour = true;
    auto weld = makeWeld(m.solid, cap.value().solid, w);
    ASSERT_TRUE(weld) << weld.error().message;
    EXPECT_NEAR(weld.value().seam.length, 2.0 * (40 + 4), 1e-6);
    EXPECT_TRUE(weld.value().solids.empty());
    EXPECT_EQ(weld.value().seam.volume, 0.0);
    EXPECT_EQ(weld.value().seam.segments.size(), 4u);
    EXPECT_TRUE(weld.value().seam.contour);
}

TEST(WeldSeam, ErrorsAreNamed) {
    auto r = buildFrame({{gp_Pnt(0, 0, 0), gp_Pnt(0, 0, 300)}}, profile("GOST 103", "40x4"));
    ASSERT_TRUE(r);
    const auto& m = r.value().members[0];
    EndCapSpec cs;
    auto cap = makeEndCap(m, m.solid, cs);
    ASSERT_TRUE(cap);
    WeldSpec w;
    w.designation = "\xD0\xA1" "2";
    EXPECT_FALSE(makeWeld(m.solid, cap.value().solid, w));  // a fillet weld in a butt joint
    w.designation = "Z9";
    EXPECT_FALSE(makeWeld(m.solid, cap.value().solid, w));
    w.designation = "H1";
    ASSERT_TRUE(weldJointDesignation("H1", true));
    EXPECT_EQ(weldJointDesignation("H1", true).value(), "\xD0\x9D" "1");
    w.standard = "GOST 1";
    EXPECT_FALSE(makeWeld(m.solid, cap.value().solid, w));
    w.standard = "GOST 5264";
    w.leg = 0;
    EXPECT_FALSE(makeWeld(m.solid, cap.value().solid, w));
    w.leg = 3;
    auto far = buildFrame({{gp_Pnt(500, 0, 0), gp_Pnt(500, 0, 300)}}, profile("GOST 103", "40x4"));
    ASSERT_TRUE(far);
    auto none = makeWeld(m.solid, far.value().members[0].solid, w);
    ASSERT_FALSE(none);
    EXPECT_NE(none.error().message.find("no contact"), std::string::npos);
}

TEST(WeldParts, CutListRowsGroupIdenticalParts) {
    auto f = tube();
    EndCapSpec s;
    s.thickness = 5;
    for (const char* e : {"start", "end"}) {
        s.end = e;
        auto cap = makeEndCap(f.members[0], f.members[0].solid, s);
        ASSERT_TRUE(cap);
        cap.value().bodyName = std::string("Cap") + std::to_string(f.parts.size() + 1);
        f.parts.push_back(cap.value());
    }
    appendPartRows(f);
    ASSERT_EQ(f.rows.size(), 2u);
    EXPECT_EQ(f.rows[0].kind, "member");
    EXPECT_EQ(f.rows[1].kind, "EndCap");
    EXPECT_EQ(f.rows[1].quantity, 2);
    EXPECT_NEAR(f.rows[1].massTotal, 2 * outerArea() * 5 * kRho, 1e-6);
    appendPartRows(f);  // idempotent
    EXPECT_EQ(f.rows.size(), 2u);
}

TEST(WeldMarkText, FollowsGost2312) {
    WeldSeam s;
    s.standard = "GOST 5264";
    s.designation = "\xD0\xA2" "1";
    s.leg = 4;
    auto m = weldMark(s);
    EXPECT_EQ(m.standardText, "\xD0\x93\xD0\x9E\xD0\xA1\xD0\xA2 5264-80-\xD0\xA2" "1");
    EXPECT_EQ(m.sizeText, "4");
    s.leg = 3.5;
    s.dashLength = 50;
    s.pitch = 100;
    EXPECT_EQ(weldMark(s).sizeText, "3,5-50Z100");
    s.pattern = "staggered";
    EXPECT_EQ(weldMark(s).sizeText, "3,5-50/100");
}
