#pragma once

// Injection moulds (PART_LEVEL2_PLAN D1, docs/modeling/MOLDS.md): shrinkage, the parting line of a pull
// direction, the parting surface with shut-off patches, the split of a blank into the die (matrix) and the
// punch with core signs and side signs, and the check before the split (draft and undercuts of B6).
//
// Conventions. `pull` is the direction in which the matrix (the half on the +pull side) is lifted off; the
// punch is the half on the -pull side. A face looks along the pull direction when n . pull > 0 (n: the
// outward normal of the material); a vertical face has n . pull = 0.

#include <bendcore/modeling/features.hpp>
#include <bendcore/modeling/geometry_analysis.hpp>

#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace bendcore::modeling {

// ---------------------------------------------------------------------------------------- shrinkage

// Shrinkage of the plastic in percent: the cavity is made larger by it, so the factor of a size is
// 1 + s / 100 (a volume grows by (1 + sx / 100)(1 + sy / 100)(1 + sz / 100)). perAxis = false: `all` for
// every axis.
struct MoldShrink {
    bool perAxis = false;
    double all = 0.0;
    double x = 0.0, y = 0.0, z = 0.0;
};
inline constexpr double kMaxMoldShrinkPercent = 50.0;
// Factors along X, Y, Z. InvalidInput: a percentage that is not finite or outside [-50, 50].
Result<std::array<double, 3>> shrinkFactors(const MoldShrink& shrink);
// The solids of the part scaled about `center` (A6 scaleBodies: a uniform shrinkage is a similarity, analytic
// surfaces stay analytic; different axes are an affine map). InvalidInput: no solid, surface bodies in the part
// (shrink the part before the surfaces are made), zero shrinkage.
Result<FeatureResult> moldScale(const TopoDS_Shape& part, const MoldShrink& shrink, const gp_Pnt& center);

// ------------------------------------------------------------------------------------- parting line

// Which edges between a vertical face and a face that looks along / against the pull direction belong to the
// line: both (a vertical wall has a line at each end), only the lower (-pull) end, only the upper end, none
// (only true changes of the sign).
enum class PartingVertical { Both, Lower, Upper, None };
const char* toString(PartingVertical v) noexcept;

struct PartingLineParams {
    gp_Dir pull{0.0, 0.0, 1.0};
    double verticalToleranceDeg = 0.01;  // |draft| up to this counts as vertical
    PartingVertical vertical = PartingVertical::Both;
    std::vector<TopoDS_Edge> include;  // edges of the part added by hand
    std::vector<TopoDS_Edge> exclude;  // edges of the part taken out by hand
};

struct PartingLineResult {
    std::vector<TopoDS_Edge> automatic;  // the silhouette found by the rule below
    std::vector<TopoDS_Edge> edges;      // after the manual edits: the line
    // Faces whose normal changes the sign inside the face (a sphere, a cylinder across the pull direction):
    // the silhouette crosses them, no edge of theirs is taken. Split such a face by a curve first.
    std::vector<TopoDS_Face> straddling;
};

// Silhouette of the solids for the direction: an edge between two faces whose normals (n . pull) have
// opposite signs, and the edges between a vertical face and a face of one sign (PartingVertical). The signs
// come from the draft analysis B6 (min and max of the angle of a face). Manual edits: `exclude` is applied
// after `include`. InvalidInput: no solid, an edge that is not an edge of the part, no edge left.
Result<PartingLineResult> findPartingLine(const TopoDS_Shape& part, const PartingLineParams& params);

// ---------------------------------------------------------------------------------- parting surface

struct PartingSurfaceParams {
    gp_Dir pull{0.0, 0.0, 1.0};
    double width = 10.0;    // mm, how far the surface goes out from the line (measured in its plane)
    bool shutoff = true;    // patch the loops inside the outer ones (through holes)
    std::vector<TopoDS_Edge> shutoffEdges;  // extra closed loops (edges of the part) patched by hand
};

// Components of an edge set: closed loops assembled from the edges (ShapeAnalysis_FreeBounds).
struct PartingLoop {
    TopoDS_Wire wire;
    double level = 0.0;  // coordinate along the pull direction, mm
    int depth = 0;       // number of loops of the same level that enclose this one (in projection)
};
// Loops of the edges. InvalidInput: an open chain, a loop that is not planar or not perpendicular to `pull`.
Result<std::vector<PartingLoop>> partingLoops(const std::vector<TopoDS_Edge>& edges, const gp_Dir& pull);

