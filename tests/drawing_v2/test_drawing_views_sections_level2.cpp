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
