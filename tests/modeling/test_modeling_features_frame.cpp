// Frames (docs/modeling/FRAMES.md, stage C2a): the library of profiles against the theoretical mass of
// the tables (1 %) and the area formulas of an angle, members of a rectangular frame (miter, butt, gap,
// anchor, rotation, mirror), the cut list and its CSV, trim and extend. References are formulas.

#include <bendcore/modeling/frame.hpp>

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

double vol(const TopoDS_Shape& s) {
    GProp_GProps p;
    BRepGProp::VolumeProperties(s, p);
    return p.Mass();
}

Bnd_Box box(const TopoDS_Shape& s) {
    Bnd_Box b;
    BRepBndLib::AddOptimal(s, b, false, false);
    return b;
}

double common(const TopoDS_Shape& a, const TopoDS_Shape& b) {
    BRepAlgoAPI_Common op(a, b);
    return op.IsDone() ? std::abs(vol(op.Shape())) : -1.0;
}

// A flat bar 40 x 4: a section with sharp corners, 40 wide in the plane of a flat frame.
FrameSettings bar(const std::string& joint) {
    FrameSettings s;
    s.profile.standard = "GOST 103";
    s.profile.designation = "40x4";
    s.joint = joint;
    return s;
}

FrameSettings square(const std::string& joint = "miter") {
    FrameSettings s;
    s.profile.standard = "GOST 30245";
    s.profile.designation = "40x40x3";
    s.profile.anchor = "centroid";
    s.joint = joint;
    return s;
}

// Rectangle L x H in the XY plane, counter-clockwise from the origin.
std::vector<FrameSegment> rectangle(double L, double H) {
    const gp_Pnt a(0, 0, 0), b(L, 0, 0), c(L, H, 0), d(0, H, 0);
    return {{a, b}, {b, c}, {c, d}, {d, a}};
}

}  // namespace

TEST(FrameProfiles, MassPerMetreAgreesWithTableWithinOnePercent) {
    int checked = 0;
    for (const auto& st : frameProfileStandards()) {
        EXPECT_FALSE(st.verified) << st.id;
        for (const auto& z : st.sizes) {
            auto face = profileSection(st, z);
            ASSERT_TRUE(face) << st.id << " " << z.designation << ": " << face.error().message;
            const double perMetre = profileArea(face.value()) * 1e-6 * kFrameSteelDensity;
            if (z.mass > 0) {
                EXPECT_NEAR(perMetre, z.mass, 0.01 * z.mass) << st.id << " " << z.designation;
                ++checked;
            }
        }
    }
    EXPECT_GT(checked, 100);
}

TEST(FrameProfiles, AngleAreaFollowsTheFormula) {
    // A = t (b1 + b2 - t) + (1 - pi/4) (R^2 - 2 r^2)
    for (const char* id : {"GOST 8509", "GOST 8510", "EN 10056"}) {
        auto st = findProfileStandard(id);
        ASSERT_TRUE(st);
        for (const auto& z : st.value()->sizes) {
            auto face = profileSection(*st.value(), z);
            ASSERT_TRUE(face);
            const double want = z.t * (z.h + z.b - z.t) + (1 - kPi / 4) * (z.R * z.R - 2 * z.r * z.r);
            EXPECT_NEAR(profileArea(face.value()), want, 1e-6 * want) << id << " " << z.designation;
        }
    }
}

TEST(FrameProfiles, UnknownStandardAndSizeAreListed) {
    auto a = findProfileStandard("GOST 1");
    ASSERT_FALSE(a);
    EXPECT_EQ(a.error().code, ErrorCode::Unsupported);
    EXPECT_NE(a.error().message.find("GOST 8509"), std::string::npos);
    auto b = findProfileSize("GOST 8509", "1x1x1");
    ASSERT_FALSE(b);
    EXPECT_NE(b.error().message.find("50x50x5"), std::string::npos);
    EXPECT_EQ(frameProfileTables().size(), frameProfileStandards().size());
}

TEST(FrameProfiles, AnchorsOfAnAngle) {
    auto st = findProfileStandard("GOST 8509");
    auto z = findProfileSize("GOST 8509", "50x50x5");
    auto face = profileSection(*st.value(), z.value());
    ASSERT_TRUE(face);
    auto c1 = profileAnchor(face.value(), "corner1");
    ASSERT_TRUE(c1);
    EXPECT_NEAR(c1.value().first, 0, 1e-9);
    auto mid = profileAnchor(face.value(), "mid2");
    EXPECT_NEAR(mid.value().first, 50, 1e-9);
    EXPECT_NEAR(mid.value().second, 25, 1e-9);
    // Centroid of an angle with equal legs: x = y = (b^2 + b t - t^2) / (2 (2 b - t)) approximately (sharp corners).
    auto cg = profileAnchor(face.value(), "centroid");
    EXPECT_NEAR(cg.value().first, cg.value().second, 1e-6);
    EXPECT_NEAR(cg.value().first, 13.9, 0.5);
    EXPECT_FALSE(profileAnchor(face.value(), "nowhere"));
}

