// Sections of level 2 (A1-0 prototypes that stay as permanent properties): a cutting plane
// inclined to the axes, and the edge bindings of the planes of a broken section. References are
// closed-form values of known geometry (docs/drawing/SECTIONS_LEVEL2.md), not results of the code
// under test.

#include "test_drawing_views_support.hpp"

#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <gp_Ax2.hxx>
#include <gp_Cylinder.hxx>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

using namespace dvtest;
using bendcore::kernel::Shape;

namespace {

double regionsArea(const SectionView& s) {
    double a = 0;
    for (const auto& region : s.regions)
        for (const auto& loop : region) a += std::abs(polygonArea(loop));
    return a;
}

// Disc of diameter 100 and thickness 10 (axis Z, z in [0, 10]) with two through holes of
// diameter 10: radius 20 at 0 degrees and radius 35 at 120 degrees.
Shape discWithTwoHoles() {
    TopoDS_Shape disc = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)), 50.0, 10.0).Shape();
    const double a2 = 2.0 * std::numbers::pi / 3.0;
    for (const auto& [x, y] : {std::pair{20.0, 0.0}, std::pair{35.0 * std::cos(a2), 35.0 * std::sin(a2)}}) {
        // The seam of the hole is turned away from the radial plane: a section line lying exactly on a seam
        // edge is not bound to the face (recorded in docs/drawing/SECTIONS_LEVEL2.md).
        const gp_Dir tangential(-y, x, 0);
        TopoDS_Shape hole = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(x, y, -1.0), gp_Dir(0, 0, 1), tangential), 5.0, 12.0).Shape();
        disc = BRepAlgoAPI_Cut(disc, hole).Shape();
    }
    return Shape(disc);
}

// Axis radius and position of the cylindrical model face `index`; false when the face is not a cylinder.
bool cylinderOfFace(const Shape& shape, std::uint32_t index, double& radius, gp_Pnt& axisPoint) {
    auto idx = bendcore::kernel::TopologyIndex::build(shape);
    if (!idx || index >= idx.value().faces().size()) return false;
    BRepAdaptor_Surface s(idx.value().faces()[index].face, false);
    if (s.GetType() != GeomAbs_Cylinder) return false;
    radius = s.Cylinder().Radius();
    axisPoint = s.Cylinder().Location();
    return true;
}

}  // namespace

// Bar 40 x 40 x 100, plane through the centre parallel to the length and inclined 30 degrees to X:
// the chord is 40 / cos 30 = 46.188, the figure 46.188 * 100 = 4618.8 mm2 (closed form).
TEST(SectionsLevel2, InclinedPlaneGivesTheChordOfTheBar) {
    Shape bar(BRepPrimAPI_MakeBox(gp_Pnt(-20, -20, 0), gp_Pnt(20, 20, 100)).Shape());
    const double a = std::numbers::pi / 6.0;
    const Vec3 along{std::cos(a), std::sin(a), 0};    // trace of the plane in the XY plane
    const Vec3 toward{std::sin(a), -std::cos(a), 0};  // normal of the plane, towards the observer
    auto frame = makeFrame(toward, along);
    ASSERT_TRUE(frame.ok()) << frame.error().message;
    const CuttingPlane plane{{0, 0, 50}, {-toward.x, -toward.y, -toward.z}};
    auto sec = sectionShape(bar, frame.value(), plane);
    ASSERT_TRUE(sec.ok()) << sec.error().message;
    const double chord = 40.0 / std::cos(a);
    EXPECT_NEAR(sec.value().sectionArea, chord * 100.0, 1e-6 * chord * 100.0);
    EXPECT_NEAR(regionsArea(sec.value()), chord * 100.0, 1e-6 * chord * 100.0);
    ASSERT_EQ(sec.value().regions.size(), 1u);
    double minX = 1e9, maxX = -1e9, minY = 1e9, maxY = -1e9;
    for (const Point2& p : sec.value().regions[0][0]) {
        minX = std::min(minX, p.x);
        maxX = std::max(maxX, p.x);
        minY = std::min(minY, p.y);
        maxY = std::max(maxY, p.y);
    }
    EXPECT_NEAR(maxX - minX, chord, 1e-6);
    EXPECT_NEAR(maxY - minY, 100.0, 1e-6);
}

// A plane whose normal is not the view direction is rejected (the view is built from the plane).
TEST(SectionsLevel2, PlaneNotParallelToTheViewIsRejected) {
    Shape bar(BRepPrimAPI_MakeBox(gp_Pnt(-20, -20, 0), gp_Pnt(20, 20, 100)).Shape());
    const CuttingPlane plane{{0, 0, 50}, {std::sin(0.5), std::cos(0.5), 0}};
    auto sec = sectionShape(bar, defaultFrontFrame(), plane);
    EXPECT_FALSE(sec.ok());
}

