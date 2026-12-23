// Motion study in the assembly document (C2, docs/assembly/MOTION.md): motors, probes and keyframes stored in
// the document (format v19), laws of the motors and the measurement of a drivable mate.

#include <bendcore/assembly_v2/motion.hpp>
#include <bendcore/formula.hpp>
#include <bendcore/modeling/saved_views.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <set>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

namespace {

Status fail(std::string message) { return Status::failure(ErrorCode::InvalidInput, std::move(message)); }

bool finite(const Vec3& v) { return v.allFinite(); }

// Names of the variables an expression uses (without the leading '$').
void collectVariables(const formula::ASTNodePtr& node, std::set<std::string>& out) {
    if (!node) return;
    switch (node->type) {
        case formula::ASTNode::Variable: {
            std::string name = node->variable_name;
            if (!name.empty() && name[0] == '$') name.erase(0, 1);
            out.insert(name);
            break;
        }
        case formula::ASTNode::UnaryOpNode: collectVariables(node->unary_operand, out); break;
        case formula::ASTNode::BinaryOpNode:
            collectVariables(node->left_operand, out);
            collectVariables(node->right_operand, out);
            break;
        case formula::ASTNode::FunctionCall:
            for (const auto& a : node->function_args) collectVariables(a, out);
            break;
        default: break;
    }
}

Result<formula::ASTNodePtr> parseLawExpression(const std::string& text) {
    if (text.find_first_not_of(" \t\r\n") == std::string::npos)
        return Error{ErrorCode::InvalidInput, "motion law: the expression is empty"};
    formula::ASTNodePtr ast;
    try {
        ast = formula::FormulaParser::parse(text);
    } catch (const std::exception& e) {
        return Error{ErrorCode::InvalidInput, std::string("motion law: expression '") + text + "': " + e.what()};
    }
    if (const std::string problem = formula::validate(ast); !problem.empty())
        return Error{ErrorCode::InvalidInput, "motion law: expression '" + text + "': " + problem};
    std::set<std::string> vars;
    collectVariables(ast, vars);
    for (const std::string& v : vars)
        if (v != "t" && v != "pi")
            return Error{ErrorCode::InvalidInput, "motion law: unknown variable '" + v + "' (only $t and pi are available)"};
    return ast;
}

double hermite(double t0, double v0, double m0, double t1, double v1, double m1, double t) {
    const double h = t1 - t0;
    const double u = (t - t0) / h;
    const double u2 = u * u, u3 = u2 * u;
    return (2 * u3 - 3 * u2 + 1) * v0 + (u3 - 2 * u2 + u) * h * m0 + (-2 * u3 + 3 * u2) * v1 + (u3 - u2) * h * m1;
}

}  // namespace

const char* toString(MotionLawKind kind) noexcept {
    switch (kind) {
        case MotionLawKind::Constant: return "constant";
        case MotionLawKind::Table: return "table";
        case MotionLawKind::Expression: return "expression";
    }
    return "constant";
}

std::optional<MotionLawKind> motionLawKindFromString(const std::string& text) {
    for (MotionLawKind k : {MotionLawKind::Constant, MotionLawKind::Table, MotionLawKind::Expression})
        if (text == toString(k)) return k;
    return std::nullopt;
}

const char* toString(MotorKind kind) noexcept { return kind == MotorKind::Rotary ? "rotary" : "linear"; }

const char* toString(AnimationEase ease) noexcept { return ease == AnimationEase::Smooth ? "smooth" : "linear"; }

std::optional<AnimationEase> animationEaseFromString(const std::string& text) {
    if (text == "linear") return AnimationEase::Linear;
    if (text == "smooth") return AnimationEase::Smooth;
    return std::nullopt;
}

Status validateLaw(const MotionLaw& law) {
    switch (law.kind) {
        case MotionLawKind::Constant:
            if (!std::isfinite(law.start) || !std::isfinite(law.speed)) return fail("motion law: start and speed must be finite");
            return std::monostate{};
        case MotionLawKind::Table: {
            if (law.table.empty()) return fail("motion law: the table needs at least one point");
            for (std::size_t i = 0; i < law.table.size(); ++i) {
                if (!std::isfinite(law.table[i].time) || !std::isfinite(law.table[i].value))
                    return fail("motion law: table point " + std::to_string(i + 1) + " is not finite");
                if (i > 0 && !(law.table[i].time > law.table[i - 1].time))
                    return fail("motion law: table times must increase (point " + std::to_string(i + 1) + ")");
            }
            return std::monostate{};
        }
        case MotionLawKind::Expression: {
            auto ast = parseLawExpression(law.expression);
            if (!ast) return ast.error();
            return std::monostate{};
        }
    }
    return fail("motion law: unknown kind");
}

