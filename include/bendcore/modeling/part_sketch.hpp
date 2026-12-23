#pragma once

// Data of the sketch and datum nodes of the part document (docs/modeling/PART_DOCUMENT.md,
// section "Эскиз"). A sketch node stores points, curves and PlaneGCS constraints whose
// numbers are expressions (bendcore::formula); at rebuild the document evaluates them, the
// sketch is solved with PlaneGCS (BoundSketch), turned into a SketchProfile and the selected
// regions become a NamedShape whose elements are named after the sketch entities.

#include <bendcore/modeling/naming.hpp>
#include <bendcore/modeling/sketch_profile.hpp>

#include <gp_Ax1.hxx>
#include <gp_Ax3.hxx>
#include <gp_Pnt.hxx>
#include <gp_Pln.hxx>

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bendcore::modeling {

// Sketch point: initial position (expressions, mm). A fixed point is pinned at that position,
// so its coordinates act as dimensions; a free point only starts the solver there.
struct SketchPointDef {
    std::string x = "0";
    std::string y = "0";
    bool fixed = false;
};

enum class SketchGeometryType {
    Line, Circle, Arc, Ellipse, EllipticalArc, BSpline,
    // Sketch level 2 (docs/modeling/SKETCH.md, "Эскиз уровня 2"):
    InterpolatedSpline,  // spline through points (Geom2dAPI_Interpolate)
    Conic,               // rational quadratic: start, control (apex of the end tangents), end; rho
    Parabola,            // quadratic Bezier (parabola arc): start, control, end
    BlockInstance,       // instance of a sketch block (group with its own frame)
    Derived,             // curves derived from the model: silhouette, section, offset of face edges
    // Sketch text (docs/modeling/TEXT_WRAP.md): the outlines of the glyphs of a TrueType font.
    Text,
};

const char* toString(SketchGeometryType type) noexcept;
std::optional<SketchGeometryType> sketchGeometryTypeFromString(std::string_view text) noexcept;

// Sketch curve; its entity id is its index in SketchData::geometry plus one.
//   Line:          start -> end (point indices)
//   Circle:        center (point index), radius (expression: initial radius)
//   Arc:           center, start, end (point indices), counterClockwise; native PlaneGCS arc
//   Ellipse:       center, focus (point indices; the focus gives the major axis direction),
//                  radius (expression: initial minor radius)
//   EllipticalArc: center, focus, radius (minor), start, end, counterClockwise
//   BSpline:       poles (point indices), degree, knots (distinct, increasing), multiplicities,
//                  weights (empty: non-rational), periodic; a non-periodic spline is clamped
//                  (end multiplicities degree + 1), its ends are the first and last poles
// construction: auxiliary geometry, never part of the profile.
// projection >= 0: the curve is the projection of model edge #projection of the sketch's
// "projected" reference slot; its points are pinned at the projection (a projected line is
// oriented so that its start has the smaller x, then the smaller y; arcs and elliptical arcs run
// counter-clockwise; an ellipse's focus is on its major axis; a spline's poles, knots, weights
// and degree are those of the projection, whose number of poles must stay the same).
// Tangent of an interpolated spline at its through point `index` (position in `poles`): direction
// at `angle` degrees to the sketch X axis, derivative magnitude `weight` (1: chord-length speed).
struct SketchTangentDef {
    int index = 0;
    std::string angle = "0";
    std::string weight = "1";
};

// Entity and point numbers of block instances and derived curves: the k-th curve (0-based) of the
// group defined by geometry g (0-based) is entity (g + 1)·kSketchGroupBase + k + 1, its j-th point
// (0-based, in creation order) is point (g + 1)·kSketchGroupBase + j. Constraints may reference them.
inline constexpr int kSketchGroupBase = 1000000;

//   InterpolatedSpline: poles = through points (point indices, >= 2), tangents; open (not periodic)
//   Conic:          start, control, end (point indices), rho (expression, 0 < rho < 1; weight of
//                   the control pole rho / (1 - rho): < 0.5 ellipse, 0.5 parabola, > 0.5 hyperbola)
//   Parabola:       start, control, end
//   BlockInstance:  block (index into SketchData::blocks), center = origin point (point index),
//                   angle (expression, degrees), scale (expression, > 0); its curves are rigid
//   Derived:        derive = "silhouette" | "section" | "offset"; sources = indices into the
//                   sketch's "derived" face references; distance (expression, offset only)
//   Text:           text (UTF-8, '\n' = line break), font (name of a registered font, empty: the default),
//                   height (expression: height of the capital letters, mm), angle (rotation, degrees),
//                   slant (italic shear, degrees), spacing (factor of the advances), alignH
//                   ("left" | "center" | "right"), alignV ("bottom" | "middle" | "top"); center = the
//                   anchor point (any point, also constrained or dimensioned); base >= 1: entity id of a curve
//                   of the sketch that the text follows (the anchor is then not used), offset = position
//                   along it, mm (see TextSpec). The glyph curves are computed after the solve; they are
//                   the group curves (g + 1)·kSketchGroupBase + k + 1 and cannot be constrained.
struct SketchGeometryDef {
    SketchGeometryType type = SketchGeometryType::Line;
    int start = -1;
    int end = -1;
    int center = -1;
    int focus = -1;
    std::string radius = "1";
    bool counterClockwise = true;
    bool construction = false;
    int projection = -1;
    std::vector<int> poles;
    int degree = 3;
    std::vector<double> knots;
    std::vector<int> multiplicities;
    std::vector<double> weights;
    bool periodic = false;
    // Sketch level 2
    int control = -1;
    std::string rho = "0.5";
    std::vector<SketchTangentDef> tangents;
    int block = -1;
    std::string angle = "0";
    std::string scale = "1";
    std::string derive;
    std::vector<int> sources;
    std::string distance = "0";
    // Text
    std::string text;
    std::string font;
    std::string height = "5";
    std::string slant = "0";
    std::string spacing = "1";
    std::string offset = "0";
    std::string alignH = "left";
    std::string alignV = "bottom";
    int base = -1;
};

enum class SketchConstraintType {
    Coincident,     // points a, b
    Horizontal,     // points a, b
    Vertical,       // points a, b
    Distance,       // points a, b; value mm
    Radius,         // circle/arc entity a; value mm
    Parallel,       // line entities a, b
    Perpendicular,  // line entities a, b
    EqualLength,    // line entities a, b
    Angle,          // line entities a, b; value degrees
    PointOnLine,    // point a, line entity b
    PointOnCircle,  // point a, circle/arc entity b
    EqualRadius,    // circle/arc entities a, b
    Symmetric,      // points a, b about line entity c
    Tangent,        // curve entities a, b (at their shared end point when they have one)
    Equal,          // entities a, b: lines (length), circles/arcs (radius), ellipses (radii)
    Concentric,     // circle/arc/ellipse entities a, b
    Midpoint,       // point a, line/arc entity b
    PointOn,        // point a, line/circle/arc/ellipse entity b
    Fix,            // point a (pinned where it is at the start of the solve)
    DistanceX,      // points a, b; b.x - a.x = value mm (signed)
    DistanceY,      // points a, b; b.y - a.y = value mm (signed)
    PointCurveDistance,  // point a, line/circle/arc entity b; value mm
    Diameter,       // circle/arc entity a; value mm
    ArcLength,      // arc entity a; value mm
    MajorRadius,    // ellipse/elliptical arc entity a; value mm
    MinorRadius,    // ellipse/elliptical arc entity a; value mm
    SymmetricPoint, // points a, b about point c
    Rotation,       // point b = point a rotated about point c by value degrees
    OffsetDistance, // entity a is the offset of entity b (both lines, or circles/arcs) by value mm;
                    // c >= 1: by the value of OffsetDistance constraint c (an earlier one; value
                    // unused) — the offset of a chain has one dimension
    EqualMinorRadius,  // ellipse/elliptical arc entities a, b: equal minor radii
    // Sketch level 2
    Collinear,          // line entities a, b
    CurveLength,        // line/arc/elliptical arc/open spline entity a; value mm
    AxisAngle,          // line entity a; b: axis (0 or -1: X, 1: Y); value degrees
    QuadrantDistance,   // point a, circle/arc entity b, quadrant c (0 +X, 1 +Y, 2 -X, 3 -Y); value mm
    EqualCurvature,     // curve entities a, b with a shared end
    CurvatureContinuous,// curve entities a, b with a shared end: tangent + equal curvature (G2)
};

const char* toString(SketchConstraintType type) noexcept;
std::optional<SketchConstraintType> sketchConstraintTypeFromString(std::string_view text) noexcept;

// Operands: point indices (0-based) or entity ids (1-based), as listed above.
// driven = true: a reference (driven) dimension — not used by the solver, its measured value is
// reported in SketchResult::constraintValues (only for dimensions: Distance, DistanceX/Y,
// PointCurveDistance, Radius, Diameter, Angle, ArcLength, MajorRadius, MinorRadius).
struct SketchConstraintDef {
    SketchConstraintType type = SketchConstraintType::Coincident;
    int a = -1;
    int b = -1;
    int c = -1;
    std::string value = "0";
    bool driven = false;
};

// Sketch block: a group of curves in its own frame (origin at local (0, 0)); instances place it.
struct SketchBlockDef {
    std::string name;
    std::vector<SketchPointDef> points;        // local coordinates (expressions)
    std::vector<SketchGeometryDef> geometry;   // Line, Circle, Arc, Ellipse, EllipticalArc, BSpline
};

struct SketchData {
    std::vector<SketchBlockDef> blocks;
    std::vector<SketchPointDef> points;
    std::vector<SketchGeometryDef> geometry;
    std::vector<SketchConstraintDef> constraints;
    // Profile regions to use. Empty: the material regions (outer contours and islands).
    // Otherwise each entry selects the region whose outer loop contains that entity (when two
    // regions qualify — an edge shared by adjacent regions — the smaller one).
    std::vector<SketchEntityId> regions;
};

// Pinned state of a projected curve: positions of its data points, radius (circle radius or
// ellipse minor radius) and, for a spline, the knots, weights and degree of the projection.
// InvalidInput when the projection is not of the definition's type (or has another number of
// spline poles).
struct ProjectedPins {
    std::vector<std::pair<int, Point2>> points;
    std::optional<double> radius;
    std::optional<BSpline2d> spline;
};
// `where` prefixes the error messages ("sketch entity N").
Result<ProjectedPins> projectedPins(const SketchGeometryDef& def, const Curve2d& projection, const std::string& where);

// Geometry definition of a new curve projected from reference `referenceIndex`: the type of the
// projection, its points appended to `data` (positions of the projection; pinned at rebuild).
SketchGeometryDef projectedDefinition(SketchData& data, const Curve2d& projection, int referenceIndex,
                                      bool construction);

// Expressions of a sketch in evaluation order: points (x, y), geometry (radius), constraints
// (value), then the level-2 extras: per geometry — Conic rho; InterpolatedSpline tangents (angle,
// weight); BlockInstance angle, scale; Derived distance; Text height, angle, slant, spacing, offset; per block — points (x, y), geometry
// (radius). The document evaluates them; the sketch feature receives the values in this order.
std::vector<const std::string*> sketchExpressions(const SketchData& data);

// True when the sketch uses level-2 content (types, constraints or blocks unknown to format v6).
bool usesSketchLevel2(const SketchData& data);

// Convenience builder for code and tests.
class SketchBuilder {
public:
    int point(std::string x, std::string y, bool fixed = false);
    SketchEntityId line(int start, int end, bool construction = false);
    SketchEntityId circle(int center, std::string radius, bool construction = false);
    SketchEntityId arc(int center, int start, int end, bool counterClockwise = true, bool construction = false);
    SketchEntityId ellipse(int center, int focus, std::string minorRadius, bool construction = false);
    SketchEntityId ellipticalArc(int center, int focus, std::string minorRadius, int start, int end,
                                 bool counterClockwise = true, bool construction = false);
    SketchEntityId bspline(std::vector<int> poles, int degree, std::vector<double> knots,
                           std::vector<int> multiplicities, std::vector<double> weights = {},
                           bool periodic = false, bool construction = false);
    SketchEntityId projected(SketchGeometryType type, int referenceIndex, bool construction = true);
    // Sketch level 2.
    SketchEntityId interpolated(std::vector<int> through, std::vector<SketchTangentDef> tangents = {},
                                bool construction = false);
    SketchEntityId conic(int start, int control, int end, std::string rho, bool construction = false);
    SketchEntityId parabola(int start, int control, int end, bool construction = false);
    int block(SketchBlockDef def);
    SketchEntityId blockInstance(int block, int origin, std::string angle = "0", std::string scale = "1");
    SketchEntityId derived(std::string mode, std::vector<int> sources, std::string distance = "0",
                           bool construction = true);
    // Text at the anchor point `anchor` (a data point), the height of the capitals as an expression.
    SketchEntityId text(int anchor, std::string text, std::string height, bool construction = false);
    int constrain(SketchConstraintType type, int a, int b, std::string value = "0", int c = -1);
    // Reference (driven) dimension: measured after the solve, does not drive the sketch.
    int reference(SketchConstraintType type, int a, int b = -1, int c = -1);

    // Axis-aligned rectangle with the fixed corner (x, y) and dimensions w, h driven by
    // Distance constraints (expressions). Entities: bottom, right, top, left.
    std::vector<SketchEntityId> rectangle(std::string x, std::string y, std::string w, std::string h);
    // Circle with a fixed centre and a Radius constraint.
    SketchEntityId fixedCircle(std::string cx, std::string cy, std::string r);
    // Closed polyline through fixed points (each point is a dimension).
    std::vector<SketchEntityId> fixedPolygon(const std::vector<std::pair<std::string, std::string>>& corners);

    SketchData& data() noexcept { return data_; }
    SketchData build() const { return data_; }

private:
    SketchData data_;
};

// Result of a sketch node.
struct SketchResult {
    explicit SketchResult(const SketchPlacement& p) : placement(p) {}

    SketchPlacement placement;
    std::vector<SketchCurve> curves;   // solved curves, construction ones included
    std::vector<Point2> points;        // solved point positions, by point index
    std::vector<std::size_t> standalonePoints;  // points used by no curve (hole centres)
    std::shared_ptr<const SketchProfile> profile;  // null when there are no profile curves
    std::vector<std::size_t> regions;  // selected regions of the profile
    // Faces of the selected regions (a face or a compound of faces) with names
    // "<sketch>:R<id>" (region, smallest entity of its outer loop), "<sketch>:E<id>" (edge of
    // entity id), "<sketch>:V<id>|<id>" (vertex shared by entities). Null without regions.
    std::shared_ptr<const NamedShape> faces;
    int dof = 0;
    std::string solverStatus;  // sketch2d status
    std::string definition;    // "fully-defined" | "under-defined" | "over-defined"
    std::vector<int> redundant;            // constraint numbers (1-based, SketchData order)
    std::vector<int> partiallyRedundant;
    std::vector<bool> pointDefined;        // by point index: fully determined by constraints
    std::vector<bool> entityDefined;       // by entity index (id - 1)
    std::vector<double> constraintValues;  // by constraint: dimension value (driven: measured)
};

// Result of a datum node: DatumPlane (plane), DatumAxis (axis), DatumPoint (point) or DatumCsys
// (csys; also its XY plane as `plane`, its Z axis as `axis` and its origin as `point`, so a
// coordinate system serves every link that takes a plane, an axis or a point).
struct DatumResult {
    std::optional<gp_Pln> plane;
    std::optional<gp_Ax1> axis;
    std::optional<gp_Pnt> point;
    std::optional<gp_Ax3> csys;
};

// The sketch data as the JSON object of a sketch node (docs/modeling/PART_DOCUMENT.md), for documents that
// hold a sketch outside a part (the layout sketch of an assembly).
std::string sketchDataToJson(const SketchData& data);
Result<SketchData> sketchDataFromJson(std::string_view text);

}  // namespace bendcore::modeling
