#pragma once

// Geometry analysis of a part (PART_LEVEL2_PLAN, B6; docs/modeling/ANALYSIS_LEVEL2.md): draft, wall
// thickness, curvature maps and combs, geometry check, comparison of two bodies and undercuts.
//
// An analysis is not an operation of the tree: it reads a shape, changes nothing and is computed on
// request. Maps are values at the vertices of a tessellation (AnalysisMesh) that the caller draws as
// an overlay; the colour scale is the business of the viewer. Vertex values that are not defined
// (no ray hit, a pole of a surface, a face outside the selection) are NaN.
//
// Conventions. Normals point out of the material. Angles are degrees, lengths mm, curvatures 1/mm.
// The mean curvature is (k1 + k2) / 2 with the sign of a convex surface positive: a sphere of radius R
// has the Gaussian curvature 1/R^2 and the mean curvature 1/R, a cylinder 0 and 1/(2R), a plane 0.

#include <bendcore/kernel/result.hpp>
#include <bendcore/kernel/shape.hpp>
#include <bendcore/kernel/tessellation.hpp>

#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>

#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace bendcore::modeling::analysis {

using Vec3 = kernel::Point3;

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

// ------------------------------------------------------------------------------------ mesh

// Deflections of the tessellation the maps are drawn on (the same meaning as kernel::tessellate).
struct MeshParams {
    double linearDeflection = 0.1;  // mm
    double angularDeflection = 0.5;  // radians
    // A map evaluates the surface or casts a ray at every vertex: more vertices than this is refused
    // with InvalidInput (coarsen the deflections or select faces).
    std::size_t maxVertices = 200000;
};

// Tessellation of the shape with the face and the surface parameters of every vertex.
struct AnalysisMesh {
    kernel::Mesh mesh;                       // positions, normals (float), indices, faceSpans
    std::vector<std::uint32_t> vertexFace;   // TopologyIndex face of every vertex
    std::vector<std::array<double, 2>> uv;   // surface parameters of every vertex (NaN: not known)
    std::vector<double> exact;               // xyz of every vertex in double precision (the mesh keeps floats)
    std::size_t vertexCount() const noexcept { return mesh.positions.size() / 3; }
    Vec3 position(std::size_t i) const {
        if (exact.size() == mesh.positions.size()) return {exact[3 * i], exact[3 * i + 1], exact[3 * i + 2]};
        return {mesh.positions[3 * i], mesh.positions[3 * i + 1], mesh.positions[3 * i + 2]};
    }
};

kernel::Result<AnalysisMesh> buildAnalysisMesh(const TopoDS_Shape& shape, const MeshParams& params = {});

// ------------------------------------------------------------------------------ directions

// "+X", "-Y", "Z" (sign optional): unit vector of a base axis. InvalidInput for another text.
kernel::Result<Vec3> axisDirection(const std::string& text);
// Direction defined by a face: the outward normal of a plane, the axis of a cylinder, cone, torus
// or surface of revolution. Unsupported for a free-form surface.
kernel::Result<Vec3> directionOfFace(const TopoDS_Face& face);
// A line: its direction; a circle or an ellipse: the normal of its plane. Unsupported otherwise.
kernel::Result<Vec3> directionOfEdge(const TopoDS_Edge& edge);
// Normalised direction; InvalidInput for a zero or non-finite vector.
kernel::Result<Vec3> normalized(const Vec3& v);

// ------------------------------------------------------------------------------------ draft

enum class DraftClass : std::uint8_t {
    Positive = 0,      // the face releases along the pull direction: angle >= threshold
    Insufficient = 1,  // 0 < |angle| < threshold: it does, but not enough
    Negative = 2,      // angle <= -threshold: the face holds the part (needs the other half of the mould)
    Vertical = 3,      // |angle| <= vertical tolerance
    Straddle = 4,      // a face whose vertices fall into several classes
};
const char* toString(DraftClass cls) noexcept;

struct DraftParams {
    Vec3 pull{0.0, 0.0, 1.0};
    double thresholdDeg = 3.0;           // required draft
    double verticalToleranceDeg = 0.01;  // up to this the face counts as vertical
    MeshParams mesh;
};

struct DraftFace {
    std::uint32_t face = 0;
    double minAngle = 0.0;  // degrees, the smallest value at the vertices of the face
    double maxAngle = 0.0;
    double area = 0.0;      // mm^2
    DraftClass cls = DraftClass::Vertical;
};

