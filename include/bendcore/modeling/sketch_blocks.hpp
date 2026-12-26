#pragma once

// Sketch data editing for blocks (docs/modeling/SKETCH.md, "Блоки эскиза"): make a block of
// entities, insert an instance, explode an instance back into plain entities. The operations
// work on SketchData and a solved SketchSystem built from the same data (positions and radii of
// the solution become the numbers of the new definitions). Numbers of points, entities and
// constraints in the returned data are renumbered after removals; the result carries the maps.

#include <bendcore/modeling/sketch_system.hpp>

#include <string>
#include <vector>

namespace bendcore::modeling {

// What an operand of a constraint is (SketchConstraintDef::a, b, c).
enum class OperandKind { None, Point, Entity, Constraint, Number };
struct ConstraintOperands {
    OperandKind a = OperandKind::None, b = OperandKind::None, c = OperandKind::None;
};
ConstraintOperands sketchConstraintOperands(SketchConstraintType type);

struct SketchRenumbering {
    std::vector<int> point;   // old point index -> new (-1 removed)
    std::vector<int> entity;  // old entity id (index) -> new id (0 removed); index 0 unused
    std::vector<int> constraint;  // old constraint number (index; 0 unused) -> new (0 removed)
};

// Removes points, geometry (0-based indices) and constraints (0-based), renumbering every
// reference: geometry points, constraint operands (also those of group curves and points, whose
// numbers contain the entity number), the OffsetDistance master, the selected regions. Geometry
// that references a removed point, or constraints that reference removed entities or points, are
// errors (InvalidInput).
Result<SketchData> eraseFromSketch(const SketchData& data, const std::set<int>& points, const std::set<int>& geometry,
                                   const std::set<int>& constraints, SketchRenumbering* map = nullptr);

struct BlockEditResult {
    SketchData data;
    SketchEntityId entity = 0;   // the instance (make, insert); the first created entity (explode)
    int block = -1;
    int originPoint = -1;        // make, insert: the origin point of the instance
    std::vector<SketchEntityId> created;  // explode: the new entities in block order
    std::vector<int> points;              // explode: the new points in block order
    int droppedConstraints = 0;           // make: constraints inside the block, fixed by its shape now
};

// Moves the entities (ids of data geometry, curves of types line, circle, arc, ellipse, elliptical arc,
// B-spline without projection) into a new block and puts an instance at `origin` (default: the
// position of the first moved point) with angle 0 and scale 1. Constraints among the moved entities
// are dropped (the block is rigid); a point or a constraint that ties moved and other entities
// is an error that names it.
Result<BlockEditResult> makeSketchBlock(const SketchData& data, const SketchSystem& solved,
                                        const std::vector<SketchEntityId>& entities, const std::string& name,
                                        const std::optional<Point2>& origin = std::nullopt);

// Adds an instance of block `block` at `at` (new origin point), angle in degrees, scale > 0.
Result<BlockEditResult> insertSketchBlock(const SketchData& data, int block, Point2 at, double angleDegrees = 0.0,
                                          double scale = 1.0);

// Replaces a block instance by ordinary entities at the solved positions; constraints that
// referenced curves or points of the instance now reference the new entities and points.
Result<BlockEditResult> explodeSketchBlock(const SketchData& data, const SketchSystem& solved, SketchEntityId instance);

}  // namespace bendcore::modeling
