// Images of compression springs (GOST 2.401): wire sections, tangent lines, abbreviation of the middle
// turns, view along the axis, against positions computed here from the spring parameters.

#include "test_symbol_support.hpp"

#include <bendcore/drawing_v2/drawing_springs.hpp>

#include <gtest/gtest.h>

#include <cmath>

using namespace bendcore::drawing_v2;
using namespace bendcore::drawing_v2::annotations;
using namespace symtest;

namespace {

constexpr double kScale = 2.0;
const Point2 kAnchor{100.0, 100.0};

SheetView sheet() { return SheetView{ProjectedView{}, kScale, kAnchor}; }

// Spring along z from the origin: d = 2, D = 16, free length 20, n = 2, n2 = 2.
SpringInfo shortSpring() {
    SpringInfo s;
    s.wire = 2;
    s.meanDiameter = 16;
    s.freeLength = 20;
    s.activeCoils = 2;
    s.endCoils = 2;
    return s;
}

// Sheet point of the local (s along the axis, t across it, +t = +w) on the front view with the axis up:
// u = (0, 1), w = (-1, 0).
Point2 S(double s, double t) { return {kAnchor.x - kScale * t, kAnchor.y + kScale * s}; }

std::vector<SymbolLine> lines(const SpringInfo& sp, SpringStyle st = SpringStyle::Section) {
    const auto imgs = springImages({sp}, defaultFrontFrame());
    EXPECT_EQ(imgs.size(), 1u);
    SpringOptions o;
    o.style = st;
    return springLines(imgs.at(0), sheet(), {}, o);
}

bool hasCircle(const std::vector<SymbolLine>& v, Point2 c, double r) {
    for (const SymbolLine& l : v)
        if (const auto* k = std::get_if<Circle>(&l.curve))
            if (samePoint(k->center, c, 1e-9) && std::abs(k->radius - r) < 1e-9) return true;
    return false;
}

}  // namespace

TEST(DrawingSprings, PitchAndCrossings) {
    const SpringInfo sp = shortSpring();
    EXPECT_NEAR(springPitch(sp), (20 - 1.5 * 2) / 2.0, 1e-12);  // t = (l0 - (n2 - 1/2) d) / n = 8.5
    const auto cr = springCrossings(sp);
    // Independent positions: first centre d/4 below the first face, support half-turns rise d/2,
    // working half-turns rise t/2, the last centre d/4 above the last face.
    const double z[9] = {-0.5, 0.5, 1.5, 5.75, 10.0, 14.25, 18.5, 19.5, 20.5};
    ASSERT_EQ(cr.size(), 9u);
    for (int j = 0; j < 9; ++j) {
        EXPECT_NEAR(cr[std::size_t(j)].s, z[j], 1e-9);
        EXPECT_EQ(cr[std::size_t(j)].side, j % 2 == 0 ? 1 : -1);
    }
    EXPECT_TRUE(validateSpring(sp).ok());
    SpringInfo bad = sp;
    bad.freeLength = 4;  // the turns would touch
    EXPECT_FALSE(validateSpring(bad).ok());
    bad = sp;
    bad.meanDiameter = 2;
    EXPECT_FALSE(validateSpring(bad).ok());
    bad = sp;
    bad.endCoils = 5;
    EXPECT_FALSE(validateSpring(bad).ok());
}