// Draft angle of a surface point with the outward normal n: asin(n . pull), positive when the
// face looks along the pull direction (a tool pulled along it frees the face), 0 for a wall parallel
// to it, -90 for a face looking against it.
struct DraftResult {
    AnalysisMesh mesh;
    std::vector<float> angle;                // degrees per vertex
    std::vector<std::uint8_t> vertexClass;   // DraftClass per vertex
    std::vector<DraftFace> faces;            // every face of the shape
    std::array<std::size_t, 5> faceCount{};  // by DraftClass
    std::array<double, 5> area{};            // mm^2 by DraftClass
};

DraftClass classifyDraft(double angleDeg, double thresholdDeg, double verticalToleranceDeg) noexcept;
// Draft angle in degrees of the outward unit normal `normal` for the unit direction `pull`.
double draftAngle(const Vec3& normal, const Vec3& pull) noexcept;

kernel::Result<DraftResult> analyzeDraft(const TopoDS_Shape& shape, const DraftParams& params);

// --------------------------------------------------------------------------------- thickness

struct ThicknessParams {
    double thinBelow = 0.0;    // mm: vertices thinner than this are counted and flagged (0: off)
    double thickAbove = 0.0;   // mm: thicker than this (0: off)
    double maxDistance = 0.0;  // mm: rays longer than this count as no hit (0: unlimited)
    // Faces to analyse (TopologyIndex); empty: all. The vertices of the others get NaN.
    std::vector<std::uint32_t> faces;
    MeshParams mesh;
};

struct ThicknessResult {
    AnalysisMesh mesh;
    std::vector<float> thickness;  // mm per vertex, NaN: no hit or not analysed
    double minThickness = kNaN, maxThickness = kNaN, meanThickness = kNaN;
    Vec3 minPoint{}, maxPoint{};
    std::size_t analysed = 0;  // vertices with a value
    std::size_t thin = 0, thick = 0;
    std::vector<std::uint32_t> thinFaces, thickFaces;  // faces with a thin / thick vertex
};

// The thickness at a vertex is the distance along the inverted outward normal to the first
// surface of the shape: the ray starts a little inside the material and must leave it.
kernel::Result<ThicknessResult> analyzeThickness(const TopoDS_Shape& shape, const ThicknessParams& params);

// -------------------------------------------------------------------------------- curvature

enum class CurvatureKind { Gaussian, Mean };

struct CurvatureParams {
    MeshParams mesh;
};

struct CurvatureResult {
    AnalysisMesh mesh;
    std::vector<float> gaussian;  // 1/mm^2 per vertex, NaN where the curvature is not defined
    std::vector<float> mean;      // 1/mm
    double minGaussian = kNaN, maxGaussian = kNaN, minMean = kNaN, maxMean = kNaN;
};

kernel::Result<CurvatureResult> analyzeCurvature(const TopoDS_Shape& shape, const CurvatureParams& params);

// Gaussian and mean curvature of a face at (u, v), in the convention of this header. NaN where the
// surface has no defined curvature (a pole).
struct SurfaceCurvature {
    double gaussian = kNaN;
    double mean = kNaN;
    double minimum = kNaN;  // principal curvatures, minimum <= maximum
    double maximum = kNaN;
};
SurfaceCurvature surfaceCurvature(const TopoDS_Face& face, double u, double v);

struct CombParams {
    double scale = 1.0;  // length of a hair in mm for the curvature 1/mm (a hair is scale * curvature)
    int density = 50;    // hairs per edge (>= 2)
};

struct CombHair {
    Vec3 base{};       // point of the curve
    Vec3 tip{};        // end of the hair
    double curvature = 0.0;  // 1/mm
    double parameter = 0.0;
};

struct CombEdge {
    std::uint32_t edge = 0;  // TopologyIndex of the edge, or the position in the list for a loose curve
    std::vector<CombHair> hairs;
    double minRadius = kNaN;  // smallest radius of curvature on the edge, mm (inf: a straight edge)
    double maxCurvature = 0.0;
};

struct CombResult {
    std::vector<CombEdge> edges;
    double maxCurvature = 0.0;
};

