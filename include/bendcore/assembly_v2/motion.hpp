#pragma once

// Motion study of an assembly (plan C2, docs/assembly/MOTION.md): motors on mates (rotary on an oriented Angle
// mate, linear on a Distance mate) with a law of the time, the sequence of solutions of the assembly in time with
// continuation from the previous step, velocities and accelerations of points by numerical differentiation with
// step control, trajectories as curves for a sketch, collisions along the motion ("time - pair of components"),
// and the keyframe animation (positions, visibility, camera, exploded view).

#include <bendcore/assembly_v2/assembly_document.hpp>
#include <bendcore/assembly_v2/collision.hpp>
#include <bendcore/assembly_v2/solver.hpp>
#include <bendcore/modeling/part_sketch.hpp>

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace bendcore::assembly_v2 {

// ---- laws

// Value of the law at the time t (seconds): degrees for a rotary motor, millimetres for a linear one.
// Errors InvalidInput: the expression does not parse, uses a variable other than $t, or is not finite at t.
kernel::Result<double> evaluateLaw(const MotionLaw& law, double t);
// Checks the law without a time: finite numbers, table with at least one point and increasing times, a parsable
// expression with only the variable $t (and pi).
Status validateLaw(const MotionLaw& law);

// Kind of the motor a mate can have: an oriented Angle mate (one reference direction in `extra`) - rotary, a Distance
// mate - linear; none for other mates.
std::optional<MotorKind> motorKindOf(const MateSpec& spec);

// The current value of the driven quantity of the mate at the placements of the document, in the units of the law
// (degrees in (-180, 180] with the sign convention of the mate - Aligned +, AntiAligned -; millimetres). It is the
// value that makes the next solution a no-op: the start of a law that begins at the current pose.
// Errors InvalidInput: the mate is not drivable, a reference does not resolve.
kernel::Result<double> measureMate(const AssemblyDocument& document, MateId mate);

// ---- the study

struct MotionOptions {
    // 0 - the value of the study settings of the document.
    double duration = 0.0;
    int steps = 0;
    SolverOptions solver;
    // The longest change of a driven value between two solutions (deg or mm): a longer step is cut into equal
    // substeps (continuation of the solution), the intermediate states are not recorded.
    double maxAngleStep = 3.0;
    double maxLinearStep = 2.0;
    // Velocities and accelerations of the probes: central differences at h and h/2 with Richardson extrapolation
    // (error O(h^4)). The correction of the extrapolation (the truncation error of the plain difference; the error
    // of the result is far below it) is compared with the tolerance. The step
    // is changed (2h, h/2, 4h, ...) until the difference of the two estimates is within the tolerance (relative to
    // max(1, |value|)); the best of the tried steps is kept.
    bool derivatives = true;
    double derivativeStep = 0.0;       // s; 0 - half of the time step
    double derivativeTolerance = 1e-4;
    int derivativeRefinements = 4;
    // Collisions along the motion ("time - pair"), tessellation as in CollisionOptions.
    bool collisions = false;
    CollisionOptions collision;
    double collisionTimeTolerance = 0.0;  // s; 0 - the time step / 1e5
    // Record the world pose of every placed part in every sample.
    bool recordPoses = true;
};

struct MotionProbeSample {
    Vec3 position = Vec3::Zero();      // world, mm
    Vec3 velocity = Vec3::Zero();      // mm/s
    Vec3 acceleration = Vec3::Zero();  // mm/s^2
    bool derivativesOk = false;        // the tolerance was reached
    double derivativeError = 0.0;      // estimate of the error of the velocity, mm/s
};

struct MotionSample {
    double time = 0.0;
    std::vector<double> motorValues;       // per motor of MotionResult::motors, deg or mm
    std::vector<MotionProbeSample> probes; // per probe of MotionResult::probes
    std::vector<Transform> poses;          // per part of MotionResult::parts (empty without recordPoses)
    double residual = 0.0;
    int dof = 0;                           // degrees of freedom left after the drive
};

struct MotionCollisionEvent {
    OccurrencePath pathA;
    OccurrencePath pathB;
    std::string nameA;
    std::string nameB;
    double start = 0.0;    // s; the time the pair starts to collide (found to collisionTimeTolerance)
    double end = 0.0;      // s; the time it stops, the end of the study when `open`
    bool atStart = false;  // colliding at the first sample (permanent contact of the model)
    bool open = false;     // still colliding at the last sample
};

struct MotionResult {
    std::vector<OccurrencePath> parts;       // placed parts of the poses
    std::vector<std::string> motors;         // ids of the motors driven
    std::vector<std::string> probes;         // ids of the probes
    std::vector<MotionSample> samples;
    bool completed = true;                   // all samples were solved
    double failedAt = 0.0;                   // the time of the failed solution when !completed
    std::string failure;                     // why
    std::vector<MotionCollisionEvent> collisions;
    std::size_t solves = 0;
    double duration = 0.0;
    int steps = 0;
};

// Runs the study on a copy of the document: the document is not changed. The drive is solved at the first time
// from the current poses, then every sample continues the solution of the previous one. A step that does not
// converge ends the study: `completed` is false and the samples before it are returned.
// Errors InvalidInput: no enabled motor, a motor on a mate that does not exist or is suppressed or broken, an invalid
// law, a probe on a missing component, steps < 1, duration <= 0; collision tessellation errors.
kernel::Result<MotionResult> runMotion(const AssemblyDocument& document, const MotionOptions& options = {});

// ---- trajectory

struct MotionTrace {
    std::vector<double> times;
    std::vector<Vec3> points;  // world
    bool closed = false;       // the end meets the start within 1e-6 of the extent: a closed curve
    double length = 0.0;       // polyline length, mm
};

// The trajectory of the probe `probe` (index in MotionResult::probes).
MotionTrace motionTrace(const MotionResult& result, std::size_t probe);
// A trace of given points (length and the closed flag are computed); times may be empty (the index is used).
MotionTrace traceFromPoints(std::vector<double> times, std::vector<Vec3> points);

// A trajectory in a plane for a sketch: 2D points in the frame (origin, x axis, normal), reduced to the points
// that keep the curve within `tolerance` (Douglas-Peucker, the closed curve keeps its start). The points are the
// through points of an interpolated spline of the sketch (docs/modeling/SKETCH.md).
struct TraceSketch {
    Vec3 origin = Vec3::Zero();
    Vec3 xAxis = Vec3::UnitX();
    Vec3 yAxis = Vec3::UnitY();
    Vec3 normal = Vec3::UnitZ();
    std::vector<std::array<double, 2>> points;
    std::vector<double> times;       // of the points
    bool closed = false;
    double planeDeviation = 0.0;     // the largest distance of the trace from the plane, mm
};
// Errors InvalidInput: fewer than 2 points, a zero normal, x axis parallel to the normal, tolerance < 0.
kernel::Result<TraceSketch> traceToSketch(const MotionTrace& trace, const Vec3& origin, const Vec3& xAxis, const Vec3& normal,
                                          double tolerance);

// The sketch data of the trace: fixed points and interpolated splines through them (an open trace is one spline,
// a closed one two splines that meet at two shared points with equal end tangents, because a closed spline
// through points is not supported by the sketch). Ready to be the `sketch` of a Sketch feature of a part document.
// The plane of the sketch is the plane of TraceSketch (the user places the sketch on it).
modeling::SketchData traceSketchData(const TraceSketch& sketch);

// ---- keyframe animation

struct AnimationFrame {
    double time = 0.0;
    std::vector<std::pair<OccurrenceId, Transform>> placements;
    std::vector<std::pair<OccurrenceId, bool>> visibility;
    std::optional<AnimationCamera> camera;
    std::optional<AnimationExplode> explode;
};

// The state of the animation at the time t: positions interpolated linearly (rotations by slerp) between the
// keyframes that set the occurrence, visibility held from the last keyframe that sets it, the camera and the
// exploded view interpolated between their keyframes (the exploded view index of the earlier one); before the
// first and after the last keyframe the state is held. `Smooth` easing of a keyframe shapes the interval that
// starts at it with smoothstep.
AnimationFrame sampleAnimation(const AssemblyAnimation& animation, double t);
// Total time of the animation: the time of the last keyframe (0 - none).
double animationDuration(const AssemblyAnimation& animation);

// Smoothstep of u in [0, 1].
double easeSmooth(double u) noexcept;

}  // namespace bendcore::assembly_v2
