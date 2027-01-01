// Curve by an equation in a sketch: sampling into a spline through points
// (docs/modeling/SKETCH_EQUATION_CURVE.md).

#include <bendcore/modeling/sketch_equation.hpp>

#include <bendcore/formula.hpp>

#include <GCPnts_AbscissaPoint.hxx>
#include <Geom2dAPI_Interpolate.hxx>
#include <Geom2dAPI_ProjectPointOnCurve.hxx>
#include <Geom2dAdaptor_Curve.hxx>
#include <Geom2d_BSplineCurve.hxx>
#include <NCollection_Array1.hxx>
#include <NCollection_HArray1.hxx>
#include <Standard_Failure.hxx>
#include <gp_Pnt2d.hxx>
#include <gp_Vec2d.hxx>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <limits>
#include <numbers>
#include <set>
#include <utility>

namespace bendcore::modeling {

namespace {

constexpr double kDeg = std::numbers::pi / 180.0;
constexpr double kMinStep = 1e-6;  // mm between two neighbouring points of the sampling

std::string num(double v) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.6g", v);
    return buf;
}

// Text of a number for a sketch expression: fixed notation with 12 decimals (the formula language has no exponent
// notation, "6e-16" does not parse), trailing zeros removed, no negative zero.
std::string exact(double v) {
    char buf[96];
    std::snprintf(buf, sizeof buf, "%.12f", v);
    std::string text = buf;
    if (text.find('.') != std::string::npos) {
        while (text.back() == '0') text.pop_back();
        if (text.back() == '.') text.pop_back();
    }
    if (text == "-0" || text.empty()) return "0";
    return text;
}

// ------------------------------------------------------------------------------------------ expressions

struct Compiled {
    formula::ASTNodePtr ast;
    std::string label;  // "y(x)", "x(t)", "r(t)": names the expression in messages
    std::string text;   // the expression as typed
    std::set<std::string> names;  // identifiers of the expression
};

// Walks the tree once: number of nodes, names used, a reference to a table cell (not allowed).
struct TreeInfo {
    int nodes = 0;
    bool reference = false;
    std::set<std::string> names;
};

void walk(const formula::ASTNodePtr& root, TreeInfo& out) {
    std::vector<const formula::ASTNode*> stack{root.get()};
    while (!stack.empty()) {
        const formula::ASTNode* n = stack.back();
        stack.pop_back();
        if (!n) continue;
        ++out.nodes;
        if (out.nodes > kEquationNodeLimit) return;
        switch (n->type) {
            case formula::ASTNode::Variable: {
                std::string name = n->variable_name;
                if (!name.empty() && name[0] == '$') name.erase(0, 1);
                out.names.insert(name);
                break;
            }
            case formula::ASTNode::UnaryOpNode: stack.push_back(n->unary_operand.get()); break;
            case formula::ASTNode::BinaryOpNode:
                stack.push_back(n->left_operand.get());
                stack.push_back(n->right_operand.get());
                break;
            case formula::ASTNode::FunctionCall:
                for (const auto& a : n->function_args) stack.push_back(a.get());
                break;
            case formula::ASTNode::SpecReference: out.reference = true; break;
            default: break;
        }
    }
}

// The text is checked before the parser sees it (length, characters, nesting), the tree after it (number of nodes,
// names, no table references); only then it is evaluated. Nothing in the language reaches beyond numbers.
Result<Compiled> compile(const std::string& text, const std::string& label, const std::string& parameter,
                         const EquationCurveInput& in) {
    using R = Result<Compiled>;
    if (text.find_first_not_of(" \t") == std::string::npos) return Result<Compiled>::failure(ErrorCode::InvalidInput, "equation " + label + " is empty");
    if (text.size() > kEquationTextLimit) {
        return Result<Compiled>::failure(ErrorCode::InvalidInput, "equation " + label + " is longer than " + std::to_string(kEquationTextLimit) + " characters");
    }
    int depth = 0;
    for (unsigned char c : text) {
        if (c < 0x20 || c > 0x7e) return Result<Compiled>::failure(ErrorCode::InvalidInput, "equation " + label + " contains a character that is not allowed");
        if (c == '(') {
            if (++depth > kEquationDepthLimit) {
                return Result<Compiled>::failure(ErrorCode::InvalidInput, "equation " + label + " nests parentheses deeper than " + std::to_string(kEquationDepthLimit));
            }
        } else if (c == ')') {
            --depth;
        }
    }
    if (text.find('=') != std::string::npos) {
        // '=' belongs to comparisons (==, <=, >=, !=) only; a leading '=' is a table reference.
        for (std::size_t i = 0; i < text.size(); ++i) {
            if (text[i] != '=') continue;
            const bool pair = (i + 1 < text.size() && text[i + 1] == '=') || (i > 0 && (text[i - 1] == '=' || text[i - 1] == '<' || text[i - 1] == '>' || text[i - 1] == '!'));
            if (!pair) return Result<Compiled>::failure(ErrorCode::InvalidInput, "equation " + label + ": '=' is only allowed in comparisons");
        }
    }
    formula::ASTNodePtr ast;
    try {
        ast = formula::FormulaParser::parse(text);
        if (!ast) return Result<Compiled>::failure(ErrorCode::InvalidInput, "equation " + label + " is empty");
        if (std::string why = formula::validate(ast); !why.empty()) return Result<Compiled>::failure(ErrorCode::InvalidInput, "equation " + label + " cannot be parsed: " + why);
    } catch (const std::exception& e) {
        return Result<Compiled>::failure(ErrorCode::InvalidInput, "equation " + label + " cannot be parsed: " + e.what());
    }
    TreeInfo info;
    walk(ast, info);
    if (info.nodes > kEquationNodeLimit) return Result<Compiled>::failure(ErrorCode::InvalidInput, "equation " + label + " has more than " + std::to_string(kEquationNodeLimit) + " terms");
    if (info.reference) return Result<Compiled>::failure(ErrorCode::InvalidInput, "equation " + label + ": references to table cells are not allowed");
    for (const std::string& name : info.names) {
        if (name == parameter || name == "pi" || in.variables.count(name)) continue;
        return Result<Compiled>::failure(ErrorCode::InvalidInput, "equation " + label + ": unknown name '" + name + "' (the parameter is " + parameter + ")");
    }
    return Compiled{ast, label, text, info.names};
}

// One evaluation context for the whole sampling: variables of the document, pi, the parameter.
class Evaluator {
public:
    Evaluator(const EquationCurveInput& in, std::string parameter) : parameter_(std::move(parameter)) {
        ctx_.variables["pi"] = std::numbers::pi;
        ctx_.variables["$pi"] = std::numbers::pi;
        for (const auto& [name, v] : in.variables) {
            ctx_.variables[name] = v;
            ctx_.variables["$" + name] = v;
        }
    }

