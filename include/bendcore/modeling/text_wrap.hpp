#pragma once

// Wrapping of sketch contours onto a face and embossing (C1, docs/modeling/TEXT_WRAP.md).
//
// Wrap: the flat coordinates (x, y) of the sketch are mapped to the surface parameters (u, v) of a
// face and the contours become edges built from the 2D curves on the surface
// (BRepBuilderAPI_MakeEdge(Geom2d_Curve, Geom_Surface)): they lie on the surface exactly. Developable
// surfaces (plane, cylinder, cone, extrusion of a curve) are unrolled isometrically, so the length of
// a wrapped curve is the length of the flat one and the area of a wrapped region is the flat area.
// Other surfaces get the projection of the sketch along its normal, with a warning.
//
// Emboss: the region faces (flat or wrapped) are thickened along the normal of the face into a tool,
// which is added to the part (relief) or cut from it (engraving).

#include <bendcore/modeling/features.hpp>

#include <Geom2d_Curve.hxx>
#include <Geom_Surface.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Ax3.hxx>
#include <gp_Pnt2d.hxx>

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace bendcore::modeling {

enum class WrapKind { Plane, Cylinder, Cone, Extrusion, Projected };
const char* toString(WrapKind kind) noexcept;

struct WrapParams {
    // The flat origin lies at the centre of the parameter range of the face; shiftX / shiftY move it (mm
    // along the unrolled x and y), `rotation` (rad) turns the sketch about its origin first.
    double shiftX = 0.0;
    double shiftY = 0.0;
    double rotation = 0.0;
    // true: project even a developable surface.
    bool forceProjection = false;
    // Frame of the sketch: the projection goes along its normal (the flat point (x, y) is origin + x X + y Y).
    gp_Ax3 frame;
};

class SurfaceWrapper {
public:
    // InvalidInput: a face without a surface, a cone whose apex is in the face, ...
    static Result<SurfaceWrapper> create(const TopoDS_Face& target, const WrapParams& params);

    WrapKind kind() const;
    bool developable() const;
    const TopoDS_Face& target() const;
    // Radius of the cylinder or the cone at the centre of the face; 0 for the others.
    double radius() const;
    // Warnings of the choice of the mapping ("the surface cannot be developed ...").
    const std::vector<std::string>& warnings() const;

    // Flat point to surface parameters (nullopt: the projection misses the surface).
    std::optional<gp_Pnt2d> uv(double x, double y) const;

    // The curve [first, last] of the flat plane as an edge on the surface with its own vertices and a 3D
    // curve. Exact (poles mapped) for lines and B-splines on the plane and the cylinder, otherwise fitted
    // to 1e-7 of the size of the curve in the parameter space.
    Result<TopoDS_Edge> wrapCurve(const opencascade::handle<Geom2d_Curve>& flat, double first, double last) const;

    // A planar face of a sketch (pcurves in the coordinates of the sketch, `flat.Surface` = the sketch
    // plane) as a face of the surface. The outward normal of the target face is the normal of the result.
    Result<TopoDS_Face> wrapFace(const TopoDS_Face& flat) const;

private:
    struct Impl;
    std::shared_ptr<const Impl> impl_;
};

// Solid of the relief: the faces (outward normal) thickened by `signedDepth` along their normal (planar faces
// are extruded, others offset with ruled walls). Error: the offset fails.
Result<TopoDS_Shape> reliefTool(const std::vector<TopoDS_Face>& faces, double signedDepth);

struct EmbossParams {
    double depth = 1.0;       // mm, > 0
    bool engrave = false;     // false: relief (outwards), true: engraving (into the material)
    bool reversed = false;    // the other side of the face
};

// `faces`: regions on the surface (wrapped) or in a plane parallel to the planar `support` face (flat); the
// normal of every face is outward. The tool starts at the faces (flat ones are moved onto the support
// plane). Roles: "Top" (relief) or "Floor" (engraving) is the face of the tool away from the part.
// Error: no body, nothing to add or cut, the offset fails.
Result<FeatureResult> emboss(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces, const TopoDS_Face& support,
                             const EmbossParams& params);

}  // namespace bendcore::modeling
