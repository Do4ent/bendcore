#pragma once

// Helpers shared by the geometry analyses (include/bendcore/modeling/geometry_analysis.hpp).

#include <bendcore/modeling/geometry_analysis.hpp>

#include <BRepAdaptor_Surface.hxx>
#include <IntCurvesFace_ShapeIntersector.hxx>
#include <TopoDS_Face.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>

#include <Standard_Failure.hxx>

#include <cmath>
#include <exception>
#include <string>

namespace bendcore::modeling::analysis::detail {

using kernel::ErrorCode;

inline std::string occtText(const Standard_Failure& f) {
    std::string text = std::string("OCCT: ") + f.ExceptionType();
    const char* message = f.what();
    if (message != nullptr && *message != '\0') text += std::string(": ") + message;
    return text;
}

inline double dot(const Vec3& a, const Vec3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
inline double length(const Vec3& a) { return std::sqrt(dot(a, a)); }
inline Vec3 sub(const Vec3& a, const Vec3& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
inline Vec3 add(const Vec3& a, const Vec3& b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
inline Vec3 scaled(const Vec3& a, double s) { return {a[0] * s, a[1] * s, a[2] * s}; }

// Outward unit normal of the face at (u, v) in double precision, in the global frame. false where the
// normal is not defined (a pole, a singular point).
bool outwardNormal(const BRepAdaptor_Surface& surface, bool reversed, double u, double v, Vec3& normal);

// Surface parameters of a point near the face: the parameters stored with the mesh, or the projection of
// the point when the mesh has none.
std::array<double, 2> surfaceParameters(const TopoDS_Face& face, const Vec3& point);

// Longest side of the bounding box of the shape (mm); 1 for an empty box.
double shapeSize(const TopoDS_Shape& shape);

// Rays against the faces of a shape.
class RayCaster {
public:
    RayCaster(const TopoDS_Shape& shape, double tolerance);
    // Distance from `origin` along the unit `direction` to the nearest surface farther than `minDistance`;
    // false when the ray leaves the shape without meeting one (or farther than maxDistance when > 0).
    bool nearest(const Vec3& origin, const Vec3& direction, double minDistance, double maxDistance, double& distance,
                 Vec3* hitPoint = nullptr);

private:
    IntCurvesFace_ShapeIntersector intersector_;
};

// Tessellation parameters of the maps: one batch, parallel where the build has threads.
kernel::TessellationParams tessellationParams(const MeshParams& params);

// Faces of the mesh that are in `selected` (all when empty): flag per TopologyIndex face.
std::vector<bool> faceMask(std::size_t faceCount, const std::vector<std::uint32_t>& selected);

}  // namespace bendcore::modeling::analysis::detail