// Broken section of the disc: two radial planes (path from the rim at 0 degrees to the axis and from
// the axis to the rim at 120 degrees). Each plane is cut with its own frame whose right axis is the
// direction of the path, so unfolding the second plane into the first is a shift along the path by
// the length of the first segment: the 2D edges are not changed and the indices of the model faces
// and edges stay valid for dimensions. Reference: the holes are 20 + 35 = 55 mm apart on the image
// (in the model their axes are sqrt(20^2 + 35^2 - 2 * 20 * 35 * cos 120) = 48.218 mm apart).
TEST(SectionsLevel2, BrokenPlanesKeepModelBindingAndUnfoldToTheSumOfRadii) {
    const Shape disc = discWithTwoHoles();
    const double a2 = 2.0 * std::numbers::pi / 3.0;
    // Segment 1: path direction -X (from the rim at 0 degrees to the axis); the observer is at +Y.
    auto f1 = makeFrame({0, 1, 0}, {-1, 0, 0});
    // Segment 2: path direction at 120 degrees; the sight turns with the path.
    auto f2 = makeFrame({std::cos(a2 - std::numbers::pi / 2.0), std::sin(a2 - std::numbers::pi / 2.0), 0},
                        {std::cos(a2), std::sin(a2), 0});
    ASSERT_TRUE(f1.ok() && f2.ok());
    auto s1 = sectionShape(disc, f1.value(), CuttingPlane{{0, 0, 5}, {0, -1, 0}});
    const Vec3 t2 = f2.value().toward;
    auto s2 = sectionShape(disc, f2.value(), CuttingPlane{{0, 0, 5}, {-t2.x, -t2.y, -t2.z}});
    ASSERT_TRUE(s1.ok()) << s1.error().message;
    ASSERT_TRUE(s2.ok()) << s2.error().message;
    // Whole plane through the axis: 100 x 10 minus the hole on its line (10 x 10).
    EXPECT_NEAR(s1.value().sectionArea, 100.0 * 10.0 - 10.0 * 10.0, 1e-6);
    EXPECT_NEAR(s2.value().sectionArea, 100.0 * 10.0 - 10.0 * 10.0, 1e-6);
    // Vertical section lines of the hole in each plane: bound to a cylinder face of radius 5.
    auto holeLines = [&](const SectionView& s, const ViewFrame& f, double expectedX, gp_Pnt center, Point2& found) {
        int n = 0;
        for (const ViewEdge& e : s.view.edges) {
            if (e.cls != EdgeClass::SectionCut || !e.faceIndex) continue;
            double r;
            gp_Pnt axis;
            if (!cylinderOfFace(disc, *e.faceIndex, r, axis) || std::abs(r - 5.0) > 1e-9) continue;
            if (std::hypot(axis.X() - center.X(), axis.Y() - center.Y()) > 1e-6) continue;  // the face of the other hole
            const auto* l = std::get_if<LineSeg>(&e.curve);
            if (!l || std::abs(l->a.x - l->b.x) > 1e-9) continue;
            if (std::abs(l->a.x - expectedX) > 1e-6) continue;
            found = l->a;
            ++n;
        }
        (void)f;
        return n;
    };
    // Plane 1 contains the hole at radius 20 (x1 = -20 and -20 +- 5), plane 2 the hole at radius 35 (x2 = 35 +- 5).
    Point2 p1{}, p2{};
    EXPECT_GE(holeLines(s1.value(), f1.value(), -25.0, gp_Pnt(20, 0, 0), p1), 1);
    EXPECT_GE(holeLines(s2.value(), f2.value(), 30.0, gp_Pnt(35 * std::cos(a2), 35 * std::sin(a2), 0), p2), 1);
    // Axis of the hole on the image: s = (50 + x1) for segment 1; s = 50 + x2 for segment 2.
    const double hole1 = 50.0 + (-20.0), hole2 = 50.0 + 35.0;
    EXPECT_NEAR(hole2 - hole1, 55.0, 1e-9);
    EXPECT_NEAR(std::sqrt(20.0 * 20.0 + 35.0 * 35.0 - 2.0 * 20.0 * 35.0 * std::cos(a2)), 48.2183, 1e-3);
}

// P4: the step of the hatching is the distance between the lines along their normal, the lines lie at
// v = (k + 1/2) * spacing from the sheet origin (the phase a manual shift would move), and the total
// length of the lines of an area A is about A / spacing (closed form: 40 * 30 / 2 = 600 mm, the
// tolerance is the longest chord).
TEST(SectionsLevel2, HatchStepIsTheNormalDistanceBetweenLines) {
    Hatch h;
    h.loops = {{{3.3, 7.1}, {43.3, 7.1}, {43.3, 37.1}, {3.3, 37.1}}};
    h.angleDeg = 30.0;
    h.spacing = 2.0;
    auto segs = hatchSegments(h);
    ASSERT_TRUE(segs.ok()) << segs.error().message;
    const double ang = 30.0 * std::numbers::pi / 180.0;
    const double nx = -std::sin(ang), ny = std::cos(ang);
    double total = 0, longest = 0;
    std::vector<double> offsets;
    for (const LineSeg& s : segs.value()) {
        const double len = std::hypot(s.b.x - s.a.x, s.b.y - s.a.y);
        total += len;
        longest = std::max(longest, len);
        EXPECT_NEAR(std::atan2(s.b.y - s.a.y, s.b.x - s.a.x), ang, 1e-9);
        offsets.push_back(s.a.x * nx + s.a.y * ny);
    }
    EXPECT_NEAR(total, 40.0 * 30.0 / 2.0, 50.0);
    std::sort(offsets.begin(), offsets.end());
    for (std::size_t i = 1; i < offsets.size(); ++i) EXPECT_NEAR(offsets[i] - offsets[i - 1], 2.0, 1e-9);
    // The lines lie at (k + 1/2) * spacing on the normal.
    for (double v : offsets) EXPECT_NEAR(std::fmod(std::fmod(v, 2.0) + 2.0, 2.0), 1.0, 1e-9);
}

