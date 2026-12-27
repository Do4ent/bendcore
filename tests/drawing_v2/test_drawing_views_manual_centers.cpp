// Plane construction of the manual centre lines and the region of a seed point (GOST 2.303 table 1, GOST 2.305 item 4.3,
// GOST 2.306). Reference values are the construction formulas, not the output of the code under test.

#include <bendcore/drawing_v2/view_sheet.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>

using namespace bendcore::drawing_v2;
using namespace bendcore::drawing_v2::views;

namespace {

constexpr double kPi = std::numbers::pi;

ViewEdge line(Point2 a, Point2 b, EdgeClass cls = EdgeClass::Sharp, Visibility v = Visibility::Visible) {
    ViewEdge e;
    e.curve = LineSeg{a, b};
    e.cls = cls;
    e.visibility = v;
    return e;
}
ViewEdge circle(Point2 c, double r) {
    ViewEdge e;
    e.curve = Circle{c, r};
    return e;
}
std::vector<ViewEdge> rectangle(double x0, double y0, double x1, double y1) {
    return {line({x0, y0}, {x1, y0}), line({x1, y0}, {x1, y1}), line({x1, y1}, {x0, y1}), line({x0, y1}, {x0, y0})};
}
double dist(Point2 p, Point2 a, Point2 b) {  // distance from a point to the line through a, b
    return std::abs((b.x - a.x) * (a.y - p.y) - (a.x - p.x) * (b.y - a.y)) / std::hypot(b.x - a.x, b.y - a.y);
}

}  // namespace

TEST(ManualCentersAxis, ParallelEdgesGiveTheMidlineOverTheCommonExtent) {
    auto r = axisBetweenEdges(LineSeg{{0, 0}, {0, 50}}, LineSeg{{8, 12}, {8, 50}});
    ASSERT_TRUE(r.ok()) << r.error().message;
    const AxisLine& a = r.value();
    EXPECT_NEAR(a.a.x, 4.0, 1e-9);
    EXPECT_NEAR(a.b.x, 4.0, 1e-9);
    EXPECT_NEAR(std::min(a.a.y, a.b.y), 12.0, 1e-9);
    EXPECT_NEAR(std::max(a.a.y, a.b.y), 50.0, 1e-9);
    EXPECT_NEAR(a.radius, 4.0, 1e-9);
    EXPECT_NEAR(dist(a.a, {0, 0}, {0, 50}), 4.0, 1e-9);
    EXPECT_NEAR(dist(a.a, {8, 12}, {8, 50}), 4.0, 1e-9);
}

TEST(ManualCentersAxis, EdgesAt90DegreesGiveTheBisectorAt45AndAt30And90The60) {
    // Edges from the corner (0, 0) along +x and +y: the bisector at 45 degrees from the x axis.
    auto r = axisBetweenEdges(LineSeg{{0, 0}, {20, 0}}, LineSeg{{0, 0}, {0, 20}});
    ASSERT_TRUE(r.ok()) << r.error().message;
    const Point2 d{r.value().b.x - r.value().a.x, r.value().b.y - r.value().a.y};
    EXPECT_NEAR(std::atan2(std::abs(d.y), std::abs(d.x)), kPi / 4, 1e-9);
    EXPECT_NEAR(std::hypot(d.x, d.y), 20.0, 1e-9);  // over the shorter edge
    // Edges at 30 and 90 degrees from the corner: the bisector at 60.
    const double c30 = std::cos(kPi / 6), s30 = std::sin(kPi / 6);
    auto r2 = axisBetweenEdges(LineSeg{{0, 0}, {10 * c30, 10 * s30}}, LineSeg{{0, 0}, {0, 10}});
    ASSERT_TRUE(r2.ok()) << r2.error().message;
    const Point2 d2{r2.value().b.x - r2.value().a.x, r2.value().b.y - r2.value().a.y};
    EXPECT_NEAR(std::atan2(d2.y, d2.x), kPi / 3, 1e-9);
}

