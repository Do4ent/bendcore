// Table of conventional rolling-element symbols of bearings (GOST 2.420, table number by the standards
// register, verified = false) and the lines drawn from it, against sizes computed here.

#include "test_symbol_support.hpp"

#include <bendcore/drawing_v2/bearings.hpp>

#include <gtest/gtest.h>

#include <cmath>

using namespace bendcore::drawing_v2;
using namespace bendcore::drawing_v2::annotations;
using namespace symtest;

namespace {

using R = BearingInfo::Rolling;

BearingImage image(R rolling, double d, double D, double B, double apex = 0.0) {
    BearingImage img;
    img.info.d = d;
    img.info.D = D;
    img.info.B = B;
    img.info.rolling = rolling;
    img.info.rollerApex = apex;
    img.origin = {0, 0};
    img.axis = {1, 0};
    return img;
}

const SheetView kView{ProjectedView{}, 1.0, {50, 100}};

std::vector<BearingLine> symbols(const std::vector<BearingLine>& all) {
    std::vector<BearingLine> out;
    for (const BearingLine& l : all)
        if (l.role == BearingLine::Role::RollingElement) out.push_back(l);
    return out;
}

}  // namespace

TEST(DrawingBearingsTable, RowsPerType) {
    const auto& t = bearingSymbolTable();
    ASSERT_EQ(t.size(), 3u);
    EXPECT_EQ(bearingSymbolSpec(R::Ball).shape, BearingSymbolSpec::Shape::Circle);
    EXPECT_EQ(bearingSymbolSpec(R::CylindricalRoller).shape, BearingSymbolSpec::Shape::Rectangle);
    EXPECT_EQ(bearingSymbolSpec(R::TaperedRoller).shape, BearingSymbolSpec::Shape::RectangleToApex);
    EXPECT_EQ(bearingSymbolSpec(R::Unknown).rolling, R::Ball);  // not recognised: drawn as a ball
    for (const auto& row : t) {
        EXPECT_FALSE(row.verified);  // the table number is to be checked with the edition (human item)
        EXPECT_NE(std::string(row.reference).find("2.420"), std::string::npos);
        EXPECT_NE(std::string(row.nameRu), "");
        EXPECT_NE(std::string(row.nameEn), "");
    }
}

TEST(DrawingBearingsTable, BallSymbol) {
    const auto lines = bearingLines(image(R::Ball, 25, 52, 15), kView, {}, BearingSymbol::RollingElement);
    const auto s = symbols(lines);
    ASSERT_EQ(s.size(), 2u);  // both sides of the axis
    for (std::size_t i = 0; i < 2; ++i) {
        const Circle c = std::get<Circle>(s[i].curve);
        EXPECT_NEAR(c.radius, 0.3 * (52 - 25) / 2.0, 1e-9);  // diameter 0.3 (D - d) = 8.1
        EXPECT_NEAR(c.center.x, 50 + 7.5, 1e-9);
        EXPECT_NEAR(c.center.y, 100 + (i == 0 ? 1 : -1) * (25 + 52) / 4.0, 1e-9);
    }
}

TEST(DrawingBearingsTable, NarrowBearingCapsTheSymbol) {
    const auto s = symbols(bearingLines(image(R::Ball, 25, 52, 6), kView, {}, BearingSymbol::RollingElement));
    EXPECT_NEAR(std::get<Circle>(s.at(0).curve).radius, 0.9 * 6 / 2.0, 1e-9);  // not more than 0.9 B
}

TEST(DrawingBearingsTable, CylindricalRollerSymbol) {
    const auto s = symbols(bearingLines(image(R::CylindricalRoller, 25, 52, 15), kView, {}, BearingSymbol::RollingElement));
    ASSERT_EQ(s.size(), 8u);  // two rectangles of four segments
    // Rectangle 0.6 B = 9 along the axis by 0.3 (D - d) = 8.1 across, centred at (B/2, +-(d + D)/4).
    std::vector<LineSeg> seg;
    for (std::size_t i = 0; i < 4; ++i) seg.push_back(std::get<LineSeg>(s[i].curve));
    const double cx = 57.5, cy = 100 + 19.25;
    EXPECT_TRUE(hasSegment(seg, {cx - 4.5, cy - 4.05}, {cx + 4.5, cy - 4.05}));
    EXPECT_TRUE(hasSegment(seg, {cx + 4.5, cy - 4.05}, {cx + 4.5, cy + 4.05}));
    EXPECT_TRUE(hasSegment(seg, {cx + 4.5, cy + 4.05}, {cx - 4.5, cy + 4.05}));
    EXPECT_TRUE(hasSegment(seg, {cx - 4.5, cy + 4.05}, {cx - 4.5, cy - 4.05}));
}

TEST(DrawingBearingsTable, TaperedRollerPointsToApex) {
    // The apex lies on the axis at s = 40: the long side of the symbol is directed there.
    const auto s = symbols(bearingLines(image(R::TaperedRoller, 25, 52, 15, 40.0), kView, {}, BearingSymbol::RollingElement));
    ASSERT_EQ(s.size(), 8u);
    const double cx = 57.5, cy = 100 + 19.25;
    const double ex = 40.0 + 50 - cx, ey = 100 - cy, n = std::hypot(ex, ey);
    const double fx = -ey / n, fy = ex / n;
    const double hl = 4.5, hw = 4.05;
    std::vector<LineSeg> seg;
    for (std::size_t i = 0; i < 4; ++i) seg.push_back(std::get<LineSeg>(s[i].curve));
    const Point2 a{cx - hl * ex / n - hw * fx, cy - hl * ey / n - hw * fy};
    const Point2 b{cx + hl * ex / n - hw * fx, cy + hl * ey / n - hw * fy};
    EXPECT_TRUE(hasSegment(seg, a, b));
    // The long side is not parallel to the axis.
    EXPECT_GT(std::abs(b.y - a.y), 1.0);
}

TEST(DrawingBearingsTable, ExportsToThreeFormats) {
    for (R r : {R::Ball, R::CylindricalRoller, R::TaperedRoller}) {
        std::vector<SymbolLine> v;
        for (const BearingLine& l : bearingLines(image(r, 25, 52, 15, 40.0), kView, {}, BearingSymbol::RollingElement))
            v.push_back({std::visit([](const auto& c) { return std::variant<LineSeg, Arc, Circle>(c); }, l.curve), l.lineType, l.layer});
        expectExports(v);
    }
}