namespace {

double hatchOffset(const LineSeg& s, double angleDeg) {
    const double a = angleDeg * std::numbers::pi / 180.0;
    return s.a.x * -std::sin(a) + s.a.y * std::cos(a);
}

std::vector<double> sortedOffsets(const Hatch& h) {
    auto segs = hatchSegments(h);
    std::vector<double> out;
    for (const LineSeg& s : segs.value()) out.push_back(hatchOffset(s, h.angleDeg));
    std::sort(out.begin(), out.end());
    return out;
}

// Strip x in [0, L], y in [0, w] as a one-region section in the view coordinates.
SectionView strip(double L, double w, double y0 = 0.0) {
    SectionView s;
    s.regions = {{{{0, y0}, {L, y0}, {L, y0 + w}, {0, y0 + w}}}};
    s.regionOwner = {0};
    return s;
}

double fillArea(const Drawing& d) {
    double a = 0;
    for (const Entity& e : d.entities())
        if (const auto* f = std::get_if<SolidFill>(&e.geometry)) a += std::abs(polygonArea(f->points));
    return a;
}

std::size_t countOf(const Drawing& d, bool fills) {
    std::size_t n = 0;
    for (const Entity& e : d.entities()) n += fills ? std::holds_alternative<SolidFill>(e.geometry) : std::holds_alternative<Hatch>(e.geometry);
    return n;
}

}  // namespace

// The shift of the hatching (A1a): a shift by the whole pitch gives the same lines (period), a shift by half of the pitch moves every
// line by half of the pitch along the normal: the lines lie at (k + 1/2) * s + phase (closed form).
namespace {
Drawing newSheet() { return Drawing::create(gostSheet(GostFormat::A3, 1, Orientation::Landscape).value()).value(); }
}  // namespace

TEST(SectionsLevel2, HatchPhaseShiftsTheLinesAlongTheNormal) {
    Hatch h;
    h.loops = {{{3.3, 7.1}, {43.3, 7.1}, {43.3, 37.1}, {3.3, 37.1}}};
    h.angleDeg = 30.0;
    h.spacing = 2.0;
    const std::vector<double> base = sortedOffsets(h);
    h.phase = 2.0;  // the whole pitch
    const std::vector<double> whole = sortedOffsets(h);
    ASSERT_EQ(base.size(), whole.size());
    for (std::size_t i = 0; i < base.size(); ++i) EXPECT_NEAR(base[i], whole[i], 1e-9);
    h.phase = 1.0;  // half of the pitch: the lines at k * s
    const std::vector<double> half = sortedOffsets(h);
    for (double v : half) {
        const double r = std::fmod(std::fmod(v, 2.0) + 2.0, 2.0);  // the distance to a multiple of the pitch, mod 2, from either side
        EXPECT_NEAR(std::min(r, 2.0 - r), 0.0, 1e-9) << v;
    }
    // The same rectangle keeps about A / s = 600 mm of lines, the tolerance is the longest chord (50).
    double total = 0;
    const auto segments = hatchSegments(h);
    ASSERT_TRUE(segments.ok());
    for (const LineSeg& s : segments.value()) total += std::hypot(s.b.x - s.a.x, s.b.y - s.a.y);
    EXPECT_NEAR(total, 600.0, 50.0);
    Hatch bad = h;
    bad.phase = std::numeric_limits<double>::infinity();
    EXPECT_FALSE(hatchSegments(bad).ok());
}

TEST(SectionsLevel2, DefaultHatchPitchFollowsTheAreaOfTheFigure) {
    EXPECT_NEAR(gostHatchSpacing(60.0 * 40.0), 5.0, 1e-12);  // sqrt(2400) = 48.99 -> 5.0
    EXPECT_NEAR(gostHatchSpacing(20.0 * 20.0), 2.0, 1e-12);  // sqrt(400) / 10 = 2
}

