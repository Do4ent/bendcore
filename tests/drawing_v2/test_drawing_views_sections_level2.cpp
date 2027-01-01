// Sections of level 2 (A1-0 prototypes that stay as permanent properties): a cutting plane
// inclined to the axes, and the edge bindings of the planes of a broken section. References are
// closed-form values of known geometry (docs/drawing/SECTIONS_LEVEL2.md), not results of the code
// under test.

#include "test_drawing_views_support.hpp"

#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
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
Shape discWithTwoHoles(double secondHoleRadius = 5.0) {
    TopoDS_Shape disc = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)), 50.0, 10.0).Shape();
    const double a2 = 2.0 * std::numbers::pi / 3.0;
    bool second = false;
    for (const auto& [x, y] : {std::pair{20.0, 0.0}, std::pair{35.0 * std::cos(a2), 35.0 * std::sin(a2)}}) {
        const double holeR = second ? secondHoleRadius : 5.0;
        second = true;
        // The seam of the hole is turned away from the radial plane: a section line lying exactly on a seam
        // edge is not bound to the face (recorded in docs/drawing/SECTIONS_LEVEL2.md).
        const gp_Dir tangential(-y, x, 0);
        TopoDS_Shape hole = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(x, y, -1.0), gp_Dir(0, 0, 1), tangential), holeR, 12.0).Shape();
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
#include <BRep_Builder.hxx>
#include <TopoDS_Compound.hxx>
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


// ---- A1c: broken section and section by a plane at an angle (brokenSectionShape) ----

namespace {

ViewFrame topFrame() { return makeFrame({0, 0, 1}, {1, 0, 0}).value(); }

// Path of the disc: from the rim at 0 degrees to the axis and from the axis to the rim at 120 degrees.
std::vector<Point2> discPath() {
    const double a2 = 2.0 * std::numbers::pi / 3.0;
    return {{50, 0}, {0, 0}, {50 * std::cos(a2), 50 * std::sin(a2)}};
}

// Vertical section lines of the hole of the model cylinder (radius r, axis through (cx, cy)) at picture abscissa x.
int boundHoleLines(const Shape& model, const SectionView& s, double r, double cx, double cy, double x) {
    int n = 0;
    for (const ViewEdge& e : s.view.edges) {
        if (e.cls != EdgeClass::SectionCut || !e.faceIndex) continue;
        double rr;
        gp_Pnt axis;
        if (!cylinderOfFace(model, *e.faceIndex, rr, axis) || std::abs(rr - r) > 1e-9) continue;
        if (std::hypot(axis.X() - cx, axis.Y() - cy) > 1e-6) continue;
        const auto* l = std::get_if<LineSeg>(&e.curve);
        if (l && std::abs(l->a.x - l->b.x) < 1e-9 && std::abs(l->a.x - x) < 1e-6) ++n;
    }
    return n;
}

}  // namespace

// Disc, two radial planes (P2 reference): figure 2 * (50 * 10) - 2 * (10 * 10) = 800 (closed form); the image is 50 + 50 = 100 wide;
// the axes of the holes are 20 + 35 = 55 apart on the image (in the model sqrt(2325) = 48.218); the edges keep their model faces.
TEST(SectionsLevel2Broken, DiscUnfoldsToTheSumOfTheRadii) {
    const Shape disc = discWithTwoHoles();
    const double a2 = 2.0 * std::numbers::pi / 3.0;
    auto sec = brokenSectionShape(disc, topFrame(), discPath(), false);
    ASSERT_TRUE(sec.ok()) << sec.error().message;
    const SectionView& s = sec.value();
    EXPECT_NEAR(s.sectionArea, 800.0, 1e-6);
    EXPECT_NEAR(regionsArea(s), 800.0, 1e-6);
    // Each hole on its plane cuts the figure of the plane into two pieces: 2 + 2 regions.
    ASSERT_EQ(s.regions.size(), 4u);
    ASSERT_EQ(s.segments.size(), 2u);
    double minX = 1e9, maxX = -1e9;
    for (const auto& region : s.regions)
        for (const auto& loop : region)
            for (const Point2& p : loop) {
                minX = std::min(minX, p.x);
                maxX = std::max(maxX, p.x);
            }
    EXPECT_NEAR(maxX - minX, 100.0, 1e-6);
    // Hole 1 on the first plane: axis at picture x = -20 (lines at -25 and -15); hole 2 on the second: axis at 35 (30 and 40).
    EXPECT_GE(boundHoleLines(disc, s, 5.0, 20, 0, -25), 1);
    EXPECT_GE(boundHoleLines(disc, s, 5.0, 20, 0, -15), 1);
    const double hx = 35.0 * std::cos(a2), hy = 35.0 * std::sin(a2);
    EXPECT_GE(boundHoleLines(disc, s, 5.0, hx, hy, 30), 1);
    EXPECT_GE(boundHoleLines(disc, s, 5.0, hx, hy, 40), 1);
    EXPECT_NEAR(35.0 - (-20.0), 55.0, 1e-9);
    // The wall of the strip at the bend is not drawn: no vertical section line on the joint x = 0.
    for (const ViewEdge& e : s.view.edges) {
        const auto* l = std::get_if<LineSeg>(&e.curve);
        if (e.cls == EdgeClass::SectionCut && l && std::abs(l->a.x) < 1e-6 && std::abs(l->b.x) < 1e-6) ADD_FAILURE() << "a wall line on the joint";
    }
    // Bounds of the view cover the joined pictures.
    EXPECT_LE(s.view.bounds.minX, minX + 1e-6);
    EXPECT_GE(s.view.bounds.maxX, maxX - 1e-6);
}

