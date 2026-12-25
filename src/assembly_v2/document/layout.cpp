// Layout sketch of an assembly (B2, docs/assembly/SKELETON.md): kinematics of the block instances as rigid bodies
// in the plane (Levenberg-Marquardt on the sketch constraints) and the parts and components made from the blocks.

#include <bendcore/assembly_v2/assembly_document.hpp>
#include <bendcore/formula.hpp>
#include <bendcore/modeling/part_features.hpp>
#include <bendcore/modeling/part_sketch.hpp>

#include <Eigen/Dense>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>
#include <set>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;
using modeling::SketchConstraintType;
using modeling::SketchData;
using modeling::SketchEntityId;
using modeling::SketchGeometryType;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTolerance = 1e-7;

struct InputProblem {
    std::string message;
};

double value(const std::string& text, const std::string& what) {
    try {
        auto ast = formula::FormulaParser::parse(text);
        if (!ast) throw InputProblem{what + ": empty expression"};
        formula::EvaluationContext context;
        const double v = formula::FormulaEvaluator::evaluate(ast, context);
        if (!std::isfinite(v)) throw InputProblem{what + " '" + text + "' is not finite"};
        return v;
    } catch (const InputProblem&) {
        throw;
    } catch (const std::exception& e) {
        throw InputProblem{what + " '" + text + "': " + e.what()};
    }
}

// Plain decimal notation: the formula parser does not read exponents.
std::string numberText(double v) {
    char buf[400];
    std::snprintf(buf, sizeof buf, "%.13f", std::abs(v) < 5e-14 ? 0.0 : v);
    std::string out = buf;
    out.erase(out.find_last_not_of('0') + 1);
    if (!out.empty() && out.back() == '.') out.pop_back();
    return out;
}

struct Body {
    std::size_t geometry = 0;
    int block = -1;
    int origin = -1;  // data point of the block origin
    double scale = 1.0;
    std::vector<Eigen::Vector2d> local;  // block points, scaled
    int unknown = 0;                     // x, y, angle (radians) at unknown, unknown + 1, unknown + 2
};

// A point of the layout: a point of a body (local), a free point (unknowns) or a constant.
struct PointRef {
    int body = -1;
    Eigen::Vector2d local = Eigen::Vector2d::Zero();
    int unknown = -1;
    Eigen::Vector2d constant = Eigen::Vector2d::Zero();
};

struct Mechanism {
    const SketchData& data;
    std::vector<Body> bodies;
    std::vector<int> freeUnknown;  // by data point: first unknown of a free point, -1 otherwise
    std::vector<int> originOf;     // by data point: body with the origin at the point, -1
    std::vector<Eigen::Vector2d> pointValue;
    Eigen::VectorXd x;
    // A soft target of a drag: |point - target| * weight joins the residuals (not part of the constraints).
    struct Soft {
        PointRef point;
        Eigen::Vector2d target = Eigen::Vector2d::Zero();
        double weight = 0.0;
    };
    std::optional<Soft> soft;