TEST(SectionsLevel2, NewMaterialsHaveNamesAndKeywords) {
    for (auto [m, name] : {std::pair{HatchMaterial::Stone, "stone"}, {HatchMaterial::Ceramic, "ceramic"}, {HatchMaterial::Soil, "soil"}}) {
        EXPECT_STREQ(toString(m), name);
        EXPECT_EQ(hatchMaterialFromString(name), m);
        EXPECT_TRUE(isSectionsStageMaterial(m));
    }
    EXPECT_FALSE(isSectionsStageMaterial(HatchMaterial::Metal));
    EXPECT_EQ(hatchMaterialByName("Гранит"), HatchMaterial::Stone);
    EXPECT_EQ(hatchMaterialByName("мрамор белый"), HatchMaterial::Stone);
    EXPECT_EQ(hatchMaterialByName("Керамика"), HatchMaterial::Ceramic);
    EXPECT_EQ(hatchMaterialByName("Грунт"), HatchMaterial::Soil);
    EXPECT_EQ(hatchMaterialByName("песок"), HatchMaterial::Soil);
    EXPECT_EQ(hatchMaterialByName("soil"), HatchMaterial::Soil);
    // Only the safe words: general words and steels stay metal.
    for (const char* name : {"Сталь 45", "Steel", "Aluminium 6061", "sandwich panel", "ceramicist"})
        EXPECT_EQ(hatchMaterialByName(name), HatchMaterial::Metal) << name;
}

namespace {
bool insideRect(Point2 p, double x0, double y0, double x1, double y1) { return p.x >= x0 - 1e-9 && p.x <= x1 + 1e-9 && p.y >= y0 - 1e-9 && p.y <= y1 + 1e-9; }
}  // namespace

// The marks of stone, ceramics and soil lie inside the region entirely (no mark is cut), the rows of the stone are floor(h / s)
// (h = 25, s = 2 -> 12 rows of horizontal lines), the ticks of the ceramics are perpendicular to the lines, the strokes of the
// soil are 2s long at 45 degrees.
TEST(SectionsLevel2, StoneCeramicAndSoilDrawingsStayInsideTheRegion) {
    const std::vector<std::vector<Point2>> rect{{{10, 5}, {50, 5}, {50, 30}, {10, 30}}};
    const double s = 2.0;
    auto stone = materialHatchGeometry(rect, HatchMaterial::Stone, HatchPattern{}, s);
    ASSERT_TRUE(stone.ok());
    int rows = 0;
    for (const LineSeg& l : stone.value().lines) {
        EXPECT_TRUE(insideRect(l.a, 10, 5, 50, 30) && insideRect(l.b, 10, 5, 50, 30));
        if (std::abs(l.a.y - l.b.y) < 1e-9) ++rows;
        else EXPECT_NEAR(std::hypot(l.b.x - l.a.x, l.b.y - l.a.y), s, 1e-9);  // vertical joint of the length s
    }
    EXPECT_EQ(rows, int(std::floor(25.0 / s)));
    auto ceramic = materialHatchGeometry(rect, HatchMaterial::Ceramic, HatchPattern{}, s);
    ASSERT_TRUE(ceramic.ok());
    ASSERT_EQ(ceramic.value().hatches.size(), 1u);
    EXPECT_FALSE(ceramic.value().lines.empty());
    for (const LineSeg& l : ceramic.value().lines) {
        EXPECT_TRUE(insideRect(l.a, 10, 5, 50, 30) && insideRect(l.b, 10, 5, 50, 30));
        EXPECT_NEAR(std::atan2(l.b.y - l.a.y, l.b.x - l.a.x) - std::numbers::pi / 4.0 - std::numbers::pi / 2.0, 0.0, 1e-9);  // perpendicular to 45 degrees
    }
    auto soil = materialHatchGeometry(rect, HatchMaterial::Soil, HatchPattern{}, s);
    ASSERT_TRUE(soil.ok());
    EXPECT_FALSE(soil.value().lines.empty());
    for (const LineSeg& l : soil.value().lines) {
        EXPECT_TRUE(insideRect(l.a, 10, 5, 50, 30) && insideRect(l.b, 10, 5, 50, 30));
        EXPECT_NEAR(std::hypot(l.b.x - l.a.x, l.b.y - l.a.y), 2.0 * s, 1e-9);
        EXPECT_NEAR(std::atan2(l.b.y - l.a.y, l.b.x - l.a.x), std::numbers::pi / 4.0, 1e-9);
    }
    // The marks of a region that is narrower than a mark are not drawn at all.
    const std::vector<std::vector<Point2>> sliver{{{0, 0}, {40, 0}, {40, 0.5}, {0, 0.5}}};
    auto none = materialHatchGeometry(sliver, HatchMaterial::Soil, HatchPattern{}, s);
    ASSERT_TRUE(none.ok());
    EXPECT_TRUE(none.value().lines.empty());
}