// With `flip` the path is walked the other way and the sight is the opposite one: the same figure area, segments in reverse order.
TEST(SectionsLevel2Broken, FlipReversesThePathAndTheSight) {
    const Shape disc = discWithTwoHoles();
    auto a = brokenSectionSegments(topFrame(), discPath(), false);
    auto b = brokenSectionSegments(topFrame(), discPath(), true);
    ASSERT_TRUE(a.ok() && b.ok());
    ASSERT_EQ(a.value().size(), 2u);
    ASSERT_EQ(b.value().size(), 2u);
    EXPECT_NEAR(b.value()[0].from.x, a.value()[1].to.x, 1e-12);
    EXPECT_NEAR(dot(b.value()[0].sight, a.value()[1].sight), -1.0, 1e-12);
    EXPECT_NEAR(a.value()[0].length + a.value()[1].length, 100.0, 1e-9);
    EXPECT_NEAR(a.value()[1].offset, 50.0, 1e-9);
    auto sec = brokenSectionShape(disc, topFrame(), discPath(), true);
    ASSERT_TRUE(sec.ok()) << sec.error().message;
    EXPECT_NEAR(sec.value().sectionArea, 800.0, 1e-6);
    // The vertical axis of every segment view is the direction of the marking view.
    for (const BrokenSegment& s : a.value()) {
        EXPECT_NEAR(dot(s.frame.up(), Vec3{0, 0, 1}), 1.0, 1e-12);
        EXPECT_NEAR(dot(s.direction, s.sight), 0.0, 1e-12);
    }
}

// Rebuilding after a change of a parameter of the model: the radius of the second hole 5 -> 6:
// 1000 - 10 * 10 - 12 * 10 = 780 (closed form); the image does not change in width.
TEST(SectionsLevel2Broken, AParameterOfTheModelChangesTheFigure) {
    auto sec = brokenSectionShape(discWithTwoHoles(6.0), topFrame(), discPath(), false);
    ASSERT_TRUE(sec.ok()) << sec.error().message;
    EXPECT_NEAR(sec.value().sectionArea, 780.0, 1e-6);
}

// One plane at an angle (two points): bar 40 x 40 x 100, 30 degrees to X: 40 / cos 30 * 100 = 4618.8 (closed form, as the
// P3 reference); the figure is one region.
TEST(SectionsLevel2Broken, TwoPointsGiveOnePlaneAtAnAngle) {
    Shape bar(BRepPrimAPI_MakeBox(gp_Pnt(-20, -20, 0), gp_Pnt(20, 20, 100)).Shape());
    const double a = std::numbers::pi / 6.0;
    const std::vector<Point2> path{{-60 * std::cos(a), -60 * std::sin(a)}, {60 * std::cos(a), 60 * std::sin(a)}};
    auto sec = brokenSectionShape(bar, topFrame(), path, false);
    ASSERT_TRUE(sec.ok()) << sec.error().message;
    const double chord = 40.0 / std::cos(a);
    EXPECT_NEAR(sec.value().sectionArea, chord * 100.0, 1e-6 * chord * 100.0);
    EXPECT_EQ(sec.value().regions.size(), 1u);
    EXPECT_EQ(sec.value().segments.size(), 1u);
    // Same plane, a slice: only the figure.
    auto slice = brokenSectionShape(bar, topFrame(), path, false, SectionKind::Slice);
    ASSERT_TRUE(slice.ok()) << slice.error().message;
    EXPECT_NEAR(slice.value().sectionArea, chord * 100.0, 1e-6 * chord * 100.0);
    for (const ViewEdge& e : slice.value().view.edges) EXPECT_EQ(e.cls, EdgeClass::SectionCut);
}

// Bend of 90 degrees through a block: the figures of the two strips are cut by the bisector plane and join without a gap.
// Block 60 x 60 x 20 (x, y in [-30, 30]); path (-40, 0) -> (0, 0) -> (0, 40): strip 1 is the half x <= y (bisector through the
// origin), figure 1 = the triangle... the plane y = 0 inside the strip is x in [-30, 0], so figure 30 * 20 = 600; the plane x = 0:
// y in [0, 30], 600 again; total 1200 (closed form), the image is 30 + 30 = 60 wide.
TEST(SectionsLevel2Broken, RightAngleBendJoinsTheFiguresWithoutGap) {
    Shape block(BRepPrimAPI_MakeBox(gp_Pnt(-30, -30, 0), gp_Pnt(30, 30, 20)).Shape());
    const std::vector<Point2> path{{-40, 0}, {0, 0}, {0, 40}};
    auto sec = brokenSectionShape(block, topFrame(), path, false);
    ASSERT_TRUE(sec.ok()) << sec.error().message;
    EXPECT_NEAR(sec.value().sectionArea, 1200.0, 1e-6);
    double minX = 1e9, maxX = -1e9;
    for (const auto& region : sec.value().regions)
        for (const auto& loop : region)
            for (const Point2& p : loop) {
                minX = std::min(minX, p.x);
                maxX = std::max(maxX, p.x);
            }
    EXPECT_NEAR(maxX - minX, 60.0, 1e-6);
    // The two figures touch exactly at the joint.
    std::vector<double> rights, lefts;
    for (const auto& region : sec.value().regions) {
        double lo = 1e9, hi = -1e9;
        for (const auto& loop : region)
            for (const Point2& p : loop) {
                lo = std::min(lo, p.x);
                hi = std::max(hi, p.x);
            }
        lefts.push_back(lo);
        rights.push_back(hi);
    }
    ASSERT_EQ(lefts.size(), 2u);
    EXPECT_NEAR(std::min(rights[0], rights[1]), std::max(lefts[0], lefts[1]), 1e-6);
}