Result<double> evaluateLaw(const MotionLaw& law, double t) {
    if (!std::isfinite(t)) return Error{ErrorCode::InvalidInput, "motion law: the time is not finite"};
    switch (law.kind) {
        case MotionLawKind::Constant: return law.start + law.speed * t;
        case MotionLawKind::Table: {
            const auto& p = law.table;
            if (p.empty()) return Error{ErrorCode::InvalidInput, "motion law: the table is empty"};
            if (t <= p.front().time) return p.front().value;
            if (t >= p.back().time) return p.back().value;
            const auto hi = std::upper_bound(p.begin(), p.end(), t, [](double x, const MotionTablePoint& q) { return x < q.time; });
            const std::size_t i1 = static_cast<std::size_t>(hi - p.begin());
            const std::size_t i0 = i1 - 1;
            if (!law.smooth) {
                const double u = (t - p[i0].time) / (p[i1].time - p[i0].time);
                return p[i0].value + u * (p[i1].value - p[i0].value);
            }
            auto slope = [&](std::size_t i) {
                const std::size_t a = i == 0 ? 0 : i - 1;
                const std::size_t b = i + 1 < p.size() ? i + 1 : i;
                return (p[b].value - p[a].value) / (p[b].time - p[a].time);
            };
            return hermite(p[i0].time, p[i0].value, slope(i0), p[i1].time, p[i1].value, slope(i1), t);
        }
        case MotionLawKind::Expression: {
            auto ast = parseLawExpression(law.expression);
            if (!ast) return ast.error();
            formula::EvaluationContext ec;
            ec.variables["t"] = t;
            ec.variables["$t"] = t;
            ec.variables["pi"] = std::numbers::pi;
            ec.variables["$pi"] = std::numbers::pi;
            double v = 0.0;
            try {
                v = formula::FormulaEvaluator::evaluate(ast.value(), ec);
            } catch (const std::exception& e) {
                return Error{ErrorCode::InvalidInput, std::string("motion law: expression '") + law.expression + "' at t = " +
                                                          std::to_string(t) + ": " + e.what()};
            }
            if (!std::isfinite(v))
                return Error{ErrorCode::InvalidInput, "motion law: expression '" + law.expression + "' is not finite at t = " + std::to_string(t)};
            return v;
        }
    }
    return Error{ErrorCode::InvalidInput, "motion law: unknown kind"};
}

std::optional<MotorKind> motorKindOf(const MateSpec& spec) {
    if (spec.type == MateType::Angle && spec.extra.size() == 1) return MotorKind::Rotary;
    if (spec.type == MateType::Distance) return MotorKind::Linear;
    return std::nullopt;
}

Result<double> measureMate(const AssemblyDocument& document, MateId id) {
    const DocumentMate* m = document.findMate(id);
    if (!m) return Error{ErrorCode::InvalidInput, "unknown mate " + std::to_string(id)};
    const auto kind = motorKindOf(m->spec);
    if (!kind) return Error{ErrorCode::InvalidInput, "mate " + std::to_string(id) + " is not an oriented angle or a distance"};
    auto ea = document.worldEntity(m->spec.a);
    if (!ea) return ea.error();
    auto eb = document.worldEntity(m->spec.b);
    if (!eb) return eb.error();
    if (*kind == MotorKind::Rotary) {
        auto ek = document.worldEntity(m->spec.extra[0]);
        if (!ek) return ek.error();
        if (!ea.value().hasDirection() || !eb.value().hasDirection() || !ek.value().hasDirection())
            return Error{ErrorCode::InvalidInput, "mate " + std::to_string(id) + ": the references need a direction"};
        const Vec3 da = ea.value().direction, db = eb.value().direction, k = ek.value().direction;
        const double angle = std::atan2(k.dot(da.cross(db)), da.dot(db));
        const double sigma = m->spec.alignment == Alignment::AntiAligned ? -1.0 : 1.0;
        return sigma * angle * 180.0 / std::numbers::pi;
    }
    const Entity& a = ea.value();
    const Entity& b = eb.value();
    if (a.isPointLike() && b.isPointLike()) return (a.point - b.point).norm();
    if (b.type == EntityType::Plane) return b.direction.dot(a.point - b.point);
    if (a.type == EntityType::Plane) return a.direction.dot(b.point - a.point);
    return Error{ErrorCode::InvalidInput, "mate " + std::to_string(id) + ": the distance references are not a point and a plane"};
}

// ---------------------------------------------------------------- document

Status AssemblyDocument::setMateValue(MateId id, double value) {
    if (!std::isfinite(value)) return fail("mate value must be finite");
    for (DocumentMate& m : mates_)
        if (m.id == id) {
            m.spec.value = value;
            return std::monostate{};
        }
    return fail("unknown root mate " + std::to_string(id));
}

namespace {

Status checkMotor(const AssemblyDocument& doc, const AssemblyMotor& motor) {
    const DocumentMate* m = doc.findMate(motor.mate);
    if (!m || doc.mateContainer(motor.mate) != doc.root())
        return fail("motor: mate " + std::to_string(motor.mate) + " is not a mate of the assembly");
    if (!motorKindOf(m->spec))
        return fail("motor: mate " + std::to_string(motor.mate) + " (" + toString(m->spec.type) +
                    ") cannot be driven: a rotary motor needs an oriented angle (with a reference direction), a linear one a distance");
    return validateLaw(motor.law);
}

}  // namespace