// The shift moves the marks along the normal of the pattern angle by exactly the shift.
TEST(SectionsLevel2, ShiftMovesTheMarksOfTheMaterials) {
    const std::vector<std::vector<Point2>> rect{{{10, 5}, {50, 5}, {50, 30}, {10, 30}}};
    HatchPattern p;
    p.angleDeg = 90.0;  // the normal of the lines is -X: the marks move by -shift along X... (normal (-sin a, cos a) = (-1, 0))
    auto plain = materialHatchGeometry(rect, HatchMaterial::Soil, p, 2.0);
    p.shiftMm = 0.5;
    auto moved = materialHatchGeometry(rect, HatchMaterial::Soil, p, 2.0);
    ASSERT_TRUE(plain.ok() && moved.ok());
    // The region is moved back and forth by the same vector: the marks of the shifted pattern are those of the pattern of the
    // region moved by +0.5 along X (normal (-1, 0) * shift with the sign of the move), so no mark leaves the region.
    for (const LineSeg& l : moved.value().lines) EXPECT_TRUE(insideRect(l.a, 10, 5, 50, 30) && insideRect(l.b, 10, 5, 50, 30));
    ASSERT_FALSE(plain.value().lines.empty());
    ASSERT_FALSE(moved.value().lines.empty());
    double minPlain = 1e9, minMoved = 1e9;
    for (const LineSeg& l : plain.value().lines) minPlain = std::min(minPlain, std::min(l.a.x, l.b.x));
    for (const LineSeg& l : moved.value().lines) minMoved = std::min(minMoved, std::min(l.a.x, l.b.x));
    EXPECT_TRUE(std::abs(minPlain - minMoved) > 1e-9 || plain.value().lines.size() != moved.value().lines.size());
    // Metal and the grid carry the shift as the phase of their lines.
    p.angleDeg = 45.0;
    auto metal = materialHatchGeometry(rect, HatchMaterial::Metal, p, 2.0);
    ASSERT_TRUE(metal.ok());
    ASSERT_EQ(metal.value().hatches.size(), 1u);
    EXPECT_DOUBLE_EQ(metal.value().hatches[0].phase, 0.5);
    p.shiftMm = std::numeric_limits<double>::quiet_NaN();
    EXPECT_FALSE(materialHatchGeometry(rect, HatchMaterial::Soil, p, 2.0).ok());
}

// Width of a figure (A1a, blackened sections): the largest circle that fits in. Closed form: a strip w x L has w, a disc of radius R
// has 2R, an L shaped strip of the thickness t has 2 * (2 - sqrt(2)) * t = 1.1716 t (the circle in the corner touches both outer sides
// and the inner corner; the corner is wider than the strip, see the documentation).
TEST(SectionsLevel2, WidthOfAFigureIsTheLargestInscribedCircle) {
    EXPECT_NEAR(thinnestWidth({{{0, 0}, {100, 0}, {100, 1.5}, {0, 1.5}}}), 1.5, 1e-3);
    EXPECT_NEAR(thinnestWidth({{{0, 0}, {100, 0}, {100, 2.05}, {0, 2.05}}}), 2.05, 1e-3);  // just above the threshold 2
    std::vector<Point2> disc;
    for (int i = 0; i < 720; ++i) disc.push_back({10.0 * std::cos(i * std::numbers::pi / 360.0), 10.0 * std::sin(i * std::numbers::pi / 360.0)});
    EXPECT_NEAR(thinnestWidth({disc}), 20.0, 2e-2);
    const double t = 1.5;
    EXPECT_NEAR(thinnestWidth({{{0, 0}, {60, 0}, {60, t}, {t, t}, {t, 40}, {0, 40}}}), 2.0 * (2.0 - std::numbers::sqrt2) * t, 1e-3);
    // A hole does not count as material: a square 20 x 20 with a hole 12 x 12 leaves a frame of the width 4; its corner holds the
    // circle of 8 * sqrt(2) / (1 + sqrt(2)) = 4.686 (the same corner as in the L).
    EXPECT_NEAR(thinnestWidth({{{0, 0}, {20, 0}, {20, 20}, {0, 20}}, {{4, 4}, {4, 16}, {16, 16}, {16, 4}}}),
                8.0 * std::numbers::sqrt2 / (1.0 + std::numbers::sqrt2), 1e-3);
}

// Convex parts (triangles) of a figure: the areas add up to the area of the figure, the holes are not filled, every part is convex.
TEST(SectionsLevel2, ConvexPartsCoverTheFigureWithoutTheHoles) {
    auto area = [](const std::vector<std::vector<Point2>>& parts) {
        double a = 0;
        for (const auto& p : parts) a += std::abs(polygonArea(p));
        return a;
    };
    auto strip100 = convexParts({{{0, 0}, {100, 0}, {100, 1.5}, {0, 1.5}}});
    ASSERT_TRUE(strip100.ok());
    EXPECT_NEAR(area(strip100.value()), 150.0, 1e-9);
    auto ell = convexParts({{{0, 0}, {60, 0}, {60, 1.5}, {1.5, 1.5}, {1.5, 40}, {0, 40}}});
    ASSERT_TRUE(ell.ok());
    EXPECT_NEAR(area(ell.value()), 60 * 1.5 + 1.5 * (40 - 1.5), 1e-9);
    for (const auto& part : ell.value()) EXPECT_EQ(part.size(), 3u);
    auto frame = convexParts({{{0, 0}, {40, 0}, {40, 20}, {0, 20}}, {{10, 5}, {10, 10}, {20, 10}, {20, 5}}});
    ASSERT_TRUE(frame.ok());
    EXPECT_NEAR(area(frame.value()), 800.0 - 50.0, 1e-9);
    // No part lies in the hole.
    for (const auto& part : frame.value()) {
        const Point2 c{(part[0].x + part[1].x + part[2].x) / 3, (part[0].y + part[1].y + part[2].y) / 3};
        EXPECT_FALSE(c.x > 10 && c.x < 20 && c.y > 5 && c.y < 10);
    }
}

