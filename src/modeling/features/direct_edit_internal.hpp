#pragma once

// Helpers shared by the direct editing operations (direct_edit.cpp, direct_edit_recognize.cpp,
// direct_edit_dimension.cpp; docs/modeling/DIRECT_EDIT.md).

#include "feature_common.hpp"

#include <bendcore/modeling/direct_edit.hpp>

#include <BRepAdaptor_Surface.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Ax1.hxx>
#include <gp_Pln.hxx>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace bendcore::modeling::direct {

using detail::History;
using detail::ShapeList;
using detail::ShapeMap;
using EdgeFaces = NCollection_IndexedDataMap<TopoDS_Shape, ShapeList, TopTools_ShapeMapHasher>;

// Tolerance of the comparison of surfaces and points (mm, rad).
constexpr double kTol = 1e-6;
constexpr double kAngTol = 1e-8;

EdgeFaces edgeFaces(const TopoDS_Shape& shape);
// Faces of the shape in TopExp::MapShapes order.
std::vector<TopoDS_Face> facesOf(const TopoDS_Shape& shape);
// Faces that share an edge with a face of `group` and are not in it.
std::vector<TopoDS_Face> neighboursOf(const EdgeFaces& map, const std::vector<TopoDS_Face>& group);
bool inList(const std::vector<TopoDS_Face>& list, const TopoDS_Shape& s);
void addUnique(std::vector<TopoDS_Face>& list, const TopoDS_Face& s);

// The solid of `target` that holds all `faces` and the rest of the bodies; a compound of several solids is
// operated body by body.
struct BodyScope {
    TopoDS_Shape body;                // the solid that the operation changes
    std::vector<TopoDS_Shape> others;  // the other solids of the target, unchanged
    bool compound = false;            // the target was a compound
    TopoDS_Shape recompose(const TopoDS_Shape& newBody) const;
};
// Errors: InvalidInput (no faces, a face that is not a face of the target, faces of different bodies).
Result<BodyScope> scopeOf(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces);

// Plane of a planar face (location applied); nullopt: not planar.
std::optional<gp_Pln> planeOf(const TopoDS_Face& face);
// Outward normal of the face at a point inside it (the orientation of the face applied).
std::optional<gp_Dir> normalOf(const TopoDS_Face& face);
// Same surface (type and parameters), the orientation of the face ignored.
bool sameSurface(const TopoDS_Face& a, const TopoDS_Face& b, double tol = kTol);
gp_Pnt centroidOf(const TopoDS_Shape& shape);
GeomAbs_SurfaceType typeOf(const TopoDS_Face& face);

// Axis of a surface of revolution (cylinder, cone); the sign of the direction is arbitrary.
std::optional<gp_Ax1> axisOf(const TopoDS_Face& face);
// Two axes on one line (the sense ignored).
bool sameAxis(const gp_Ax1& a, const gp_Ax1& b, double tol = kTol);

// Defeaturing of `faces` of `body`: the healed solid and the (normalised) history body -> healed.
struct Healed {
    TopoDS_Shape shape;
    History history;
};
Result<Healed> defeature(const TopoDS_Shape& body, const std::vector<TopoDS_Face>& faces, DirectEditReport* report);

// The history of an edit of `body` into `result`. Faces of the group map to the new faces matched by
// `compatible` (and, when `motion` is given, by position after it); every other face must have exactly one
// image, else the edit changes the topology: Unsupported, the faces in the report. `strict`: every group
// face needs one image and every new face a group face.
struct EditCheck {
    const gp_Trsf* motion = nullptr;
    bool strict = false;
    std::function<bool(const TopoDS_Face& oldFace, const TopoDS_Face& newFace)> compatible;
};
Result<FeatureResult> finishEdit(const TopoDS_Shape& body, const TopoDS_Shape& result, const History& raw,
                                 const std::vector<TopoDS_Face>& group, const EditCheck& check, DirectEditReport* report,
                                 const char* what);

// The face of `shape` that holds `point` (within tolerance), preferring planar faces; null: none.
TopoDS_Face faceAt(const TopoDS_Shape& shape, const gp_Pnt& point);

}  // namespace bendcore::modeling::direct
