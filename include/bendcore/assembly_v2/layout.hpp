#pragma once

// Layout sketch of an assembly (B2, docs/assembly/SKELETON.md): a sketch with blocks on the XY plane whose
// block instances are rigid bodies that move in the plane. The pins and sliders are the ordinary sketch
// constraints (coincident, point on line, ...) between block points, block lines and fixed points, so the
// mechanism is checked before any detailed part is modelled.

#include <bendcore/kernel/result.hpp>
#include <bendcore/modeling/part_sketch.hpp>

#include <optional>
#include <string>
#include <vector>

namespace bendcore::assembly_v2 {

// Pose of a block instance in the layout plane.
struct LayoutPose {
    modeling::SketchEntityId instance = 0;  // data entity id of the block instance
    int block = -1;                         // index into SketchData::blocks
    double x = 0.0;
    double y = 0.0;
    double angle = 0.0;  // degrees
};

struct LayoutSolution {
    std::vector<LayoutPose> poses;  // one per block instance, in the order of the geometry
    int dof = 0;                    // degrees of freedom of the mechanism (unknowns - rank of the Jacobian)
    int redundant = 0;              // equations beyond the rank
    bool converged = false;         // the residual is below 1e-7
    double residual = 0.0;
};

// Solves the layout from the positions stored in `data` (a warm start) and, when `write` is given, stores the
// solution there (positions of the block origins and free points, angles of the instances).
// InvalidInput: the sketch has no block instance, an operand does not exist, an expression does not evaluate,
// or a constraint of a type a layout does not support.
kernel::Result<LayoutSolution> solveLayoutSketch(const modeling::SketchData& data, modeling::SketchData* write = nullptr);

struct LayoutSweepStep {
    double value = 0.0;
    LayoutSolution solution;
};

struct LayoutSweep {
    std::vector<LayoutSweepStep> steps;  // the steps that assemble
    bool complete = false;               // all steps assemble
    std::optional<double> failedAt;      // the first value at which the mechanism does not assemble
};

// Drives the dimension constraint `constraint` (0-based number in SketchData::constraints, type Distance,
// DistanceX, DistanceY or Angle) from `from` to `to` in `steps` intervals, warm starting every step from the
// last one. InvalidInput: no such constraint, not a dimension, steps outside 1..720, values not finite.
kernel::Result<LayoutSweep> sweepLayoutSketch(const modeling::SketchData& data, int constraint, double from, double to, int steps);

}  // namespace bendcore::assembly_v2