    Result<double> at(const Compiled& e, double t) {
        ctx_.variables[parameter_] = t;
        ctx_.variables["$" + parameter_] = t;
        try {
            const double v = formula::FormulaEvaluator::evaluate(e.ast, ctx_);
            if (!std::isfinite(v)) return Result<double>::failure(ErrorCode::InvalidInput, "equation " + e.label + " at " + parameter_ + " = " + num(t) + " is not finite");
            return v;
        } catch (const std::exception& ex) {
            return Result<double>::failure(ErrorCode::InvalidInput, "equation " + e.label + " at " + parameter_ + " = " + num(t) + ": " + ex.what());
        }
    }

private:
    formula::EvaluationContext ctx_;
    std::string parameter_;
};

// ------------------------------------------------------------------------------------------ the curve P(t)

class Curve {
public:
    Curve(const EquationCurveInput& in, Compiled a, Compiled b)
        : in_(in), first_(std::move(a)), second_(std::move(b)), eval_(in, in.mode == EquationMode::Cartesian ? "x" : "t") {}

    std::string parameter() const { return in_.mode == EquationMode::Cartesian ? "x" : "t"; }

    Result<Point2> at(double t) {
        Point2 p{};
        switch (in_.mode) {
            case EquationMode::Cartesian: {
                auto y = eval_.at(first_, t);
                if (!y) return Result<Point2>::failure(ErrorCode::InvalidInput, y.error().message);
                p = {t, y.value()};
                break;
            }
            case EquationMode::Parametric: {
                auto x = eval_.at(first_, t);
                if (!x) return Result<Point2>::failure(ErrorCode::InvalidInput, x.error().message);
                auto y = eval_.at(second_, t);
                if (!y) return Result<Point2>::failure(ErrorCode::InvalidInput, y.error().message);
                p = {x.value(), y.value()};
                break;
            }
            case EquationMode::Polar: {
                auto r = eval_.at(first_, t);
                if (!r) return Result<Point2>::failure(ErrorCode::InvalidInput, r.error().message);
                p = {r.value() * std::cos(t * kDeg), r.value() * std::sin(t * kDeg)};
                break;
            }
        }
        if (!std::isfinite(p.x) || !std::isfinite(p.y)) return Result<Point2>::failure(ErrorCode::InvalidInput, "the point at " + parameter() + " = " + num(t) + " is not finite");
        if (std::abs(p.x) > kEquationMaxCoordinate || std::abs(p.y) > kEquationMaxCoordinate) {
            return Result<Point2>::failure(ErrorCode::InvalidInput, "the point (" + num(p.x) + "; " + num(p.y) + ") at " + parameter() + " = " + num(t) + " is farther than " + num(kEquationMaxCoordinate) + " mm from the origin");
        }
        return p;
    }

