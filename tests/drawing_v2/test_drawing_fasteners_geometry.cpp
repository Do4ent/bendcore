// Outline and conventional images of fasteners (GOST 2.315, 2.311): the lines against dimensions
// computed here from the table values of the product (independent of the drawing code), the choice of
// the view, unsectioned fasteners, export to DXF / SVG / PDF.

#include "test_symbol_support.hpp"

#include <bendcore/drawing_v2/drawing_fasteners.hpp>

#include <gtest/gtest.h>

#include <cmath>

using namespace bendcore::drawing_v2;
using namespace bendcore::drawing_v2::annotations;
using namespace symtest;

namespace {

constexpr double kScale = 2.0;
const Point2 kAnchor{100.0, 100.0};

// Bolt M10x40 (ISO 4014 table: s = 16, k = 6.4), pitch 1.5, thread 2d + 6 = 26 from the free end.
FastenerInfo bolt() {
    FastenerInfo f;
    f.shape = FastenerShape::HexBolt;
    f.origin = {0, 0, 50};
    f.axis = {0, 0, -1};  // head up (front view: z is up), shank down
    f.d = 10;
    f.length = 40;
    f.headHeight = 6.4;
    f.acrossFlats = 16;
    f.minorDiameter = 10 - 1.226869 * 1.5;
    f.threadLength = 26;
    return f;
}

SheetView sheet() { return SheetView{ProjectedView{}, kScale, kAnchor}; }

// Sheet point of the model point (x, z) on the front view.
Point2 S(double x, double z) { return {kAnchor.x + kScale * x, kAnchor.y + kScale * z}; }

std::vector<SymbolLine> sideLines(const FastenerInfo& f, FastenerOptions o = {FastenerStyle::Simplified}) {
    const auto imgs = fastenerImages({f}, defaultFrontFrame());
    EXPECT_EQ(imgs.size(), 1u);
    return fastenerLines(imgs.at(0), sheet(), {}, o);
}

}  // namespace

TEST(DrawingFasteners, HexBoltSideView) {
    const FastenerInfo f = bolt();
    const auto lines = sideLines(f);
    const auto thick = segments(lines, LineType::SolidThick);
    const auto thin = segments(lines, LineType::SolidThin);
    const double e = 16.0 * 2.0 / std::sqrt(3.0), z0 = 50.0, z1 = 50.0 - 6.4, z2 = 50.0 - 46.4, h = 5.0;
    // Head: rectangle e x k and the two edges between the three visible faces at +-e/4.
    EXPECT_TRUE(hasSegment(thick, S(-e / 2, z0), S(e / 2, z0)));
    EXPECT_TRUE(hasSegment(thick, S(-e / 2, z1), S(e / 2, z1)));
    EXPECT_TRUE(hasSegment(thick, S(-e / 2, z0), S(-e / 2, z1)));
    EXPECT_TRUE(hasSegment(thick, S(e / 2, z0), S(e / 2, z1)));
    EXPECT_TRUE(hasSegment(thick, S(e / 4, z0), S(e / 4, z1)));
    EXPECT_TRUE(hasSegment(thick, S(-e / 4, z0), S(-e / 4, z1)));
    // Shank d = 10, l = 40 and its end.
    EXPECT_TRUE(hasSegment(thick, S(-h, z1), S(-h, z2)));
    EXPECT_TRUE(hasSegment(thick, S(h, z1), S(h, z2)));
    EXPECT_TRUE(hasSegment(thick, S(-h, z2), S(h, z2)));
    // Thread: thin lines at d3/2 over 26 mm from the end, thick end-of-thread line across the shank.
    const double m = (10 - 1.226869 * 1.5) / 2, zt = z2 + 26;
    ASSERT_EQ(thin.size(), 2u);
    EXPECT_TRUE(hasSegment(thin, S(-m, zt), S(-m, z2)));
    EXPECT_TRUE(hasSegment(thin, S(m, zt), S(m, z2)));
    EXPECT_TRUE(hasSegment(thick, S(-h, zt), S(h, zt)));
    EXPECT_EQ(thick.size(), 6u + 3u + 1u);
    // Total length on the sheet equals (k + l) * scale.
    double ymin = 1e9, ymax = -1e9;
    for (const LineSeg& s : thick)
        for (Point2 p : {s.a, s.b}) { ymin = std::min(ymin, p.y); ymax = std::max(ymax, p.y); }
    EXPECT_NEAR(ymax - ymin, 46.4 * kScale, 1e-9);
}

TEST(DrawingFasteners, AssociativityWithParameter) {
    FastenerInfo f = bolt();
    const auto a = sideLines(f);
    f.length = 60;  // longer bolt of the same part: the image follows
    const auto b = sideLines(f);
    double ya = 1e9, yb = 1e9;
    for (const LineSeg& s : segments(a, LineType::SolidThick)) ya = std::min({ya, s.a.y, s.b.y});
    for (const LineSeg& s : segments(b, LineType::SolidThick)) yb = std::min({yb, s.a.y, s.b.y});
    EXPECT_NEAR(ya - yb, 20.0 * kScale, 1e-9);
}

