// Adaptive parts and the dependency graph (B1b, docs/assembly/IN_CONTEXT.md, sections 9 and 10).
//
// An adaptive parameter is a variable of a part document that the assembly drives: the mates of the assembly make
// its value an unknown, the part is rebuilt with the value found. The poses of the components and the parameters are
// found by one Levenberg-Marquardt over [x, p]: the derivatives by the poses are analytic (linearize, solver.hpp),
// the derivative by a parameter is one difference (the part is rebuilt at p + h; there is no symbolic derivative of
// a CAD rebuild) and the Hessian is the Gauss-Newton J^T J. The step is of minimal norm in the metric that makes
// parameters cheap and the rotations of adaptive components expensive, so a length changes before a part tilts.

#include <bendcore/assembly_v2/assembly_document.hpp>
#include <bendcore/assembly_v2/solver.hpp>

#include <nlohmann/json.hpp>

#include <Eigen/Dense>
#include <Eigen/SVD>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <map>
#include <set>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

namespace {

// A number as an expression of the part document: fixed notation without an exponent, trailing zeros trimmed.
std::string expressionOf(double v) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.12f", v);
    std::string s = buf;
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s.empty() || s == "-0" ? "0" : s;
}

struct Binding {
    DefinitionId definition = 0;
    std::string variable;
    double start = 0.0;
    std::optional<double> min;
    std::optional<double> max;
};

double clampTo(const Binding& b, double v) {
    if (b.min) v = std::max(v, *b.min);
    if (b.max) v = std::min(v, *b.max);
    return v;
}

// The first cycle of the graph (edges in the order of the chain), empty if there is none.
std::vector<DependencyEdge> findCycle(const std::set<DefinitionId>& nodes, const std::vector<DependencyEdge>& edges) {
    std::map<DefinitionId, std::vector<const DependencyEdge*>> out;
    for (const DependencyEdge& e : edges) out[e.provider].push_back(&e);
    std::map<DefinitionId, int> color;  // 0 new, 1 on the stack, 2 done
    std::vector<const DependencyEdge*> stack;
    std::vector<DependencyEdge> found;
    std::function<bool(DefinitionId)> visit = [&](DefinitionId n) -> bool {
        color[n] = 1;
        for (const DependencyEdge* e : out[n]) {
            if (color[e->dependent] == 1) {
                std::size_t from = stack.size();
                for (std::size_t i = 0; i < stack.size(); ++i)
                    if (stack[i]->provider == e->dependent) {
                        from = i;
                        break;
                    }
                for (std::size_t i = from; i < stack.size(); ++i) found.push_back(*stack[i]);
                found.push_back(*e);
                return true;
            }
            if (color[e->dependent] == 0) {
                stack.push_back(e);
                if (visit(e->dependent)) return true;
                stack.pop_back();
            }
        }
        color[n] = 2;
        return false;
    };
    for (DefinitionId n : nodes)
        if (color[n] == 0 && visit(n)) return found;
    return {};
}

// A cycle of the graph that passes through `start`, empty if there is none.
std::vector<DependencyEdge> cycleThrough(const std::vector<DependencyEdge>& edges, DefinitionId start) {
    std::set<DefinitionId> visited;
    std::vector<const DependencyEdge*> stack;
    std::vector<DependencyEdge> found;
    std::function<bool(DefinitionId)> visit = [&](DefinitionId n) -> bool {
        for (const DependencyEdge& e : edges) {
            if (e.provider != n) continue;
            if (e.dependent == start) {
                for (const DependencyEdge* s : stack) found.push_back(*s);
                found.push_back(e);
                return true;
            }
            if (!visited.insert(e.dependent).second) continue;
            stack.push_back(&e);
            if (visit(e.dependent)) return true;
            stack.pop_back();
        }
        return false;
    };
    visited.insert(start);
    visit(start);
    return found;
}


// Weights of the step metric (the step minimises h^T D h among the steps that solve the linearised equations).
constexpr double kParameterWeight = 1e-4;         // parameters are cheap next to a shift in mm
constexpr double kAdaptiveRotationWeight = 1e4;   // times L^2: tilting an adaptive part is expensive
constexpr double kMaxRotationStep = 0.3;          // rad, as in the pose solver
constexpr double kStepResidual = 1e-10;           // the joint iteration stops at this max |r_i|