TEST(ManualCentersAxis, ImpossibleInputIsRefusedWithAReason) {
    EXPECT_FALSE(axisBetweenEdges(LineSeg{{0, 0}, {10, 0}}, LineSeg{{0, 5}, {0, 5}}).ok());           // zero length
    EXPECT_FALSE(axisBetweenEdges(LineSeg{{0, 0}, {10, 0}}, LineSeg{{20, 0}, {30, 0}}).ok());          // one line
    EXPECT_FALSE(axisBetweenEdges(LineSeg{{0, 0}, {10, 0}}, LineSeg{{20, 5}, {30, 5}}).ok());          // no overlap
    EXPECT_FALSE(axisThroughPoints({1, 1}, {1, 1}, 5).ok());
    EXPECT_FALSE(axisThroughPoints({0, 0}, {10, 0}, -1).ok());
    // Radius 5 on a 10 mm axis: the line type follows the same rule as the automatic axes (checked in the render tests).
    auto a = axisThroughPoints({0, 0}, {10, 0}, 5);
    ASSERT_TRUE(a.ok());
    EXPECT_NEAR(a.value().radius, 5.0, 1e-12);
}

TEST(ManualCentersPitch, CircleThroughThreeHolesOfTheBoltCircle) {
    // Holes of the flange: BC/2 = 47.5 at 0, 120 and 240 degrees.
    std::vector<Point2> c;
    for (int deg : {0, 120, 240}) c.push_back({47.5 * std::cos(deg * kPi / 180), 47.5 * std::sin(deg * kPi / 180)});
    auto r = pitchCircleThrough(c);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(r.value().center.x, 0.0, 1e-6);
    EXPECT_NEAR(r.value().center.y, 0.0, 1e-6);
    EXPECT_NEAR(r.value().radius, 47.5, 1e-6);
    // A fourth centre on the circle is accepted, one off it (by more than 1e-5 R) is refused, as are two points and a line.
    c.push_back({47.5 * std::cos(60 * kPi / 180), 47.5 * std::sin(60 * kPi / 180)});
    EXPECT_TRUE(pitchCircleThrough(c).ok());
    c.push_back({40, 0});
    EXPECT_FALSE(pitchCircleThrough(c).ok());
    EXPECT_FALSE(pitchCircleThrough({{0, 0}, {1, 0}}).ok());
    EXPECT_FALSE(pitchCircleThrough({{0, 0}, {1, 0}, {2, 0}}).ok());
}

TEST(ManualCentersSuppress, MarksAxesAndTheCircleOfCentres) {
    CenterGeometry g;
    for (int i = 0; i < 4; ++i) {
        CenterMark m;
        m.center = {10.0 * i, 0};
        m.radius = 2;
        m.faceIndex = UINT32_MAX;
        m.edgeIndex = 100 + i;
        m.radial = Point2{1, 0};
        g.marks.push_back(m);
    }
    CenterMark byFace;
    byFace.center = {0, 50};
    byFace.faceIndex = 7;
    g.marks.push_back(byFace);
    g.axes.push_back(AxisLine{{0, 0}, {0, 10}, 3, 9});
    g.circles.push_back(PitchCircle{{0, 0}, 20, {0, 1, 2, 3}});
    // One edge of four: the circle keeps three centres.
    EXPECT_EQ(suppressCenters(g, {}, {100}), 1u);
    ASSERT_EQ(g.marks.size(), 4u);
    ASSERT_EQ(g.circles.size(), 1u);
    EXPECT_EQ(g.circles[0].members.size(), 3u);
    // A face: the mark of the face and the axis of the face go.
    EXPECT_EQ(suppressCenters(g, {7, 9}, {}), 2u);
    EXPECT_TRUE(g.axes.empty());
    // A second edge: two centres remain, the circle goes and the marks lose their radial lines.
    EXPECT_EQ(suppressCenters(g, {}, {101}), 1u);
    EXPECT_TRUE(g.circles.empty());
    for (const CenterMark& m : g.marks) EXPECT_FALSE(m.radial.has_value());
}