// Comb of curvature of the edges (the edges of the shape in TopologyIndex order, or those listed in
// `edges`; empty: all of them). A hair points away from the centre of curvature.
kernel::Result<CombResult> curvatureComb(const TopoDS_Shape& shape, const std::vector<std::uint32_t>& edges,
                                         const CombParams& params);
// Curvature of one edge at a parameter (1/mm; 0 for a straight edge).
double edgeCurvature(const TopoDS_Edge& edge, double parameter);

// ------------------------------------------------------------------------------------ check

enum class CheckCategory {
    Invalid,          // BRepCheck_Analyzer
    SmallEdge,
    SmallFace,
    FreeEdge,         // an edge of one face only: a boundary of a shell that is not closed
    Gap,              // two free edges closer than the gap tolerance but not joined
    SelfIntersection  // BOPAlgo_ArgumentAnalyzer
};
const char* toString(CheckCategory category) noexcept;

struct CheckParams {
    double smallEdge = 0.1;       // mm: edges shorter than this
    double smallFaceArea = 0.01;  // mm^2: faces smaller than this
    double gapTolerance = 0.1;    // mm: free edges closer than this form a gap (0: no search)
    bool selfIntersection = true;
};

struct CheckItem {
    CheckCategory category = CheckCategory::Invalid;
    std::string kind;                      // "vertex" | "edge" | "face" | "wire" | "shell" | "solid" | "shape"
    std::vector<std::uint32_t> faces;      // elements to highlight (TopologyIndex)
    std::vector<std::uint32_t> edges;
    std::vector<std::uint32_t> vertices;
    double value = kNaN;                   // length, area or gap width, mm / mm^2
    std::string status;                    // BRepCheck / BOP status name, or empty
    Vec3 point{};                          // where to look
};

struct CheckResult {
    std::vector<CheckItem> items;
    bool valid = true;                  // BRepCheck_Analyzer
    std::size_t freeBoundWires = 0;     // ShapeAnalysis_FreeBounds: closed + open wires of free edges
    std::size_t count(CheckCategory category) const;
};

kernel::Result<CheckResult> checkGeometry(const TopoDS_Shape& shape, const CheckParams& params);

// --------------------------------------------------------------------------------- compare

struct CompareParams {
    int bins = 10;
    bool signedDistance = true;  // the sign needs a solid reference: positive outside it
    bool twoSided = false;       // also the vertices of the reference against the shape
    MeshParams mesh;
};

struct CompareResult {
    AnalysisMesh mesh;
    std::vector<float> deviation;  // mm per vertex of `mesh` (signed when possible)
    double maxDeviation = 0.0;     // maximum of |deviation|
    double meanDeviation = 0.0;    // mean of |deviation|
    double rmsDeviation = 0.0;
    double minSigned = 0.0, maxSigned = 0.0;
    Vec3 maxPoint{};
    bool isSigned = false;
    double reverseMax = kNaN;      // twoSided: the largest distance from a vertex of the reference
    std::vector<std::size_t> histogram;  // |deviation| in `bins` equal intervals from 0 to maxDeviation
};

kernel::Result<CompareResult> compareShapes(const TopoDS_Shape& shape, const TopoDS_Shape& reference,
                                            const CompareParams& params);

// -------------------------------------------------------------------------------- undercut

struct UndercutParams {
    Vec3 pull{0.0, 0.0, 1.0};
    // true: two halves of the mould (a face is freed along the pull direction or against it,
    // whichever side it looks to); false: one tool pulled along the direction only.
    bool bothSides = true;
    double verticalToleranceDeg = 0.01;
    MeshParams mesh;
};

struct UndercutFace {
    std::uint32_t face = 0;
    double blockedRatio = 0.0;  // share of the area of the face that is blocked, 0..1
    double blockDistance = 0.0; // the longest free path to a blocking surface, mm
    Vec3 boxMin{}, boxMax{};    // bounding box of the blocked samples
};

struct UndercutResult {
    AnalysisMesh mesh;
    std::vector<float> blocked;  // 0..1 per vertex: share of the incident triangles that are blocked
    std::vector<UndercutFace> faces;  // only the faces with a blocked part
    double blockedArea = 0.0;    // mm^2
    Vec3 boxMin{}, boxMax{};     // bounding box of every blocked sample
    bool any() const noexcept { return !faces.empty(); }
};

kernel::Result<UndercutResult> analyzeUndercut(const TopoDS_Shape& shape, const UndercutParams& params);

}  // namespace bendcore::modeling::analysis