// Step of minimal weighted norm of J h = -r (mu = 0), or the damped step (J^T J + mu D) h = -J^T r. The columns of
// Js are J D^-1/2; `free` marks the columns that may move. Returns D^-1/2 times the solution.
Eigen::VectorXd weightedStep(const Eigen::MatrixXd& Js, const Eigen::VectorXd& r, const Eigen::VectorXd& invSqrtD,
                             const std::vector<char>& free, double mu) {
    std::vector<Eigen::Index> cols;
    for (Eigen::Index j = 0; j < Js.cols(); ++j)
        if (free[static_cast<std::size_t>(j)]) cols.push_back(j);
    Eigen::VectorXd h = Eigen::VectorXd::Zero(Js.cols());
    const Eigen::Index n = static_cast<Eigen::Index>(cols.size());
    if (n == 0) return h;
    const Eigen::Index m = Js.rows();
    Eigen::MatrixXd A(mu > 0.0 ? m + n : m, n);
    Eigen::VectorXd b = Eigen::VectorXd::Zero(A.rows());
    for (Eigen::Index k = 0; k < n; ++k) A.col(k).head(m) = Js.col(cols[static_cast<std::size_t>(k)]);
    b.head(m) = -r;
    if (mu > 0.0) A.bottomRows(n) = std::sqrt(mu) * Eigen::MatrixXd::Identity(n, n);
    Eigen::CompleteOrthogonalDecomposition<Eigen::MatrixXd> cod;
    cod.setThreshold(1e-9);
    cod.compute(A);
    const Eigen::VectorXd y = cod.solve(b);
    for (Eigen::Index k = 0; k < n; ++k) {
        const Eigen::Index j = cols[static_cast<std::size_t>(k)];
        h[j] = invSqrtD[j] * y[k];
    }
    return h;
}

// True when the free motions of one component (basis of the null space restricted to its 6 columns, rotation
// scaled by L) are more than a spin about an axis: two or more degrees of freedom, a translation or a screw.
bool underdeterminedAcross(const Eigen::MatrixXd& motions, double L) {
    if (motions.cols() == 0) return false;
    Eigen::JacobiSVD<Eigen::MatrixXd> svd(motions, Eigen::ComputeThinU);
    int rank = 0;
    for (Eigen::Index k = 0; k < svd.singularValues().size(); ++k)
        if (svd.singularValues()[k] > 1e-6) ++rank;
    if (rank >= 2) return true;
    if (rank == 0) return false;
    const Eigen::VectorXd u = svd.matrixU().col(0);
    const Vec3 t = u.head<3>();
    const Vec3 w = u.tail<3>() / L;
    if (w.norm() * L < 1e-6) return true;  // a translation
    return std::abs(t.dot(w.normalized())) > 1e-6;  // a screw: the shift along the axis of rotation is not a spin
}

}  // namespace

// ---------------------------------------------------------------- summaries of the part document

std::vector<AdaptiveSummary> adaptiveSummaries(std::string_view text) {
    std::vector<AdaptiveSummary> out;
    if (text.find("adaptiveParameters") == std::string_view::npos) return out;
    const nlohmann::json doc = nlohmann::json::parse(text, nullptr, false);
    if (!doc.is_object() || !doc.contains("adaptiveParameters") || !doc.at("adaptiveParameters").is_array()) return out;
    std::map<std::string, std::string> expressions;
    if (doc.contains("variables") && doc.at("variables").is_array())
        for (const auto& v : doc.at("variables"))
            if (v.is_object() && v.contains("name") && v.contains("expression") && v.at("expression").is_string())
                expressions[v.at("name").get<std::string>()] = v.at("expression").get<std::string>();
    for (const auto& j : doc.at("adaptiveParameters")) {
        if (!j.is_object() || !j.contains("variable")) continue;
        AdaptiveSummary s;
        s.variable = j.at("variable").get<std::string>();
        const auto it = expressions.find(s.variable);
        if (it == expressions.end()) continue;
        char* end = nullptr;
        const double v = std::strtod(it->second.c_str(), &end);
        if (end != it->second.c_str() && end && *end == '\0' && std::isfinite(v)) s.value = v;
        if (j.contains("min") && j.at("min").is_number()) s.min = j.at("min").get<double>();
        if (j.contains("max") && j.at("max").is_number()) s.max = j.at("max").get<double>();
        out.push_back(std::move(s));
    }
    return out;
}

// ---------------------------------------------------------------- dependency graph