TEST(Frame, StraightMemberVolumeIsAreaTimesLength) {
    auto r = buildFrame({{gp_Pnt(0, 0, 0), gp_Pnt(0, 0, 750)}}, square());
    ASSERT_TRUE(r) << r.error().message;
    const auto& m = r.value().members[0];
    EXPECT_NEAR(m.length, 750, 1e-6);
    EXPECT_NEAR(vol(m.solid), m.area * 750, 1e-6 * m.area * 750);
    ASSERT_EQ(r.value().rows.size(), 1u);
    EXPECT_EQ(r.value().rows[0].quantity, 1);
    EXPECT_EQ(m.bodyName, "Pos1.1");
    EXPECT_NEAR(m.mass, m.area * 750 * 7850e-9, 1e-9);
}

TEST(Frame, MiteredRectangleHasOuterLengthAndFortyFiveDegrees) {
    const double L = 1000, H = 600, w = 40;
    auto r = buildFrame(rectangle(L, H), square());
    ASSERT_TRUE(r) << r.error().message;
    const auto& f = r.value();
    ASSERT_EQ(f.members.size(), 4u);
    // The segments run along the axes of the members: the outer length is the axis length plus the width.
    EXPECT_NEAR(f.members[0].length, L + w, 1e-6);
    EXPECT_NEAR(f.members[1].length, H + w, 1e-6);
    for (const auto& m : f.members) {
        EXPECT_NEAR(m.angle[0], 45.0, 1e-6);
        EXPECT_NEAR(m.angle[1], 45.0, 1e-6);
        EXPECT_EQ(m.endKind[0], "miter");
        // A plane through the centroid axis: volume = area x axis length.
        EXPECT_NEAR(vol(m.solid), m.area * m.axisLength, 1e-6 * m.area * m.axisLength);
    }
    ASSERT_EQ(f.rows.size(), 2u);
    EXPECT_EQ(f.rows[0].quantity, 2);
    EXPECT_EQ(f.rows[1].quantity, 2);
    EXPECT_NEAR(f.rows[0].length, L + w, 1e-6);
    EXPECT_NEAR(f.rows[0].angle[0], 45.0, 1e-6);
    // The members touch without overlapping.
    for (std::size_t i = 0; i < 4; ++i)
        for (std::size_t j = i + 1; j < 4; ++j) EXPECT_LT(common(f.members[i].solid, f.members[j].solid), 1e-3) << i << "," << j;
}

TEST(Frame, MiterGapShortensTheMemberAlongTheCut) {
    const double L = 1000, H = 600, w = 40, g = 2.0;
    auto s = square();
    s.gap = g;
    auto r = buildFrame(rectangle(L, H), s);
    ASSERT_TRUE(r) << r.error().message;
    // Each cut plane moves by g/2 along its normal; the axial shift is (g/2) / cos(45 deg).
    EXPECT_NEAR(r.value().members[0].length, L + w - 2 * (g / 2) * std::sqrt(2.0), 1e-6);
}

TEST(Frame, ButtJointExtendsTheContinuingMember) {
    const double w = 40;
    const gp_Pnt a(0, 0, 0), b(1000, 0, 0), c(1000, 600, 0);
    auto s = bar("butt");
    auto r = buildFrame({{a, b}, {b, c}}, s);
    ASSERT_TRUE(r) << r.error().message;
    const auto& f = r.value();
    EXPECT_NEAR(f.members[0].length, 1000 + w / 2, 1e-6);  // runs through
    EXPECT_NEAR(f.members[1].length, 600 - w / 2, 1e-6);   // cut to its face
    EXPECT_EQ(f.members[1].endKind[0], "butt");
    EXPECT_NEAR(f.members[1].angle[0], 0.0, 1e-6);
    EXPECT_NEAR(common(f.members[0].solid, f.members[1].solid), 0.0, 1e-3);
    // The other segment continues.
    s.joints.push_back({1, 2, "butt", 2});
    auto q = buildFrame({{a, b}, {b, c}}, s);
    ASSERT_TRUE(q) << q.error().message;
    EXPECT_NEAR(q.value().members[0].length, 1000 - w / 2, 1e-6);
    EXPECT_NEAR(q.value().members[1].length, 600 + w / 2, 1e-6);
}