    // Direction of the curve at an end (degrees) by a one-sided difference of the fifth order; none where the curve
    // has no direction (the equation fails next to the end, the derivative is zero or not finite).
    std::optional<double> direction(bool atStart) {
        const double h = (in_.t1 - in_.t0) * 1e-4;
        const double sign = atStart ? 1.0 : -1.0;
        const double base = atStart ? in_.t0 : in_.t1;
        constexpr double w[5] = {-25.0, 48.0, -36.0, 16.0, -3.0};
        double dx = 0.0, dy = 0.0;
        for (int k = 0; k < 5; ++k) {
            auto p = at(base + sign * k * h);
            if (!p) return std::nullopt;
            dx += w[k] * p.value().x;
            dy += w[k] * p.value().y;
        }
        dx *= sign / (12.0 * h);
        dy *= sign / (12.0 * h);
        if (!std::isfinite(dx) || !std::isfinite(dy) || std::hypot(dx, dy) < 1e-12) return std::nullopt;
        return std::atan2(dy, dx) / kDeg;
    }

private:
    const EquationCurveInput& in_;
    Compiled first_, second_;
    Evaluator eval_;
};

// Expression text of the point P(t) for the sketch: the parameter replaced by its value, document variables kept.
std::pair<std::string, std::string> pointExpression(EquationMode mode, const Compiled& a, const Compiled& b, const std::string& parameter, double t) {
    const std::string value = exact(t);
    const std::string arg = "(" + value + ")";
    switch (mode) {
        case EquationMode::Cartesian: return {arg, substituteParameter(a.text, parameter, value)};
        case EquationMode::Parametric: return {substituteParameter(a.text, parameter, value), substituteParameter(b.text, parameter, value)};
        case EquationMode::Polar: {
            const std::string r = "(" + substituteParameter(a.text, parameter, value) + ")";
            return {r + "*cos" + arg, r + "*sin" + arg};
        }
    }
    return {arg, "0"};
}

// Direction of the curve at an end as an expression: the same one-sided difference of the fifth order as
// Curve::direction, written over the point expressions; atan2 of the two sums (degrees in the formula language).
std::string directionExpression(EquationMode mode, const Compiled& a, const Compiled& b, const std::string& parameter, double t0, double t1, bool atStart) {
    const double h = (t1 - t0) * 1e-4;
    const double sign = atStart ? 1.0 : -1.0;
    const double base = atStart ? t0 : t1;
    constexpr int w[5] = {-25, 48, -36, 16, -3};
    std::string sumX, sumY;
    for (int k = 0; k < 5; ++k) {
        const auto [px, py] = pointExpression(mode, a, b, parameter, base + sign * k * h);
        const std::string weight = "(" + std::to_string(w[k]) + ")*";
        if (k > 0) {
            sumX += "+";
            sumY += "+";
        }
        sumX += weight + "(" + px + ")";
        sumY += weight + "(" + py + ")";
    }
    const std::string s = atStart ? "" : "(-1)*";
    return "atan2(" + s + "(" + sumY + ")," + s + "(" + sumX + "))";
}

// ------------------------------------------------------------------------------------------ the fit

struct Fit {
    occ::handle<Geom2d_BSplineCurve> curve;
    std::vector<double> params;  // chord-length parameters of the through points
};

// The same interpolation as the sketch node builds (sketch_system.cpp): chord-length parameters, tangents of unit
// speed at the ends. The check of the deviation is made on this very curve.
Result<Fit> fit(const std::vector<Point2>& pts, const std::optional<double>& startAngle, const std::optional<double>& endAngle) {
    const int n = static_cast<int>(pts.size());
    Fit out;
    out.params.push_back(0.0);
    for (int i = 1; i < n; ++i) {
        const double d = std::hypot(pts[i].x - pts[i - 1].x, pts[i].y - pts[i - 1].y);
        if (!(d > kMinStep)) {
            return Result<Fit>::failure(ErrorCode::InvalidInput, "the curve stands still between two neighbouring points (" + num(pts[i - 1].x) + "; " + num(pts[i - 1].y) +
                             "): the step is " + num(d) + " mm, less than " + num(kMinStep) + " mm");
        }
        out.params.push_back(out.params.back() + d);
    }
    try {
        occ::handle<NCollection_HArray1<gp_Pnt2d>> hp = new NCollection_HArray1<gp_Pnt2d>(1, n);
        occ::handle<NCollection_HArray1<double>> hu = new NCollection_HArray1<double>(1, n);
        for (int i = 0; i < n; ++i) {
            hp->SetValue(i + 1, gp_Pnt2d(pts[i].x, pts[i].y));
            hu->SetValue(i + 1, out.params[i]);
        }
        Geom2dAPI_Interpolate interp(hp, hu, false, 1e-9);
        if (startAngle || endAngle) {
            NCollection_Array1<gp_Vec2d> tv(1, n);
            occ::handle<NCollection_HArray1<bool>> flags = new NCollection_HArray1<bool>(1, n);
            for (int i = 1; i <= n; ++i) {
                tv.SetValue(i, gp_Vec2d(1, 0));
                flags->SetValue(i, false);
            }
            if (startAngle) {
                tv.SetValue(1, gp_Vec2d(std::cos(*startAngle * kDeg), std::sin(*startAngle * kDeg)));
                flags->SetValue(1, true);
            }
            if (endAngle) {
                tv.SetValue(n, gp_Vec2d(std::cos(*endAngle * kDeg), std::sin(*endAngle * kDeg)));
                flags->SetValue(n, true);
            }
            interp.Load(tv, flags, false);
        }
        interp.Perform();
        if (!interp.IsDone() || interp.Curve().IsNull()) return Result<Fit>::failure(ErrorCode::OperationFailed, "the spline through the sampled points failed");
        out.curve = interp.Curve();
    } catch (const Standard_Failure& f) {
        return Result<Fit>::failure(ErrorCode::OperationFailed, std::string("the spline through the sampled points failed: ") + f.what());
    }
    return out;
}

}  // namespace

