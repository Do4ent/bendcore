#pragma once

// Surface modelling (B4a, docs/modeling/SURFACES.md): surfaces by extrusion, revolution, sweep and loft on
// open and closed contours, a planar surface, a fill (N-sided patch), an offset surface, an extension, a
// knit (sewing, a solid from a closed set) and a thickened surface.
//
// Every operation takes the shape of the part (`target`: solids and surface bodies) and returns the new
// state of the whole part in FeatureResult::shape (the compound of the bodies that stay and the new ones),
// the new surface bodies in FeatureResult::tool, the history of the elements of the input and the names
// the operation gives itself in FeatureResult::roles.

#include <bendcore/kernel/result.hpp>
#include <bendcore/modeling/boundary.hpp>
#include <bendcore/modeling/features.hpp>

#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_Ax1.hxx>
#include <gp_Ax3.hxx>
#include <gp_Pln.hxx>

#include <optional>
#include <string>
#include <vector>

namespace bendcore::modeling {

// The solids and the free shells / faces of a shape (a compound is entered).
struct PartBodies {
    std::vector<TopoDS_Shape> solids;
    std::vector<TopoDS_Shape> surfaces;
};
PartBodies partBodiesOf(const TopoDS_Shape& shape);

// Contour of a surface profile: the wires of a sketch (open or closed) and, for a closed profile, its
// planar face (outer contour first, holes next).
struct SurfaceContour {
    std::vector<TopoDS_Wire> wires;
    TopoDS_Face face;  // null: an open contour
    gp_Ax3 placement;
    bool closed() const { return !face.IsNull(); }
};
// The contour of a profile face (a closed contour).
SurfaceContour contourOfProfile(const Profile& profile);

// Edges of the shape that exactly one face uses (degenerated edges and seams are not free).
std::vector<TopoDS_Edge> freeEdgesOf(const TopoDS_Shape& shape);

struct SurfaceExtrudeParams {
    ExtentType extent = ExtentType::Blind;  // Blind, Symmetric or TwoSided
    double distance = 10.0;
    double distance2 = 0.0;
    bool reversed = false;
    double startOffset = 0.0;
    bool caps = false;  // closed contour: close the ends with planar faces (a closed shell)
};
Result<FeatureResult> extrudeSurface(const SurfaceContour& contour, const TopoDS_Shape& target, const SurfaceExtrudeParams& p);

struct SurfaceRevolveParams {
    gp_Ax1 axis;
    RevolveExtent extent = RevolveExtent::Angle;
    double angle = 0.0;   // rad
    double angle2 = 0.0;  // rad (TwoSided)
    bool reversed = false;
    bool caps = false;
};
Result<FeatureResult> revolveSurface(const SurfaceContour& contour, const TopoDS_Shape& target, const SurfaceRevolveParams& p);

Result<FeatureResult> sweepSurface(const SurfaceContour& contour, const TopoDS_Wire& path, const TopoDS_Shape& target,
                                   const SweepParams& p, bool caps);

// The sections need the same number of contours; LoftParams: ruled and closed are used, the level-2
// inputs (guides, centre line, conditions, synchronisation) are Unsupported.
Result<FeatureResult> loftSurface(const std::vector<SurfaceContour>& sections, const TopoDS_Shape& target,
                                  const LoftParams& p, bool caps);

// Planar surfaces: one face for each group of wires (outer contour first, holes next), in the plane `plane`
// (nullopt: the plane of the contour) by BRepBuilderAPI_MakeFace(plane, wire). Holes must lie inside.
Result<FeatureResult> planarSurface(const TopoDS_Shape& target, const std::vector<std::vector<TopoDS_Wire>>& contours,
                                    const std::optional<gp_Pln>& plane);

// Fill: an N-sided patch on the closed chain `edges` with the condition `continuity` to the faces `supports`
// (one per edge, null for G0) and optional constraint curves inside.
struct FillEdge {
    TopoDS_Shape edge;
    BoundaryContinuity continuity = BoundaryContinuity::G0;
    TopoDS_Face support;
};
Result<FeatureResult> fillSurface(const TopoDS_Shape& target, const std::vector<FillEdge>& edges,
                                  const std::vector<TopoDS_Shape>& constraints);

// Offset of the faces `faces` by `distance` along their normal (negative: against it). The source stays.
Result<FeatureResult> offsetSurface(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces, double distance);

enum class ExtendMode { SameSurface, Linear };
// Extension of the faces that own the free `edges` by `distance` past them. SameSurface continues the
// surface (analytic surfaces keep their type), Linear continues it along its tangent
// (GeomLib::ExtendSurfByLength with C1). Error: an edge that is not a boundary of the parameter domain
// of its face or is not free.
Result<FeatureResult> extendSurface(const TopoDS_Shape& target, const std::vector<TopoDS_Edge>& edges, double distance,
                                    ExtendMode mode);

// Knit: sews the surface bodies holding `faces` into one body (shells). `makeSolid`: the closed shell
// becomes a solid (Boss, NewBody). Failure: the message lists the free edges ("free edges: <n>: <names>")
// through `freeEdges` of the error report (the original edges of the input that stay free).
struct KnitReport {
    std::vector<TopoDS_Edge> freeEdges;  // edges of the input faces that stay free after sewing
};
Result<FeatureResult> knitSurface(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces, double tolerance,
                                  bool makeSolid, FeatureMode mode, KnitReport* report = nullptr);

// Solid between the faces and their offset by `offset` along the face normal (negative: against it): the
// two skins and ruled walls along the free edges (the relief of an embossed text). The faces are not in a
// part: used by Emboss. Error: the offset fails (the offset exceeds the radius of curvature).
Result<TopoDS_Shape> thickenFacesToSolid(const std::vector<TopoDS_Face>& faces, double offset);

enum class ThickenSide { Outside, Inside, Both };
// Thickened surface: the bodies holding `faces` become a solid of thickness `thickness` (Both: on each side).
Result<FeatureResult> thickenSurface(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces, double thickness,
                                     ThickenSide side, FeatureMode mode);

}  // namespace bendcore::modeling
