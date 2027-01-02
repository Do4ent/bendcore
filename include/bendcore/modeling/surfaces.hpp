#pragma once

// Surface modelling (B4a, docs/modeling/SURFACES.md): surfaces by extrusion, revolution, sweep and loft on
// open and closed contours, a planar surface, a fill (N-sided patch), an offset surface, an extension, a
// knit (sewing, a solid from a closed set) and a thickened surface.
// B4b: trim (mutual and by a tool), replace face, cut with a surface, ruled surface, delete face with a patch
// and the mid surface of a thin-walled part.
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

// ---------------------------------------------------------------------------------------------- B4b

// Which side of a tool surface stays: Positive is the side the normal of the tool faces points to.
enum class SurfaceSide { Positive, Negative, All };

// Trim: the surface bodies that hold `faces` are split by the tool and the parts on the chosen side stay.
// `tools` are faces of the part (surface bodies, solids) or standalone faces (a big plane, a swept sketch).
// `mutual`: `tools` are faces of a second surface body, which is split by the first one in turn
// (`keepTool` is its side). Error: the tool does not cross the surface, a part lies on the tool.
struct TrimParams {
    std::vector<TopoDS_Face> faces;
    std::vector<TopoDS_Face> tools;
    bool mutual = false;
    SurfaceSide keep = SurfaceSide::Positive;
    SurfaceSide keepTool = SurfaceSide::Positive;
    bool extend = false;  // grow the tool faces past the surface first (a plane or a spline continues)
};
Result<FeatureResult> trimSurface(const TopoDS_Shape& target, const TrimParams& p);

// Cut with a surface: the solids (`bodies`; empty: all) that the tool divides lose the material on the side
// of the normal of the tool (`flip`: on the other side). The tool is the whole surface body of each face of
// `tools`; `extend` grows the tool surfaces past the bodies first. `keepSurface`: the tool body stays.
struct CutParams {
    std::vector<TopoDS_Shape> bodies;
    std::vector<TopoDS_Face> tools;
    bool flip = false;
    bool extend = false;
    bool keepSurface = true;
};
Result<FeatureResult> cutWithSurface(const TopoDS_Shape& target, const CutParams& p);

// The faces of a replace-face or mid-surface operation that make it fail ("faces: <names>" of the message).
struct FaceReport {
    std::vector<TopoDS_Face> faces;
};
// Replace face: the faces `faces` of solids are replaced by the surface bodies of `tools` (the surface is
// extended past the body, the body is divided by it, the part beyond is removed; a surface above a planar face
// adds the material up to it). The kept side is the side the inside of the body (against the normal of the
// replaced face) is on. `keepSurface`: the surface body stays. Error: the surface overlaps no part of a face
// (report->faces holds those faces) or does not reach through the body.
Result<FeatureResult> replaceFace(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces,
                                  const std::vector<TopoDS_Face>& tools, bool keepSurface, FaceReport* report = nullptr);

// Ruled surface on edges: a strip of `length` from every edge in the direction D = cos(a) * W + sin(a) * N,
// where W is the tangent of the supporting face perpendicular to the edge and away from the face, N its normal
// (Tangent: a = 0, Normal: a = 90 degrees, Angle: `angle`). `flip` reverses D. The supporting face of an edge is
// the one in `supports` that holds it, else the only face of the part that holds it.
enum class RuledType { Tangent, Normal, Angle };
struct RuledParams {
    RuledType type = RuledType::Normal;
    double length = 10.0;
    double angle = 0.0;  // rad, from the tangent plane towards the normal (RuledType::Angle)
    bool flip = false;
    std::vector<TopoDS_Face> supports;
};
Result<FeatureResult> ruledSurface(const TopoDS_Shape& target, const std::vector<TopoDS_Edge>& edges, const RuledParams& p);

// Delete face: the faces are removed from their solid or surface body. Patch: every hole is closed by a
// planar face (a planar loop with G0) or by a fill with the continuity to the faces around it, and a closed
// shell of a solid becomes a solid again. Open: the hole stays (a solid becomes a surface body).
enum class PatchMode { Patch, Open };
Result<FeatureResult> deleteFace(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces, PatchMode mode,
                                 BoundaryContinuity continuity = BoundaryContinuity::G0);

// Mid surface of thin walls. A pair is two faces of one solid that are parallel offsets of each other
// (planes, coaxial cylinders and cones, concentric spheres and tori) with material between them.
struct MidPair {
    TopoDS_Face first, second;
    double thickness = 0.0;  // distance between the faces, mm
};
// Automatic search over the solids `bodies` (empty: all solids): pairs whose thickness is at most `threshold`
// (a face is in one pair, the thinnest first).
Result<std::vector<MidPair>> findMidSurfacePairs(const TopoDS_Shape& target, const std::vector<TopoDS_Shape>& bodies,
                                                 double threshold);
// Mid surfaces of the given pairs (thickness is computed here): the part of the surface half way between the
// faces where both overlap, as new surface bodies; the solids stay. Error: a pair that is no offset pair or
// does not overlap (report->faces holds its faces).
Result<FeatureResult> midSurface(const TopoDS_Shape& target, const std::vector<std::pair<TopoDS_Face, TopoDS_Face>>& pairs,
                                 FaceReport* report = nullptr);

}  // namespace bendcore::modeling