TEST(DrawingFasteners, OtherShapes) {
    FastenerInfo f;
    f.origin = {0, 0, 30};
    f.axis = {0, 0, -1};
    f.d = 10;
    // Cap screw ISO 4762 M10x30: dk = 16, k = 10.
    f.shape = FastenerShape::SocketHeadScrew;
    f.length = 30;
    f.headHeight = 10;
    f.headDiameter = 16;
    f.acrossFlats = 8;
    auto thick = segments(sideLines(f), LineType::SolidThick);
    EXPECT_EQ(thick.size(), 4u + 3u);
    EXPECT_TRUE(hasSegment(thick, S(-8, 30), S(8, 30)));
    EXPECT_TRUE(hasSegment(thick, S(-5, 20), S(-5, -10)));
    // Nut: m = 8.4 (M10), s = 16: six lines as the head of a bolt.
    f = {};
    f.origin = {0, 0, 10};
    f.axis = {0, 0, -1};
    f.shape = FastenerShape::HexNut;
    f.d = 10;
    f.headHeight = 8.4;
    f.acrossFlats = 16;
    EXPECT_EQ(segments(sideLines(f), LineType::SolidThick).size(), 6u);
    // Washer 10: d2 = 20, h = 2: rectangle 20 x 2.
    f = {};
    f.origin = {0, 0, 10};
    f.axis = {0, 0, -1};
    f.shape = FastenerShape::PlainWasher;
    f.headHeight = 2;
    f.outerDiameter = 20;
    f.innerDiameter = 10.5;
    thick = segments(sideLines(f), LineType::SolidThick);
    EXPECT_EQ(thick.size(), 4u);
    EXPECT_TRUE(hasSegment(thick, S(-10, 10), S(10, 10)));
    EXPECT_TRUE(hasSegment(thick, S(-10, 8), S(10, 8)));
    // Pin 6 x 24 with chamfer 1: octagon and two chamfer edges.
    f = {};
    f.origin = {0, 0, 24};
    f.axis = {0, 0, -1};
    f.shape = FastenerShape::ParallelPin;
    f.d = 6;
    f.length = 24;
    f.chamfer = 1;
    thick = segments(sideLines(f), LineType::SolidThick);
    EXPECT_EQ(thick.size(), 10u);
    EXPECT_TRUE(hasSegment(thick, S(-2, 24), S(2, 24)));      // top face 6 - 2 * 1
    EXPECT_TRUE(hasSegment(thick, S(-3, 23), S(3, 23)));      // chamfer edge
    EXPECT_TRUE(hasSegment(thick, S(-3, 23), S(-3, 1)));      // cylinder
}

TEST(DrawingFasteners, EndViews) {
    const ViewFrame top = makeFrame({0, 0, 1}, {1, 0, 0}).value();
    const FastenerInfo f = bolt();  // axis -z: head toward the viewer on top
    auto imgs = fastenerImages({f}, top);
    ASSERT_EQ(imgs.size(), 1u);
    EXPECT_EQ(imgs[0].view, FastenerView::EndHead);
    auto lines = fastenerLines(imgs[0], sheet(), {}, {FastenerStyle::Simplified});
    // Hexagon of s = 16 across flats: six sides of s / sqrt(3), centred at the origin of the part (0, 0).
    const auto thick = segments(lines, LineType::SolidThick);
    ASSERT_EQ(thick.size(), 6u);
    for (const LineSeg& s : thick) EXPECT_NEAR(std::hypot(s.a.x - s.b.x, s.a.y - s.b.y), 16.0 / std::sqrt(3.0) * kScale, 1e-9);
    // Chamfer circle of diameter s.
    bool circle = false;
    for (const SymbolLine& l : lines)
        if (const auto* c = std::get_if<Circle>(&l.curve)) circle = std::abs(c->radius - 8.0 * kScale) < 1e-9 && l.lineType == LineType::SolidThin;
    EXPECT_TRUE(circle);
    // From the free end: shank circle d and the 270 degree thread arc at d3.
    FastenerInfo g = f;
    g.axis = {0, 0, 1};
    imgs = fastenerImages({g}, top);
    ASSERT_EQ(imgs.size(), 1u);
    EXPECT_EQ(imgs[0].view, FastenerView::EndFree);
    lines = fastenerLines(imgs[0], sheet(), {}, {FastenerStyle::Simplified});
    ASSERT_EQ(lines.size(), 2u);
    EXPECT_NEAR(std::get<Circle>(lines[0].curve).radius, 5.0 * kScale, 1e-9);
    const Arc arc = std::get<Arc>(lines[1].curve);
    EXPECT_NEAR(arc.radius, (10 - 1.226869 * 1.5) / 2 * kScale, 1e-6);
    EXPECT_NEAR(arc.endDeg - arc.startDeg, 270.0, 1e-9);
    EXPECT_EQ(lines[1].lineType, LineType::SolidThin);
    // Nut: hexagon, hole of the internal thread D1 and the major-diameter arc.
    FastenerInfo n;
    n.shape = FastenerShape::HexNut;
    n.axis = {0, 0, -1};
    n.d = 10;
    n.acrossFlats = 16;
    n.headHeight = 8.4;
    n.minorDiameter = 10 - 1.082532 * 1.5;
    imgs = fastenerImages({n}, top);
    lines = fastenerLines(imgs.at(0), sheet(), {}, {FastenerStyle::Simplified});
    EXPECT_EQ(segments(lines, LineType::SolidThick).size(), 6u);
    EXPECT_EQ(lines.size(), 8u);
    EXPECT_NEAR(std::get<Circle>(lines[6].curve).radius, n.minorDiameter / 2 * kScale, 1e-9);
}