    explicit Mechanism(const SketchData& d) : data(d) {
        const std::size_t np = d.points.size();
        freeUnknown.assign(np, -1);
        originOf.assign(np, -1);
        for (std::size_t k = 0; k < np; ++k)
            pointValue.emplace_back(value(d.points[k].x, "point " + std::to_string(k) + " x"),
                                    value(d.points[k].y, "point " + std::to_string(k) + " y"));
        std::vector<double> state;
        for (std::size_t g = 0; g < d.geometry.size(); ++g) {
            const modeling::SketchGeometryDef& def = d.geometry[g];
            if (def.type != SketchGeometryType::BlockInstance) continue;
            const std::string where = "block instance " + std::to_string(g + 1);
            if (def.block < 0 || static_cast<std::size_t>(def.block) >= d.blocks.size()) throw InputProblem{where + ": the block does not exist"};
            if (def.center < 0 || static_cast<std::size_t>(def.center) >= np) throw InputProblem{where + ": the origin point does not exist"};
            if (originOf[static_cast<std::size_t>(def.center)] >= 0) throw InputProblem{where + ": two blocks share the origin point"};
            Body body;
            body.geometry = g;
            body.block = def.block;
            body.origin = def.center;
            body.scale = value(def.scale, where + " scale");
            if (!(body.scale > 0.0)) throw InputProblem{where + ": the scale must be positive"};
            const modeling::SketchBlockDef& blk = d.blocks[static_cast<std::size_t>(def.block)];
            for (std::size_t j = 0; j < blk.points.size(); ++j)
                body.local.emplace_back(body.scale * value(blk.points[j].x, where + " point x"),
                                        body.scale * value(blk.points[j].y, where + " point y"));
            body.unknown = static_cast<int>(state.size());
            originOf[static_cast<std::size_t>(def.center)] = static_cast<int>(bodies.size());
            const Eigen::Vector2d o = pointValue[static_cast<std::size_t>(def.center)];
            state.insert(state.end(), {o.x(), o.y(), value(def.angle, where + " angle") * kPi / 180.0});
            bodies.push_back(std::move(body));
        }
        if (bodies.empty()) throw InputProblem{"the layout has no block instance"};
        for (std::size_t k = 0; k < np; ++k) {
            if (d.points[k].fixed || originOf[k] >= 0) continue;
            freeUnknown[k] = static_cast<int>(state.size());
            state.push_back(pointValue[k].x());
            state.push_back(pointValue[k].y());
        }
        x = Eigen::Map<Eigen::VectorXd>(state.data(), static_cast<Eigen::Index>(state.size()));
    }

    PointRef point(int operand) const {
        PointRef r;
        if (operand >= modeling::kSketchGroupBase) {
            const std::size_t g = static_cast<std::size_t>(operand / modeling::kSketchGroupBase) - 1;
            const std::size_t j = static_cast<std::size_t>(operand % modeling::kSketchGroupBase);
            for (std::size_t b = 0; b < bodies.size(); ++b)
                if (bodies[b].geometry == g && j < bodies[b].local.size()) {
                    r.body = static_cast<int>(b);
                    r.local = bodies[b].local[j];
                    return r;
                }
            throw InputProblem{"there is no block point " + std::to_string(operand)};
        }
        if (operand < 0 || static_cast<std::size_t>(operand) >= data.points.size()) throw InputProblem{"there is no point " + std::to_string(operand)};
        const std::size_t k = static_cast<std::size_t>(operand);
        if (originOf[k] >= 0) r.body = originOf[k];
        else if (freeUnknown[k] >= 0) r.unknown = freeUnknown[k];
        else r.constant = pointValue[k];
        return r;
    }

    // Ends of a line: a data line (entity g + 1) or a line of a block instance ((g + 1) * base + k + 1).
    std::pair<PointRef, PointRef> line(int operand) const {
        if (operand >= modeling::kSketchGroupBase) {
            const std::size_t g = static_cast<std::size_t>(operand / modeling::kSketchGroupBase) - 1;
            const std::size_t k = static_cast<std::size_t>(operand % modeling::kSketchGroupBase) - 1;
            if (g < data.geometry.size() && data.geometry[g].type == SketchGeometryType::BlockInstance) {
                const auto& blk = data.blocks[static_cast<std::size_t>(data.geometry[g].block)];
                if (k < blk.geometry.size() && blk.geometry[k].type == SketchGeometryType::Line) {
                    const int base = static_cast<int>(g + 1) * modeling::kSketchGroupBase;
                    return {point(base + blk.geometry[k].start), point(base + blk.geometry[k].end)};
                }
            }
        } else if (operand >= 1 && static_cast<std::size_t>(operand) <= data.geometry.size() &&
                   data.geometry[static_cast<std::size_t>(operand - 1)].type == SketchGeometryType::Line) {
            const auto& g = data.geometry[static_cast<std::size_t>(operand - 1)];
            return {point(g.start), point(g.end)};
        }
        throw InputProblem{"entity " + std::to_string(operand) + " is not a line"};
    }