const char* toString(EquationMode mode) noexcept {
    switch (mode) {
        case EquationMode::Cartesian: return "cartesian";
        case EquationMode::Parametric: return "parametric";
        case EquationMode::Polar: return "polar";
    }
    return "cartesian";
}

std::string substituteParameter(const std::string& text, const std::string& parameter, const std::string& value) {
    std::string out;
    const std::size_t n = text.size();
    auto identStart = [](char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; };
    auto identPart = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; };
    std::size_t i = 0;
    while (i < n) {
        const char c = text[i];
        if (std::isdigit(static_cast<unsigned char>(c)) || (c == '.' && i + 1 < n && std::isdigit(static_cast<unsigned char>(text[i + 1])))) {
            std::size_t j = i;
            while (j < n && (std::isdigit(static_cast<unsigned char>(text[j])) || text[j] == '.')) ++j;
            out.append(text, i, j - i);
            i = j;
        } else if (identStart(c) || (c == '$' && i + 1 < n && identStart(text[i + 1]))) {
            std::size_t j = i + (c == '$' ? 1 : 0);
            const std::size_t nameStart = j;
            while (j < n && identPart(text[j])) ++j;
            std::size_t k = j;
            while (k < n && (text[k] == ' ' || text[k] == '\t')) ++k;
            const bool call = k < n && text[k] == '(';
            if (!call && text.compare(nameStart, j - nameStart, parameter) == 0 && j - nameStart == parameter.size()) {
                out += "(" + value + ")";
            } else {
                out.append(text, i, j - i);
            }
            i = j;
        } else {
            out += c;
            ++i;
        }
    }
    return out;
}