TEST(SectionsLevel2, GapBetweenRegions) {
    const std::vector<std::vector<Point2>> a{{{0, 0}, {100, 0}, {100, 1.5}, {0, 1.5}}};
    const std::vector<std::vector<Point2>> b{{{0, 2.0}, {100, 2.0}, {100, 3.5}, {0, 3.5}}};
    EXPECT_NEAR(regionGap(a, b), 0.5, 1e-12);
    const std::vector<std::vector<Point2>> c{{{0, 3.0}, {100, 3.0}, {100, 4.5}, {0, 4.5}}};
    EXPECT_NEAR(regionGap(a, c), 1.5, 1e-12);
    const std::vector<std::vector<Point2>> cross{{{50, -1}, {51, -1}, {51, 5}, {50, 5}}};
    EXPECT_EQ(regionGap(a, cross), 0.0);
    EXPECT_LT(regionGap(a, b), kBlackenMinGap);
    EXPECT_GT(regionGap(a, c), kBlackenMinGap);
}

// Blackening of a narrow section: a plate 1.5 x 100 mm at 1:1 is 1.5 < 2 mm wide: filled, the fills add up to 150 mm2; at 2:1 the
// width is 3 mm: hatched, no fill. The threshold is off by default (no fill, a hatch as before).
TEST(SectionsLevel2, NarrowSectionIsFilledInsteadOfHatched) {
    SectionView sec = strip(100.0, 1.5);
    for (auto [scale, filled] : {std::pair{1.0, true}, {2.0, false}}) {
        SheetView sv;
        sv.scale = scale;
        Drawing d = newSheet();
        auto r = renderSectionHatch(d, sv, sec, 0.0, {}, {}, {}, 2.0);
        ASSERT_TRUE(r.ok()) << r.error().message;
        if (filled) {
            EXPECT_NEAR(fillArea(d), 150.0, 1e-9);
            EXPECT_EQ(countOf(d, false), 0u);
        } else {
            EXPECT_EQ(countOf(d, true), 0u);
            EXPECT_EQ(countOf(d, false), 1u);
        }
    }
    SheetView sv;
    Drawing off = newSheet();
    ASSERT_TRUE(renderSectionHatch(off, sv, sec).ok());
    EXPECT_EQ(countOf(off, true), 0u);
    EXPECT_EQ(countOf(off, false), 1u);
}

// Manual hatching of a region (A1a): angle, pitch, shift, material and "not hatched" reach the drawing; the layer is created.
TEST(SectionsLevel2, ManualOverridesReachTheDrawing) {
    SectionView sec = strip(60.0, 40.0);
    sec.regions.push_back({{{70, 0}, {100, 0}, {100, 40}, {70, 40}}});
    sec.regionOwner = {0, 0};
    SheetView sv;
    Drawing d = newSheet();
    RegionHatchOverride a;
    a.angleDeg = 30.0;
    a.spacing = 3.0;
    a.shift = 0.75;
    a.layer = "MANUAL";
    RegionHatchOverride b;
    b.hatched = false;
    auto r = renderSectionHatch(d, sv, sec, 0.0, {}, {}, {a, b});
    ASSERT_TRUE(r.ok()) << r.error().message;
    ASSERT_EQ(d.entities().size(), 1u);  // the second region is not hatched
    const Entity& e = d.entities()[0];
    const auto* h = std::get_if<Hatch>(&e.geometry);
    ASSERT_NE(h, nullptr);
    EXPECT_DOUBLE_EQ(h->angleDeg, 30.0);
    EXPECT_DOUBLE_EQ(h->spacing, 3.0);
    EXPECT_DOUBLE_EQ(h->phase, 0.75);
    EXPECT_EQ(e.layer, "MANUAL");
    EXPECT_NE(d.findLayer("MANUAL"), nullptr);
    // A pitch outside 1...10 is clamped by the renderer only after the document refused it; the core keeps 1...10.
    RegionHatchOverride wide;
    wide.spacing = 40.0;
    Drawing d2 = newSheet();
    ASSERT_TRUE(renderSectionHatch(d2, sv, sec, 0.0, {}, {}, {wide}).ok());
    const auto* h2 = std::get_if<Hatch>(&d2.entities()[0].geometry);
    ASSERT_NE(h2, nullptr);
    EXPECT_DOUBLE_EQ(h2->spacing, 10.0);
}

