#pragma once

// Mesh to B-rep and work with facets (PART_LEVEL2_PLAN D2, docs/modeling/MESH_TO_BREP.md):
//   meshToBody       flat facets -> faces, sewn, coplanar faces united; a shell and the list of free edges
//                    when the mesh is not closed;
//   segmentMesh      RANSAC segmentation of a mesh into planes, cylinders, spheres and cones;
//   fitMeshSurfaces  analytic faces from the recognised regions, facets for the rest;
//   clipMesh         cut of a mesh by a plane (optionally capped);
//   mesh measures    distance, area of a region, volume of a closed mesh.

#include <bendcore/kernel/mesh_export.hpp>
#include <bendcore/kernel/result.hpp>
#include <bendcore/kernel/section.hpp>

#include <TopoDS_Shape.hxx>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace bendcore::modeling {

using kernel::ErrorCode;
using kernel::Point3;
using kernel::Result;
using kernel::TriangleMesh;

struct MeshFreeEdge {
    Point3 a{};
    Point3 b{};
};

struct MeshToBodyParams {
    // Sewing tolerance, mm; 0 = automatic (1e-7 of the bounding box diagonal, at least 1e-7 mm).
    double sewTolerance = 0.0;
    // Unite coplanar faces (ShapeUpgrade_UnifySameDomain).
    bool unify = true;
};

struct MeshBodyInfo {
    bool closed = false;            // every shell is closed: the shape holds solids
    std::size_t triangles = 0;      // triangles used
    std::size_t skipped = 0;        // degenerate triangles that gave no face
    std::size_t faces = 0;          // faces of the result
    std::size_t shells = 0;
    std::size_t nonManifoldEdges = 0;  // edges shared by more than two triangles (sewn as is)
    std::vector<MeshFreeEdge> freeEdges;  // boundary edges of the sewn shells (empty when closed)
};

struct MeshBody {
    TopoDS_Shape shape;  // a solid, a compound of solids, or (not closed) a shell / compound of shells
    MeshBodyInfo info;
};

// Errors: InvalidInput (no triangle, bad tolerance), OperationFailed (sewing gave nothing).
Result<MeshBody> meshToBody(const TriangleMesh& mesh, const MeshToBodyParams& params = {});

enum class MeshSurfaceKind { Plane, Cylinder, Sphere, Cone };
const char* toString(MeshSurfaceKind kind) noexcept;

struct MeshRegion {
    MeshSurfaceKind kind = MeshSurfaceKind::Plane;
    std::vector<std::uint32_t> triangles;
    double area = 0.0;      // mm^2 of the facets
    Point3 origin{};        // plane: a point; cylinder: a point of the axis; sphere: the centre; cone: the apex
    Point3 axis{0, 0, 1};   // plane: unit normal (as the facets face); cylinder, cone: unit axis; sphere: unused
    double radius = 0.0;    // cylinder, sphere
    double halfAngle = 0.0; // cone, radians
    double maxError = 0.0;  // largest distance of a facet vertex to the surface, mm
    double rmsError = 0.0;
    bool built = false;     // fitMeshSurfaces made an analytic face of it
};

struct MeshSegmentParams {
    // Largest distance of a vertex to the surface, mm; 0 = automatic (2e-3 of the bounding box diagonal).
    double tolerance = 0.0;
    // Largest angle between a facet normal and the surface normal there, degrees.
    double angleDegrees = 15.0;
    std::size_t minPlaneTriangles = 2;
    std::size_t minCurvedTriangles = 6;
    bool planes = true;
    bool cylinders = true;
    bool spheres = true;
    bool cones = true;
};

struct MeshSegmentation {
    std::vector<MeshRegion> regions;          // largest first
    std::vector<std::int32_t> triangleRegion;  // region of every triangle, -1 = facet
    double tolerance = 0.0;                    // the tolerance that was used
    std::size_t facets = 0;                    // triangles outside the regions
};

Result<MeshSegmentation> segmentMesh(const TriangleMesh& mesh, const MeshSegmentParams& params = {});

struct MeshFit {
    MeshBody body;
    MeshSegmentation segmentation;  // regions[i].built tells what became an analytic face
    std::vector<std::string> warnings;
};

// segmentMesh, then an analytic face per region (bounded by the region outline); the other triangles stay
// planar facets. A region whose face cannot be built stays facets and is reported in `warnings`.
Result<MeshFit> fitMeshSurfaces(const TriangleMesh& mesh, const MeshSegmentParams& segment = {},
                                const MeshToBodyParams& body = {});

// Keeps the part of the mesh on the side the normal points away from ({p : (p - origin).n <= 0}). With
// `cap` the mesh must be closed and the cut is closed by a planar face (through a solid); without it
// triangles are cut and the section stays open. Errors: InvalidInput (zero normal, cap of an open mesh),
// OperationFailed (nothing is left).
Result<TriangleMesh> clipMesh(const TriangleMesh& mesh, const kernel::SectionPlane& plane, bool cap);

// What a mesh node (MeshToBody, MeshFitSurfaces, MeshBoolean) tells the panels: the check of the sewn body, the
// recognised regions (with their facets, for the highlight) and the warnings.
struct MeshNodeResult {
    std::string mesh;       // id of the reference mesh the node reads
    bool fitted = false;    // regions were searched (MeshFitSurfaces)
    MeshBodyInfo info;
    std::vector<MeshRegion> regions;
    double tolerance = 0.0;
    std::size_t facets = 0;  // triangles outside the regions
    std::vector<std::string> warnings;
};

// Tessellation of a shape into a welded mesh (the facets of planar faces are exact).
Result<TriangleMesh> meshOfShape(const TopoDS_Shape& shape, double linearDeflection = 0.05);

// Measures. Area of the triangles `triangles` (all when empty). Smallest distance between the surfaces
// of two meshes: vertex-to-triangle in both directions (an edge-to-edge minimum between two skew edges is
// not searched), 0 when a vertex of one lies on the other. Distance of a point to the surface of a mesh.
double meshAreaOf(const TriangleMesh& mesh, const std::vector<std::uint32_t>& triangles = {});
double meshVolumeOf(const TriangleMesh& mesh);  // divergence theorem, signed (positive for outward facets)
Result<double> meshPointDistance(const TriangleMesh& mesh, const Point3& p);
Result<double> meshMeshDistance(const TriangleMesh& a, const TriangleMesh& b);

}  // namespace bendcore::modeling
