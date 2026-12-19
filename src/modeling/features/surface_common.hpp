#pragma once

// Helpers shared by surface.cpp and surface_edit.cpp (docs/modeling/SURFACES.md).

#include "feature_common.hpp"

#include <bendcore/modeling/surfaces.hpp>

#include <BRepAdaptor_Surface.hxx>
#include <TopoDS_Iterator.hxx>

#include <algorithm>
#include <functional>

namespace bendcore::modeling::detail {}

namespace bendcore::modeling {

// The solids of the part as one shape (null: none).
TopoDS_Shape solidsOnlyShape(const TopoDS_Shape& target);
// The part after an operation: the solids, the surface bodies except `removed`, and `added`.
FeatureResult partResult(const TopoDS_Shape& target, const std::vector<TopoDS_Shape>& removed,
                         const std::vector<TopoDS_Shape>& added, detail::History history);
// The free shells and faces of a shape.
std::vector<TopoDS_Shape> newSurfaceBodies(const TopoDS_Shape& shape);
// Those bodies, each checked valid; error "<what> built no surface".
Result<std::vector<TopoDS_Shape>> checkedBodies(const TopoDS_Shape& shape, const char* what);

// ---- B4b (surface_ops.cpp)

// The surface bodies of `target` that hold the faces; error for a face of a solid or an unknown face.
Result<std::vector<TopoDS_Shape>> surfaceBodiesHolding(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces);
// The unique faces of a shape in the order of the traversal.
std::vector<TopoDS_Face> uniqueFacesOf(const TopoDS_Shape& shape);
// Signed distance of a point to the nearest of the tool faces: positive on the side of their normals, 0 when
// the point lies on the tool (within `tol`) or the side is undefined.
double toolSignedDistance(const gp_Pnt& p, const std::vector<TopoDS_Face>& tool, double tol);
// Signed distance of the most distant sample of a piece (a face: points inside it; a solid: vertices).
double pieceSide(const TopoDS_Shape& piece, const std::vector<TopoDS_Face>& tool, double tol);
// Faces joined into free shells (faces that share an edge) and single faces, the faces themselves not copied.
std::vector<TopoDS_Shape> groupFacesIntoBodies(const std::vector<TopoDS_Face>& faces);
// The part after an operation that may change solids too: every body of `target` except `removed`, then `added`.
FeatureResult assembleParts(const TopoDS_Shape& target, const std::vector<TopoDS_Shape>& removed,
                            const std::vector<TopoDS_Shape>& added, detail::History history);
// A face of the surface of `face` grown past the part: a plane to a square around `center`, a B-spline surface
// linearly on all four sides, an analytic surface in its parameters.
Result<TopoDS_Face> grownToolFace(const TopoDS_Face& face, double size, const gp_Pnt& center);
// The solids that the images of `solid` in a split result form (the solid itself when it is unchanged).
std::vector<TopoDS_Shape> solidPiecesOf(const TopoDS_Shape& solid, const detail::History& raw, const TopoDS_Shape& result);
// Names of roles for the images of tool faces in a result: "<prefix><i>.<k>", the images sorted by place.
void addToolRoles(FeatureResult& out, const std::vector<TopoDS_Face>& tools, const detail::History& raw,
                  const TopoDS_Shape& result, const char* prefix);

}  // namespace bendcore::modeling