std::vector<DependencyEdge> AssemblyDocument::dependencyEdges(DefinitionId overrideId, const std::vector<ExternalLinkSummary>* links) const {
    std::vector<DependencyEdge> edges;
    auto componentName = [&](const OccurrencePath& path) {
        if (path.empty()) return std::string("?");
        const Occurrence* o = findOccurrence(path.back());
        return o ? o->name : "occurrence " + std::to_string(path.back());
    };
    for (const Definition& d : definitions_) {
        if (d.kind != DefinitionKind::Part) continue;
        const std::vector<ExternalLinkSummary>& list = d.id == overrideId && links ? *links : d.externalLinks;
        for (const ExternalLinkSummary& link : list) {
            // A link that is not refreshed does not make its host depend on the source.
            if (link.broken || link.frozen || link.locked || link.lost || link.sourcePath.empty()) continue;
            auto source = terminalDefinition(link.sourcePath);
            if (!source) continue;
            DependencyEdge e;
            e.provider = source.value();
            e.dependent = d.id;
            e.kind = DependencyEdge::Kind::ExternalReference;
            e.reference = link.reference;
            std::string elements;
            for (const std::string& n : link.elementNames) elements += (elements.empty() ? "" : ", ") + n;
            e.description = "component '" + (link.hostPath.empty() ? d.name : componentName(link.hostPath)) + "' (part '" + d.name +
                            "') takes the external reference " + link.reference + " '" + link.name + "'" +
                            (elements.empty() ? std::string() : " [element " + elements + "]") + " from component '" +
                            (link.sourceName.empty() ? componentName(link.sourcePath) : link.sourceName) + "' (part '" +
                            definitions_[source.value()].name + "')";
            edges.push_back(std::move(e));
        }
    }
    // Adaptivity: a part whose parameter is found from the mates depends on every other part those mates touch. Two
    // adaptive parts that are mated to each other are solved together and do not make a cycle by themselves.
    std::set<std::pair<DefinitionId, DefinitionId>> seen;
    for (const auto* list : mateLists()) {
        for (const DocumentMate& m : *list) {
            std::vector<std::pair<DefinitionId, std::string>> sides;
            for (std::size_t k = 0; k < m.spec.sideCount(); ++k) {
                const OccurrencePath& path = m.spec.side(k).path;
                auto def = terminalDefinition(path);
                if (def && definitions_[def.value()].kind == DefinitionKind::Part) sides.emplace_back(def.value(), componentName(path));
            }
            for (const auto& [adaptive, adaptiveName] : sides) {
                const Definition& p = definitions_[adaptive];
                if (p.adaptive.empty()) continue;
                for (const auto& [other, otherName] : sides) {
                    if (other == adaptive || !definitions_[other].adaptive.empty()) continue;
                    if (!seen.insert({other, adaptive}).second) continue;
                    DependencyEdge e;
                    e.provider = other;
                    e.dependent = adaptive;
                    e.kind = DependencyEdge::Kind::Adaptive;
                    e.reference = p.adaptive.front().variable;
                    e.description = "component '" + adaptiveName + "' (part '" + p.name + "') adapts its parameter '" +
                                    p.adaptive.front().variable + "' to the mates with component '" + otherName + "' (part '" +
                                    definitions_[other].name + "')";
                    edges.push_back(std::move(e));
                }
            }
        }
    }
    addJointAdaptiveEdges(edges);
    return edges;
}