Result<EquationSample> sampleEquationCurve(const EquationCurveInput& in) {
    using R = Result<EquationSample>;
    if (!std::isfinite(in.t0) || !std::isfinite(in.t1)) return Result<EquationSample>::failure(ErrorCode::InvalidInput, "the range of the parameter must be finite numbers");
    if (!(in.t1 > in.t0)) return Result<EquationSample>::failure(ErrorCode::InvalidInput, "the parameter range must satisfy t0 < t1, got [" + num(in.t0) + ", " + num(in.t1) + "]");
    if (in.mode == EquationMode::Polar && in.t1 - in.t0 > 3600.0) return Result<EquationSample>::failure(ErrorCode::InvalidInput, "the angle range of a polar curve is at most 3600 degrees, got " + num(in.t1 - in.t0));
    if (!std::isfinite(in.tolerance) || in.tolerance < kEquationMinTolerance) {
        return Result<EquationSample>::failure(ErrorCode::InvalidInput, "the deviation tolerance must be a number of at least " + num(kEquationMinTolerance) + " mm, got " + num(in.tolerance));
    }
    if (in.segments < 4 || in.segments > kEquationMaxSegments) {
        return Result<EquationSample>::failure(ErrorCode::InvalidInput, "the number of segments must be between 4 and " + std::to_string(kEquationMaxSegments) + ", got " + std::to_string(in.segments));
    }
    const std::string param = in.mode == EquationMode::Cartesian ? "x" : "t";
    Compiled a, b;
    if (in.mode == EquationMode::Cartesian) {
        auto c = compile(in.y, "y(x)", param, in);
        if (!c) return R::failure(c.error().code, c.error().message);
        a = c.value();
    } else if (in.mode == EquationMode::Parametric) {
        auto cx = compile(in.x, "x(t)", param, in);
        if (!cx) return R::failure(cx.error().code, cx.error().message);
        auto cy = compile(in.y, "y(t)", param, in);
        if (!cy) return R::failure(cy.error().code, cy.error().message);
        a = cx.value();
        b = cy.value();
    } else {
        auto c = compile(in.r, "r(t)", param, in);
        if (!c) return R::failure(c.error().code, c.error().message);
        a = c.value();
    }
    Curve curve(in, a, b);
    auto first = curve.at(in.t0);
    if (!first) return R::failure(first.error().code, first.error().message);
    auto last = curve.at(in.t1);
    if (!last) return R::failure(last.error().code, last.error().message);
    const bool meet = std::hypot(first.value().x - last.value().x, first.value().y - last.value().y) <= in.tolerance;
    const bool selfClosed = in.closed && meet;
    const std::optional<double> startAngle = curve.direction(true);
    const std::optional<double> endAngle = curve.direction(false);

    double best = std::numeric_limits<double>::infinity();
    int n = in.segments;
    for (;;) {
        std::vector<Point2> pts(static_cast<std::size_t>(n) + 1);
        for (int i = 0; i <= n; ++i) {
            auto p = curve.at(i == n ? in.t1 : in.t0 + (in.t1 - in.t0) * i / n);
            if (!p) return R::failure(p.error().code, p.error().message);
            pts[i] = p.value();
        }
        if (selfClosed) pts[n] = pts[0];
        auto f = fit(pts, startAngle, endAngle);
        if (!f) return R::failure(f.error().code, f.error().message);
        const occ::handle<Geom2d_BSplineCurve>& spline = f.value().curve;
        const std::vector<double>& u = f.value().params;

        // Deviation: analytic points between the samples (quarters and the middle of each segment), each measured
        // against the spline near the place where it is expected.
        Geom2dAdaptor_Curve adaptor(spline);
        double dev = 0.0;
        for (int i = 0; i < n && dev <= in.tolerance; ++i) {
            const double lo = u[std::max(0, i - 1)], hi = u[std::min(n, i + 2)];
            for (int q = 1; q <= 3 && dev <= in.tolerance; ++q) {
                auto p = curve.at(in.t0 + (in.t1 - in.t0) * (i + q * 0.25) / n);
                if (!p) return R::failure(p.error().code, p.error().message);
                const gp_Pnt2d target(p.value().x, p.value().y);
                const double guess = u[i] + (u[i + 1] - u[i]) * q * 0.25;
                double d = target.Distance(spline->Value(guess));
                try {
                    Geom2dAPI_ProjectPointOnCurve proj(target, spline, lo, hi);
                    if (proj.NbPoints() > 0) d = std::min(d, proj.LowerDistance());
                } catch (const Standard_Failure&) {
                    // the distance to the guessed point stays (an upper bound)
                }
                dev = std::max(dev, d);
            }
        }
        best = std::min(best, dev);
        if (dev <= in.tolerance) {
            EquationSample out;
            out.points = std::move(pts);
            out.closedByCurve = selfClosed;
            out.startAngle = startAngle;
            out.endAngle = endAngle;
            out.segments = n;
            out.deviation = dev;
            out.length = GCPnts_AbscissaPoint::Length(adaptor);
            for (int i = 0; i <= n; ++i) out.parameters.push_back(i == n ? in.t1 : in.t0 + (in.t1 - in.t0) * i / n);
            // Document variables the equation uses (the parameter is not one, even when a variable has its name).
            std::set<std::string> used;
            for (const Compiled* e : {&a, &b}) {
                for (const std::string& name : e->names) {
                    if (name != param && in.variables.count(name)) used.insert(name);
                }
            }
            out.variablesUsed.assign(used.begin(), used.end());
            if (in.linkVariables && !used.empty()) {
                out.linked = true;
                const std::size_t count = static_cast<std::size_t>(n) + 1 - (selfClosed ? 1 : 0);
                for (std::size_t i = 0; i < count; ++i) {
                    auto [px, py] = pointExpression(in.mode, a, b, param, out.parameters[i]);
                    out.pointX.push_back(std::move(px));
                    out.pointY.push_back(std::move(py));
                }
                if (startAngle) out.startAngleExpr = directionExpression(in.mode, a, b, param, in.t0, in.t1, true);
                if (endAngle) out.endAngleExpr = directionExpression(in.mode, a, b, param, in.t0, in.t1, false);
            }
            return out;
        }
        if (n >= kEquationMaxSegments) {
            return Result<EquationSample>::failure(ErrorCode::InvalidInput, "the curve cannot be approximated within " + num(in.tolerance) + " mm by " + std::to_string(kEquationMaxSegments) +
                                        " segments: the best deviation is " + num(best) + " mm");
        }
        n = std::min(kEquationMaxSegments, n * 2);
    }
}