TEST(ManualCentersNearest, TheNearestMarkOrAxisWithinTheTolerance) {
    CenterGeometry g;
    CenterMark m;
    m.center = {10, 10};
    m.radius = 3;
    g.marks.push_back(m);
    g.axes.push_back(AxisLine{{30, 0}, {30, 20}, 3, 1});
    auto hitMark = nearestCenter(g, {10, 12.5}, 1.0, 3.0);
    ASSERT_TRUE(hitMark);
    EXPECT_TRUE(hitMark->first);
    auto hitAxis = nearestCenter(g, {30.4, 8}, 1.0, 3.0);
    ASSERT_TRUE(hitAxis);
    EXPECT_FALSE(hitAxis->first);
    EXPECT_FALSE(nearestCenter(g, {20, 5}, 1.0, 3.0));
}

TEST(ViewRegion, RectangleLShapeAndSquareWithAHole) {
    // Rectangle 40 x 30.
    auto r = regionAtPoint(rectangle(0, 0, 40, 30), {10, 10}, 0.01);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(r.value().area, 1200.0, 1e-9);
    // L-shape: 40 x 30 without the corner 20 x 15: 1200 - 300 = 900.
    std::vector<ViewEdge> l = {line({0, 0}, {40, 0}), line({40, 0}, {40, 15}), line({40, 15}, {20, 15}),
                               line({20, 15}, {20, 30}), line({20, 30}, {0, 30}), line({0, 30}, {0, 0})};
    auto rl = regionAtPoint(l, {5, 25}, 0.01);
    ASSERT_TRUE(rl.ok()) << rl.error().message;
    EXPECT_NEAR(rl.value().area, 900.0, 1e-9);
    // Square 60 x 60 with a hole d = 20: 3600 - pi * 100, with the deficit of the polygon bounded by (4 pi / 3) r s.
    auto sq = rectangle(0, 0, 60, 60);
    sq.push_back(circle({30, 30}, 10));
    auto rh = regionAtPoint(sq, {5, 5}, 0.01);
    ASSERT_TRUE(rh.ok()) << rh.error().message;
    const double exact = 3600.0 - kPi * 100.0;
    EXPECT_NEAR(rh.value().area, exact, 4.0 * kPi / 3.0 * 10.0 * 0.01 + 1e-9);
    EXPECT_EQ(rh.value().loops.size(), 2u);
    // A seed inside the hole is the hole itself.
    auto inner = regionAtPoint(sq, {30, 30}, 0.01);
    ASSERT_TRUE(inner.ok()) << inner.error().message;
    EXPECT_NEAR(inner.value().area, kPi * 100.0, 4.0 * kPi / 3.0 * 10.0 * 0.01 + 1e-9);
}

TEST(ViewRegion, HiddenAndSmoothEdgesDoNotBoundTheRegionAndErrorsAreReasoned) {
    auto e = rectangle(0, 0, 40, 30);
    e.push_back(line({20, 0}, {20, 30}, EdgeClass::Smooth));                               // a transition line
    e.push_back(line({10, 0}, {10, 30}, EdgeClass::Sharp, Visibility::Hidden));            // a hidden line
    auto r = regionAtPoint(e, {5, 5}, 0.01);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(r.value().area, 1200.0, 1e-9);
    // A seed on an edge, outside the figure and an open polyline: each gives an error.
    EXPECT_FALSE(regionAtPoint(e, {0, 10}, 0.01).ok());
    EXPECT_FALSE(regionAtPoint(e, {100, 100}, 0.01).ok());
    EXPECT_FALSE(regionAtPoint({line({0, 0}, {10, 0}), line({10, 0}, {10, 10})}, {3, 3}, 0.01).ok());
    EXPECT_FALSE(regionAtPoint(rectangle(0, 0, 10, 10), {5, 5}, 0.0).ok());
}