    Eigen::Vector2d at(const PointRef& r, const Eigen::VectorXd& s) const {
        if (r.body >= 0) {
            const Body& b = bodies[static_cast<std::size_t>(r.body)];
            const double c = std::cos(s[b.unknown + 2]), n = std::sin(s[b.unknown + 2]);
            return {s[b.unknown] + c * r.local.x() - n * r.local.y(), s[b.unknown + 1] + n * r.local.x() + c * r.local.y()};
        }
        if (r.unknown >= 0) return {s[r.unknown], s[r.unknown + 1]};
        return r.constant;
    }

    std::vector<double> residuals(const Eigen::VectorXd& s) const {
        std::vector<double> out;
        // A fixed origin point pins the body there (a revolute joint with the ground).
        for (const Body& b : bodies)
            if (data.points[static_cast<std::size_t>(b.origin)].fixed) {
                const Eigen::Vector2d p = pointValue[static_cast<std::size_t>(b.origin)];
                out.push_back(s[b.unknown] - p.x());
                out.push_back(s[b.unknown + 1] - p.y());
            }
        for (std::size_t i = 0; i < data.constraints.size(); ++i) {
            const modeling::SketchConstraintDef& c = data.constraints[i];
            if (c.driven) continue;
            const std::string where = "constraint " + std::to_string(i + 1);
            auto number = [&] { return value(c.value, where + " value"); };
            auto direction = [&](int operand) -> Eigen::Vector2d {
                const auto [a, b] = line(operand);
                const Eigen::Vector2d d = at(b, s) - at(a, s);
                const double n = d.norm();
                if (n < 1e-12) throw InputProblem{where + ": a line of zero length"};
                return d / n;
            };
            switch (c.type) {
                case SketchConstraintType::Coincident: {
                    const Eigen::Vector2d d = at(point(c.b), s) - at(point(c.a), s);
                    out.push_back(d.x());
                    out.push_back(d.y());
                    break;
                }
                case SketchConstraintType::Fix: {
                    const PointRef p = point(c.a);
                    const Eigen::Vector2d d = at(p, s) - at(p, x);
                    out.push_back(d.x());
                    out.push_back(d.y());
                    break;
                }
                case SketchConstraintType::Distance: out.push_back((at(point(c.b), s) - at(point(c.a), s)).norm() - number()); break;
                case SketchConstraintType::DistanceX: out.push_back(at(point(c.b), s).x() - at(point(c.a), s).x() - number()); break;
                case SketchConstraintType::DistanceY: out.push_back(at(point(c.b), s).y() - at(point(c.a), s).y() - number()); break;
                case SketchConstraintType::Horizontal: out.push_back(at(point(c.b), s).y() - at(point(c.a), s).y()); break;
                case SketchConstraintType::Vertical: out.push_back(at(point(c.b), s).x() - at(point(c.a), s).x()); break;
                case SketchConstraintType::PointOnLine:
                case SketchConstraintType::PointOn: {
                    const auto [a, b] = line(c.b);
                    const Eigen::Vector2d d = direction(c.b), r = at(point(c.a), s) - at(a, s);
                    out.push_back(d.x() * r.y() - d.y() * r.x());
                    break;
                }
                case SketchConstraintType::Parallel: {
                    const Eigen::Vector2d a = direction(c.a), b = direction(c.b);
                    out.push_back(a.x() * b.y() - a.y() * b.x());
                    break;
                }
                case SketchConstraintType::Perpendicular: out.push_back(direction(c.a).dot(direction(c.b))); break;
                case SketchConstraintType::Angle: {
                    const Eigen::Vector2d a = direction(c.a), b = direction(c.b);
                    const double now = std::atan2(a.x() * b.y() - a.y() * b.x(), a.dot(b));
                    out.push_back(std::remainder(now - number() * kPi / 180.0, 2.0 * kPi));
                    break;
                }
                default: throw InputProblem{where + ": a layout supports coincident, fix, distance, horizontal, vertical, "
                                                    "point on line, parallel, perpendicular and angle constraints only"};
            }
        }
        if (soft) {
            const Eigen::Vector2d d = (at(soft->point, s) - soft->target) * soft->weight;
            out.push_back(d.x());
            out.push_back(d.y());
        }
        return out;
    }