Result<std::string> AssemblyDocument::addMotor(AssemblyMotor motor) {
    if (auto st = checkMotor(*this, motor); !st) return st.error();
    std::vector<std::string> taken;
    for (const AssemblyMotor& e : motors_) {
        taken.push_back(e.id);
        if (e.mate == motor.mate) return Error{ErrorCode::InvalidInput, "motor: mate " + std::to_string(motor.mate) + " already has the motor '" + e.id + "'"};
    }
    if (motor.id.empty()) motor.id = modeling::nextSavedId("Motor", taken);
    else if (std::find(taken.begin(), taken.end(), motor.id) != taken.end())
        return Error{ErrorCode::InvalidInput, "motor '" + motor.id + "' already exists"};
    if (motor.name.empty()) motor.name = motor.id;
    const std::string id = motor.id;
    motors_.push_back(std::move(motor));
    return id;
}

Status AssemblyDocument::editMotor(const std::string& id, AssemblyMotor motor) {
    auto it = std::find_if(motors_.begin(), motors_.end(), [&](const AssemblyMotor& e) { return e.id == id; });
    if (it == motors_.end()) return fail("no motor '" + id + "'");
    if (auto st = checkMotor(*this, motor); !st) return st;
    for (const AssemblyMotor& e : motors_)
        if (e.id != id && e.mate == motor.mate) return fail("motor: mate " + std::to_string(motor.mate) + " already has the motor '" + e.id + "'");
    motor.id = id;
    if (motor.name.empty()) motor.name = id;
    *it = std::move(motor);
    return std::monostate{};
}

Status AssemblyDocument::removeMotor(const std::string& id) {
    auto it = std::find_if(motors_.begin(), motors_.end(), [&](const AssemblyMotor& e) { return e.id == id; });
    if (it == motors_.end()) return fail("no motor '" + id + "'");
    motors_.erase(it);
    return std::monostate{};
}

Status AssemblyDocument::setMotionStudy(MotionStudySettings settings) {
    if (!std::isfinite(settings.duration) || !(settings.duration > 0.0)) return fail("motion study: the duration must be positive");
    if (settings.steps < 1 || settings.steps > 100000) return fail("motion study: the number of steps must be 1..100000");
    std::vector<std::string> taken;
    for (const MotionProbe& p : settings.probes)
        if (!p.id.empty()) taken.push_back(p.id);
    for (MotionProbe& p : settings.probes) {
        if (p.id.empty()) {
            p.id = modeling::nextSavedId("Probe", taken);
            taken.push_back(p.id);
        }
    }
    std::set<std::string> seen;
    for (MotionProbe& p : settings.probes) {
        if (!seen.insert(p.id).second) return fail("motion study: probe '" + p.id + "' is repeated");
        if (!finite(p.point)) return fail("motion study: probe '" + p.id + "' has a non-finite point");
        if (p.path.empty() || !worldPlacement(p.path)) return fail("motion study: probe '" + p.id + "' is on a component that does not exist");
        if (p.name.empty()) p.name = p.id;
    }
    motionStudy_ = std::move(settings);
    return std::monostate{};
}

Status AssemblyDocument::setAnimation(AssemblyAnimation animation) {
    if (!std::isfinite(animation.fps) || !(animation.fps > 0.0) || animation.fps > 240.0) return fail("animation: fps must lie in (0, 240]");
    double last = -1.0;
    for (std::size_t k = 0; k < animation.keyframes.size(); ++k) {
        AnimationKeyframe& f = animation.keyframes[k];
        const std::string what = "animation: keyframe " + std::to_string(k + 1);
        if (!std::isfinite(f.time) || f.time < 0.0) return fail(what + ": the time must be finite and not negative");
        if (!(f.time > last)) return fail(what + ": the times of the keyframes must increase");
        last = f.time;
        std::set<OccurrenceId> seen;
        for (auto& [id, t] : f.placements) {
            if (!findOccurrence(id) || !seen.insert(id).second) return fail(what + ": occurrence " + std::to_string(id) + " does not exist or is repeated");
            if (!t.position.allFinite() || !t.rotation.coeffs().allFinite() || t.rotation.norm() < 1e-9) return fail(what + ": a placement is not finite");
            t.rotation.normalize();
        }
        seen.clear();
        for (const auto& [id, v] : f.visibility)
            if (!findOccurrence(id) || !seen.insert(id).second) return fail(what + ": occurrence " + std::to_string(id) + " does not exist or is repeated");
        if (f.camera) {
            const AnimationCamera& c = *f.camera;
            if (!finite(c.position) || !finite(c.target) || !finite(c.up) || !std::isfinite(c.fov) || !(c.fov > 0.0 && c.fov < 180.0))
                return fail(what + ": the camera is not finite (fov must lie in (0, 180))");
            if ((c.position - c.target).norm() < 1e-9 || c.up.norm() < 1e-9) return fail(what + ": the camera position equals the target, or the up vector is zero");
        }
        if (f.explode && (f.explode->view < -1 || !std::isfinite(f.explode->progress) || f.explode->progress < 0.0))
            return fail(what + ": the exploded view is invalid");
    }
    animation_ = std::move(animation);
    return std::monostate{};
}

}  // namespace bendcore::assembly_v2