TEST(DrawingSprings, SectionCirclesChordsAndTangents) {
    const auto v = lines(shortSpring());
    const double r = 1.0 * kScale;
    // Interior wire sections are full circles of the wire diameter at (s, +-D/2).
    const double z[9] = {-0.5, 0.5, 1.5, 5.75, 10.0, 14.25, 18.5, 19.5, 20.5};
    std::size_t full = 0;
    for (int j = 0; j < 9; ++j) {
        const double t = j % 2 == 0 ? 8.0 : -8.0;
        const bool inside = z[j] - 1 >= 0 && z[j] + 1 <= 20;
        if (inside) {
            EXPECT_TRUE(hasCircle(v, S(z[j], t), r)) << j;
            ++full;
        }
    }
    EXPECT_EQ(full, 5u);
    std::size_t circles = 0, arcs = 0;
    for (const SymbolLine& l : v) {
        circles += std::holds_alternative<Circle>(l.curve);
        arcs += std::holds_alternative<Arc>(l.curve);
    }
    EXPECT_EQ(circles, 5u);
    EXPECT_EQ(arcs, 4u);  // the four wire sections cut by the ground end faces
    // End sections: chord on the end face at distance h = d/2 from the wire centre: length 2 sqrt(r^2 - h^2).
    const auto thick = segments(v, LineType::SolidThick);
    const double half = std::sqrt(1.0 - 0.25);
    EXPECT_TRUE(hasSegment(thick, S(0, 8 + half), S(0, 8 - half)));    // j = 0 on the first face
    EXPECT_TRUE(hasSegment(thick, S(0, -8 + half), S(0, -8 - half)));  // j = 1
    EXPECT_TRUE(hasSegment(thick, S(20, 8 + half), S(20, 8 - half)));  // j = 8 on the last face
    EXPECT_TRUE(hasSegment(thick, S(20, -8 + half), S(20, -8 - half)));
    // Back half-turns of a right-hand spring: from crossing 3 (t = -R) to crossing 4 (t = +R): the two
    // tangents are the centre line shifted by +-r along its normal.
    const double ds = 10.0 - 5.75, dt = 16.0, len = std::hypot(ds, dt);
    const double ns = -dt / len, nt = ds / len;
    EXPECT_TRUE(hasSegment(thick, S(5.75 + ns, -8 + nt), S(10.0 + ns, 8 + nt)));
    EXPECT_TRUE(hasSegment(thick, S(5.75 - ns, -8 - nt), S(10.0 - ns, 8 - nt)));
    // The tangents touch the circles: distance from the centre of the section to the line equals r.
    const double dist = std::abs((S(10.0, 8).x - S(5.75, -8).x) * (S(5.75, -8).y - S(5.75 + ns, -8 + nt).y) -
                                 (S(5.75, -8).x - S(5.75 + ns, -8 + nt).x) * (S(10.0, 8).y - S(5.75, -8).y)) /
                        std::hypot(S(10.0, 8).x - S(5.75, -8).x, S(10.0, 8).y - S(5.75, -8).y);
    EXPECT_NEAR(dist, r, 1e-9);
    // The unsectioned (thin) lines do not occur.
    EXPECT_EQ(count(v, LineType::DashDotThin), 0u);
}

TEST(DrawingSprings, LeftHandUsesOtherHalfTurns) {
    SpringInfo l = shortSpring();
    l.rightHand = false;
    const auto v = segments(lines(l), LineType::SolidThick);
    const double ds = 5.75 - 1.5, dt = -16.0, len = std::hypot(ds, dt);  // crossing 2 (t = +R) to 3 (t = -R)
    const double ns = -dt / len, nt = ds / len;
    EXPECT_TRUE(hasSegment(v, S(1.5 + ns, 8 + nt), S(5.75 + ns, -8 + nt)));
    const auto right = segments(lines(shortSpring()), LineType::SolidThick);
    EXPECT_FALSE(hasSegment(right, S(1.5 + ns, 8 + nt), S(5.75 + ns, -8 + nt)));
}

TEST(DrawingSprings, ManyTurnsAreAbbreviated) {
    SpringInfo sp;
    sp.wire = 2;
    sp.meanDiameter = 16;
    sp.freeLength = 40;
    sp.activeCoils = 6;
    sp.endCoils = 2;  // n1 = 8 > 4: end turns only (4 crossings per end)
    const auto cr = springCrossings(sp);
    ASSERT_EQ(cr.size(), 17u);
    const auto v = lines(sp);
    // Centre lines through the centres of the omitted sections on both sides: from the last kept
    // crossing of the side to the first kept one of the upper end.
    const auto cl = segments(v, LineType::DashDotThin);
    ASSERT_EQ(cl.size(), 2u);
    EXPECT_TRUE(hasSegment(cl, S(cr[2].s, 8), S(cr[14].s, 8)));
    EXPECT_TRUE(hasSegment(cl, S(cr[3].s, -8), S(cr[13].s, -8)));
    // No wire section circles between the kept ends (crossings 4..12).
    for (int j = 4; j <= 12; ++j)
        EXPECT_FALSE(hasCircle(v, S(cr[std::size_t(j)].s, j % 2 == 0 ? 8 : -8), 1.0 * kScale)) << j;
    EXPECT_TRUE(hasCircle(v, S(cr[3].s, -8), 1.0 * kScale));  // last kept section of the lower end
    // Using a larger threshold draws every turn and no centre lines.
    SpringOptions o;
    o.abbreviateAbove = 20;
    const auto full = springLines(springImages({sp}, defaultFrontFrame()).at(0), sheet(), {}, o);
    EXPECT_EQ(count(full, LineType::DashDotThin), 0u);
    EXPECT_TRUE(hasCircle(full, S(cr[8].s, 8), 1.0 * kScale));
}