    Eigen::VectorXd vector(const Eigen::VectorXd& s) const {
        const std::vector<double> r = residuals(s);
        return Eigen::Map<const Eigen::VectorXd>(r.data(), static_cast<Eigen::Index>(r.size()));
    }

    Eigen::MatrixXd jacobian(const Eigen::VectorXd& s, Eigen::Index rows) const {
        Eigen::MatrixXd j(rows, s.size());
        for (Eigen::Index k = 0; k < s.size(); ++k) {
            const double h = 1e-6 * std::max(1.0, std::abs(s[k]));
            Eigen::VectorXd a = s, b = s;
            a[k] += h;
            b[k] -= h;
            j.col(k) = (vector(a) - vector(b)) / (2.0 * h);
        }
        return j;
    }

    LayoutSolution solve() {
        Eigen::VectorXd s = x;
        Eigen::VectorXd r = vector(s);
        double lambda = 1e-6;
        for (int it = 0; it < 200 && r.size() > 0 && r.norm() > 1e-11; ++it) {
            const Eigen::MatrixXd j = jacobian(s, r.size());
            Eigen::MatrixXd h = j.transpose() * j;
            h.diagonal().array() += lambda;
            const Eigen::VectorXd step = h.ldlt().solve(-(j.transpose() * r));
            const Eigen::VectorXd next = s + step;
            const Eigen::VectorXd rn = vector(next);
            if (rn.norm() < r.norm()) {
                s = next;
                r = rn;
                lambda = std::max(lambda / 4.0, 1e-12);
            } else {
                lambda *= 8.0;
                if (lambda > 1e10) break;
            }
        }
        LayoutSolution out;
        out.residual = r.size() > 0 ? r.norm() : 0.0;
        out.converged = out.residual <= kTolerance;
        int rank = 0;
        if (r.size() > 0) {
            Eigen::JacobiSVD<Eigen::MatrixXd> svd(jacobian(s, r.size()));
            const auto& sv = svd.singularValues();
            const double limit = 1e-6 * std::max(1.0, sv.size() > 0 ? sv[0] : 0.0);
            for (Eigen::Index k = 0; k < sv.size(); ++k)
                if (sv[k] > limit) ++rank;
        }
        out.dof = static_cast<int>(s.size()) - rank;
        out.redundant = static_cast<int>(r.size()) - rank;
        for (const Body& b : bodies) {
            LayoutPose pose;
            pose.instance = static_cast<SketchEntityId>(b.geometry + 1);
            pose.block = b.block;
            pose.x = s[b.unknown];
            pose.y = s[b.unknown + 1];
            pose.angle = std::remainder(s[b.unknown + 2], 2.0 * kPi) * 180.0 / kPi;
            out.poses.push_back(pose);
        }
        x = s;
        return out;
    }

    // Drags the point of the body to the target: a soft pull with a falling weight (warm start from the current
    // positions, so the branch of the mechanism does not change), then the hard constraints alone again, so that
    // they hold to the tolerance. A target out of reach ends at the nearest point of the reachable set: the error of
    // the last pull is of the order weight^2 * distance, about 1e-9 mm.
    LayoutSolution drag(const PointRef& point, const Eigen::Vector2d& target) {
        for (const double weight : {1e-1, 1e-2, 1e-3, 1e-4, 1e-5}) {
            soft = Soft{point, target, weight};
            solve();
        }
        soft.reset();
        return solve();
    }

    void write(SketchData& into) const {
        for (const Body& b : bodies) {
            into.points[static_cast<std::size_t>(b.origin)].x = numberText(x[b.unknown]);
            into.points[static_cast<std::size_t>(b.origin)].y = numberText(x[b.unknown + 1]);
            into.geometry[b.geometry].angle = numberText(std::remainder(x[b.unknown + 2], 2.0 * kPi) * 180.0 / kPi);
        }
        for (std::size_t k = 0; k < freeUnknown.size(); ++k)
            if (freeUnknown[k] >= 0) {
                into.points[k].x = numberText(x[freeUnknown[k]]);
                into.points[k].y = numberText(x[freeUnknown[k] + 1]);
            }
    }
};