Result<SketchEquationResult> addEquationCurve(const SketchData& data, const EquationCurveInput& input) {
    auto sampled = sampleEquationCurve(input);
    if (!sampled) return Result<SketchEquationResult>::failure(sampled.error().code, sampled.error().message);
    SketchEquationResult out;
    out.data = data;
    out.sample = std::move(sampled).value();
    const EquationSample& s = out.sample;
    const int firstPoint = static_cast<int>(out.data.points.size());
    const std::size_t count = s.points.size() - (s.closedByCurve ? 1 : 0);
    for (std::size_t i = 0; i < count; ++i) {
        if (s.linked) out.data.points.push_back({s.pointX[i], s.pointY[i], true});
        else out.data.points.push_back({exact(s.points[i].x), exact(s.points[i].y), true});
        out.points.push_back(firstPoint + static_cast<int>(i));
    }
    SketchGeometryDef spline;
    spline.type = SketchGeometryType::InterpolatedSpline;
    spline.poles = out.points;
    if (s.closedByCurve) spline.poles.push_back(out.points.front());
    if (s.startAngle) spline.tangents.push_back({0, s.linked ? s.startAngleExpr : exact(*s.startAngle), "1"});
    if (s.endAngle) spline.tangents.push_back({static_cast<int>(spline.poles.size()) - 1, s.linked ? s.endAngleExpr : exact(*s.endAngle), "1"});
    out.data.geometry.push_back(spline);
    out.curve = static_cast<SketchEntityId>(out.data.geometry.size());
    if (input.closed && !s.closedByCurve) {
        SketchGeometryDef line;
        line.type = SketchGeometryType::Line;
        line.start = out.points.back();
        line.end = out.points.front();
        out.data.geometry.push_back(line);
        out.closingLine = static_cast<SketchEntityId>(out.data.geometry.size());
    }
    return out;
}

}  // namespace bendcore::modeling