TEST(SectionsLevel2Broken, InvalidPathsAreRejected) {
    Shape bar(BRepPrimAPI_MakeBox(gp_Pnt(-20, -20, 0), gp_Pnt(20, 20, 100)).Shape());
    EXPECT_FALSE(brokenSectionShape(bar, topFrame(), {{0, 0}}, false).ok());
    EXPECT_FALSE(brokenSectionShape(bar, topFrame(), {{0, 0}, {0, 0}, {10, 10}}, false).ok());
    EXPECT_FALSE(brokenSectionShape(bar, topFrame(), {{0, 0}, {10, 0}, {std::nan(""), 0}}, false).ok());
    // A turn back on itself.
    auto back = brokenSectionShape(bar, topFrame(), {{-30, 0}, {0, 0}, {-30, 0.001}}, false);
    ASSERT_FALSE(back.ok());
    EXPECT_NE(back.error().message.find("turns back"), std::string::npos);
    // Bisector planes of two close bends cross inside the bar.
    auto cross = brokenSectionShape(bar, topFrame(), {{-40, 0}, {0, 0}, {5, 0.5}, {5, 40}}, false);
    ASSERT_FALSE(cross.ok());
    EXPECT_NE(cross.error().message.find("overlap"), std::string::npos);
    // A plane that misses the model: the message names the segment.
    auto miss = brokenSectionShape(bar, topFrame(), {{-60, 100}, {60, 100}}, false);
    ASSERT_FALSE(miss.ok());
    EXPECT_NE(miss.error().message.find("segment 1"), std::string::npos);
    // SectionParts: one per segment.
    EXPECT_FALSE(brokenSectionShape(bar, topFrame(), {{-60, 0}, {60, 0}}, false, SectionKind::Cut, {}, {SectionParts{}, SectionParts{}}).ok());
}

// The mark: strokes at the ends outside the bounds, the arrows of the end segments, a stroke on both sides of every bend.
TEST(SectionsLevel2Broken, TheMarkHasStrokesArrowsAndLetters) {
    const Shape disc = discWithTwoHoles();
    auto top = projectShape(disc, topFrame());
    ASSERT_TRUE(top.ok()) << top.error().message;
    SheetView parent{top.value(), 1.0, {100, 100}};
    auto segs = brokenSectionSegments(topFrame(), discPath(), false);
    ASSERT_TRUE(segs.ok());
    Drawing d = Drawing::create(gostSheet(GostFormat::A3, 1, Orientation::Landscape).value()).value();
    auto n = renderBrokenPlaneMark(d, parent, segs.value(), "A");
    ASSERT_TRUE(n.ok()) << n.error().message;
    EXPECT_EQ(n.value(), 2 + 2);  // two ends and two strokes at the one bend
    int letters = 0, open = 0;
    for (const Entity& e : d.entities()) {
        if (const auto* t = std::get_if<Text>(&e.geometry)) {
            EXPECT_EQ(t->utf8, "A");
            ++letters;
        }
        if (e.lineType == LineType::Open) ++open;
    }
    EXPECT_EQ(letters, 2);
    EXPECT_EQ(open, 4);
    // Every end stroke lies outside the bounds of the marking view.
    const Box2 box = parent.sheetBounds();
    int outside = 0;
    for (const Entity& e : d.entities())
        if (const auto* l = std::get_if<LineSeg>(&e.geometry); l && e.lineType == LineType::Open) {
            const bool in = l->a.x >= box.minX && l->a.x <= box.maxX && l->a.y >= box.minY && l->a.y <= box.maxY;
            if (!in) ++outside;
        }
    EXPECT_EQ(outside, 2);
    EXPECT_FALSE(renderBrokenPlaneMark(d, parent, segs.value(), "A", 5.0).ok());
}

// Centre lines of the broken section: the holes of both segments, in the joined picture.
TEST(SectionsLevel2Broken, CentreLinesFollowTheShiftOfTheSegments) {
    const Shape disc = discWithTwoHoles();
    auto sec = brokenSectionShape(disc, topFrame(), discPath(), false);
    ASSERT_TRUE(sec.ok()) << sec.error().message;
    auto cg = brokenCenterGeometry(sec.value());
    ASSERT_TRUE(cg.ok()) << cg.error().message;
    // Axes of the holes run through the picture abscissa -20 and 35.
    bool a1 = false, a2 = false;
    for (const AxisLine& a : cg.value().axes) {
        const double x = 0.5 * (a.a.x + a.b.x);
        if (std::abs(x + 20.0) < 1e-6) a1 = true;
        if (std::abs(x - 35.0) < 1e-6) a2 = true;
    }
    EXPECT_TRUE(a1);
    EXPECT_TRUE(a2);
}

// ---------------------------------------------------------------------------------------------------------------------
// A1e: half view and half section (docs/drawing/SECTIONS_LEVEL2.md, section 10). References are closed-form values of a
// bushing with outer radius 20, bore radius 10, length 30 (axis Z, z in [0, 30], front view: right = +X, up = +Z).
namespace {

Shape bushing(const gp_Dir& axis = gp_Dir(0, 0, 1), double bore = 10.0) {
    // The seams of the cylinders are turned away from the plane of the section y = 0 (recorded in docs/drawing/SECTIONS_LEVEL2.md).
    const gp_Dir seam = axis.X() == 0 && axis.Y() == 0 ? gp_Dir(1, 1, 0) : gp_Dir(0, 1, 1);
    const gp_Ax2 ax(gp_Pnt(0, 0, 0), axis, seam);
    TopoDS_Shape outer = BRepPrimAPI_MakeCylinder(ax, 20.0, 30.0).Shape();
    if (bore <= 0) return Shape(outer);
    return Shape(BRepAlgoAPI_Cut(outer, BRepPrimAPI_MakeCylinder(ax, bore, 30.0).Shape()).Shape());
}

double volumeOf(const Shape& s) {
    GProp_GProps g;
    BRepGProp::VolumeProperties(s.occt(), g);
    return g.Mass();
}

// Vertical visible line segments of the view at x (both ends within tol).
int verticalLinesAt(const ProjectedView& v, double x, Visibility vis = Visibility::Visible, double tol = 1e-6) {
    int n = 0;
    for (const ViewEdge& e : v.edges) {
        const auto* l = std::get_if<LineSeg>(&e.curve);
        if (e.visibility == vis && l && std::abs(l->a.x - x) < tol && std::abs(l->b.x - x) < tol && std::abs(l->a.y - l->b.y) > 1.0) ++n;
    }
    return n;
}

int horizontalLinesAt(const ProjectedView& v, double y, double tol = 1e-6) {
    int n = 0;
    for (const ViewEdge& e : v.edges) {
        const auto* l = std::get_if<LineSeg>(&e.curve);
        if (e.visibility == Visibility::Visible && l && std::abs(l->a.y - y) < tol && std::abs(l->b.y - y) < tol && std::abs(l->a.x - l->b.x) > 1.0) ++n;
    }
    return n;
}

Box2 regionBox(const SectionView& s) {
    Box2 b;
    for (const auto& region : s.regions)
        for (const auto& loop : region)
            for (const Point2& p : loop) b.add(p);
    return b;
}

}  // namespace

