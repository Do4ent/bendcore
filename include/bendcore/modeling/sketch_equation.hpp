#pragma once

// Curve by an equation in a sketch (docs/modeling/SKETCH_EQUATION_CURVE.md, step E5a): y = f(x),
// x(t) and y(t), or r(t) in polar coordinates are sampled into points and written to the sketch as
// one spline through points (fixed points). The equation itself is not stored in the sketch: the part
// format has no field for it (docs/plans/sketch_tools/E4.md, section 9). Step E5b: when the equation uses
// document variables, the coordinates of the points (and the end tangents) are written as expressions of
// those variables, so that changing a variable moves the curve at the next rebuild.

#include <bendcore/modeling/part_sketch.hpp>

#include <map>
#include <string>
#include <vector>

namespace bendcore::modeling {

enum class EquationMode {
    Cartesian,   // y = f(x) for x in [t0, t1]; the parameter token is `x`
    Parametric,  // x = x(t), y = y(t) for t in [t0, t1]; the parameter token is `t`
    Polar,       // r = r(t), t is the angle in degrees in [t0, t1]; the point is (r cos t, r sin t)
};

const char* toString(EquationMode mode) noexcept;

// Limits that make an expression safe to evaluate: the language has no loops, no assignment and no
// access to anything but the numbers it is given, and the text is checked before it is parsed.
inline constexpr std::size_t kEquationTextLimit = 512;   // characters of one expression
inline constexpr int kEquationDepthLimit = 32;           // nested parentheses
inline constexpr int kEquationNodeLimit = 256;           // nodes of the parsed tree
inline constexpr int kEquationMaxSegments = 256;         // segments of the sampled curve (a spline through 257 points solves in ~1 s, 512 in ~9 s)
inline constexpr double kEquationMinTolerance = 1e-6;    // mm
inline constexpr double kEquationMaxCoordinate = 1e6;    // mm, largest |x| or |y| of a sampled point

struct EquationCurveInput {
    EquationMode mode = EquationMode::Cartesian;
    std::string x;  // Parametric: x(t)
    std::string y;  // Cartesian: f(x); Parametric: y(t)
    std::string r;  // Polar: r(t)
    double t0 = 0.0;
    double t1 = 1.0;
    // Largest distance between the analytic curve and the spline, mm (1e-6 ...). The number of segments doubles
    // from `segments` until the check passes, at most kEquationMaxSegments.
    double tolerance = 0.01;
    int segments = 32;  // first number of segments, 4 ... kEquationMaxSegments
    // true: a curve whose ends meet (within the tolerance) becomes one closed spline, any other curve is closed
    // by a line from its end to its start.
    bool closed = false;
    // Values of the document variables usable in the expressions (the parameter token wins over a variable of the
    // same name; `pi` is defined when no variable has that name). The values give the sampling; with linkVariables
    // the names stay in the point expressions as well.
    std::map<std::string, double> variables;
    // true: when the equation uses at least one document variable, the points and the end tangents of the spline
    // are written as expressions (the parameter is replaced by its value in parentheses, the variables stay
    // names). The number of segments is fixed at creation and the deviation is NOT checked again after a variable
    // changes. false, or no variable used: numbers.
    bool linkVariables = true;
};

struct EquationSample {
    std::vector<Point2> points;  // through points; closedByCurve: the last one equals the first
    bool closedByCurve = false;  // the curve ends meet: the spline starts and ends at the same point
    std::optional<double> startAngle;  // direction of the curve at its start, degrees (the spline is bound to it)
    std::optional<double> endAngle;
    int segments = 0;            // segments of the final sampling
    double deviation = 0.0;      // largest checked distance between the spline and the analytic curve, mm
    double length = 0.0;         // length of the spline, mm
    std::vector<double> parameters;  // parameter value of each of `points` (same order)
    // Linked to the document variables (linkVariables and at least one variable used): expressions of the points and
    // of the end tangents (degrees); empty otherwise. pointX/pointY have one entry per point.
    bool linked = false;
    std::vector<std::string> pointX, pointY;
    std::string startAngleExpr, endAngleExpr;
    std::vector<std::string> variablesUsed;  // names of the document variables the equation uses, sorted
};

// Replaces every occurrence of the identifier `parameter` (also written `$parameter`) in the expression by `value`
// in parentheses. Works on tokens: identifiers that only contain the name (`tan` for `t`, `max`), names of functions
// (an identifier followed by `(`) and parts of numbers are left alone.
std::string substituteParameter(const std::string& expression, const std::string& parameter, const std::string& value);

// Samples the curve without touching a sketch. InvalidInput: an expression that cannot be parsed or uses a name other
// than the parameter, a variable or `pi`, or is longer / deeper than the limits; t1 <= t0; a value that is not finite
// (the message names the parameter value); a point farther than kEquationMaxCoordinate; tolerance or number of
// segments out of range; the curve stands still (two neighbouring points closer than 1e-6 mm); the deviation stays
// above the tolerance at kEquationMaxSegments (the message gives the best deviation reached).
Result<EquationSample> sampleEquationCurve(const EquationCurveInput& input);

struct SketchEquationResult {
    SketchData data;
    SketchEntityId curve = 0;        // the spline through points
    SketchEntityId closingLine = 0;  // the line that closes an open curve (`closed`), 0: none
    std::vector<int> points;         // the new points in order along the curve (0-based indices)
    EquationSample sample;
};

// Appends the sampled curve to `data`: fixed points, one interpolated-spline (tangents at both ends when the curve
// has a direction there) and, for an open curve with `closed`, a line from its end to its start.
Result<SketchEquationResult> addEquationCurve(const SketchData& data, const EquationCurveInput& input);

}  // namespace bendcore::modeling