void AssemblyDocument::addJointAdaptiveEdges(std::vector<DependencyEdge>& edges) const {
    // Mated adaptive parts are solved together: a chain of links that leads from one of them to another one closes a
    // cycle through the joint solve, so the edge back is added (conservative: whether the link changes an adaptive size
    // is not analysed).
    std::map<DefinitionId, DefinitionId> parent;
    std::function<DefinitionId(DefinitionId)> root = [&](DefinitionId n) {
        auto it = parent.find(n);
        if (it == parent.end() || it->second == n) return n;
        return it->second = root(it->second);
    };
    std::set<DefinitionId> mated;
    for (const auto* list : mateLists()) {
        for (const DocumentMate& m : *list) {
            std::vector<DefinitionId> adaptive;
            for (std::size_t k = 0; k < m.spec.sideCount(); ++k) {
                auto def = terminalDefinition(m.spec.side(k).path);
                if (def && definitions_[def.value()].kind == DefinitionKind::Part && !definitions_[def.value()].adaptive.empty())
                    adaptive.push_back(def.value());
            }
            for (std::size_t k = 1; k < adaptive.size(); ++k) {
                if (adaptive[k] == adaptive[0]) continue;
                mated.insert(adaptive[0]);
                mated.insert(adaptive[k]);
                parent.emplace(adaptive[0], adaptive[0]);
                parent.emplace(adaptive[k], adaptive[k]);
                parent[root(adaptive[k])] = root(adaptive[0]);
            }
        }
    }
    if (mated.empty()) return;
    const std::vector<DependencyEdge> built = edges;
    auto reaches = [&](DefinitionId from, DefinitionId to) {
        std::set<DefinitionId> visited{from};
        std::vector<DefinitionId> queue{from};
        for (std::size_t i = 0; i < queue.size(); ++i)
            for (const DependencyEdge& e : built) {
                if (e.provider != queue[i]) continue;
                if (e.dependent == to) return true;
                if (visited.insert(e.dependent).second) queue.push_back(e.dependent);
            }
        return false;
    };
    for (DefinitionId from : mated)
        for (DefinitionId to : mated) {
            if (from == to || root(from) != root(to) || !reaches(from, to)) continue;
            DependencyEdge e;
            e.provider = to;
            e.dependent = from;
            e.kind = DependencyEdge::Kind::Adaptive;
            e.reference = definitions_[from].adaptive.front().variable;
            e.description = "parts '" + definitions_[from].name + "' and '" + definitions_[to].name +
                            "' are mated adaptive parts and are solved together";
            edges.push_back(std::move(e));
        }
}

std::string AssemblyDocument::cycleText(const std::vector<DependencyEdge>& cycle) const {
    std::string names = "'" + definitions_[cycle.front().provider].name + "'";
    std::string steps;
    for (std::size_t i = 0; i < cycle.size(); ++i) {
        names += " -> '" + definitions_[cycle[i].dependent].name + "'";
        steps += (i ? "; " : "") + std::to_string(i + 1) + ") " + cycle[i].description;
    }
    return names + ": " + steps;
}

std::string AssemblyDocument::cycleMessageThrough(DefinitionId id, const std::vector<DependencyEdge>& edges) const {
    const std::vector<DependencyEdge> cycle = cycleThrough(edges, id);
    return cycle.empty() ? std::string() : cycleText(cycle);
}

DependencyGraph AssemblyDocument::dependencyGraph() const {
    DependencyGraph g;
    g.edges = dependencyEdges();
    std::set<DefinitionId> nodes;
    for (const Definition& d : definitions_)
        if (d.kind == DefinitionKind::Part) nodes.insert(d.id);
    g.cycle = findCycle(nodes, g.edges);
    if (!g.cycle.empty()) {
        g.cycleDetail = cycleText(g.cycle);
        g.cycleMessage = "dependency cycle: " + g.cycleDetail;
        return g;
    }
    // Kahn: providers before dependents, the smallest id first among the ready ones.
    std::map<DefinitionId, int> inDegree;
    for (DefinitionId n : nodes) inDegree[n] = 0;
    for (const DependencyEdge& e : g.edges) ++inDegree[e.dependent];
    std::set<DefinitionId> ready;
    for (const auto& [n, k] : inDegree)
        if (k == 0) ready.insert(n);
    while (!ready.empty()) {
        const DefinitionId n = *ready.begin();
        ready.erase(ready.begin());
        g.order.push_back(n);
        for (const DependencyEdge& e : g.edges)
            if (e.provider == n && --inDegree[e.dependent] == 0) ready.insert(e.dependent);
    }
    return g;
}

// ---------------------------------------------------------------- adaptive solve