TEST(DrawingFasteners, ViewSelection) {
    FastenerInfo oblique = bolt();
    oblique.axis = {0, std::sqrt(0.5), -std::sqrt(0.5)};
    EXPECT_TRUE(fastenerImages({oblique}, defaultFrontFrame()).empty());
    FastenerInfo along = bolt();
    along.axis = {0, 1, 0};  // away from the front viewer: end view, head side
    const auto imgs = fastenerImages({bolt(), along, oblique}, defaultFrontFrame());
    ASSERT_EQ(imgs.size(), 2u);
    EXPECT_EQ(imgs[0].view, FastenerView::Side);
    EXPECT_EQ(imgs[1].view, FastenerView::EndHead);
    EXPECT_EQ(imgs[1].fastener, 1u);
}

TEST(DrawingFasteners, ConventionalAtSmallScale) {
    const FastenerInfo f = bolt();
    const auto imgs = fastenerImages({f}, defaultFrontFrame());
    // d = 10 at scale 0.1 is 1 mm on the sheet: conventional (axis line, head lines), Auto picks it.
    SheetView v{ProjectedView{}, 0.1, kAnchor};
    const auto lines = fastenerLines(imgs[0], v, {}, {});
    ASSERT_EQ(lines.size(), 3u);
    EXPECT_EQ(count(lines, LineType::DashDotThin), 1u);
    const auto axis = segments(lines, LineType::DashDotThin).at(0);
    EXPECT_NEAR(std::hypot(axis.a.x - axis.b.x, axis.a.y - axis.b.y), 46.4 * 0.1, 1e-9);
    // At scale 2 Auto gives the simplified image.
    EXPECT_GT(fastenerLines(imgs[0], sheet(), {}, {}).size(), 3u);
    // End view conventional: a cross.
    const ViewFrame top = makeFrame({0, 0, 1}, {1, 0, 0}).value();
    const auto e = fastenerImages({f}, top);
    const auto cross = fastenerLines(e.at(0), v, {}, {FastenerStyle::Conventional});
    ASSERT_EQ(cross.size(), 2u);
}

TEST(DrawingFasteners, UnsectionedInSection) {
    const ViewFrame front = defaultFrontFrame();
    CuttingPlane plane;
    plane.point = {0, 0, 0};
    plane.sight = {0, 1, 0};
    FastenerInfo in = bolt();             // axis in the plane y = 0
    FastenerInfo off = bolt();
    off.origin = {0, 5, 50};              // parallel to the plane, 5 mm off it
    FastenerInfo across = bolt();
    across.axis = {0, 1, 0};              // perpendicular to the plane: cut across, hatched as usual
    const auto imgs = fastenerImagesInSection({in, off, across}, front, plane);
    ASSERT_EQ(imgs.size(), 1u);
    EXPECT_EQ(imgs[0].fastener, 0u);
    in.child = 3;
    const auto img3 = fastenerImagesInSection({in}, front, plane);
    SectionView sec;
    sec.regions = {{{{0, 0}, {1, 0}, {1, 1}}}, {{{5, 5}, {6, 5}, {6, 6}}}};
    sec.regionOwner = {3, 4};
    ViewEdge e3, e4;
    e3.curve = LineSeg{{0, 0}, {1, 0}};
    e4.curve = LineSeg{{5, 5}, {6, 5}};
    sec.view.edges = {e3, e4};
    const EdgeChildOf childOf = [&](const ViewEdge& e) -> std::optional<std::size_t> {
        return std::get<LineSeg>(e.curve).a.x < 2 ? 3u : 4u;
    };
    const SectionView out = withUnsectionedFasteners(sec, img3, childOf);
    ASSERT_EQ(out.regions.size(), 1u);
    EXPECT_EQ(out.regionOwner[0], 4);
    ASSERT_EQ(out.view.edges.size(), 1u);
    EXPECT_NEAR(std::get<LineSeg>(out.view.edges[0].curve).a.x, 5.0, 1e-12);
}

TEST(DrawingFasteners, ExportsToThreeFormats) {
    const ViewFrame top = makeFrame({0, 0, 1}, {1, 0, 0}).value();
    std::vector<SymbolLine> all = sideLines(bolt());
    for (const FastenerImage& i : fastenerImages({bolt()}, top)) {
        const auto l = fastenerLines(i, sheet(), {}, {FastenerStyle::Simplified});
        all.insert(all.end(), l.begin(), l.end());
    }
    expectExports(all);
}
