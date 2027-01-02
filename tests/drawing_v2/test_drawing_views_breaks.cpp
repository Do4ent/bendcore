// Broken and cropped views (docs/drawing/VIEWS.md, "Breaks" and "Cropped view"). The expected numbers come from closed formulas:
// for a break [a, b] with a gap g (model mm = gap on the sheet / scale) a coordinate t >= b is drawn at t - (b - a) + g.

#include "test_drawing_views_support.hpp"

#include <BRepAlgoAPI_Cut.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <gp_Ax2.hxx>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <numbers>

using namespace dvtest;
using bendcore::kernel::Shape;

namespace {

Drawing a3() { return Drawing::create(gostSheet(GostFormat::A3, 1, Orientation::Landscape).value()).value(); }

// Shaft d20 x 100 along X.
Shape shaft() { return Shape(BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, 0), gp_Dir(1, 0, 0)), 10.0, 100.0).Shape()); }

// Plate 100 x 40 (X x Z), 5 thick, with holes d6 along Y at the given x, z = 20.
Shape plateWithHoles(const std::vector<double>& xs, double d = 6.0) {
    TopoDS_Shape s = BRepPrimAPI_MakeBox(100.0, 5.0, 40.0).Shape();
    for (double x : xs)
        s = BRepAlgoAPI_Cut(s, BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(x, -1, 20), gp_Dir(0, 1, 0)), d / 2, 7.0).Shape()).Shape();
    return Shape(s);
}

SheetView front(const Shape& s, double scale = 1.0, Point2 anchor = {50, 100}) {
    auto v = projectShape(s, defaultFrontFrame());
    EXPECT_TRUE(v.ok());
    return SheetView{v.value(), scale, anchor};
}

ViewBreak cutX(double from, double to, ViewBreakStyle style = ViewBreakStyle::Wavy) {
    return ViewBreak{BreakAxis::X, from, to, style, std::nullopt};
}

Status draw(Drawing& d, const SheetView& v) {
    SheetView flat = v;
    flat.breaks.clear();
    flat.crop.clear();
    const std::size_t first = d.entities().size();
    if (auto st = renderView(d, flat); !st) return st;
    return applyViewCuts(d, first, v);
}

// Horizontal segments of the visible layer at sheet height y, sorted by x.
std::vector<std::pair<double, double>> horizontalAt(const Drawing& d, double y) {
    std::vector<std::pair<double, double>> out;
    for (const Entity& e : d.entities())
        if (const auto* l = std::get_if<LineSeg>(&e.geometry))
            if (std::abs(l->a.y - y) < 1e-6 && std::abs(l->b.y - y) < 1e-6 && e.layer == "VISIBLE")
                out.emplace_back(std::min(l->a.x, l->b.x), std::max(l->a.x, l->b.x));
    std::sort(out.begin(), out.end());
    return out;
}

double length(const LineSeg& l) { return std::hypot(l.b.x - l.a.x, l.b.y - l.a.y); }

}  // namespace

TEST(DrawingViewBreaks, MapMovesThePartBeyondTheBreak) {
    SheetView v = front(shaft());
    v.breaks = {cutX(30, 70)};
    EXPECT_NEAR(v.toSheet({20, 0}).x, 50 + 20, 1e-9);
    EXPECT_NEAR(v.toSheet({80, 0}).x, 50 + 80 - 40 + 5, 1e-9);  // 45
    EXPECT_NEAR(v.sheetBounds().width(), 100 - 40 + 5, 1e-6);   // 65
    EXPECT_TRUE(v.removedByBreak({50, 0}));
    EXPECT_FALSE(v.removedByBreak({30, 0}));
    for (double t : {0.0, 12.0, 45.0, 70.0, 99.0}) EXPECT_NEAR(v.fromSheet(v.toSheet({t, 3})).x, t, 1e-9) << t;
    v.scale = 2.0;  // the gap of 5 mm of the sheet is 2.5 mm of the model
    EXPECT_NEAR(v.toSheet({80, 0}).x - 50, 2.0 * (80 - 40 + 2.5), 1e-9);  // 85
    v.scale = 1.0;
    v.breaks = {cutX(20, 30), cutX(60, 75)};
    EXPECT_NEAR(v.sheetBounds().width(), 100 - 10 - 15 + 2 * 5, 1e-6);
    EXPECT_NEAR(v.fromSheet(v.toSheet({90, 0})).x, 90, 1e-9);
}

TEST(DrawingViewBreaks, CutsTheGeneratrix) {
    SheetView v = front(shaft());
    v.breaks = {cutX(30, 70)};
    Drawing d = a3();
    ASSERT_TRUE(draw(d, v));
    const auto top = horizontalAt(d, 100 + 10);
    ASSERT_EQ(top.size(), 2u);
    EXPECT_NEAR(top[0].first, 50, 1e-6);
    EXPECT_NEAR(top[0].second, 80, 1e-6);
    EXPECT_NEAR(top[1].first, 85, 1e-6);
    EXPECT_NEAR(top[1].second, 115, 1e-6);
    EXPECT_NEAR((top[0].second - top[0].first) + (top[1].second - top[1].first), 60, 1e-6);
}