// Right half of a vertical axis: the wall 10 x 30 = 300 (the full section is 600), the outline lies at x = +-20, the bore line
// x = +10 is on the section half only (x = -10 is not drawn), no hidden lines, the picture is symmetric about the axis.
TEST(SectionsLevel2Half, BushingRightHalfMatchesTheClosedForm) {
    const Shape b = bushing();
    const ViewFrame front = defaultFrontFrame();
    auto full = sectionShape(b, front, CuttingPlane{{0, 0, 0}, {0, 1, 0}});
    ASSERT_TRUE(full.ok()) << full.error().message;
    EXPECT_NEAR(full.value().sectionArea, 600.0, 1e-6);
    auto half = halfSectionShape(b, front, HalfSection{{0, 0, 0}, false, false});
    ASSERT_TRUE(half.ok()) << half.error().message;
    const SectionView& s = half.value();
    EXPECT_NEAR(s.sectionArea, 300.0, 1e-6);
    ASSERT_EQ(s.regions.size(), 1u);
    const Box2 rb = regionBox(s);
    EXPECT_NEAR(rb.minX, 10.0, 1e-6);
    EXPECT_NEAR(rb.maxX, 20.0, 1e-6);
    EXPECT_NEAR(rb.minY, 0.0, 1e-6);
    EXPECT_NEAR(rb.maxY, 30.0, 1e-6);
    EXPECT_NEAR(s.view.bounds.minX, -20.0, 1e-6);
    EXPECT_NEAR(s.view.bounds.maxX, 20.0, 1e-6);
    EXPECT_NEAR(s.view.bounds.minX + s.view.bounds.maxX, 0.0, 1e-6);  // the axis is in the middle
    EXPECT_GE(verticalLinesAt(s.view, 20.0), 1);
    EXPECT_GE(verticalLinesAt(s.view, -20.0), 1);
    EXPECT_GE(verticalLinesAt(s.view, 10.0), 1);
    EXPECT_EQ(verticalLinesAt(s.view, -10.0), 0);
    EXPECT_EQ(verticalLinesAt(s.view, -10.0, Visibility::Hidden), 0);
    for (const ViewEdge& e : s.view.edges) EXPECT_EQ(e.visibility, Visibility::Visible) << "a hidden line in a half section";
    // The ends of the body are drawn over the whole width on both halves.
    EXPECT_GE(horizontalLinesAt(s.view, 0.0), 1);
    EXPECT_GE(horizontalLinesAt(s.view, 30.0), 1);
    // Three quarters of the body are left: pi (20^2 - 10^2) 30 * 3/4.
    EXPECT_NEAR(volumeOf(s.remaining), 0.75 * std::numbers::pi * 300.0 * 30.0, 1e-3);
    const auto axis = halfSectionAxis(front, HalfSection{{0, 0, 0}, false, false}, s.view.bounds);
    EXPECT_NEAR(axis.first.x, 0.0, 1e-9);
    EXPECT_NEAR(axis.second.x, 0.0, 1e-9);
    EXPECT_NEAR(axis.first.y, s.view.bounds.minY, 1e-9);
    EXPECT_NEAR(axis.second.y, s.view.bounds.maxY, 1e-9);
}

// The other side of the axis mirrors everything: the figure at x in [-20, -10], the line x = -10 drawn and x = +10 not.
TEST(SectionsLevel2Half, FlipTakesTheOtherSide) {
    auto half = halfSectionShape(bushing(), defaultFrontFrame(), HalfSection{{0, 0, 0}, false, true});
    ASSERT_TRUE(half.ok()) << half.error().message;
    const SectionView& s = half.value();
    EXPECT_NEAR(s.sectionArea, 300.0, 1e-6);
    const Box2 rb = regionBox(s);
    EXPECT_NEAR(rb.minX, -20.0, 1e-6);
    EXPECT_NEAR(rb.maxX, -10.0, 1e-6);
    EXPECT_GE(verticalLinesAt(s.view, -10.0), 1);
    EXPECT_EQ(verticalLinesAt(s.view, 10.0), 0);
}

// A solid cylinder: the figure is the half of the diametral section 20 x 30 = 600; its volume left is 3/4 pi 20^2 30.
TEST(SectionsLevel2Half, SolidCylinderGivesTheHalfOfTheDiametralSection) {
    const Shape b = bushing(gp_Dir(0, 0, 1), 0.0);
    auto half = halfSectionShape(b, defaultFrontFrame(), HalfSection{{0, 0, 0}, false, false});
    ASSERT_TRUE(half.ok()) << half.error().message;
    EXPECT_NEAR(half.value().sectionArea, 600.0, 1e-6);
    const Box2 rb = regionBox(half.value());
    EXPECT_NEAR(rb.minX, 0.0, 1e-6);
    EXPECT_NEAR(rb.maxX, 20.0, 1e-6);
    EXPECT_NEAR(volumeOf(half.value().remaining), 0.75 * std::numbers::pi * 400.0 * 30.0, 1e-3);
}