bool isDimension(SketchConstraintType type) {
    return type == SketchConstraintType::Distance || type == SketchConstraintType::DistanceX ||
           type == SketchConstraintType::DistanceY || type == SketchConstraintType::Angle;
}

// The sketch of a block as the profile of its part: the block points pinned, the curves as they are.
SketchData blockSketch(const modeling::SketchBlockDef& block) {
    SketchData data;
    data.points = block.points;
    for (modeling::SketchPointDef& p : data.points) p.fixed = true;
    data.geometry = block.geometry;
    return data;
}

Transform poseTransform(const LayoutPose& pose, double z) {
    Transform t;
    t.position = Vec3(pose.x, pose.y, z);
    t.rotation = Quat(Eigen::AngleAxisd(pose.angle * kPi / 180.0, Vec3::UnitZ()));
    return t;
}

}  // namespace

Result<LayoutSolution> solveLayoutSketch(const SketchData& data, SketchData* write) {
    try {
        Mechanism m(data);
        LayoutSolution s = m.solve();
        if (write) m.write(*write);
        return s;
    } catch (const InputProblem& e) {
        return Error{ErrorCode::InvalidInput, "layout sketch: " + e.message};
    }
}

Result<LayoutSweep> sweepLayoutSketch(const SketchData& data, int constraint, double from, double to, int steps) {
    if (constraint < 0 || static_cast<std::size_t>(constraint) >= data.constraints.size())
        return Error{ErrorCode::InvalidInput, "layout: there is no constraint " + std::to_string(constraint + 1)};
    if (!isDimension(data.constraints[static_cast<std::size_t>(constraint)].type))
        return Error{ErrorCode::InvalidInput, "layout: only a distance or angle dimension can drive the mechanism"};
    if (steps < 1 || steps > 720 || !std::isfinite(from) || !std::isfinite(to))
        return Error{ErrorCode::InvalidInput, "layout: a sweep takes 1 to 720 steps between finite values"};
    LayoutSweep out;
    SketchData work = data;
    work.constraints[static_cast<std::size_t>(constraint)].driven = false;
    for (int i = 0; i <= steps; ++i) {
        const double v = from + (to - from) * i / steps;
        work.constraints[static_cast<std::size_t>(constraint)].value = numberText(v);
        SketchData next = work;
        auto s = solveLayoutSketch(work, &next);
        if (!s) return s.error();
        if (!s.value().converged) {
            out.failedAt = v;
            return out;
        }
        work = std::move(next);
        out.steps.push_back({v, std::move(s).value()});
    }
    out.complete = true;
    return out;
}

// ---------------------------------------------------------------- the layout of a document

Result<LayoutSolution> AssemblyDocument::setLayout(SketchData data) {
    auto s = solveLayoutSketch(data);
    if (!s) return s;
    if (!layout_) layout_.emplace();
    layout_->data = std::move(data);
    return s;
}

Status AssemblyDocument::removeLayout() {
    if (!layout_) return Status::failure(ErrorCode::InvalidInput, "the assembly has no layout sketch");
    layout_.reset();
    return std::monostate{};
}

Result<LayoutSolution> AssemblyDocument::solveLayout() const {
    if (!layout_) return Error{ErrorCode::InvalidInput, "the assembly has no layout sketch"};
    return solveLayoutSketch(layout_->data);
}

Result<LayoutSweep> AssemblyDocument::sweepLayout(int constraint, double from, double to, int steps) const {
    if (!layout_) return Error{ErrorCode::InvalidInput, "the assembly has no layout sketch"};
    return sweepLayoutSketch(layout_->data, constraint, from, to, steps);
}

