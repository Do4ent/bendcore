// Mesh to B-rep and facets (D2, docs/modeling/MESH_TO_BREP.md). References are formulas: a^3, pi R^2 H, 4/3 pi R^3.

#include "mesh_fixtures.hpp"

#include <bendcore/kernel/reference_mesh.hpp>
#include <bendcore/modeling/mesh_body.hpp>

#include <BRepAdaptor_Surface.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <gtest/gtest.h>

#include <cmath>

using namespace bendcore;
using namespace bendcore::modeling;
using bendcore::test::Mesh;

namespace {

double volumeOf(const TopoDS_Shape& s) {
    GProp_GProps p;
    BRepGProp::VolumeProperties(s, p);
    return p.Mass();
}

int facesOfType(const TopoDS_Shape& s, GeomAbs_SurfaceType t) {
    int n = 0;
    for (TopExp_Explorer ex(s, TopAbs_FACE); ex.More(); ex.Next())
        if (BRepAdaptor_Surface(TopoDS::Face(ex.Current())).GetType() == t) ++n;
    return n;
}

int faceCount(const TopoDS_Shape& s) {
    int n = 0;
    for (TopExp_Explorer ex(s, TopAbs_FACE); ex.More(); ex.Next()) ++n;
    return n;
}

double angleBetweenAxes(const Point3& a, const Point3& b) {
    const double d = std::abs(a[0] * b[0] + a[1] * b[1] + a[2] * b[2]);
    return std::acos(std::min(1.0, d));
}

}  // namespace

TEST(MeshBody, CubeGivesSixPlanarFacesAndVolumeASquared) {
    const double a = 12.5;
    auto body = meshToBody(bendcore::test::cubeMesh(a));
    ASSERT_TRUE(body) << body.error().message;
    EXPECT_TRUE(body.value().info.closed);
    EXPECT_TRUE(body.value().info.freeEdges.empty());
    EXPECT_EQ(body.value().info.faces, 6u);
    EXPECT_EQ(faceCount(body.value().shape), 6);
    EXPECT_EQ(facesOfType(body.value().shape, GeomAbs_Plane), 6);
    EXPECT_NEAR(volumeOf(body.value().shape), a * a * a, 1.0e-6 * a * a * a);
}

TEST(MeshBody, WithoutUnifyEveryTriangleStaysAFace) {
    MeshToBodyParams p;
    p.unify = false;
    auto body = meshToBody(bendcore::test::cubeMesh(10.0), p);
    ASSERT_TRUE(body) << body.error().message;
    EXPECT_EQ(faceCount(body.value().shape), 12);
    EXPECT_TRUE(body.value().info.closed);
}

TEST(MeshBody, OpenMeshGivesAShellAndTheFreeEdges) {
    Mesh m = bendcore::test::cubeMesh(10.0);
    // Drop the two triangles of the top face (z = a): quad index 1 -> triangles 2 and 3.
    m.triangles.erase(m.triangles.begin() + 2, m.triangles.begin() + 4);
    auto body = meshToBody(m);
    ASSERT_TRUE(body) << body.error().message;
    EXPECT_FALSE(body.value().info.closed);
    EXPECT_EQ(body.value().shape.ShapeType(), TopAbs_SHELL);
    EXPECT_EQ(faceCount(body.value().shape), 5);
    ASSERT_EQ(body.value().info.freeEdges.size(), 4u);
    // The free edges lie in the plane z = a and have the length a.
    for (const auto& e : body.value().info.freeEdges) {
        EXPECT_NEAR(e.a[2], 10.0, 1e-9);
        EXPECT_NEAR(e.b[2], 10.0, 1e-9);
        EXPECT_NEAR(std::hypot(e.a[0] - e.b[0], e.a[1] - e.b[1]), 10.0, 1e-9);
    }
}

TEST(MeshBody, RejectsEmptyAndBadInput) {
    EXPECT_FALSE(meshToBody(Mesh{}));
    Mesh bad = bendcore::test::cubeMesh(1.0);
    bad.triangles[0][0] = 99;
    EXPECT_FALSE(meshToBody(bad));
    MeshToBodyParams p;
    p.sewTolerance = -1.0;
    EXPECT_FALSE(meshToBody(bendcore::test::cubeMesh(1.0), p));
}

TEST(MeshSegment, CubeIsSixPlanes) {
    auto seg = segmentMesh(bendcore::test::cubeMesh(10.0));
    ASSERT_TRUE(seg) << seg.error().message;
    ASSERT_EQ(seg.value().regions.size(), 6u);
    for (const auto& r : seg.value().regions) {
        EXPECT_EQ(r.kind, MeshSurfaceKind::Plane);
        EXPECT_EQ(r.triangles.size(), 2u);
        EXPECT_NEAR(r.area, 100.0, 1e-9);
    }
    EXPECT_EQ(seg.value().facets, 0u);
}