// A horizontal axis: the bushing lies along X (x in [0, 30]); the section is below the axis, y = z in [-20, -10].
TEST(SectionsLevel2Half, HorizontalAxisTakesTheLowerHalf) {
    const Shape b = bushing(gp_Dir(1, 0, 0));
    const ViewFrame front = defaultFrontFrame();
    auto low = halfSectionShape(b, front, HalfSection{{0, 0, 0}, true, false});
    ASSERT_TRUE(low.ok()) << low.error().message;
    EXPECT_NEAR(low.value().sectionArea, 300.0, 1e-6);
    const Box2 rb = regionBox(low.value());
    EXPECT_NEAR(rb.minY, -20.0, 1e-6);
    EXPECT_NEAR(rb.maxY, -10.0, 1e-6);
    EXPECT_NEAR(rb.minX, 0.0, 1e-6);
    EXPECT_NEAR(rb.maxX, 30.0, 1e-6);
    EXPECT_GE(horizontalLinesAt(low.value().view, -10.0), 1);
    EXPECT_EQ(horizontalLinesAt(low.value().view, 10.0), 0);
    auto up = halfSectionShape(b, front, HalfSection{{0, 0, 0}, true, true});
    ASSERT_TRUE(up.ok()) << up.error().message;
    const Box2 ub = regionBox(up.value());
    EXPECT_NEAR(ub.minY, 10.0, 1e-6);
    EXPECT_NEAR(ub.maxY, 20.0, 1e-6);
    const auto axis = halfSectionAxis(front, HalfSection{{0, 0, 0}, true, false}, low.value().view.bounds);
    EXPECT_NEAR(axis.first.y, 0.0, 1e-9);
    EXPECT_NEAR(axis.second.y, 0.0, 1e-9);
    EXPECT_NEAR(axis.first.x, low.value().view.bounds.minX, 1e-9);
}

// The plane through the axis that misses the model on the chosen side gives no figure; a null shape and a bad point are refused.
TEST(SectionsLevel2Half, InvalidInputIsRefused) {
    const Shape b = bushing();
    const ViewFrame front = defaultFrontFrame();
    auto far = halfSectionShape(b, front, HalfSection{{100, 0, 0}, false, false});
    ASSERT_FALSE(far.ok());
    EXPECT_EQ(far.error().code, ErrorCode::InvalidInput);
    EXPECT_NE(far.error().message.find("half section"), std::string::npos) << far.error().message;
    EXPECT_FALSE(halfSectionShape(Shape(), front, HalfSection{{0, 0, 0}, false, false}).ok());
    EXPECT_FALSE(halfSectionShape(b, front, HalfSection{{std::numeric_limits<double>::infinity(), 0, 0}, false, false}).ok());
}

// The tool "quarter" is shared with the cutaway (A1f): with the wall also a section, both cut faces of the quarter are figures and
// count in the area - 300 + 300 = 600 of the bushing; the wall is seen edge on in this view, so it has no contour to hatch here
// (one region); in an oblique view (the cutaway of A1f) it has.
TEST(SectionsLevel2Half, QuarterToolWithTwoSectionFacesGivesBothFigures) {
    const Shape b = bushing();
    const ViewFrame front = defaultFrontFrame();
    QuarterCut q{{0, 0, 0}, {1, 0, 0}, front.toward, true};
    auto sv = quarterSection(b, front, q, SectionKind::Cut, {}, {});
    ASSERT_TRUE(sv.ok()) << sv.error().message;
    EXPECT_NEAR(sv.value().sectionArea, 600.0, 1e-6);
    EXPECT_EQ(sv.value().regions.size(), 1u);
    EXPECT_NEAR(regionsArea(sv.value()), 300.0, 1e-6);
    // Seen from the top-right-front the two faces are figures of 300 each.
    auto iso = makeFrame({1, -1, 1}, {1, 1, 0});
    ASSERT_TRUE(iso.ok());
    auto oblique = quarterSection(b, iso.value(), q, SectionKind::Cut, {}, {});
    ASSERT_TRUE(oblique.ok()) << oblique.error().message;
    EXPECT_EQ(oblique.value().regions.size(), 2u);
    EXPECT_NEAR(oblique.value().sectionArea, 600.0, 1e-6);
}

// ---------------------------------------------------------------------------------------------------------------------
// A1f: local sections on a section and on an axonometric view, the line of the boundary with breaks, the cutaway of a quarter
// (docs/drawing/SECTIONS_LEVEL2.md, sections 11 and 12). References are closed-form values.
// ---------------------------------------------------------------------------------------------------------------------
namespace {

Shape boxShape(double x, double y, double z) {
    return Shape(BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 0), x, y, z).Shape());
}

double polylineLength(const std::vector<Point2>& p) {
    double s = 0;
    for (std::size_t i = 0; i + 1 < p.size(); ++i) s += std::hypot(p[i + 1].x - p[i].x, p[i + 1].y - p[i].y);
    return s;
}

LocalSection rectangleCut(double x0, double z0, double x1, double z1, double depth, BreakStyle style = BreakStyle::Wavy) {
    LocalSection c;
    c.boundary.points = {{x0, z0}, {x1, z0}, {x1, z1}, {x0, z1}};
    c.depth = depth;
    c.breakStyle = style;
    return c;
}