Result<AdaptiveSolveReport> AssemblyDocument::solveAdaptive(const SolverOptions& options) {
    AdaptiveSolveReport report;
    const DependencyGraph graph = dependencyGraph();
    if (!graph.acyclic()) return Error{ErrorCode::OperationFailed, "dependency cycle: " + graph.cycleDetail};

    std::vector<Binding> bindings;
    for (const Definition& d : definitions_) {
        if (d.kind != DefinitionKind::Part || d.adaptive.empty()) continue;
        auto part = partDocumentOf(d.id);
        if (!part) return part.error();
        for (const modeling::AdaptiveParameter& a : part.value().adaptiveParameters()) {
            auto value = part.value().variableValue(a.variable);
            if (!value) return Error{ErrorCode::InvalidInput, "the adaptive parameter '" + a.variable + "' of part '" + d.name + "' has no value"};
            Binding b;
            b.definition = d.id;
            b.variable = a.variable;
            b.start = value.value();
            b.min = a.min;
            b.max = a.max;
            bindings.push_back(std::move(b));
        }
    }
    if (bindings.empty()) {
        auto solved = solve(options);
        if (!solved) return solved.error();
        report.solve = std::move(solved).value();
        report.residualNorm = report.solve.residualNorm;
        report.converged = true;
        return report;
    }

    const std::size_t n = bindings.size();
    // Writes the values into a document: a part is rebuilt only when its value differs from the stored one.
    auto apply = [&](AssemblyDocument& target, const std::vector<double>& values) -> Result<bool> {
        for (std::size_t i = 0; i < n; ++i) {
            if (values[i] == bindings[i].start) continue;
            auto part = target.partDocumentOf(bindings[i].definition);
            if (!part) return part.error();
            if (auto st = part.value().setVariable(bindings[i].variable, expressionOf(values[i])); !st) return st.error();
            auto committed = target.commitPartInContext(bindings[i].definition, part.value());
            if (!committed) return committed.error();
        }
        return true;
    };
    int evaluations = 0;
    // The solver model of the assembly with the parts rebuilt for the values.
    auto modelAt = [&](const std::vector<double>& values) -> Result<SolverModel> {
        ++evaluations;
        AssemblyDocument trial = *this;
        auto applied = apply(trial, values);
        if (!applied) return applied.error();
        return trial.buildSolverModel();
    };
    std::vector<double> p0(n);
    for (std::size_t i = 0; i < n; ++i) p0[i] = bindings[i].start;

    // Without any change of the parameters: the mates may already hold (a free neighbour moves instead).
    AssemblyDocument plain = *this;
    auto plainSolve = plain.solve(options);
    if (!plainSolve) return plainSolve.error();
    ++evaluations;
    const double r0 = plainSolve.value().residualNorm;

    struct Best {
        std::vector<double> p;
        std::vector<Transform> x;
        double norm = 0.0;
    };
    int iterations = 0;
    // Joint Levenberg-Marquardt over the poses of `start` (component order of the solver model) and the parameters.
    auto descend = [&](const SolverModel& first, std::vector<Transform> x) -> Result<Best> {
        std::vector<double> p = p0;
        SolverModel model = first;
        Linearization lin = linearize(model.assembly, x);
        std::vector<char> adaptiveComponent(model.assembly.components().size(), 0);
        for (std::size_t c = 0; c < model.componentPath.size(); ++c) {
            auto def = terminalDefinition(model.componentPath[c]);
            if (def) adaptiveComponent[c] = !definitions_[def.value()].adaptive.empty();
        }
        const std::size_t rows = static_cast<std::size_t>(lin.residual.size());
        const std::size_t poseVars = 6 * lin.components.size();
        const std::size_t vars = poseVars + n;
        for (int it = 0; it < 60 && rows > 0 && lin.residual.cwiseAbs().maxCoeff() > kStepResidual; ++it) {
            Eigen::MatrixXd J = Eigen::MatrixXd::Zero(static_cast<Eigen::Index>(rows), static_cast<Eigen::Index>(vars));
            if (poseVars) J.leftCols(static_cast<Eigen::Index>(poseVars)) = lin.jacobian;
            for (std::size_t i = 0; i < n; ++i) {
                const double h = 1e-5 * std::max(1.0, std::abs(p[i]));
                // Forward difference; backward when the value may not or cannot be built forward.
                for (double step : {h, -h}) {
                    std::vector<double> q = p;
                    q[i] += step;
                    if (step > 0.0 && bindings[i].max && q[i] > *bindings[i].max && p[i] - h >= bindings[i].min.value_or(-HUGE_VAL)) continue;
                    auto moved = modelAt(q);
                    if (!moved) continue;
                    const Linearization l = linearize(moved.value().assembly, x, &lin.mates);
                    if (static_cast<std::size_t>(l.residual.size()) != rows) continue;
                    J.col(static_cast<Eigen::Index>(poseVars + i)) = (l.residual - lin.residual) / (q[i] - p[i]);
                    break;
                }
            }
            Eigen::VectorXd invSqrtD(static_cast<Eigen::Index>(vars));
            for (std::size_t k = 0; k < lin.components.size(); ++k) {
                const double L = lin.lengths[k];
                const double w = adaptiveComponent[lin.components[k]] ? kAdaptiveRotationWeight : 1.0;
                invSqrtD.segment<3>(static_cast<Eigen::Index>(6 * k)).setConstant(1.0);
                invSqrtD.segment<3>(static_cast<Eigen::Index>(6 * k + 3)).setConstant(1.0 / (L * std::sqrt(w)));
            }
            invSqrtD.tail(static_cast<Eigen::Index>(n)).setConstant(1.0 / std::sqrt(kParameterWeight));
            const Eigen::MatrixXd Js = J * invSqrtD.asDiagonal();
            const double F = 0.5 * lin.residual.squaredNorm();
            double mu = 0.0;
            bool accepted = false;
            double stepLength = 0.0;
            for (int attempt = 0; attempt < 14 && !accepted; ++attempt) {
                // A parameter whose step leaves its bounds is set to the bound and the others are solved again.
                std::vector<char> free(vars, 1);
                Eigen::VectorXd fixed = Eigen::VectorXd::Zero(static_cast<Eigen::Index>(vars));
                Eigen::VectorXd h;
                for (std::size_t pass = 0; pass <= n; ++pass) {
                    h = weightedStep(Js, lin.residual + J * fixed, invSqrtD, free, mu) + fixed;
                    bool again = false;
                    for (std::size_t i = 0; i < n; ++i) {
                        const Eigen::Index j = static_cast<Eigen::Index>(poseVars + i);
                        if (!free[poseVars + i]) continue;
                        const double v = p[i] + h[j];
                        const double c = clampTo(bindings[i], v);
                        if (c != v) {
                            free[poseVars + i] = 0;
                            fixed[j] = c - p[i];
                            again = true;
                        }
                    }
                    if (!again) break;
                }
                double maxRot = 0.0;
                for (std::size_t k = 0; k < lin.components.size(); ++k)
                    maxRot = std::max(maxRot, h.segment<3>(static_cast<Eigen::Index>(6 * k + 3)).norm());
                if (maxRot > kMaxRotationStep) h *= kMaxRotationStep / maxRot;
                if (!h.allFinite()) break;
                std::vector<double> q = p;
                for (std::size_t i = 0; i < n; ++i) q[i] = clampTo(bindings[i], p[i] + h[static_cast<Eigen::Index>(poseVars + i)]);
                std::vector<Transform> y = x;
                for (std::size_t k = 0; k < lin.components.size(); ++k)
                    y[lin.components[k]] = applyIncrement(x[lin.components[k]], h.segment<6>(static_cast<Eigen::Index>(6 * k)));
                std::optional<SolverModel> next;
                if (q != p) {
                    auto built = modelAt(q);
                    if (built) next = std::move(built).value();
                }
                if (q == p || next) {
                    Linearization l = linearize(next ? next->assembly : model.assembly, y, &lin.mates);
                    if (static_cast<std::size_t>(l.residual.size()) == rows && 0.5 * l.residual.squaredNorm() < F) {
                        // Alignment stays as resolved at the start; a limit that became violated is activated and stays.
                        const Linearization fresh = linearize(next ? next->assembly : model.assembly, y);
                        for (std::size_t k = 0; k < l.mates.size() && k < fresh.mates.size(); ++k)
                            if (l.mates[k].limit == LimitState::Inactive) l.mates[k].limit = fresh.mates[k].limit;
                        stepLength = h.norm();
                        x = std::move(y);
                        p = std::move(q);
                        if (next) model = std::move(*next);
                        lin = linearize(model.assembly, x, &l.mates);
                        accepted = true;
                        break;
                    }
                }
                mu = mu == 0.0 ? 1e-6 * std::max(1e-12, Js.colwise().squaredNorm().maxCoeff()) : mu * 10.0;
            }
            if (!accepted) break;
            ++iterations;
            if (stepLength <= 1e-12) break;
        }
        return Best{std::move(p), std::move(x), lin.residual.norm()};
    };

    std::vector<double> p = p0;
    std::vector<Transform> x;
    bool improved = false;
    if (r0 > kAdaptiveTolerance) {
        auto model = buildSolverModel();
        if (!model) return model.error();
        // First from the poses of the document: free directions stay where the user left the parts. If that does not
        // converge, from the poses of the plain solve.
        auto posesOf = [](const SolverModel& sm) {
            std::vector<Transform> out;
            for (const Component& c : sm.assembly.components()) out.push_back(c.pose);
            return out;
        };
        auto found = descend(model.value(), posesOf(model.value()));
        if (!found) return found.error();
        Best best = std::move(found).value();
        if (best.norm > kAdaptiveTolerance) {
            auto solvedModel = plain.buildSolverModel();
            if (!solvedModel) return solvedModel.error();
            if (solvedModel.value().componentPath == model.value().componentPath) {
                auto second = descend(model.value(), posesOf(solvedModel.value()));
                if (!second) return second.error();
                if (second.value().norm < best.norm) best = std::move(second).value();
            }
        }
        if (best.norm < r0) {
            p = std::move(best.p);
            x = std::move(best.x);
            improved = true;
        }
    }

    // Write the best values into this document and solve the poses for them.
    auto applied = apply(*this, p);
    if (!applied) return applied.error();
    if (improved) {
        auto model = buildSolverModel();
        if (!model) return model.error();
        if (model.value().componentPath.size() == x.size()) {
            applyPoses(model.value(), x);
            if (auto u = updatePatterns(); !u) return u.error();
        }
    }
    auto solved = solve(options);
    if (!solved) return solved.error();
    report.solve = std::move(solved).value();
    report.residualNorm = report.solve.residualNorm;
    report.converged = report.residualNorm <= kAdaptiveTolerance;
    report.iterations = iterations;
    report.evaluations = evaluations;
    for (std::size_t i = 0; i < n; ++i) {
        AdaptiveParameterResult r;
        r.definition = bindings[i].definition;
        r.definitionName = definitions_[r.definition].name;
        r.variable = bindings[i].variable;
        r.before = bindings[i].start;
        r.value = p[i];
        r.changed = p[i] != bindings[i].start;
        r.atBound = (bindings[i].min && p[i] <= *bindings[i].min) || (bindings[i].max && p[i] >= *bindings[i].max);
        report.parameters.push_back(std::move(r));
    }
    auto warnings = adaptiveWarnings();
    if (!warnings) return warnings.error();
    report.warnings = std::move(warnings).value();
    return report;
}

