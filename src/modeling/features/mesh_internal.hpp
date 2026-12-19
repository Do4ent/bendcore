#pragma once

// Shared by mesh_body.cpp and mesh_segment.cpp.

#include <bendcore/modeling/mesh_body.hpp>

#include <TopoDS_Face.hxx>

#include <vector>

namespace bendcore::modeling {

// Sews the faces, closes the shells into solids and (unify) unites the coplanar faces. Used by meshToBody and
// by the surface fit.
Result<MeshBody> finishBody(const std::vector<TopoDS_Face>& faces, double sewTol, double diagonal, bool unify, std::size_t triangles,
                            std::size_t skipped);

// The planar face of one triangle (null for a degenerate one).
TopoDS_Face triangleFace(const TriangleMesh& mesh, std::uint32_t triangle, double diagonal);
bool isValidShape(const TopoDS_Shape& shape);
double shapeVolume(const TopoDS_Shape& shape);

}  // namespace bendcore::modeling