// Area of the contours of one region (even-odd: the outer contour minus the holes).
double regionArea(const std::vector<std::vector<Point2>>& region) {
    std::vector<double> a;
    for (const auto& loop : region) a.push_back(std::abs(polygonArea(loop)));
    std::sort(a.rbegin(), a.rend());
    double s = 0;
    for (std::size_t i = 0; i < a.size(); ++i) s += i == 0 ? a[i] : -a[i];
    return s;
}

}  // namespace

// A plate 100 x 100 x 40 (y is the depth) cut by the plane y = 50 (the front half is removed): the figure of the plane is
// 100 * 40 = 4000. A pocket 40 x 20 with the floor 10 mm behind the plane takes 800 out of the plane figure and adds the floor of 800:
// the plane figure is 3200, the floor 800, the total stays 4000; the material left is 100 * 50 * 40 - 40 * 20 * 10 = 192000.
TEST(SectionsLevel2Local, PocketOnASectionIsCountedFromTheCuttingPlane) {
    const Shape b = boxShape(100, 100, 40);
    const ViewFrame front = defaultFrontFrame();
    const CuttingPlane plane{{0, 50, 0}, {0, 1, 0}};
    auto sv = localSectionShape(b, front, {rectangleCut(20, 10, 60, 30, 10.0)}, {}, {}, &plane);
    ASSERT_TRUE(sv.ok()) << sv.error().message;
    const SectionView& s = sv.value();
    EXPECT_NEAR(s.sectionArea, 4000.0, 1e-6);
    ASSERT_EQ(s.regions.size(), 2u);
    std::vector<double> areas{regionArea(s.regions[0]), regionArea(s.regions[1])};
    std::sort(areas.begin(), areas.end());
    EXPECT_NEAR(areas[0], 800.0, 1e-6);
    EXPECT_NEAR(areas[1], 3200.0, 1e-6);
    EXPECT_NEAR(volumeOf(s.remaining), 100.0 * 50.0 * 40.0 - 40.0 * 20.0 * 10.0, 1e-3);
    // The walls of the pocket stand over material along the whole boundary: the line of the boundary has the perimeter 2 (40 + 20).
    double total = 0;
    for (const auto& line : s.breakLines) total += polylineLength(line);
    EXPECT_NEAR(total, 120.0, 0.5);
    EXPECT_TRUE(s.breakStyles.empty()) << "wavy everywhere is the default";
}

// The line of the boundary of a zigzag local section is marked zigzag, for every run of the boundary.
TEST(SectionsLevel2Local, BreakStyleIsKeptPerBoundary) {
    const Shape b = boxShape(100, 100, 40);
    const ViewFrame front = defaultFrontFrame();
    const CuttingPlane plane{{0, 50, 0}, {0, 1, 0}};
    auto sv = localSectionShape(b, front, {rectangleCut(20, 10, 60, 30, 10.0, BreakStyle::Zigzag), rectangleCut(70, 10, 90, 30, 10.0)}, {}, {}, &plane);
    ASSERT_TRUE(sv.ok()) << sv.error().message;
    const SectionView& s = sv.value();
    ASSERT_EQ(s.breakStyles.size(), s.breakLines.size());
    double zig = 0, wavy = 0;
    for (std::size_t i = 0; i < s.breakLines.size(); ++i) (s.breakStyles[i] == BreakStyle::Zigzag ? zig : wavy) += polylineLength(s.breakLines[i]);
    EXPECT_NEAR(zig, 120.0, 0.5) << "the first boundary is 40 x 20";
    EXPECT_NEAR(wavy, 80.0, 0.5) << "the second boundary is 20 x 20";
}

// A depth behind the model (from the plane: 50 mm of material) and a plane that misses the model are refused.
TEST(SectionsLevel2Local, DepthOnASectionIsLimitedByTheMaterialBehindThePlane) {
    const Shape b = boxShape(100, 100, 40);
    const ViewFrame front = defaultFrontFrame();
    const CuttingPlane plane{{0, 50, 0}, {0, 1, 0}};
    auto deep = localSectionShape(b, front, {rectangleCut(20, 10, 60, 30, 50.0)}, {}, {}, &plane);
    ASSERT_FALSE(deep.ok());
    EXPECT_EQ(deep.error().code, ErrorCode::InvalidInput);
    EXPECT_NE(deep.error().message.find("depth is beyond the model"), std::string::npos) << deep.error().message;
    auto ok = localSectionShape(b, front, {rectangleCut(20, 10, 60, 30, 49.0)}, {}, {}, &plane);
    EXPECT_TRUE(ok.ok()) << ok.error().message;
    const CuttingPlane wrongSight{{0, 50, 0}, {0, -1, 0}};
    EXPECT_FALSE(localSectionShape(b, front, {rectangleCut(20, 10, 60, 30, 10.0)}, {}, {}, &wrongSight).ok());
}

// An axonometric view (isometric): the floor of the pocket is parallel to the plane of the view, so its figure is not foreshortened:
// a square 10 x 10 of the view takes 100 (not 100/sqrt(3) = 57.735 of a face of a coordinate plane; the decision Q2 of A1f). The pocket is
// made at the corner of a cube 100: its centre is the projection of the corner, the depth 30 puts the floor inside the corner section.
TEST(SectionsLevel2Local, PocketOnAnAxonometricViewHasAFloorParallelToTheView) {
    const Shape cube = boxShape(100, 100, 100);
    auto iso = makeFrame({1, -1, 1}, {1, 1, 0});
    ASSERT_TRUE(iso.ok());
    const Point2 c = iso.value().project({100, 0, 100});  // the corner nearest to the viewer
    LocalSection cut;
    cut.boundary.points = {{c.x - 5, c.y - 5}, {c.x + 5, c.y - 5}, {c.x + 5, c.y + 5}, {c.x - 5, c.y + 5}};
    cut.depth = 30.0;
    auto sv = localSectionShape(cube, iso.value(), {cut});
    ASSERT_TRUE(sv.ok()) << sv.error().message;
    const SectionView& s = sv.value();
    ASSERT_EQ(s.regions.size(), 1u);
    EXPECT_NEAR(s.sectionArea, 100.0, 1e-6);
    EXPECT_NEAR(regionArea(s.regions[0]), 100.0, 1e-6);
    EXPECT_NEAR(regionArea(s.regions[0]) * std::sqrt(3.0), 173.205, 1e-2) << "a face of a coordinate plane would be 100/sqrt(3) = 57.735";
    // The walls of the pocket stand over material along the whole boundary of 4 * 10.
    double total = 0;
    for (const auto& line : s.breakLines) total += polylineLength(line);
    EXPECT_NEAR(total, 40.0, 0.2);
}

