#pragma once

// Решатель связей 3D-эскиза (docs/modeling/SKETCH3D.md, этап B2b плана «Деталь, уровень 2»).
//
// Неизвестные — координаты точек (3 на точку, мм). Кривые (отрезок, дуга по трём точкам, дуга по
// центру, началу и концу, сплайн через точки) заданы индексами своих точек. Связи — вектор
// невязок от координат точек с точными производными (прямое дифференцирование на двойных числах).
// Метод — Левенберг — Марквардт (схема Нильсена обновления демпфирования), как у решателя
// сопряжений сборки (src/assembly_v2/solver.cpp, docs/assembly/SOLVER.md), но неизвестные здесь —
// точки, а не положения тел. Диагностика строится по рангу якобиана: степени свободы, избыточные
// связи (не добавляют независимых уравнений), противоречивые (ненулевая невязка в минимуме),
// определённость каждой точки и кривой (для цвета в редакторе).
//
// Решатель не зависит от OCCT: опорные элементы модели (ребро, грань) входят связью-обратным
// вызовом `external`, который возвращает невязку и её производную по точке.

#include <Eigen/Dense>

#include <functional>
#include <string>
#include <vector>

namespace bendcore::modeling::sketch3d {

using Vec3 = Eigen::Vector3d;

enum class GeometryType {
    Line,       // points: start, end
    Arc3,       // points: start, point on the arc, end
    ArcCenter,  // points: centre, start, end; the end is held at the radius of the start
    Spline,     // points: through points (at least two); natural cubic spline, chord-length parameter
};

const char* toString(GeometryType type) noexcept;

struct Geometry {
    GeometryType type = GeometryType::Line;
    std::vector<int> points;
    bool construction = false;
    bool large = false;  // ArcCenter: the arc longer than a half circle (from start to end clockwise about the normal)
};

enum class ConstraintType {
    Coincident,     // points a, b
    Fix,            // point a stays at `target`
    ParallelAxis,   // line a is parallel to axis b (0 X, 1 Y, 2 Z)
    Parallel,       // lines a, b
    Perpendicular,  // lines a, b
    PointOnCurve,   // point a lies on curve b (line: the infinite line; arc: its circle; spline: the curve)
    Tangent,        // curves a, b meet tangentially at their common end point
    EqualLength,    // lines a, b: equal lengths; arcs a, b: equal radii
    Distance,       // points a, b; value mm
    Length,         // line a (length) or arc a (arc length); value mm
    Angle,          // lines a, b; angle between their directions, value degrees (0..180)
    Radius,         // arc a; value mm
    ArcEnd,         // internal: the end of the centre arc a lies at the radius of its start (added by the solver)
    External,       // point a against an element of the model (`external`, `externalRows` equations)
};

const char* toString(ConstraintType type) noexcept;

// Residual of an external constraint at point p: `r` has externalRows entries, `J` is externalRows x 3.
using ExternalResidual = std::function<bool(const Vec3& p, Eigen::VectorXd& r, Eigen::MatrixXd& J)>;

struct Constraint {
    ConstraintType type = ConstraintType::Coincident;
    int a = -1;
    int b = -1;
    double value = 0.0;
    Vec3 target = Vec3::Zero();
    bool driven = false;  // reference dimension: measured, not solved
    std::string name;
    int externalRows = 0;
    ExternalResidual external;
};

struct Problem {
    std::vector<Vec3> points;
    std::vector<Geometry> geometry;
    std::vector<Constraint> constraints;
};

struct Options {
    int maxIterations = 300;
    double residualTolerance = 1e-9;   // max |r_i| (mm, or dimensionless for directions)
    double gradientTolerance = 1e-12;
    double stepTolerance = 1e-14;
    double initialDamping = 1e-3;
    double rankTolerance = 1e-8;
    double conflictAbsolute = 1e-6;
    double conflictRelative = 1e-3;
};

enum class Status { Solved, Conflicting, NotConverged, Invalid };

const char* toString(Status status) noexcept;

struct ConstraintReport {
    int equations = 0;
    int rank = 0;         // rank of the rows of this constraint alone
    int independent = 0;  // rank gained over the earlier constraints
    double residual = 0.0;
    double measured = 0.0;  // dimension types: the value in the solution (mm, degrees); else 0
};

struct Report {
    Status status = Status::Solved;
    std::string message;  // Invalid: why the problem cannot be solved
    int iterations = 0;
    double residualNorm = 0.0;
    int variables = 0;
    int rank = 0;
    int dof = 0;
    std::vector<Vec3> points;                  // the solution
    std::vector<ConstraintReport> constraints; // by constraint
    std::vector<int> conflicting;              // constraint indices (Conflicting only)
    std::vector<int> redundant;                // constraints that add no independent equation
    std::vector<bool> pointDefined;            // by point: fully determined by the constraints
    std::vector<bool> geometryDefined;         // by geometry
    // "fully-defined", "under-defined" or "over-defined" (conflicting constraints).
    std::string definition;
    bool success() const noexcept { return status == Status::Solved; }
};

// Equations of a constraint (its rows of the residual vector).
int equationCount(const Problem& problem, const Constraint& c);

// Solves the problem from its initial points. Never throws; an invalid problem (index out of range,
// a curve without enough points, tangent curves without a common end point) gets Status::Invalid.
Report solve(const Problem& problem, const Options& options = {});

// Tangent direction (unnormalised) of a curve at the end `atEnd` (false: first point, true: last) in
// the given point positions; used by the document to report and by tests. Arcs: counter-clockwise
// about their normal; a spline: derivative with respect to the chord length.
Vec3 endTangent(const Geometry& g, const std::vector<Vec3>& points, bool atEnd);

// Centre, radius and unit normal of an arc (Arc3 and ArcCenter) in the given positions; false for a
// degenerate arc (collinear points).
bool arcCircle(const Geometry& g, const std::vector<Vec3>& points, Vec3& center, double& radius, Vec3& normal);

// Point of a natural cubic spline through `through` at the chord-length parameter `u` (0..total length).
Vec3 splinePoint(const std::vector<Vec3>& through, double u);
// Total chord length of the through points.
double splineParameterLength(const std::vector<Vec3>& through);
// End derivatives (with respect to the chord length) of the natural spline.
void splineEndDerivatives(const std::vector<Vec3>& through, Vec3& start, Vec3& end);

}  // namespace bendcore::modeling::sketch3d