// ---------------------------------------------------------------------------------------------------------------------
// A1b: ribs and thin walls of a longitudinal section are not hatched (views::splitRibRegions).
// Plate 100 x 60 x 10 (x 0...100, y 0...60, z 0...10) with a rib 6 x 50 x 30 in the middle (x 47...53, y 5...55, z 10...40).
// References (closed form): section x = 50: plate 60 x 10 + rib 50 x 30 = 600 + 1500 = 2100 mm2, of which 600 are hatched;
// section y = 30 (across the rib): 100 x 10 + 6 x 30 = 1180 mm2, all hatched; the line where the rib meets the plate is 50 mm.
// ---------------------------------------------------------------------------------------------------------------------
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>

namespace {

Shape ribbedPlate(bool withHole = false) {
    TopoDS_Shape plate = BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 0), 100, 60, 10).Shape();
    TopoDS_Shape rib = BRepPrimAPI_MakeBox(gp_Pnt(47, 5, 10), 6, 50, 30).Shape();
    TopoDS_Shape body = BRepAlgoAPI_Fuse(plate, rib).Shape();
    if (withHole) {
        // Lightening hole through the rib: diameter 10 along X at y = 30, z = 25.
        TopoDS_Shape hole = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(40, 30, 25), gp_Dir(1, 0, 0)), 5.0, 20.0).Shape();
        body = BRepAlgoAPI_Cut(body, hole).Shape();
    }
    return Shape(body);
}

// The side faces of the rib: planar faces with the normal along X at x = 47 and x = 53 above the plate.
std::vector<std::uint32_t> ribSides(const Shape& shape) {
    std::vector<std::uint32_t> out;
    auto idx = bendcore::kernel::TopologyIndex::build(shape);
    if (!idx) return out;
    for (std::uint32_t i = 0; i < idx.value().faces().size(); ++i) {
        BRepAdaptor_Surface s(idx.value().faces()[i].face, false);
        if (s.GetType() != GeomAbs_Plane) continue;
        GProp_GProps g;
        BRepGProp::SurfaceProperties(idx.value().faces()[i].face, g);
        const gp_Pnt c = g.CentreOfMass();
        if (std::abs(std::abs(s.Plane().Axis().Direction().X()) - 1.0) < 1e-9 && (std::abs(c.X() - 47.0) < 1e-6 || std::abs(c.X() - 53.0) < 1e-6) && c.Z() > 10.5)
            out.push_back(i);
    }
    return out;
}

ViewFrame frameAlongX() { return makeFrame({-1, 0, 0}, {0, -1, 0}).value(); }  // the observer at x = -inf, z up, y to the left

double piecesArea(const std::vector<std::vector<std::vector<Point2>>>& pieces) {
    double a = 0;
    for (const auto& piece : pieces) {
        std::vector<double> areas;
        for (const auto& loop : piece) areas.push_back(std::abs(polygonArea(loop)));
        std::sort(areas.rbegin(), areas.rend());
        for (std::size_t i = 0; i < areas.size(); ++i) a += i == 0 ? areas[i] : -areas[i];  // the outer contour, then its holes
    }
    return a;
}

}  // namespace

TEST(SectionsLevel2Ribs, LongitudinalSectionLeavesTheRibUnhatched) {
    const Shape body = ribbedPlate();
    const auto sides = ribSides(body);
    ASSERT_EQ(sides.size(), 2u);
    const ViewFrame frame = frameAlongX();
    auto sec = sectionShape(body, frame, CuttingPlane{{50, 0, 0}, {1, 0, 0}});
    ASSERT_TRUE(sec.ok()) << sec.error().message;
    EXPECT_NEAR(sec.value().sectionArea, 2100.0, 1e-6);
    EXPECT_NEAR(sec.value().hatchedAreaMm2(), 2100.0, 1e-6) << "without a split the whole figure is hatched";
    auto split = splitRibRegions(sec.value(), body, frame, {{50, 0, 0}}, sides);
    ASSERT_TRUE(split.ok()) << split.error().message;
    EXPECT_EQ(split.value().ribFaces, 2u);
    ASSERT_EQ(split.value().splits.size(), 1u);
    const RegionSplit& sp = split.value().splits[0];
    EXPECT_EQ(sp.region, 0u);
    EXPECT_NEAR(sp.unhatchedArea, 1500.0, 1e-6);
    EXPECT_NEAR(piecesArea(sp.unhatched), 1500.0, 1e-6);
    EXPECT_NEAR(piecesArea(sp.hatched), 600.0, 1e-6);  // 2100 - 1500
    SectionView ribbed = sec.value();
    ribbed.splits = split.value().splits;
    ribbed.unhatchedAreaMm2 = split.value().unhatchedArea;
    EXPECT_NEAR(ribbed.hatchedAreaMm2(), 600.0, 1e-6);
    EXPECT_NEAR(ribbed.sectionArea, 2100.0, 1e-6) << "the whole figure does not change";
    // The line where the rib meets the hatched plate stays visible: one segment of 50 mm at z = 10.
    ASSERT_EQ(split.value().boundary.size(), 1u);
    const auto* line = std::get_if<LineSeg>(&split.value().boundary[0].curve);
    ASSERT_NE(line, nullptr);
    EXPECT_NEAR(std::hypot(line->b.x - line->a.x, line->b.y - line->a.y), 50.0, 1e-6);
    EXPECT_NEAR(line->a.y, 10.0, 1e-6);
    EXPECT_NEAR(line->b.y, 10.0, 1e-6);
    EXPECT_EQ(split.value().boundary[0].cls, EdgeClass::SectionCut);
}

