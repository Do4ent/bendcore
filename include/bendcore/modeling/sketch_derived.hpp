#pragma once

// Sketch curves derived from the model (docs/modeling/SKETCH.md, "Эскиз уровня 2"):
//   silhouette — contour (outline) lines of faces seen along the sketch normal: the curves on the
//                faces where the surface normal is perpendicular to the sketch normal (exact HLR,
//                HLRBRep_Algo), visible and hidden, projected onto the sketch plane;
//   section    — intersection of faces with the sketch plane (BRepAlgoAPI_Section);
//   offset     — the outer boundary of a face projected onto the sketch plane and offset in it by a
//                distance (BRepOffsetAPI_MakeOffset, arcs at convex corners; > 0 outward).
// Curves are in sketch coordinates, in a deterministic order (documented per function).

#include <bendcore/modeling/sketch_profile.hpp>

#include <TopoDS_Face.hxx>

#include <vector>

namespace bendcore::modeling {

// Ordered by their midpoints (x, then y). Error when no face has an outline in this direction.
Result<std::vector<Curve2d>> silhouetteCurves(const SketchPlacement& placement, const std::vector<TopoDS_Face>& faces,
                                              double tolerance = 1e-6);

// Ordered by face, then by midpoint (x, then y); an edge shared by two faces appears once.
// Error when the plane misses every face.
Result<std::vector<Curve2d>> sectionCurves(const SketchPlacement& placement, const std::vector<TopoDS_Face>& faces,
                                           double tolerance = 1e-6);

// The outer wire of the face, projected, offset by `distance` (non-zero); in the order of the
// offset wire starting at the curve whose start point is lowest (y, then x).
Result<std::vector<Curve2d>> offsetFaceCurves(const SketchPlacement& placement, const TopoDS_Face& face, double distance,
                                              double tolerance = 1e-6);

}  // namespace bendcore::modeling