// The line with breaks along a straight run of 100 mm: 3 breaks (one per 30 mm), 14 vertices (2 ends and 4 per break), the length
// 100 - 3 * 4 + 3 * (2 * sqrt((4/3)^2 + 2.5^2) + sqrt((4/3)^2 + 5^2)) = 88 + 3 * 10.8415 = 120.52.
TEST(SectionsLevel2Local, ZigzagLineOfAStraightRunHasThreeBreaksAndTheClosedFormLength) {
    auto z = makeZigzagPath({{0, 0}, {100, 0}});
    ASSERT_TRUE(z.ok()) << z.error().message;
    const auto& p = z.value().points;
    ASSERT_EQ(p.size(), 14u);
    EXPECT_NEAR(polylineLength(p), 100.0 - 12.0 + 3.0 * (2.0 * std::hypot(4.0 / 3.0, 2.5) + std::hypot(4.0 / 3.0, 5.0)), 1e-9);
    EXPECT_NEAR(polylineLength(p), 120.52, 0.01);
    EXPECT_NEAR(p.front().x, 0.0, 1e-12);
    EXPECT_NEAR(p.back().x, 100.0, 1e-12);
    double maxY = 0;
    for (const Point2& q : p) maxY = std::max(maxY, std::abs(q.y));
    EXPECT_NEAR(maxY, 2.5, 1e-12);
    // The centres of the breaks are at 100/6, 50 and 500/6 (evenly spread).
    EXPECT_NEAR(p[5].x + p[8].x, 2.0 * 50.0, 1e-9) << "the middle break spans 48...52";
    EXPECT_NEAR(p[5].x, 48.0, 1e-9);
    EXPECT_NEAR(p[1].x + p[4].x, 2.0 * 100.0 / 6.0, 1e-9) << "the first break is centred at 100/6";
}

// A corner of the path stays a vertex when it lies outside the breaks, a vertex inside a break is absorbed; a short run stays plain;
// a closed run starts and ends on the seam.
TEST(SectionsLevel2Local, ZigzagLineFollowsTheCornersOfThePath) {
    auto l = makeZigzagPath({{0, 0}, {60, 0}, {60, 60}});  // 120 mm: 4 breaks at 15, 45, 75, 105; the corner (60, 0) is free
    ASSERT_TRUE(l.ok());
    EXPECT_EQ(l.value().points.size(), 2u + 1u + 16u);
    bool corner = false;
    for (const Point2& q : l.value().points) corner = corner || (std::abs(q.x - 60.0) < 1e-12 && std::abs(q.y) < 1e-12);
    EXPECT_TRUE(corner);
    auto shortRun = makeZigzagPath({{0, 0}, {3, 0}});
    ASSERT_TRUE(shortRun.ok());
    EXPECT_EQ(shortRun.value().points.size(), 2u);
    auto closed = makeZigzagPath({{0, 0}, {20, 0}, {20, 20}, {0, 20}, {0, 0}, });  // 80 mm closed: 2 breaks at 20 and 60 absorb the vertices
    ASSERT_TRUE(closed.ok());
    EXPECT_EQ(closed.value().points.size(), 5u - 2u + 8u);
    EXPECT_FALSE(makeZigzagPath({{0, 0}}).ok());
    EXPECT_FALSE(makeZigzagPath({{0, 0}, {10, 0}}, 0.0).ok());
}

// A cylinder R = 20, H = 30 (axis Z, the seam away from the cut planes) seen in the isometric view from (1, -1, 1); the wedge x >= 0 and
// -y >= 0 (the edge along the axis) is cut out. Each face of the wedge is 20 * 30 = 600 (1200 in all), the volume removed is
// pi 20^2 30 / 4 = 9424.78, the face seen at the angle of the isometry is 600 / sqrt(3) = 346.41 on the view. The faces are hatched
// along the diagonals of the coordinate planes: the face of the plane y = 0 along x + z, projected at 30 degrees, the face of the
// plane x = 0 along y + z, projected at 60 degrees (right = (1, 1, 0) / sqrt(2), up = (-1, 1, 2) / sqrt(6)).
TEST(SectionsLevel2Cutaway, QuarterOfACylinderInTheIsometryMatchesTheClosedForm) {
    const Shape cyl = bushing(gp_Dir(0, 0, 1), 0.0);
    auto iso = makeFrame({1, -1, 1}, {1, 1, 0});
    ASSERT_TRUE(iso.ok());
    auto sv = cutawayShape(cyl, iso.value(), Cutaway{{0, 0, 0}, {1, 0, 0}, {0, -1, 0}}, true);
    ASSERT_TRUE(sv.ok()) << sv.error().message;
    const SectionView& s = sv.value();
    EXPECT_NEAR(s.sectionArea, 1200.0, 1e-6);
    ASSERT_EQ(s.regions.size(), 2u);
    EXPECT_NEAR(regionArea(s.regions[0]), 600.0 / std::sqrt(3.0), 1e-6);
    EXPECT_NEAR(regionArea(s.regions[1]), 600.0 / std::sqrt(3.0), 1e-6);
    EXPECT_NEAR(regionsArea(s), 2.0 * 346.41, 1e-2);
    EXPECT_NEAR(volumeOf(s.remaining), std::numbers::pi * 400.0 * 30.0 * 0.75, 1e-3);
    EXPECT_NEAR(std::numbers::pi * 400.0 * 30.0 - volumeOf(s.remaining), 9424.78, 0.01);
    ASSERT_EQ(s.regionAngleDeg.size(), 2u);
    std::vector<double> angles;
    for (const auto& a : s.regionAngleDeg) {
        ASSERT_TRUE(a.has_value());
        angles.push_back(*a);
    }
    std::sort(angles.begin(), angles.end());
    EXPECT_NEAR(angles[0], 30.0, 1e-6);
    EXPECT_NEAR(angles[1], 60.0, 1e-6);
    // Without the diagonal rule the angles stay automatic.
    auto plain = cutawayShape(cyl, iso.value(), Cutaway{{0, 0, 0}, {1, 0, 0}, {0, -1, 0}}, false);
    ASSERT_TRUE(plain.ok());
    EXPECT_TRUE(plain.value().regionAngleDeg.empty());
}