TEST(MeshSegment, CylinderRadiusAndAxisWithinTheChordalTolerance) {
    const double R = 7.0, H = 25.0;
    const int n = 48;
    const double sagitta = R * (1.0 - std::cos(M_PI / n));
    auto seg = segmentMesh(bendcore::test::cylinderMesh(R, H, n, 3.0, -2.0));
    ASSERT_TRUE(seg) << seg.error().message;
    const MeshRegion* cyl = nullptr;
    int planes = 0;
    for (const auto& r : seg.value().regions) {
        if (r.kind == MeshSurfaceKind::Cylinder) cyl = &r;
        if (r.kind == MeshSurfaceKind::Plane) ++planes;
    }
    ASSERT_NE(cyl, nullptr);
    EXPECT_EQ(planes, 2);
    EXPECT_EQ(cyl->triangles.size(), static_cast<std::size_t>(2 * n));
    EXPECT_NEAR(cyl->radius, R, sagitta);
    EXPECT_LE(angleBetweenAxes(cyl->axis, {0, 0, 1}), sagitta / H);
    // The axis passes through (3, -2).
    EXPECT_NEAR(cyl->origin[0], 3.0, sagitta);
    EXPECT_NEAR(cyl->origin[1], -2.0, sagitta);
    EXPECT_EQ(seg.value().facets, 0u);
}

TEST(MeshSegment, SphereRadiusAndCentre) {
    const double R = 9.0;
    auto seg = segmentMesh(bendcore::test::sphereMesh(R, 32, 16, 1.0, 2.0, 3.0));
    ASSERT_TRUE(seg) << seg.error().message;
    ASSERT_GE(seg.value().regions.size(), 1u);
    const MeshRegion& s = seg.value().regions[0];
    EXPECT_EQ(s.kind, MeshSurfaceKind::Sphere);
    const double sagitta = R * (1.0 - std::cos(M_PI / 16));
    EXPECT_NEAR(s.radius, R, sagitta);
    EXPECT_NEAR(s.origin[0], 1.0, sagitta);
    EXPECT_NEAR(s.origin[1], 2.0, sagitta);
    EXPECT_NEAR(s.origin[2], 3.0, sagitta);
    EXPECT_EQ(s.triangles.size(), seg.value().triangleRegion.size());
}

TEST(MeshSegment, ConeHalfAngleAndApex) {
    const double r = 8.0, h = 20.0;
    auto seg = segmentMesh(bendcore::test::coneMesh(r, h, 48));
    ASSERT_TRUE(seg) << seg.error().message;
    const MeshRegion* cone = nullptr;
    for (const auto& reg : seg.value().regions)
        if (reg.kind == MeshSurfaceKind::Cone) cone = &reg;
    ASSERT_NE(cone, nullptr);
    EXPECT_NEAR(cone->halfAngle, std::atan(r / h), 0.01);
    EXPECT_NEAR(cone->origin[2], h, 0.05);
    EXPECT_NEAR(std::abs(cone->axis[2]), 1.0, 1e-3);
}

TEST(MeshSegment, DisabledKindsAndBadParameters) {
    MeshSegmentParams p;
    p.cylinders = false;
    p.cones = false;
    auto seg = segmentMesh(bendcore::test::cylinderMesh(5, 10, 32), p);
    ASSERT_TRUE(seg);
    for (const auto& r : seg.value().regions) EXPECT_EQ(r.kind, MeshSurfaceKind::Plane);
    EXPECT_GT(seg.value().facets, 0u);
    MeshSegmentParams bad;
    bad.angleDegrees = 120.0;
    EXPECT_FALSE(segmentMesh(bendcore::test::cubeMesh(1.0), bad));
    EXPECT_FALSE(segmentMesh(Mesh{}));
}

TEST(MeshFit, CubeFitIsSixPlanarFaces) {
    auto fit = fitMeshSurfaces(bendcore::test::cubeMesh(10.0));
    ASSERT_TRUE(fit) << fit.error().message;
    EXPECT_TRUE(fit.value().body.info.closed);
    EXPECT_EQ(faceCount(fit.value().body.shape), 6);
    EXPECT_NEAR(volumeOf(fit.value().body.shape), 1000.0, 1e-6);
}

