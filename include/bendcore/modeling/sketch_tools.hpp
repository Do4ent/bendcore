#pragma once

// Sketch editing tools over BoundSketch (docs/modeling/SKETCH.md, section "Инструменты"):
// trim and extend to intersections, offset of a chain, mirror, linear and circular patterns,
// fillet and chamfer of a corner. Every tool changes the geometry of the sketch and adds the
// constraints that keep the result consistent when the sketch is solved again (point-on-object
// at cut points, parallel/concentric + distance for offsets, symmetry for mirrors, translation
// and rotation for patterns, tangency + radius for fillets). The sketch is not solved by the
// tools; points are placed at their exact positions so the sketch stays solved.

#include <bendcore/modeling/sketch_profile.hpp>

#include <set>
#include <string>
#include <vector>

namespace bendcore::modeling {

struct SketchEditResult {
    std::vector<SketchEntityId> created;      // new entities, in creation order
    std::vector<SketchEntityId> modified;     // entities whose end points changed
    std::vector<SketchEntityId> removed;      // entities removed
    std::vector<sketch2d::Id> points;         // new sketch points
    std::vector<sketch2d::Id> constraints;    // new constraints
    sketch2d::Id dimension = 0;               // offset: the distance dimension of the offset
    // transformEntities: constraints removed (their numbers; they do not exist any more), points that
    // changed position (in place) and dimensions whose value changed: new = old * factor + offset.
    std::vector<sketch2d::Id> dropped;
    std::vector<sketch2d::Id> moved;
    struct ValueChange {
        sketch2d::Id constraint = 0;
        double factor = 1.0;
        double offset = 0.0;
    };
    std::vector<ValueChange> valueChanges;
};

enum class OffsetCorners {
    Extend,  // convex corners: the offset curves are extended to their intersection
    Round,   // convex corners: an arc of radius |distance| around the original corner
};

struct OffsetOptions {
    double distance = 0.0;   // > 0: left of the chain direction, < 0: right
    bool bothSides = false;  // also the offset at -distance (same dimension)
    OffsetCorners corners = OffsetCorners::Extend;
    bool constrain = true;
};

// Removes the piece of a line, arc or circle that contains `pick`, bounded by the nearest
// intersections with the other live entities (construction ones included) or by the curve
// ends. A piece between two intersections splits the entity in two; a piece without
// intersections removes the entity. The new end points get point-on constraints with the
// cutting entities. A circle needs at least two intersections.
Result<SketchEditResult> trimEntity(BoundSketch& sketch, SketchEntityId entity, const Point2& pick);

// Extends the end of a line or arc nearest to `pick` up to the nearest intersection with another
// live entity; the new end point gets a point-on constraint with that entity.
Result<SketchEditResult> extendEntity(BoundSketch& sketch, SketchEntityId entity, const Point2& pick);

// Offsets a connected chain (in chain order; closed when the last entity meets the first) of
// lines, arcs, elliptical arcs and open splines, or one closed entity (circle, ellipse, closed
// spline). The direction is that of the first entity towards the second. Lines and arcs offset
// exactly (arc radius ± distance), the other curves are approximated by splines
// (Geom2d_OffsetCurve -> Geom2dConvert_ApproxCurve, 1e-6 of the sketch size). Tangent joints
// share the end point; concave corners are cut at the intersection of the offsets; convex corners
// are extended to the intersection (Extend; lines and arcs only) or rounded by an arc around the
// original corner (Round, and always at a convex corner next to a spline).
// With `constrain`: lines get parallel, arcs and circles share the centre; every line, arc and
// circle gets an OffsetDistance constraint, the first is the offset dimension (`dimension`), the
// others take its value; joints are tangent where the source is (and at round corners); spline
// poles keep their offsets from the source start pole (or ellipse centre). Constraints the solver
// reports redundant are removed.
Result<SketchEditResult> offsetChain(BoundSketch& sketch, const std::vector<SketchEntityId>& chain,
                                     const OffsetOptions& options);
Result<SketchEditResult> offsetChain(BoundSketch& sketch, const std::vector<SketchEntityId>& chain,
                                     double distance, bool constrain = true);

// Mirror copies about a line entity. Points on the axis are reused; the others get mirrored
// copies with symmetric constraints (and equal radius for circles).
Result<SketchEditResult> mirrorEntities(BoundSketch& sketch, const std::vector<SketchEntityId>& entities,
                                        SketchEntityId axis, bool constrain = true);

// count - 1 copies translated by k * step (k = 1 .. count - 1); copied points get DistanceX and
// DistanceY constraints from their originals (and equal radius for circles).
Result<SketchEditResult> linearPattern(BoundSketch& sketch, const std::vector<SketchEntityId>& entities,
                                       const Point2& step, int count, bool constrain = true);

// count - 1 copies rotated about point `center` by k * stepDegrees; copied points get rotation
// constraints from their originals (and equal radius for circles). The centre point is reused.
Result<SketchEditResult> circularPattern(BoundSketch& sketch, const std::vector<SketchEntityId>& entities,
                                         sketch2d::Id center, int count, double stepDegrees,
                                         bool constrain = true);

enum class TransformMode {
    Translate,  // by `vector`
    Rotate,     // about `center` by `angleDegrees` (counter-clockwise)
    Scale,      // about `center` by `factor` (> 0)
};

struct TransformOptions {
    TransformMode mode = TransformMode::Translate;
    Point2 vector{};               // Translate
    Point2 center{};               // Rotate, Scale
    double angleDegrees = 0.0;     // Rotate
    double factor = 1.0;           // Scale
    // false: the entities themselves move; true: `copies` copies are made, copy k (1 .. copies) is
    // translated by k * vector, rotated by k * angle, scaled by factor^k.
    bool copy = false;
    int copies = 1;
    // Move in place: true keeps the constraints that survive the transformation (see below) and the
    // constraints that tie the moved entities to the rest of the sketch (the sketch is solved again
    // afterwards, so the moved entities may be pulled back); false removes every constraint that
    // touches them. Copy: false (SolidWorks default) gives free copies; true repeats the constraints
    // among the copied entities on every copy.
    bool keepRelations = true;
    // Points moved together with the entities although no entity uses them (the through points
    // of a spline through points, whose own poles are hidden).
    std::vector<sketch2d::Id> extraPoints;
};

// Moves, rotates or scales entities (lines, circles, arcs, ellipses, elliptical arcs, B-splines) or
// copies them transformed. The positions are exact; the sketch is not solved. Points shared with
// entities outside the selection move with it (those entities stretch).
//   Constraints among the transformed entities (every operand inside) in place or copied with
//   `keepRelations`: kept as they are, except
//     Rotate: horizontal/vertical stay for a turn by a multiple of 180 degrees and swap for 90/270
//             degrees, dropped for other angles; distance-x/y change sign at 180 degrees and are dropped
//             at other angles; quadrant distances are dropped; the angle to an axis changes by the turn;
//     Scale:  every length dimension (distance, distance-x/y, radius, diameter, arc and curve length,
//             major/minor radius, point-curve and quadrant distance, offset distance) is multiplied.
//   Constraints that tie transformed entities to others (boundary): kept in place with
//   `keepRelations`, removed otherwise; never copied. `Fix` constraints follow their point.
Result<SketchEditResult> transformEntities(BoundSketch& sketch, const std::vector<SketchEntityId>& entities,
                                           const TransformOptions& options);

// Splits a line, arc, elliptical arc or B-spline at the projection of `picks[0]` into two curves that share
// a new point (the original keeps the start, the new entity gets the end), or a closed curve (circle,
// ellipse, closed spline) at two points into two arcs (splines: two splines). A point at a curve end or
// outside the curve is rejected, as is a wrong number of picks.
//   Line: the pieces are made collinear (so the direction, point-on, parallel, ... relations of the line
//     keep holding for both). Arc, elliptical arc: the pieces share centre (and focus); their radii follow
//     from the shared point. Circle, ellipse: radius, equal, concentric, tangent and point-on relations move
//     to the first arc (the second one shares centre and both ends). Relations that tie a curve at one end
//     (tangent, equal curvature, G2) move to the piece that keeps that end.
//   Relations that would silently stop holding (equal length, midpoint, curve and arc length of the split
//     curve, quadrant and offset dimensions of a circle, dimensions tied to a spline) reject the operation and
//     name their kinds; the sketch is not changed then.
//   `dimension`: adds a length dimension to the first piece (line: distance of its ends, others: curve
//     length) taken from the geometry, so the division point is defined (`SketchEditResult::dimension`);
//     without it the point stays free along the curve (one degree of freedom, two for a closed curve).
Result<SketchEditResult> splitEntity(BoundSketch& sketch, SketchEntityId entity, const std::vector<Point2>& picks,
                                     bool dimension = false);

// Stretches: moves the sketch points `points` by `vector`. Curves whose points are all selected move as a
// whole, curves with some of their points selected (lines, splines) stretch; arcs, ellipses and elliptical
// arcs must have all or none of their points selected. Positions are exact; the sketch is not solved.
//   Constraints whose operands all move keep their value (a `Fix` follows its point). Constraints between
//   moving and fixed parts: dimensions get the value measured after the move (`valueChanges`: factor 1,
//   offset = new - old); relations (horizontal, vertical, coincident, parallel, tangent, ...) stay when they
//   still hold, otherwise the operation is rejected (sketch unchanged) and recommends `keepRelations = false`.
//   With `keepRelations = false` every constraint that touches the selection is removed (`dropped`).
Result<SketchEditResult> stretchPoints(BoundSketch& sketch, const std::vector<sketch2d::Id>& points, const Point2& vector,
                                       bool keepRelations = true);

// Merges two sketch points: adds a coincident constraint between them. Before that the second point moves onto
// the first one (`moved`), so the solver does not jump; when the second point is fixed (fixed flag or a Fix
// constraint) the first one moves instead. Rejected (sketch unchanged) when both points are fixed, are already
// coincident, or are two points of one curve. The new constraint is in `constraints`.
Result<SketchEditResult> mergePoints(BoundSketch& sketch, sketch2d::Id first, sketch2d::Id second);

struct RepairOptions {
    // Largest gap between two free ends that is closed (mm). 0: the default, 1e-3 of the sketch size (the
    // largest coordinate, at least 1) but at most 0.1 mm. Explicit values: 1e-6 ... 1 mm.
    double tolerance = 0.0;
    bool dropDegenerate = true;   // remove curves of zero length or radius (profile issue Degenerate)
    bool mergeDuplicates = true;  // remove a curve that lies exactly on another one of the same kind
    bool closeGaps = true;        // join free ends closer than `tolerance` (coincident constraint)
    // Curves the tool must not remove and points it must not move (texts, blocks, projected edges, conics,
    // splines through points and their hidden poles).
    std::set<SketchEntityId> protectedEntities;
    std::set<sketch2d::Id> protectedPoints;
};

// What repairSketch did: `removed` (SketchEditResult) holds the removed curves, `moved` the moved points,
// `constraints` the new coincident constraints, `dropped` the constraints that went away with a removed curve.
struct SketchRepairResult : SketchEditResult {
    int degenerate = 0;  // curves of zero size removed
    int merged = 0;      // duplicate curves removed
    int closed = 0;      // gaps closed
    double tolerance = 0.0;                    // the tolerance that was used
    std::vector<ProfileIssue> remaining;       // profile issues of the repaired sketch (nothing to repair them with)
    std::vector<std::string> notes;            // gaps that were found but not closed, with the reason
};

// Repairs the defects that keep the curves of a solved sketch from forming a profile, in this order:
//   1. Degenerate curves (zero length, zero radius, invalid data) are removed. Their points that nothing else
//      uses are removed too; the neighbours that met at the removed curve stay joined (coincident).
//   2. Exact duplicates (two lines on the same two points, equal circles and arcs, ...; construction flag equal) are
//      reduced to one curve; the one with more constraints stays, constraints of the removed one go with it.
//   3. Free ends of different curves that are closer than `tolerance` (more than the profile tolerance 1e-6 apart) are
//      joined like mergePoints does it: the end with fewer constraints moves onto the other one, coincident is added.
// The sketch is solved at the end; when the constraints then conflict, or the tolerance is invalid, the operation is
// rejected and the sketch is not changed. `remaining` lists what is left (open contours, crossings, overlaps ...),
// each with its place; nothing is done about them.
Result<SketchRepairResult> repairSketch(BoundSketch& sketch, const RepairOptions& options = {});

// Fillet of the corner where lines `a` and `b` meet (shared end point, or two coincident end
// points): tangent arc of `radius`, the lines are shortened to the tangent points. The corner
// point stays as a "virtual sharp" constrained onto both lines, so dimensions to it survive.
Result<SketchEditResult> filletCorner(BoundSketch& sketch, SketchEntityId a, SketchEntityId b, double radius);

// Chamfer of the same kind of corner: distances d1 along `a` and d2 along `b` from the corner.
Result<SketchEditResult> chamferCorner(BoundSketch& sketch, SketchEntityId a, SketchEntityId b, double d1, double d2);

}  // namespace bendcore::modeling
