// Adaptive parts and the dependency graph (B1b, docs/assembly/IN_CONTEXT.md, sections 9 and 10).
//
// An adaptive parameter is a variable of a part document that the assembly drives: the mates of the assembly make
// its value an unknown, the part is rebuilt with the value found. The assembly solver itself is not changed: the
// poses are solved for every trial value of the parameters and the sum of squares of the mate residuals left after
// that, g(p), is minimised over the parameters (variable projection). For a rod between two lugs g(p) is a
// parabola with the minimum 0 at the length equal to the distance, and one Newton step finds it. The Hessian of g is
// built by finite differences, so the number of parameters of one solve is bounded (kMaxAdaptiveParameters).

#include <bendcore/assembly_v2/assembly_document.hpp>

#include <nlohmann/json.hpp>

#include <Eigen/Dense>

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
    return edges;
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
    if (bindings.size() > kMaxAdaptiveParameters)
        return Error{ErrorCode::InvalidInput, "at most " + std::to_string(kMaxAdaptiveParameters) + " adaptive parameters can be solved together, the assembly has " +
                                                  std::to_string(bindings.size())};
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
    // g(p): squared residual norm of the mates after the poses are solved for the values; infinity if the parts do not build.
    int evaluations = 0;
    auto evaluate = [&](const std::vector<double>& values) -> Result<double> {
        ++evaluations;
        AssemblyDocument trial = *this;
        auto applied = apply(trial, values);
        if (!applied) return applied.error();
        auto solved = trial.solve(options);
        if (!solved) return solved.error();
        const double r = solved.value().residualNorm;
        return r * r;
    };
    auto tryEvaluate = [&](const std::vector<double>& values) {
        auto g = evaluate(values);
        return g ? g.value() : std::numeric_limits<double>::infinity();
    };

    std::vector<double> p(n), p0(n);
    for (std::size_t i = 0; i < n; ++i) p[i] = p0[i] = bindings[i].start;
    auto first = evaluate(p);
    if (!first) return first.error();
    double g = first.value();
    const double tolerance = kAdaptiveTolerance;
    int iterations = 0;
    for (int it = 0; it < 40 && std::sqrt(g) > tolerance; ++it) {
        // Gradient and Hessian of g by central differences.
        std::vector<double> h(n);
        for (std::size_t i = 0; i < n; ++i) h[i] = 1e-3 * std::max(1.0, std::abs(p[i]));
        auto at = [&](std::size_t i, double di, std::size_t j, double dj) {
            std::vector<double> q = p;
            q[i] += di;
            if (j != i) q[j] += dj;
            return tryEvaluate(q);
        };
        Eigen::VectorXd grad(n);
        Eigen::MatrixXd hess(n, n);
        bool finite = true;
        for (std::size_t i = 0; i < n && finite; ++i) {
            const double plus = at(i, h[i], i, 0.0), minus = at(i, -h[i], i, 0.0);
            if (!std::isfinite(plus) || !std::isfinite(minus)) {
                finite = false;
                break;
            }
            grad[i] = (plus - minus) / (2 * h[i]);
            hess(i, i) = (plus - 2 * g + minus) / (h[i] * h[i]);
            for (std::size_t j = 0; j < i && finite; ++j) {
                const double pp = at(i, h[i], j, h[j]), pm = at(i, h[i], j, -h[j]), mp = at(i, -h[i], j, h[j]), mm = at(i, -h[i], j, -h[j]);
                if (!std::isfinite(pp) || !std::isfinite(pm) || !std::isfinite(mp) || !std::isfinite(mm)) {
                    finite = false;
                    break;
                }
                hess(i, j) = hess(j, i) = (pp - pm - mp + mm) / (4 * h[i] * h[j]);
            }
        }
        if (!finite) break;
        ++iterations;
        // Damped Newton step: increase the damping until g decreases.
        double lambda = 0.0;
        bool accepted = false;
        for (int attempt = 0; attempt < 10 && !accepted; ++attempt) {
            Eigen::MatrixXd m = hess;
            for (std::size_t i = 0; i < n; ++i) m(i, i) += lambda;
            Eigen::LDLT<Eigen::MatrixXd> ldlt(m);
            bool positive = ldlt.info() == Eigen::Success && ldlt.isPositive();
            if (positive)
                for (Eigen::Index k = 0; k < ldlt.vectorD().size(); ++k) positive = positive && ldlt.vectorD()[k] > 1e-14;
            if (positive) {
                const Eigen::VectorXd step = ldlt.solve(-grad);
                std::vector<double> q = p;
                for (std::size_t i = 0; i < n; ++i) q[i] = clampTo(bindings[i], p[i] + step[static_cast<Eigen::Index>(i)]);
                const double gq = tryEvaluate(q);
                if (std::isfinite(gq) && gq < g) {
                    p = std::move(q);
                    g = gq;
                    accepted = true;
                    break;
                }
            }
            lambda = lambda == 0.0 ? 1e-3 * std::max(1e-12, hess.trace() / static_cast<double>(n)) + 1e-9 : lambda * 10.0;
        }
        if (!accepted) break;
    }

    // Write the best values into this document and solve the poses for them.
    const bool improved = g < first.value();
    if (!improved) p = p0;
    auto applied = apply(*this, p);
    if (!applied) return applied.error();
    auto solved = solve(options);
    if (!solved) return solved.error();
    report.solve = std::move(solved).value();
    report.residualNorm = report.solve.residualNorm;
    report.converged = report.residualNorm <= tolerance;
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
    return report;
}

}  // namespace bendcore::assembly_v2