namespace {

// The point of a block instance in the frame of the block (unscaled), as a point of the mechanism.
Result<LayoutSolution> dragSolve(const SketchData& data, SketchEntityId instance, const Eigen::Vector2d& local,
                                 const Eigen::Vector2d& target, SketchData* write) {
    if (!std::isfinite(local.x()) || !std::isfinite(local.y()) || !std::isfinite(target.x()) || !std::isfinite(target.y()))
        return Error{ErrorCode::InvalidInput, "layout: the drag point and the target must be finite"};
    try {
        Mechanism m(data);
        const LayoutSolution before = m.solve();
        if (!before.converged) return Error{ErrorCode::OperationFailed, "layout: the mechanism does not assemble, nothing to drag"};
        if (before.dof <= 0)
            return Error{ErrorCode::OperationFailed, "layout: the mechanism has no freedom (0 degrees of freedom): free a dimension to drag"};
        const auto body = std::find_if(m.bodies.begin(), m.bodies.end(), [&](const Body& b) { return b.geometry + 1 == instance; });
        if (body == m.bodies.end()) return Error{ErrorCode::InvalidInput, "layout: there is no block instance " + std::to_string(instance)};
        PointRef point;
        point.body = static_cast<int>(body - m.bodies.begin());
        point.local = body->scale * local;
        LayoutSolution s = m.drag(point, target);
        if (!s.converged)
            return Error{ErrorCode::OperationFailed, "layout: the mechanism does not assemble at the target (residual " + numberText(s.residual) + ")"};
        if (write) m.write(*write);
        return s;
    } catch (const InputProblem& e) {
        return Error{ErrorCode::InvalidInput, "layout sketch: " + e.message};
    }
}

}  // namespace

Result<LayoutSolution> AssemblyDocument::previewLayoutDrag(SketchEntityId instance, const Eigen::Vector2d& local,
                                                           const Eigen::Vector2d& target) const {
    if (!layout_) return Error{ErrorCode::InvalidInput, "the assembly has no layout sketch"};
    return dragSolve(layout_->data, instance, local, target, nullptr);
}

Status AssemblyDocument::moveLayoutComponents(const LayoutSolution& s) {
    for (const LayoutBinding& b : layout_->bindings) {
        // A component moved into a subassembly stands in the frame of that subassembly: not driven.
        if (!b.path.empty() || !findOccurrence(b.occurrence)) continue;
        for (const LayoutPose& pose : s.poses)
            if (pose.instance == b.instance)
                if (auto st = setPlacement(b.occurrence, poseTransform(pose, b.level * layout_->thickness)); !st) return st;
    }
    return std::monostate{};
}

Result<LayoutSolution> AssemblyDocument::commitLayoutDrag(SketchEntityId instance, const Eigen::Vector2d& local,
                                                          const Eigen::Vector2d& target) {
    if (!layout_) return Error{ErrorCode::InvalidInput, "the assembly has no layout sketch"};
    SketchData solved = layout_->data;
    auto s = dragSolve(layout_->data, instance, local, target, &solved);
    if (!s) return s;
    AssemblyDocument backup = *this;
    layout_->data = std::move(solved);
    if (auto st = moveLayoutComponents(s.value()); !st) {
        *this = std::move(backup);
        return st.error();
    }
    return s;
}

Result<LayoutSolution> AssemblyDocument::driveLayout(int constraint, double v) {
    if (!layout_) return Error{ErrorCode::InvalidInput, "the assembly has no layout sketch"};
    SketchData data = layout_->data;
    if (constraint < 0 || static_cast<std::size_t>(constraint) >= data.constraints.size() ||
        !isDimension(data.constraints[static_cast<std::size_t>(constraint)].type) || !std::isfinite(v))
        return Error{ErrorCode::InvalidInput, "layout: only a distance or angle dimension can drive the mechanism"};
    data.constraints[static_cast<std::size_t>(constraint)].value = numberText(v);
    SketchData solved = data;
    auto s = solveLayoutSketch(data, &solved);
    if (!s) return s;
    if (!s.value().converged)
        return Error{ErrorCode::OperationFailed, "layout: the mechanism does not assemble at " + numberText(v)};
    layout_->data = std::move(solved);
    if (auto st = moveLayoutComponents(s.value()); !st) return st.error();
    return s;
}