Result<std::vector<std::string>> AssemblyDocument::adaptiveWarnings() const {
    std::vector<std::string> warnings;
    auto model = buildSolverModel();
    if (!model) return model.error();
    std::vector<Transform> x;
    for (const Component& c : model.value().assembly.components()) x.push_back(c.pose);
    Linearization lin = linearize(model.value().assembly, x);
    const Eigen::Index vars = lin.jacobian.cols();
    if (vars == 0) return warnings;
    for (std::size_t k = 0; k < lin.components.size(); ++k)
        lin.jacobian.middleCols<3>(static_cast<Eigen::Index>(6 * k + 3)) /= lin.lengths[k];
    for (Eigen::Index i = 0; i < lin.jacobian.rows(); ++i) {
        const double norm = lin.jacobian.row(i).norm();
        if (norm > 1e-14) lin.jacobian.row(i) /= norm;
        else lin.jacobian.row(i).setZero();
    }
    // Null space of the pose equations: the last vars - rank columns of Q of the QR of J^T.
    Eigen::MatrixXd null = Eigen::MatrixXd::Identity(vars, vars);
    if (lin.jacobian.rows() > 0) {
        Eigen::ColPivHouseholderQR<Eigen::MatrixXd> qr(lin.jacobian.transpose());
        qr.setThreshold(1e-8);
        const Eigen::MatrixXd Q = qr.householderQ();
        null = Q.rightCols(vars - qr.rank());
    }
    for (std::size_t k = 0; k < lin.components.size(); ++k) {
        const OccurrencePath& path = model.value().componentPath[lin.components[k]];
        auto def = terminalDefinition(path);
        if (!def || definitions_[def.value()].adaptive.empty()) continue;
        if (!underdeterminedAcross(null.middleRows(static_cast<Eigen::Index>(6 * k), 6), lin.lengths[k])) continue;
        const Occurrence* o = findOccurrence(path.back());
        warnings.push_back("adaptive part '" + definitions_[def.value()].name + "' (component '" + (o ? o->name : std::string("?")) +
                      "') is underdetermined across: fix it or add a concentric mate");
    }
    return warnings;
}

}  // namespace bendcore::assembly_v2