TEST(DrawingSprings, ExteriorAndEndViews) {
    const auto ext = lines(shortSpring(), SpringStyle::Exterior);
    // Exterior: tangents of the front half-turns (the even ones of a right-hand spring), outer wire arcs.
    const auto thick = segments(ext, LineType::SolidThick);
    // Even j = 4: crossing 4 (t = +R, s = 10) to crossing 5 (t = -R, s = 14.25).
    const double d4 = 14.25 - 10.0, t4 = -16.0, l4 = std::hypot(d4, t4);
    EXPECT_TRUE(hasSegment(thick, S(10 - t4 / l4, 8 + d4 / l4), S(14.25 - t4 / l4, -8 + d4 / l4)));
    for (const SymbolLine& l : ext) EXPECT_FALSE(std::holds_alternative<Circle>(l.curve));
    // View along the axis: circles of D + d and D - d.
    const ViewFrame top = makeFrame({0, 0, 1}, {1, 0, 0}).value();
    const auto img = springImages({shortSpring()}, top);
    ASSERT_EQ(img.size(), 1u);
    EXPECT_EQ(img[0].view, SpringView::EndOn);
    const auto e = springLines(img[0], sheet(), {});
    ASSERT_EQ(e.size(), 2u);
    EXPECT_NEAR(std::get<Circle>(e[0].curve).radius, (8 + 1) * kScale, 1e-9);
    EXPECT_NEAR(std::get<Circle>(e[1].curve).radius, (8 - 1) * kScale, 1e-9);
}

TEST(DrawingSprings, ViewSelectionAndSection) {
    SpringInfo oblique = shortSpring();
    oblique.axis = {0, std::sqrt(0.5), std::sqrt(0.5)};
    EXPECT_TRUE(springImages({oblique}, defaultFrontFrame()).empty());
    CuttingPlane plane;
    plane.point = {0, 0, 0};
    plane.sight = {0, 1, 0};
    SpringInfo off = shortSpring();
    off.origin = {0, 3, 0};
    SpringInfo in = shortSpring();
    in.child = 7;
    const auto imgs = springImagesInSection({in, off}, defaultFrontFrame(), plane);
    ASSERT_EQ(imgs.size(), 1u);
    SectionView sec;
    sec.regions = {{{{0, 0}, {1, 0}, {1, 1}}}, {{{5, 5}, {6, 5}, {6, 6}}}};
    sec.regionOwner = {7, 8};
    const SectionView out = withUnsectionedSprings(sec, imgs, [](const ViewEdge&) { return std::optional<std::size_t>{}; });
    ASSERT_EQ(out.regions.size(), 1u);
    EXPECT_EQ(out.regionOwner[0], 8);
}

TEST(DrawingSprings, AssociativityAndExports) {
    SpringInfo a = shortSpring(), b = shortSpring();
    b.meanDiameter = 24;  // changed parameter: the sections move out by 4 mm each side
    const auto la = lines(a), lb = lines(b);
    EXPECT_TRUE(hasCircle(la, S(5.75, -8), 1.0 * kScale));
    EXPECT_TRUE(hasCircle(lb, S(5.75, -12), 1.0 * kScale));
    expectExports(la);
    expectExports(lines(shortSpring(), SpringStyle::Exterior));
    const ViewFrame top = makeFrame({0, 0, 1}, {1, 0, 0}).value();
    expectExports(springLines(springImages({a}, top).at(0), sheet(), {}));
    SpringInfo many = a;
    many.freeLength = 40;
    many.activeCoils = 6;
    expectExports(lines(many));
}