TEST(DrawingViewBreaks, HolesMoveOrDisappearAndACircleOnTheBreakIsAnError) {
    SheetView v = front(plateWithHoles({20, 50, 80}));
    v.breaks = {cutX(30, 70)};
    Drawing d = a3();
    ASSERT_TRUE(draw(d, v));
    std::vector<double> centres;
    for (const Entity& e : d.entities())
        if (const auto* c = std::get_if<Circle>(&e.geometry))
            if (e.layer == "VISIBLE") centres.push_back(c->center.x - 50);
    std::sort(centres.begin(), centres.end());
    ASSERT_EQ(centres.size(), 2u);
    EXPECT_NEAR(centres[0], 20, 1e-6);
    EXPECT_NEAR(centres[1], 45, 1e-6);

    v.breaks = {cutX(20, 60)};  // through the hole at x = 20
    Drawing d2 = a3();
    const Status st = draw(d2, v);
    ASSERT_FALSE(st.ok());
    EXPECT_NE(st.error().message.find("an arc or circle crosses the break"), std::string::npos);
}

TEST(DrawingViewBreaks, BreakLines) {
    SheetView v = front(shaft());
    for (const ViewBreakStyle style : {ViewBreakStyle::Straight, ViewBreakStyle::Wavy, ViewBreakStyle::Zigzag}) {
        v.breaks = {cutX(30, 70, style)};
        Drawing d = a3();
        ASSERT_TRUE(renderViewBreakLines(d, v));
        ASSERT_EQ(d.entities().size(), 2u);
        const double xs[] = {50 + 30, 50 + 30 + 5};
        for (int i = 0; i < 2; ++i) {
            const Entity& e = d.entities()[std::size_t(i)];
            if (style == ViewBreakStyle::Straight) {
                const auto& l = std::get<LineSeg>(e.geometry);
                EXPECT_EQ(e.lineType, LineType::SolidThin);
                EXPECT_NEAR(l.a.x, xs[i], 1e-9);
                EXPECT_NEAR(length(l), 20 + 2 * kBreakLineOvershoot, 1e-9);
            } else if (style == ViewBreakStyle::Wavy) {
                // S = 20, wave 8: 5 half waves; amplitude min(1, 0.2 * 5) = 1. x = x0 -/+ sin(pi 5 s / S).
                EXPECT_EQ(e.lineType, LineType::SolidWavy);
                const auto& p = std::get<Polyline>(e.geometry).points;
                double len = 0;
                for (std::size_t k = 0; k < p.size(); ++k) {
                    const double s = p[k].y - 90.0;
                    EXPECT_NEAR(std::abs(p[k].x - xs[i]), std::abs(std::sin(std::numbers::pi * 5 * s / 20)), 1e-6);
                    if (k) len += std::hypot(p[k].x - p[k - 1].x, p[k].y - p[k - 1].y);
                }
                double exact = 0;
                const int n = 200000;
                for (int k = 0; k < n; ++k) {
                    const double s = 20.0 * (k + 0.5) / n, slope = std::numbers::pi * 5 / 20 * std::cos(std::numbers::pi * 5 * s / 20);
                    exact += std::hypot(1.0, slope) * 20.0 / n;
                }
                EXPECT_NEAR(len, exact, 0.02);
            } else {
                EXPECT_EQ(e.lineType, LineType::SolidThinZigzag);
            }
        }
    }
}

TEST(DrawingViewBreaks, Validation) {
    SheetView v = front(plateWithHoles({20}));
    auto message = [&](std::vector<ViewBreak> b) {
        v.breaks = std::move(b);
        const Status st = checkViewCuts(v);
        return st.ok() ? std::string() : st.error().message;
    };
    EXPECT_EQ(message({cutX(30, 70)}), "");
    EXPECT_NE(message({cutX(70, 30)}).find("from less than to"), std::string::npos);
    EXPECT_NE(message({cutX(30, 50), cutX(40, 60)}).find("overlap"), std::string::npos);
    EXPECT_NE(message({cutX(90, 120)}).find("goes beyond the view"), std::string::npos);
    EXPECT_NE(message({cutX(30, 34)}).find("removes less than its gap"), std::string::npos);
    EXPECT_NE(message({cutX(30, 33), cutX(40, 43), cutX(50, 53), cutX(60, 63), cutX(70, 73)}).find("at most 4 breaks"),
              std::string::npos);
    v.breaks.clear();
    v.crop = {{10, 10}, {50, 30}, {50, 10}, {10, 30}};
    EXPECT_NE(checkViewCuts(v).error().message.find("intersects itself"), std::string::npos);
    v.crop = {{10, 10}, {50, 10}};
    EXPECT_NE(checkViewCuts(v).error().message.find("at least 3 points"), std::string::npos);
    v.crop = {{40, 10}, {60, 10}, {60, 30}, {40, 30}};
    EXPECT_NE(checkViewCuts(v).error().message.find("holds nothing"), std::string::npos);
}