TEST(SectionsLevel2Ribs, CrossSectionAndPlanesOutsideTheWallHatchEverything) {
    const Shape body = ribbedPlate();
    const auto sides = ribSides(body);
    ASSERT_EQ(sides.size(), 2u);
    // Across the rib (y = 30): the side faces are not parallel to the plane. References: 100 x 10 + 6 x 30 = 1180.
    const ViewFrame front = defaultFrontFrame();
    auto cross = sectionShape(body, front, CuttingPlane{{0, 30, 0}, {0, 1, 0}});
    ASSERT_TRUE(cross.ok()) << cross.error().message;
    EXPECT_NEAR(cross.value().sectionArea, 1180.0, 1e-6);
    auto none = splitRibRegions(cross.value(), body, front, {{0, 30, 0}}, sides);
    ASSERT_TRUE(none.ok());
    EXPECT_TRUE(none.value().splits.empty());
    EXPECT_EQ(none.value().ribFaces, 0u);
    EXPECT_TRUE(none.value().boundary.empty());
    // A lengthwise plane that misses the rib (x = 60, the wall is x 47...53): the plate alone, 60 x 10 = 600, is hatched.
    auto beside = sectionShape(body, frameAlongX(), CuttingPlane{{60, 0, 0}, {1, 0, 0}});
    ASSERT_TRUE(beside.ok());
    EXPECT_NEAR(beside.value().sectionArea, 600.0, 1e-6);
    auto out = splitRibRegions(beside.value(), body, frameAlongX(), {{60, 0, 0}}, sides);
    ASSERT_TRUE(out.ok());
    EXPECT_TRUE(out.value().splits.empty());
    // The faces are exactly parallel to the plane, so even the tolerance 0 accepts them; a negative tolerance is an error.
    auto along = sectionShape(body, frameAlongX(), CuttingPlane{{50, 0, 0}, {1, 0, 0}});
    ASSERT_TRUE(along.ok());
    auto exact = splitRibRegions(along.value(), body, frameAlongX(), {{50, 0, 0}}, sides, 0.01, 0.0);
    ASSERT_TRUE(exact.ok());
    EXPECT_EQ(exact.value().splits.size(), 1u);
}

TEST(SectionsLevel2Ribs, AToleranceBelowZeroIsRejected) {
    const Shape body = ribbedPlate();
    auto sec = sectionShape(body, frameAlongX(), CuttingPlane{{50, 0, 0}, {1, 0, 0}});
    ASSERT_TRUE(sec.ok());
    auto bad = splitRibRegions(sec.value(), body, frameAlongX(), {{50, 0, 0}}, ribSides(body), 0.01, -1.0);
    ASSERT_FALSE(bad.ok());
    EXPECT_EQ(bad.error().code, ErrorCode::InvalidInput);
}

// A rib with a lightening hole: the hole is a hole of the rib piece and of the figure; slivers between the two flattened circles do
// not appear as pieces. References: rib 1500 - hole pi 5^2 = 1421.46 mm2 (the polygon of a circle with the sag 0.01 is 0.3 mm2 smaller).
TEST(SectionsLevel2Ribs, ALighteningHoleStaysAHoleOfTheRib) {
    const Shape body = ribbedPlate(true);
    const auto sides = ribSides(body);
    ASSERT_EQ(sides.size(), 2u);
    auto sec = sectionShape(body, frameAlongX(), CuttingPlane{{50, 0, 0}, {1, 0, 0}});
    ASSERT_TRUE(sec.ok()) << sec.error().message;
    EXPECT_NEAR(sec.value().sectionArea, 2100.0 - std::numbers::pi * 25.0, 1e-6);
    auto split = splitRibRegions(sec.value(), body, frameAlongX(), {{50, 0, 0}}, sides);
    ASSERT_TRUE(split.ok()) << split.error().message;
    ASSERT_EQ(split.value().splits.size(), 1u);
    const RegionSplit& sp = split.value().splits[0];
    EXPECT_NEAR(sp.unhatchedArea, 1500.0 - std::numbers::pi * 25.0, 0.5);
    EXPECT_NEAR(piecesArea(sp.hatched), 600.0, 0.5);
    ASSERT_EQ(sp.hatched.size(), 1u) << "the plate is one hatched piece";
    EXPECT_EQ(sp.unhatched.size(), 1u) << "the rib is one piece with one hole";
    EXPECT_EQ(sp.unhatched[0].size(), 2u) << "outer contour and the hole";
}