TEST(MeshFit, CylinderBecomesAnAnalyticFace) {
    const double R = 7.0, H = 25.0;
    auto fit = fitMeshSurfaces(bendcore::test::cylinderMesh(R, H, 64));
    ASSERT_TRUE(fit) << fit.error().message;
    for (const auto& w : fit.value().warnings) ADD_FAILURE() << w;
    EXPECT_TRUE(fit.value().body.info.closed);
    EXPECT_EQ(facesOfType(fit.value().body.shape, GeomAbs_Cylinder), 1);
    EXPECT_EQ(facesOfType(fit.value().body.shape, GeomAbs_Plane), 2);
    const double exact = M_PI * R * R * H;
    EXPECT_NEAR(volumeOf(fit.value().body.shape), exact, 0.01 * exact);
}

TEST(MeshFit, SphereBecomesAnAnalyticFace) {
    const double R = 9.0;
    auto fit = fitMeshSurfaces(bendcore::test::sphereMesh(R, 40, 20));
    ASSERT_TRUE(fit) << fit.error().message;
    for (const auto& w : fit.value().warnings) ADD_FAILURE() << w;
    EXPECT_EQ(facesOfType(fit.value().body.shape, GeomAbs_Sphere), 1);
    const double exact = 4.0 / 3.0 * M_PI * R * R * R;
    EXPECT_NEAR(volumeOf(fit.value().body.shape), exact, 1.0e-3 * exact);
}

TEST(MeshClip, CubeCutInTheMiddleHasHalfTheVolume) {
    const double a = 10.0;
    const Mesh cube = bendcore::test::cubeMesh(a);
    kernel::SectionPlane plane{{0, 0, a / 2}, {0, 0, 1}};
    auto capped = clipMesh(cube, plane, true);
    ASSERT_TRUE(capped) << capped.error().message;
    const auto props = kernel::meshProperties(capped.value());
    EXPECT_TRUE(props.closed);
    EXPECT_NEAR(meshVolumeOf(capped.value()), a * a * a / 2.0, 1e-6);
    EXPECT_NEAR(props.max[2], a / 2, 1e-9);
    // The same cut as a solid.
    auto body = meshToBody(cube);
    ASSERT_TRUE(body);
    auto cut = kernel::clipByPlane(kernel::Shape(body.value().shape), plane);
    ASSERT_TRUE(cut);
    EXPECT_NEAR(volumeOf(cut.value().occt()), a * a * a / 2.0, 1e-6);
}

TEST(MeshClip, UncappedCutLeavesTheSectionOpen) {
    const Mesh cube = bendcore::test::cubeMesh(10.0);
    auto open = clipMesh(cube, {{3, 0, 0}, {1, 0, 0}}, false);  // keeps x <= 3
    ASSERT_TRUE(open) << open.error().message;
    const auto props = kernel::meshProperties(open.value());
    EXPECT_FALSE(props.closed);
    EXPECT_NEAR(props.max[0], 3.0, 1e-9);
    // The area is that of the cube walls: 100 (x = 0) + 4 * 3 * 10.
    EXPECT_NEAR(props.area, 100.0 + 120.0, 1e-9);
    EXPECT_FALSE(clipMesh(cube, {{20, 0, 0}, {-1, 0, 0}}, false));  // nothing kept
    EXPECT_FALSE(clipMesh(cube, {{0, 0, 0}, {0, 0, 0}}, false));
    Mesh holed = cube;
    holed.triangles.pop_back();
    EXPECT_FALSE(clipMesh(holed, {{0, 0, 5}, {0, 0, 1}}, true));
}

TEST(MeshMeasure, VolumeAreaAndDistancesAgainstFormulas) {
    const double R = 6.0, H = 15.0;
    const int n = 90;
    const Mesh cyl = bendcore::test::cylinderMesh(R, H, n);
    // The volume of the inscribed prism of the cylinder: (n/2) R^2 sin(2 pi / n) H.
    EXPECT_NEAR(meshVolumeOf(cyl), 0.5 * n * R * R * std::sin(2 * M_PI / n) * H, 1e-9);
    EXPECT_NEAR(meshVolumeOf(cyl), M_PI * R * R * H, 2.0e-3 * M_PI * R * R * H);
    const Mesh cube = bendcore::test::cubeMesh(4.0);
    EXPECT_NEAR(meshAreaOf(cube), 96.0, 1e-12);
    EXPECT_NEAR(meshAreaOf(cube, {0, 1}), 16.0, 1e-12);
    auto d = meshPointDistance(cube, {2, 2, 9});
    ASSERT_TRUE(d);
    EXPECT_NEAR(d.value(), 5.0, 1e-12);
    auto gap = meshMeshDistance(cube, bendcore::test::cubeMesh(4.0, 0, 0, 7.5));
    ASSERT_TRUE(gap);
    EXPECT_NEAR(gap.value(), 3.5, 1e-12);
    auto touching = meshMeshDistance(cube, bendcore::test::cubeMesh(4.0, 4, 0, 0));
    ASSERT_TRUE(touching);
    EXPECT_NEAR(touching.value(), 0.0, 1e-12);
}
