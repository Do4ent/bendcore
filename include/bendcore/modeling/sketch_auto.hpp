#pragma once

// Level-2 sketch tools over BoundSketch (docs/modeling/SKETCH.md, "Эскиз уровня 2"):
//   addPolygon       — regular polygon, inscribed or circumscribed about a construction circle;
//   autoConstrain    — applies the constraints that hold in the current geometry
//                      (coincident, horizontal, vertical, parallel, perpendicular, collinear,
//                      equal, concentric, tangent, midpoint, point on curve);
//   autoDimension    — adds driving dimensions until the sketch is fully defined.
// Like the tools of sketch_tools.hpp they change the geometry/constraints of the sketch and do
// not leave it unsolved: every constraint is solved on trial and removed when it conflicts or is
// redundant. Points that must not be touched (hidden poles of splines through points, points of
// blocks and derived curves) are passed in `exclude`.

#include <bendcore/modeling/sketch_tools.hpp>

#include <set>

namespace bendcore::modeling {

enum class PolygonKind {
    Inscribed,      // vertices on the construction circle (radius = circumradius)
    Circumscribed,  // sides tangent to the construction circle (radius = inradius)
};

struct PolygonOptions {
    int sides = 6;                  // 3 .. 256
    Point2 center{0, 0};
    double radius = 1.0;            // > 0
    double rotationDegrees = 0.0;   // inscribed: angle of the first vertex; circumscribed: of the
                                    // normal of the first side (from the centre, to the X axis)
    PolygonKind kind = PolygonKind::Inscribed;
    bool constrain = true;          // point-on/tangent + equal sides; the circle stays a construction curve
};

// Creates the centre point, a construction circle and `sides` lines (v0 v1, v1 v2, ..., v(n-1) v0).
// result.created: the circle first, then the lines in order; result.points: centre, then the vertices.
// With `constrain` the polygon has 4 degrees of freedom (centre, radius, rotation).
Result<SketchEditResult> addPolygon(BoundSketch& sketch, const PolygonOptions& options);

struct AutoConstrainOptions {
    // 0: coordinates tolerance 1e-4 of the sketch size; angles within 0.1 degree.
    double distanceTolerance = 0.0;
    double angleToleranceDegrees = 0.1;
    std::set<sketch2d::Id> exclude;            // points the tool must not constrain
    std::set<SketchEntityId> excludeEntities;  // entities the tool must not constrain
};

// Result: constraints = the constraints that were added (sketch2d tags, in order); `kinds` counts
// them by sketch2d kind name.
struct AutoConstrainResult : SketchEditResult {
    std::vector<std::pair<std::string, int>> kinds;
    int dof = 0;
    std::string definition;
};
Result<AutoConstrainResult> autoConstrain(BoundSketch& sketch, const AutoConstrainOptions& options = {});

struct AutoDimensionOptions {
    int maxDimensions = 400;
    std::set<sketch2d::Id> exclude;
    std::set<SketchEntityId> excludeEntities;
};

// Adds driving dimensions (line lengths and angles to the X axis, radii, ellipse radii, positions
// of points from a fixed origin point, which is created when the sketch has none). Stops when the
// sketch is fully defined or no dimension reduces the degrees of freedom. A dimension that would
// conflict or be redundant is not added. result.points: the origin point when it was created.
// Errors: the sketch has conflicting constraints.
Result<AutoConstrainResult> autoDimension(BoundSketch& sketch, const AutoDimensionOptions& options = {});

}  // namespace bendcore::modeling