Result<LayoutPartsReport> AssemblyDocument::updateLayoutParts(std::optional<double> thickness,
                                                              const std::map<SketchEntityId, int>& levels,
                                                              const std::string& onlyBlock) {
    if (!layout_) return Error{ErrorCode::InvalidInput, "the assembly has no layout sketch"};
    const double t = thickness.value_or(layout_->thickness);
    if (!(t > 0.0) || !std::isfinite(t)) return Error{ErrorCode::InvalidInput, "layout: the thickness must be > 0"};
    if (!onlyBlock.empty() && std::abs(t - layout_->thickness) > 1e-12)
        return Error{ErrorCode::InvalidInput, "layout: the thickness is common to the blocks, change it for all blocks at once"};
    SketchData solved = layout_->data;
    auto solution = solveLayoutSketch(layout_->data, &solved);
    if (!solution) return solution.error();
    if (!solution.value().converged) return Error{ErrorCode::OperationFailed, "layout: the mechanism does not assemble"};
    for (const LayoutPose& pose : solution.value().poses) {
        const auto& g = layout_->data.geometry[pose.instance - 1];
        if (g.scale != "1") {
            double s = 0.0;
            try {
                s = value(g.scale, "scale");
            } catch (const InputProblem& e) {
                return Error{ErrorCode::InvalidInput, "layout sketch: " + e.message};
            }
            if (std::abs(s - 1.0) > 1e-12)
                return Error{ErrorCode::InvalidInput, "layout: a scaled block instance cannot become a part"};
        }
    }

    AssemblyDocument backup = *this;
    auto undo = [&](Error e) -> Result<LayoutPartsReport> {
        *this = std::move(backup);
        return e;
    };
    LayoutPartsReport report;
    // Poses of the instances this call works on: all, or those of the block `onlyBlock`.
    std::vector<LayoutPose> poses;
    for (const LayoutPose& pose : solution.value().poses)
        if (onlyBlock.empty() || layout_->data.blocks[static_cast<std::size_t>(pose.block)].name == onlyBlock) poses.push_back(pose);
    if (!onlyBlock.empty() && poses.empty())
        return undo(Error{ErrorCode::InvalidInput, "layout: the block '" + onlyBlock + "' has no instance"});
    std::set<int> used;
    for (const LayoutPose& pose : poses) used.insert(pose.block);

    for (int block : used) {
        const modeling::SketchBlockDef& def = layout_->data.blocks[static_cast<std::size_t>(block)];
        auto known = std::find_if(layout_->parts.begin(), layout_->parts.end(), [&](const LayoutBlockPart& p) {
            return p.block == def.name && hasDefinition(p.definition) && definitions_[p.definition].partDocument != nullptr;
        });
        const SketchData sketch = blockSketch(def);
        const std::string distance = numberText(t);
        if (known == layout_->parts.end()) {
            modeling::PartDocument part(modeling::partRegistry());
            modeling::FeatureSpec sk;
            sk.type = "Sketch";
            sk.id = "Sketch1";
            sk.options = {{"plane", "XY"}};
            sk.sketch = sketch;
            modeling::FeatureSpec ex;
            ex.type = "Extrude";
            ex.id = "Extrude1";
            ex.links = {{"sketch", "Sketch1"}};
            ex.parameters = {{"distance", distance}};
            if (auto id = part.addFeature(std::move(sk)); !id) return undo(id.error());
            if (auto id = part.addFeature(std::move(ex)); !id) return undo(id.error());
            const modeling::RebuildReport rebuilt = part.rebuild();
            if (!rebuilt.failed.empty())
                return undo(Error{ErrorCode::InvalidInput, "layout: the block '" + def.name + "' has no closed profile to extrude"});
            auto data = partDataFromDocument(static_cast<const modeling::PartDocument&>(part));
            if (!data) return undo(data.error());
            auto text = part.toJson();
            if (!text) return undo(text.error());
            data.value().document = std::make_shared<const std::string>(std::move(text).value());
            auto added = addPart(def.name, std::move(data).value());
            if (!added) return undo(added.error());
            std::erase_if(layout_->parts, [&](const LayoutBlockPart& p) { return p.block == def.name; });
            layout_->parts.push_back({def.name, added.value()});
            report.created.push_back(added.value());
        } else {
            const DefinitionId id = known->definition;
            auto part = partDocumentOf(id);
            if (!part) return undo(part.error());
            const auto before = part.value().toJson();
            if (!before) return undo(before.error());
            if (auto st = part.value().setSketch("Sketch1", sketch); !st) return undo(st.error());
            if (auto st = part.value().setParameter("Extrude1", "distance", distance); !st) return undo(st.error());
            const auto after = part.value().toJson();
            if (!after) return undo(after.error());
            if (after.value() != before.value()) {
                auto committed = commitPartInContext(id, part.value());
                if (!committed) return undo(committed.error());
                report.rebuilt.push_back(id);
            }
        }
    }

    std::vector<LayoutBinding> bindings;
    // Bindings of the other blocks stay as they are.
    auto blockOf = [&](const LayoutBinding& b) -> std::string {
        if (b.instance == 0 || b.instance > layout_->data.geometry.size()) return {};
        const int index = layout_->data.geometry[b.instance - 1].block;
        return index >= 0 && static_cast<std::size_t>(index) < layout_->data.blocks.size()
                   ? layout_->data.blocks[static_cast<std::size_t>(index)].name
                   : std::string();
    };
    std::vector<LayoutBinding> others;
    if (!onlyBlock.empty())
        for (const LayoutBinding& b : layout_->bindings)
            if (blockOf(b) != onlyBlock) others.push_back(b);
    for (const LayoutPose& pose : poses) {
        const std::string& block = layout_->data.blocks[static_cast<std::size_t>(pose.block)].name;
        const auto part = std::find_if(layout_->parts.begin(), layout_->parts.end(),
                                       [&](const LayoutBlockPart& p) { return p.block == block; });
        auto old = std::find_if(layout_->bindings.begin(), layout_->bindings.end(), [&](const LayoutBinding& b) {
            const Occurrence* o = findOccurrence(b.occurrence);
            return b.instance == pose.instance && o && o->definition == part->definition;
        });
        if (old != layout_->bindings.end() && !old->path.empty()) {
            bindings.push_back(*old);  // moved into a subassembly: kept as it is, not driven
            continue;
        }
        LayoutBinding binding;
        binding.instance = pose.instance;
        const auto level = levels.find(pose.instance);
        binding.level = level != levels.end() ? level->second : old != layout_->bindings.end() ? old->level : 0;
        const Transform placement = poseTransform(pose, binding.level * t);
        if (old == layout_->bindings.end()) {
            auto occurrence = addOccurrence(part->definition, placement);
            if (!occurrence) return undo(occurrence.error());
            if (auto st = setFixed(occurrence.value(), true); !st) return undo(st.error());
            binding.occurrence = occurrence.value();
            report.added.push_back(binding.occurrence);
        } else {
            binding.occurrence = old->occurrence;
            const Occurrence* o = findOccurrence(binding.occurrence);
            if ((o->placement.position - placement.position).norm() > 1e-9 ||
                o->placement.rotation.angularDistance(placement.rotation) > 1e-9) {
                if (auto st = setPlacement(binding.occurrence, placement); !st) return undo(st.error());
                report.moved.push_back(binding.occurrence);
            }
        }
        bindings.push_back(binding);
    }
    for (const LayoutBinding& b : layout_->bindings) {
        if (!onlyBlock.empty() && blockOf(b) != onlyBlock) continue;
        if (!b.path.empty()) continue;  // a component of a subassembly is not removed with the instance
        const bool kept = std::any_of(bindings.begin(), bindings.end(), [&](const LayoutBinding& n) { return n.occurrence == b.occurrence; });
        if (!kept && findOccurrence(b.occurrence)) {
            if (auto st = removeOccurrence(b.occurrence); !st) return undo(st.error());
            report.removed.push_back(b.occurrence);
        }
    }
    bindings.insert(bindings.end(), others.begin(), others.end());
    layout_->bindings = std::move(bindings);
    layout_->thickness = t;
    layout_->data = std::move(solved);
    return report;
}

}  // namespace bendcore::assembly_v2