// Parting surface: for every outer loop a ring from the line outwards by `width` (a ruled surface between the
// loop and its offset curve with intersection joins, lying in the plane of the loop), for every loop inside
// another (a through hole) a planar patch that closes it. Roles: Strip<i> (rings) and Patch<i>. New surface
// bodies are added to the part (FeatureResult::tool). Error: width <= 0, the line has no outer loop.
Result<FeatureResult> partingSurface(const TopoDS_Shape& target, const std::vector<TopoDS_Edge>& line,
                                     const PartingSurfaceParams& params);

// -------------------------------------------------------------------------------------- mould split

// A sign: the faces of the part and the direction in which they are extended through the blank.
struct MoldSign {
    std::vector<TopoDS_Face> faces;
    gp_Dir direction{0.0, 0.0, 1.0};
};

struct MoldSplitParams {
    gp_Dir pull{0.0, 0.0, 1.0};
    // Margins of the blank around the bounding box of the part, in the frame of the pull direction: across it
    // (marginX, marginY) and along it (marginZ, both ends), mm. All > 0.
    double marginX = 5.0, marginY = 5.0, marginZ = 5.0;
    // Faces of the parting surface (empty: every surface body of the part).
    std::vector<TopoDS_Face> parting;
    // The parting plane is grown to cover the blank (true) or the surface is used as it is (it must then reach
    // the walls of the blank: its width is at least the distance to them).
    bool extend = true;
    std::vector<MoldSign> signs;      // core signs and side signs, taken out of the matrix and the punch
    bool keepDetail = false;          // the part stays as a body next to the matrix and the punch
    bool keepSurface = false;         // the parting surface stays
    bool checkUndercuts = true;       // warn about undercuts and faces without draft
    double draftThresholdDeg = 1.0;   // required draft for that warning
};

struct MoldSplitInfo {
    double blankVolume = 0.0;
    double matrixVolume = 0.0;
    double punchVolume = 0.0;
    double detailVolume = 0.0;
    double signVolume = 0.0;
    int matrixSolids = 0, punchSolids = 0, signSolids = 0;
    double partingLevel = 0.0;  // along the pull direction from the centre of the part, mm
};

// Splits the blank (a box around the solids of the part) by the parting surface and subtracts the part:
// the matrix (+pull side), the punch (-pull side) and the signs replace the solids of the part (they stay
// with keepDetail). Volume balance: blank = matrix + punch + part + signs, checked here. The parting surface must
// be planar and perpendicular to the pull direction (one level), as partingSurface builds it. Warnings:
// undercuts that no sign covers, faces below the draft threshold.
// Error: no solid or no surface, margins <= 0, a surface that is not such a plane, a surface that does not
// cross the part or divide the blank (widen it or extend), pieces on the parting plane, a sign without volume.
Result<FeatureResult> moldSplit(const TopoDS_Shape& target, const MoldSplitParams& params, MoldSplitInfo* info = nullptr);

// ------------------------------------------------------------------------------------------- check

struct MoldCheckParams {
    gp_Dir pull{0.0, 0.0, 1.0};
    double thresholdDeg = 1.0;
    double verticalToleranceDeg = 0.01;
    bool bothSides = true;  // a mould of two halves; false: one tool pulled along `pull`
    bool undercuts = true;
};

struct MoldCheckFace {
    std::uint32_t index = 0;  // face index in the topology of the solids of the part
    TopoDS_Face face;
    double minAngle = 0.0, maxAngle = 0.0;  // degrees
    double area = 0.0;                      // mm^2
    double blockedRatio = 0.0;              // undercut list: share of the area that is blocked
    double blockDistance = 0.0;
};

struct MoldCheckResult {
    // Faces whose draft is below the threshold: vertical (|angle| <= tolerance) and 0 < |angle| < threshold.
    std::vector<MoldCheckFace> lowDraft;
    std::vector<MoldCheckFace> undercuts;
    double lowDraftArea = 0.0, undercutArea = 0.0;
    bool clean() const noexcept { return lowDraft.empty() && undercuts.empty(); }
};

// Draft (B6 analyzeDraft) and undercut analyses (B6 analyzeUndercut) of the solids of the part.
Result<MoldCheckResult> checkMold(const TopoDS_Shape& part, const MoldCheckParams& params);

}  // namespace bendcore::modeling