TEST(DrawingViewCrop, RectangleAroundAHole) {
    // Plate 100 x 100 with a hole d20 in the middle, crop 60 x 60 about the middle.
    TopoDS_Shape s = BRepPrimAPI_MakeBox(gp_Pnt(-50, 0, -50), 100.0, 5.0, 100.0).Shape();
    s = BRepAlgoAPI_Cut(s, BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, -1, 0), gp_Dir(0, 1, 0)), 10.0, 7.0).Shape()).Shape();
    SheetView v = front(Shape(s), 1.0, {200, 150});
    v.crop = {{-30, -30}, {30, -30}, {30, 30}, {-30, 30}};
    ASSERT_TRUE(checkViewCuts(v));
    Drawing d = a3();
    ASSERT_TRUE(draw(d, v));
    int circles = 0, contour = 0;
    for (const Entity& e : d.entities()) {
        if (const auto* c = std::get_if<Circle>(&e.geometry)) {
            ++circles;
            EXPECT_NEAR(2 * std::numbers::pi * c->radius, 62.832, 1e-3);
        } else if (const auto* l = std::get_if<LineSeg>(&e.geometry)) {
            EXPECT_EQ(e.layer, "THIN") << "the outline of the plate is outside the contour";
            EXPECT_NEAR(length(*l), 60, 1e-9);
            ++contour;
        }
    }
    EXPECT_EQ(circles, 1);
    EXPECT_EQ(contour, 4);
    EXPECT_NEAR(v.sheetBounds().width(), 60, 1e-9);
}

TEST(DrawingViewCrop, ContourDividesACircleByTheIntersections) {
    SheetView v = front(plateWithHoles({20}, 10.0), 1.0, {0, 0});
    // The right half plane x >= 23 of the hole (centre 20, 20, radius 5): the arc from -acos(3/5) to +acos(3/5).
    v.crop = {{23, 5}, {40, 5}, {40, 35}, {23, 35}};
    Drawing d = a3();
    ASSERT_TRUE(draw(d, v));
    const Arc* arc = nullptr;
    for (const Entity& e : d.entities())
        if (const auto* a = std::get_if<Arc>(&e.geometry)) arc = a;
    ASSERT_NE(arc, nullptr);
    const double half = std::acos(3.0 / 5.0) * 180.0 / std::numbers::pi;
    EXPECT_NEAR(arc->startDeg, 360 - half, 1e-6);
    EXPECT_NEAR(arc->endDeg, half, 1e-6);
}

TEST(DrawingViewCrop, HatchRegionIsCut) {
    // Square 100 x 100 with a square hole 20 x 20, clipped to 60 x 60: 3600 - 400. A concave contour (L shape) too.
    const std::vector<std::vector<Point2>> loops{{{-50, -50}, {50, -50}, {50, 50}, {-50, 50}}, {{-10, -10}, {10, -10}, {10, 10}, {-10, 10}}};
    auto area = [](const std::vector<std::vector<Point2>>& ls) {
        // Even-odd: loops that lie inside others are holes.
        double a = 0;
        for (std::size_t i = 0; i < ls.size(); ++i) {
            int depth = 0;
            for (std::size_t j = 0; j < ls.size(); ++j) {
                if (i == j) continue;
                const Point2 p = ls[i][0];
                bool in = false;
                for (std::size_t m = 0, n = ls[j].size() - 1; m < ls[j].size(); n = m++)
                    if ((ls[j][m].y > p.y) != (ls[j][n].y > p.y) &&
                        p.x < (ls[j][n].x - ls[j][m].x) * (p.y - ls[j][m].y) / (ls[j][n].y - ls[j][m].y) + ls[j][m].x)
                        in = !in;
                depth += in ? 1 : 0;
            }
            a += (depth % 2 ? -1.0 : 1.0) * std::abs(polygonArea(ls[i]));
        }
        return a;
    };
    EXPECT_NEAR(area(clipLoops(loops, {{-30, -30}, {30, -30}, {30, 30}, {-30, 30}})), 3600 - 400, 1e-6);
    // L: 60 x 60 less the upper right 30 x 30; the hole 20 x 20 loses its quarter there.
    const std::vector<Point2> l{{-30, -30}, {30, -30}, {30, 0}, {0, 0}, {0, 30}, {-30, 30}};
    EXPECT_NEAR(area(clipLoops(loops, l)), (3600 - 900) - 300, 1e-6);
    // Boundaries that coincide with the edges of the region.
    EXPECT_NEAR(area(clipLoops(loops, {{-50, -50}, {0, -50}, {0, 50}, {-50, 50}})), (10000 - 400) / 2.0, 1e-6);
}