TEST(Frame, OverlapJointKeepsBothMembersWhole) {
    const double w = 40;
    const gp_Pnt a(0, 0, 0), b(1000, 0, 0), c(1000, 600, 0);
    auto r = buildFrame({{a, b}, {b, c}}, bar("overlap"));
    ASSERT_TRUE(r) << r.error().message;
    EXPECT_NEAR(r.value().members[0].length, 1000 + w / 2, 1e-6);
    EXPECT_NEAR(r.value().members[1].length, 600, 1e-6);
    EXPECT_GT(common(r.value().members[0].solid, r.value().members[1].solid), 1.0);
}

TEST(Frame, CubeOfTwelveEdgesGivesTwelveBodiesThatDoNotOverlap) {
    const double a = 500;
    const gp_Pnt P[8] = {{0, 0, 0}, {a, 0, 0}, {a, a, 0}, {0, a, 0}, {0, 0, a}, {a, 0, a}, {a, a, a}, {0, a, a}};
    const int E[12][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 5}, {5, 6}, {6, 7}, {7, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    std::vector<FrameSegment> segs;
    for (auto& e : E) segs.push_back({P[e[0]], P[e[1]]});
    auto r = buildFrame(segs, square());  // mitre of three members is a butt joint, with a warning
    ASSERT_TRUE(r) << r.error().message;
    const auto& f = r.value();
    ASSERT_EQ(f.members.size(), 12u);
    EXPECT_FALSE(f.warnings.empty());
    int total = 0;
    for (const auto& row : f.rows) total += row.quantity;
    EXPECT_EQ(total, 12);
    EXPECT_LT(f.rows.size(), 12u);  // identical members are counted together
    // Members of one row are of equal length and angles.
    for (const auto& row : f.rows)
        for (int seg : row.segments) EXPECT_NEAR(f.members[static_cast<std::size_t>(seg - 1)].length, row.length, 0.01);
    for (std::size_t i = 0; i < 12; ++i) {
        EXPECT_GT(vol(f.members[i].solid), 0.0);
        for (std::size_t j = i + 1; j < 12; ++j) EXPECT_LT(common(f.members[i].solid, f.members[j].solid), 1e-2) << i << "," << j;
    }
    // Body names are unique.
    std::set<std::string> names;
    for (const auto& m : f.members) names.insert(m.bodyName);
    EXPECT_EQ(names.size(), 12u);
}

TEST(Frame, AnchorRotationAndMirrorPlaceTheSection) {
    // Member along +x: section x -> global y, section y -> global z.
    auto build = [](FrameSettings s) {
        auto r = buildFrame({{gp_Pnt(0, 0, 0), gp_Pnt(100, 0, 0)}}, s);
        EXPECT_TRUE(r);
        return box(r.value().members[0].solid);
    };
    FrameSettings s;
    s.profile.standard = "GOST 8509";
    s.profile.designation = "50x50x5";
    s.profile.anchor = "corner1";
    double x0, y0, z0, x1, y1, z1;
    build(s).Get(x0, y0, z0, x1, y1, z1);
    EXPECT_NEAR(y0, 0, 1e-6);
    EXPECT_NEAR(y1, 50, 1e-6);
    EXPECT_NEAR(z0, 0, 1e-6);
    EXPECT_NEAR(z1, 50, 1e-6);
    s.profile.mirror = true;
    build(s).Get(x0, y0, z0, x1, y1, z1);
    EXPECT_NEAR(y0, -50, 1e-6);
    EXPECT_NEAR(y1, 0, 1e-6);
    s.profile.mirror = false;
    s.profile.rotation = kPi / 2;
    build(s).Get(x0, y0, z0, x1, y1, z1);
    EXPECT_NEAR(y0, -50, 1e-6);
    EXPECT_NEAR(y1, 0, 1e-6);
    EXPECT_NEAR(z0, 0, 1e-6);
    EXPECT_NEAR(z1, 50, 1e-6);
    s.profile.rotation = 0;
    s.profile.anchor = "center";
    build(s).Get(x0, y0, z0, x1, y1, z1);
    EXPECT_NEAR(y0, -25, 1e-6);
    EXPECT_NEAR(z1, 25, 1e-6);
}

TEST(Frame, GroupsGiveDifferentProfilesAndErrorsAreNamed) {
    auto s = square();
    FrameGroup g;
    g.name = "legs";
    g.segments = {2, 4};
    g.profile.standard = "GOST 8732";
    g.profile.designation = "57x3.5";
    s.groups.push_back(g);
    auto r = buildFrame(rectangle(1000, 600), s);
    ASSERT_TRUE(r) << r.error().message;
    EXPECT_EQ(r.value().members[1].profile.designation, "57x3.5");
    EXPECT_EQ(r.value().members[0].profile.designation, "40x40x3");
    EXPECT_EQ(r.value().rows.size(), 2u);
    s.groups[0].segments = {9};
    auto bad = buildFrame(rectangle(1000, 600), s);
    ASSERT_FALSE(bad);
    EXPECT_NE(bad.error().message.find("segment 9"), std::string::npos);
    auto s2 = square();
    s2.profile.designation = "1x1";
    auto bad2 = buildFrame(rectangle(1000, 600), s2);
    ASSERT_FALSE(bad2);
    EXPECT_NE(bad2.error().message.find("segment 1"), std::string::npos);
}

TEST(Frame, CutListCsvHasOneLinePerRow) {
    auto r = buildFrame(rectangle(1000, 600), square());
    ASSERT_TRUE(r);
    const std::string csv = cutListCsv(r.value().rows);
    EXPECT_EQ(std::count(csv.begin(), csv.end(), '\n'), 3);
    EXPECT_NE(csv.find("Position,Standard,Designation"), std::string::npos);
    EXPECT_NE(csv.find("1,GOST 30245,40x40x3,1040.00,45.00,45.00,2,"), std::string::npos);
}

TEST(FrameTrim, PlaneTrimsAndExtendsAMember) {
    auto r = buildFrame({{gp_Pnt(0, 0, 0), gp_Pnt(1000, 0, 0)}}, square());
    ASSERT_TRUE(r);
    const auto& m = r.value().members[0];
    TrimExtendSpec spec;
    spec.end = "end";
    spec.plane = gp_Pln(gp_Pnt(900, 0, 0), gp_Dir(1, 0, 0));
    auto t = trimExtendMember(m, m.solid, spec);
    ASSERT_TRUE(t) << t.error().message;
    EXPECT_FALSE(t.value().extended);
    FrameMember tm = m;
    tm.solid = t.value().solid;
    measureMember(tm);
    EXPECT_NEAR(tm.length, 900, 1e-6);
    EXPECT_NEAR(vol(tm.solid), m.area * 900, 1e-6 * m.area * 900);
    spec.plane = gp_Pln(gp_Pnt(1100, 0, 0), gp_Dir(1, 0, 0));
    auto e = trimExtendMember(m, m.solid, spec);
    ASSERT_TRUE(e) << e.error().message;
    EXPECT_TRUE(e.value().extended);
    tm.solid = e.value().solid;
    measureMember(tm);
    EXPECT_NEAR(tm.length, 1100, 1e-6);
    EXPECT_NEAR(vol(tm.solid), m.area * 1100, 1e-6 * m.area * 1100);
    // A tilted plane: the long point is half a width times tan(angle) beyond the axis point.
    const double ang = 30.0 * kPi / 180.0;
    spec.plane = gp_Pln(gp_Pnt(1100, 0, 0), gp_Dir(std::cos(ang), std::sin(ang), 0));
    auto q = trimExtendMember(m, m.solid, spec);
    ASSERT_TRUE(q) << q.error().message;
    EXPECT_NEAR(q.value().angle, 30.0, 1e-6);
    tm.solid = q.value().solid;
    measureMember(tm);
    EXPECT_NEAR(tm.length, 1100 + 20 * std::tan(ang), 1e-6);
}

TEST(FrameTrim, BodyToolTrimsAtItsFace) {
    auto r = buildFrame({{gp_Pnt(0, 0, 0), gp_Pnt(1000, 0, 0)}, {gp_Pnt(800, -100, 0), gp_Pnt(800, 300, 0)}}, bar("overlap"));
    ASSERT_TRUE(r) << r.error().message;
    // The member along y (x = 800) is the tool for the member along x, which crosses it.
    const auto& m = r.value().members[0];
    TrimExtendSpec spec;
    spec.usePlane = false;
    spec.end = "end";
    spec.tool = r.value().members[1].solid;
    auto t = trimExtendMember(m, m.solid, spec);
    ASSERT_TRUE(t) << t.error().message;
    FrameMember tm = m;
    tm.solid = t.value().solid;
    measureMember(tm);
    EXPECT_NEAR(tm.length, 800 - 20, 1e-6);
}