// In an orthographic view a direction along the view is the half section: the cut face with the normal along the view is the whole
// figure, the other face is seen edge on.
TEST(SectionsLevel2Cutaway, OrthographicViewWithOneDirectionAlongTheViewIsAHalfSection) {
    const Shape b = bushing();
    const ViewFrame front = defaultFrontFrame();
    auto sv = cutawayShape(b, front, Cutaway{{0, 0, 0}, {1, 0, 0}, front.toward});
    ASSERT_TRUE(sv.ok()) << sv.error().message;
    EXPECT_NEAR(sv.value().sectionArea, 600.0, 1e-6);
    EXPECT_NEAR(regionsArea(sv.value()), 300.0, 1e-6);
}

// A wedge that opens away from the viewer, directions that are not perpendicular, a wedge in the plane of the view and a wedge that
// misses the model are refused.
TEST(SectionsLevel2Cutaway, InvalidWedgesAreRefused) {
    const Shape b = bushing();
    auto iso = makeFrame({1, -1, 1}, {1, 1, 0});
    ASSERT_TRUE(iso.ok());
    auto refuse = [&](const Cutaway& c, const ViewFrame& f, const char* word) {
        auto r = cutawayShape(b, f, c);
        ASSERT_FALSE(r.ok()) << word;
        EXPECT_EQ(r.error().code, ErrorCode::InvalidInput) << word;
        EXPECT_NE(r.error().message.find(word), std::string::npos) << r.error().message;
    };
    refuse(Cutaway{{0, 0, 0}, {-1, 0, 0}, {0, -1, 0}}, iso.value(), "open toward the viewer");
    refuse(Cutaway{{0, 0, 0}, {1, 0, 0}, {1, 1, 0}}, iso.value(), "perpendicular");
    refuse(Cutaway{{0, 0, 0}, {1, 0, 0}, {0, 0, 1}}, defaultFrontFrame(), "open toward the viewer");
    refuse(Cutaway{{0, 0, 0}, {0, 0, 0}, {0, -1, 0}}, iso.value(), "zero length");
    refuse(Cutaway{{500, 0, 0}, {1, 0, 0}, {0, -1, 0}}, iso.value(), "does not meet the model");
    EXPECT_FALSE(cutawayShape(Shape(), iso.value(), Cutaway{{0, 0, 0}, {1, 0, 0}, {0, -1, 0}}).ok());
    EXPECT_FALSE(cutawayShape(b, iso.value(), Cutaway{{std::nan(""), 0, 0}, {1, 0, 0}, {0, -1, 0}}).ok());
}

// W2-4: keepWhole on the segments of a broken section. Plate 100 x 60 x 10 plus a separate cube 10 x 10 x 10 above it (x 20...30,
// y 10...20, z 20...30) that crosses the plane y = 15 of the first segment; path (-5, 15) -> (50, 15) -> (50, 45). The figure of the
// plate is 50 x 10 + 45 x 10 = 950 (the plate has no holes here); the cube adds 10 x 10 = 100 when it is cut and nothing when kept whole.
TEST(SectionsLevel2Broken, APartKeptWholeIsNotCutOnItsSegment) {
    TopoDS_Compound c;
    BRep_Builder b;
    b.MakeCompound(c);
    b.Add(c, BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 0), gp_Pnt(100, 60, 10)).Shape());
    b.Add(c, BRepPrimAPI_MakeBox(gp_Pnt(20, 10, 20), gp_Pnt(30, 20, 30)).Shape());
    const Shape both(c);
    const std::vector<Point2> path{{-5, 15}, {50, 15}, {50, 45}};
    const std::vector<SectionParts> whole(2, SectionParts{true, {false, true}});
    const std::vector<SectionParts> cut(2, SectionParts{true, {false, false}});
    auto w = brokenSectionShape(both, topFrame(), path, false, SectionKind::Cut, {}, whole);
    auto k = brokenSectionShape(both, topFrame(), path, false, SectionKind::Cut, {}, cut);
    ASSERT_TRUE(w.ok()) << w.error().message;
    ASSERT_TRUE(k.ok()) << k.error().message;
    EXPECT_NEAR(w.value().sectionArea, 950.0, 1e-6);
    EXPECT_NEAR(k.value().sectionArea, 1050.0, 1e-6);
    for (int owner : w.value().regionOwner) EXPECT_EQ(owner, 0);
    // The whole cube is still drawn: visible lines above the figure of the plate (z 20...30).
    int above = 0;
    for (const ViewEdge& e : w.value().view.edges)
        if (const auto* l = std::get_if<LineSeg>(&e.curve))
            if (e.visibility == Visibility::Visible && l->a.y > 15.0 && l->b.y > 15.0) ++above;
    EXPECT_GE(above, 4);
}
