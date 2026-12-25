// Dimension chains on the assembly document: part dimensions, automatic construction through mates and
// evaluation with the nominals measured in the model (docs/assembly/TOLERANCE_CHAINS.md).

#include <bendcore/assembly_v2/occt_entities.hpp>
#include <bendcore/assembly_v2/tolerance_chains.hpp>
#include "chain_internal.hpp"
#include <bendcore/drawing_v2/tolerances.hpp>
#include <bendcore/modeling/part_document.hpp>
#include <bendcore/modeling/part_sketch.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <queue>
#include <set>
#include <tuple>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

namespace {

constexpr double kPositionTolerance = 1e-6;  // mm
constexpr double kDirectionTolerance = 1e-6;

Result<Entity> entityOf(const AssemblyDocument& doc, const GeometryRef& ref) { return doc.worldEntity(ref); }

bool isAxis(const Entity& e) { return e.type == EntityType::Axis || e.type == EntityType::Cylinder; }

// Position of an element along the chain axis d; empty: the element is not perpendicular to the chain.
std::optional<double> position(const Entity& e, const Vec3& d) {
    if (e.type == EntityType::Plane) {
        if (std::abs(std::abs(e.direction.dot(d)) - 1.0) > kDirectionTolerance) return std::nullopt;
    } else if (isAxis(e)) {
        if (std::abs(e.direction.dot(d)) > kDirectionTolerance) return std::nullopt;
    }
    return e.point.dot(d);
}

struct Closing {
    Vec3 d;
    double a = 0.0;
    double b = 0.0;
};

// Axis of the chain: the outward normal of a planar closing face, else the perpendicular between two axes, else
// the line between the points. The closing nominal is positive, except between facing planes of different
// components, where the sign is that of the gap along the normal of element a (negative: interference).
Result<Closing> closingAxis(const AssemblyDocument& doc, const GeometryRef& a, const GeometryRef& b) {
    auto ea = entityOf(doc, a);
    if (!ea) return Error{ea.error().code, "element A of the closing link: " + ea.error().message};
    auto eb = entityOf(doc, b);
    if (!eb) return Error{eb.error().code, "element B of the closing link: " + eb.error().message};
    const Entity& x = ea.value();
    const Entity& y = eb.value();
    Closing c;
    if (x.type == EntityType::Plane) c.d = x.direction.normalized();
    else if (y.type == EntityType::Plane) c.d = y.direction.normalized();
    else {
        Vec3 w = y.point - x.point;
        if (isAxis(x)) w -= w.dot(x.direction.normalized()) * x.direction.normalized();
        else if (isAxis(y)) w -= w.dot(y.direction.normalized()) * y.direction.normalized();
        if (w.norm() < kPositionTolerance)
            return Error{ErrorCode::InvalidInput, "the elements of the closing link coincide: no direction of the chain"};
        c.d = w.normalized();
    }
    const auto pa = position(x, c.d);
    const auto pb = position(y, c.d);
    if (!pa || !pb) return Error{ErrorCode::InvalidInput, "the elements of the closing link are not parallel"};
    const bool facing = x.type == EntityType::Plane && y.type == EntityType::Plane &&
                        x.direction.dot(y.direction) < -1.0 + kDirectionTolerance && a.path != b.path;
    c.a = *pa;
    c.b = *pb;
    if (!facing && c.b - c.a < -kPositionTolerance) {
        c.d = -c.d;
        c.a = -c.a;
        c.b = -c.b;
    }
    return c;
}

// ---- construction

struct Node {
    OccurrencePath path;
    double position = 0.0;
    GeometryRef ref;
};

struct Edge {
    int to = -1;
    double cost = 0.0;
    ChainLink link;  // from -> to
};

struct Graph {
    std::vector<Node> nodes;
    std::vector<std::vector<Edge>> edges;
    std::map<std::pair<OccurrencePath, long long>, int> index;

    int node(const OccurrencePath& path, double pos, const GeometryRef& ref, bool prefer = false) {
        const long long key = std::llround(pos / (kPositionTolerance * 10));
        for (long long k : {key, key - 1, key + 1}) {
            auto it = index.find({path, k});
            if (it != index.end() && std::abs(nodes[it->second].position - pos) <= kPositionTolerance * 10) {
                if (prefer) nodes[it->second].ref = ref;
                return it->second;
            }
        }
        const int id = static_cast<int>(nodes.size());
        index[{path, key}] = id;
        nodes.push_back({path, pos, ref});
        edges.emplace_back();
        return id;
    }
};

// Leaf parts of the assembly that are not suppressed.
void collectParts(const AssemblyDocument& doc, const std::vector<Occurrence>& list, OccurrencePath& path,
                  std::vector<OccurrencePath>& out) {
    for (const Occurrence& o : list) {
        if (o.suppressed) continue;
        path.push_back(o.id);
        const Definition& d = doc.definition(o.definition);
        if (d.kind == DefinitionKind::Part) out.push_back(path);
        else collectParts(doc, d.occurrences, path, out);
        path.pop_back();
    }
}

}  // namespace

const char* toString(ChainProblemCode code) noexcept {
    switch (code) {
        case ChainProblemCode::NoLinks: return "noLinks";
        case ChainProblemCode::Dangling: return "dangling";
        case ChainProblemCode::NotParallel: return "notParallel";
        case ChainProblemCode::NoTolerance: return "noTolerance";
        case ChainProblemCode::BadTolerance: return "badTolerance";
        case ChainProblemCode::NotClosed: return "notClosed";
        case ChainProblemCode::NotCoplanar: return "notCoplanar";
        case ChainProblemCode::UnsupportedElement: return "unsupportedElement";
    }
    return "noLinks";
}

const char* toString(ChainType type) noexcept {
    switch (type) {
        case ChainType::Linear: return "linear";
        case ChainType::Planar: return "planar";
        case ChainType::Angular: return "angular";
    }
    return "linear";
}

Result<std::vector<PartDimension>> partDimensions(const std::string& documentText,
                                                  std::shared_ptr<const modeling::FeatureRegistry> registry) {
    auto doc = modeling::PartDocument::fromJson(documentText, std::move(registry));
    if (!doc) return doc.error();
    std::vector<PartDimension> out;
    for (const std::string& id : doc.value().featureIds()) {
        auto f = doc.value().feature(id);
        if (!f || f.value().suppressed) continue;
        const modeling::FeatureInfo& info = f.value();
        if (info.sketch && info.sketchResult) {
            const auto& list = info.sketch->constraints;
            const auto& values = info.sketchResult->constraintValues;
            for (std::size_t i = 0; i < list.size() && i < values.size(); ++i) {
                using T = modeling::SketchConstraintType;
                const T t = list[i].type;
                if (list[i].driven || (t != T::Distance && t != T::DistanceX && t != T::DistanceY && t != T::Radius &&
                                       t != T::Diameter && t != T::PointCurveDistance))
                    continue;
                const double v = std::abs(values[i]);
                if (v <= kPositionTolerance) continue;
                out.push_back({id + "/c" + std::to_string(i + 1), id + ": " + modeling::toString(t), v});
            }
        }
        for (const auto& [name, value] : info.values) {
            std::string lower = name;
            for (char& ch : lower) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            const bool length = lower.find("angle") == std::string::npos && lower.find("count") == std::string::npos &&
                                lower.find("side") == std::string::npos && lower.find("ratio") == std::string::npos &&
                                lower.find("factor") == std::string::npos;
            if (!length || !std::isfinite(value) || std::abs(value) <= kPositionTolerance) continue;
            if (info.sketch) continue;  // sketch expression values are covered by the dimensions
            out.push_back({id + "/" + name, id + ": " + name, std::abs(value)});
        }
    }
    return out;
}

Result<ChainLink> manualChainLink(const AssemblyDocument& doc, GeometryRef from, GeometryRef to) {
    for (GeometryRef* r : {&from, &to}) {
        auto e = entityOf(doc, *r);
        if (!e) return e.error();
        doc.nameElement(*r);
    }
    ChainLink link;
    link.kind = ChainLinkKind::Manual;
    link.from = std::move(from);
    link.to = std::move(to);
    return link;
}

Result<ToleranceChain> buildToleranceChain(const AssemblyDocument& doc, GeometryRef a, GeometryRef b,
                                           const ChainBuildOptions& options) {
    auto closing = closingAxis(doc, a, b);
    if (!closing) return closing.error();
    const Vec3 d = closing.value().d;
    Graph g;

    // Faces (planes across the chain, cylinder axes across it) of every part, plus the closing elements.
    std::vector<OccurrencePath> parts;
    {
        OccurrencePath path;
        collectParts(doc, doc.topLevel(), path, parts);
    }
    std::map<OccurrencePath, std::vector<int>> partNodes;
    auto addNode = [&](const GeometryRef& ref, bool prefer) -> std::optional<int> {
        auto e = entityOf(doc, ref);
        if (!e) return std::nullopt;
        const auto p = position(e.value(), d);
        if (!p) return std::nullopt;
        const int n = g.node(ref.path, *p, ref, prefer);
        auto& list = partNodes[ref.path];
        if (std::find(list.begin(), list.end(), n) == list.end()) list.push_back(n);
        return n;
    };
    for (const OccurrencePath& path : parts) {
        auto def = doc.partDefinitionAt(path);
        if (!def) continue;
        const Definition& part = doc.definition(def.value());
        if (!part.topology) continue;
        for (std::uint32_t i = 0; i < part.topology->faces().size(); ++i) {
            GeometryRef ref{path, ElementRef::face(i), EntityUse::Auto, std::nullopt};
            auto e = entityOf(doc, ref);
            if (!e || (e.value().type != EntityType::Plane && !isAxis(e.value()))) continue;
            addNode(ref, false);
        }
    }
    const auto start = addNode(a, true);
    const auto goal = addNode(b, true);
    if (!start || !goal) return Error{ErrorCode::InvalidInput, "the elements of the closing link are not parallel"};
    if (*start == *goal)
        return Error{ErrorCode::InvalidInput, "the elements of the closing link lie on one face of one part"};

    // Mates are contacts between parts.
    for (const DocumentMate& m : doc.mates()) {
        if (m.suppressed || m.broken()) continue;
        const MateType t = m.spec.type;
        if (t != MateType::Coincident && t != MateType::Distance && t != MateType::LimitDistance &&
            t != MateType::Concentric && t != MateType::Tangent)
            continue;
        if (t == MateType::Tangent) continue;
        const auto x = addNode(m.spec.a, false);
        const auto y = addNode(m.spec.b, false);
        if (!x || !y || *x == *y || g.nodes[*x].path == g.nodes[*y].path) continue;
        ChainLink link;
        link.kind = ChainLinkKind::Mate;
        link.mate = m.id;
        link.name = m.spec.name;  // empty: the report and the page name it by the mate number
        link.from = m.spec.a;
        link.to = m.spec.b;
        const double length = std::abs(g.nodes[*y].position - g.nodes[*x].position);
        if (t == MateType::Coincident || t == MateType::Concentric) {
            link.tolerance.kind = ChainToleranceKind::Contact;
        } else if (t == MateType::LimitDistance) {
            link.tolerance = {ChainToleranceKind::Limits, "", std::max(m.spec.value, m.spec.valueMax) - length,
                              std::min(m.spec.value, m.spec.valueMax) - length};
        }
        g.edges[*x].push_back({*y, 1.0, link});
        std::swap(link.from, link.to);
        g.edges[*y].push_back({*x, 1.0, link});
    }

    // Dimensions inside one part: preferred when a part dimension has the measured value.
    std::map<DefinitionId, std::vector<PartDimension>> dimensions;
    for (auto& [path, list] : partNodes) {
        auto def = doc.partDefinitionAt(path);
        if (!def) continue;
        const Definition& part = doc.definition(def.value());
        if (!dimensions.count(part.id)) {
            std::vector<PartDimension> found;
            if (options.registry && part.partDocument) {
                auto r = partDimensions(*part.partDocument, options.registry);
                if (r) found = std::move(r).value();
            }
            dimensions[part.id] = std::move(found);
        }
        for (const int x : list)
            for (const int y : list) {
                if (x == y) continue;
                if ((x == *start && y == *goal) || (x == *goal && y == *start)) continue;  // the closing link itself
                const double length = std::abs(g.nodes[y].position - g.nodes[x].position);
                if (length <= kPositionTolerance) continue;
                ChainLink link;
                link.kind = ChainLinkKind::Part;
                link.from = g.nodes[x].ref;
                link.to = g.nodes[y].ref;
                link.name = part.name;
                double cost = 100.0;  // a size measured in the model, only when no dimension fits
                for (const PartDimension& dim : dimensions[part.id]) {
                    if (std::abs(dim.value - length) > kPositionTolerance) continue;
                    link.dimension = dim.key;
                    link.name = part.name + " " + dim.label;
                    cost = 1.0;
                    for (const DimensionTolerance& k : doc.dimensionTolerances())
                        if (k.definition == part.id && k.dimension == dim.key) link.tolerance = k.tolerance;
                    break;
                }
                g.edges[x].push_back({y, cost, link});
            }
    }

    // Dijkstra with a deterministic order.
    const std::size_t n = g.nodes.size();
    std::vector<double> cost(n, 1e300);
    std::vector<std::pair<int, const Edge*>> back(n, {-1, nullptr});
    std::priority_queue<std::pair<double, int>, std::vector<std::pair<double, int>>, std::greater<>> queue;
    cost[*start] = 0.0;
    queue.push({0.0, *start});
    while (!queue.empty()) {
        const auto [c, x] = queue.top();
        queue.pop();
        if (c > cost[x]) continue;
        for (const Edge& e : g.edges[x]) {
            if (c + e.cost < cost[e.to] - 1e-9) {
                cost[e.to] = c + e.cost;
                back[e.to] = {x, &e};
                queue.push({cost[e.to], e.to});
            }
        }
    }
    if (cost[*goal] >= 1e300)
        return Error{ErrorCode::InvalidInput, "no chain of dimensions and mates connects the elements of the closing link"};

    ToleranceChain chain;
    chain.a = a;
    chain.b = b;
    doc.nameElement(chain.a);
    doc.nameElement(chain.b);
    for (int x = *goal; x != *start; x = back[x].first) chain.links.push_back(back[x].second->link);
    std::reverse(chain.links.begin(), chain.links.end());
    for (ChainLink& link : chain.links) {
        doc.nameElement(link.from);
        doc.nameElement(link.to);
    }
    return chain;
}

ChainEvaluation evaluateToleranceChain(const AssemblyDocument& doc, const ToleranceChain& chain) {
    if (chain.type == ChainType::Planar) return detail::evaluatePlanarChain(doc, chain);
    if (chain.type == ChainType::Angular) return detail::evaluateAngularChain(doc, chain);
    ChainEvaluation out;
    auto closing = closingAxis(doc, chain.a, chain.b);
    if (!closing) {
        out.problems.push_back({ChainProblemCode::Dangling, -1, closing.error().message});
        return out;
    }
    const Vec3 d = closing.value().d;
    for (int k = 0; k < 3; ++k) out.axis[k] = d[k];
    out.nominal = closing.value().b - closing.value().a;
    if (chain.links.empty()) out.problems.push_back({ChainProblemCode::NoLinks, -1, {}});

    std::vector<ChainTerm> terms;
    bool measurable = true;
    for (std::size_t i = 0; i < chain.links.size(); ++i) {
        const ChainLink& l = chain.links[i];
        ChainLinkResult r;
        r.name = l.name;
        r.kind = l.kind;
        r.dimension = l.dimension;
        const int index = static_cast<int>(i);
        auto from = entityOf(doc, l.from);
        auto to = entityOf(doc, l.to);
        if (!from || !to) {
            out.problems.push_back({ChainProblemCode::Dangling, index, (!from ? from : to).error().message});
            out.links.push_back(std::move(r));
            measurable = false;
            continue;
        }
        const auto p = position(from.value(), d);
        const auto q = position(to.value(), d);
        if (!p || !q) {
            out.problems.push_back({ChainProblemCode::NotParallel, index, {}});
            out.links.push_back(std::move(r));
            measurable = false;
            continue;
        }
        const double step = *q - *p;
        r.direction = step < -kPositionTolerance ? -1 : 1;
        r.coefficient = r.direction;
        r.nominal = std::abs(step);
        out.sumNominal += step;
        ChainTolerance tolerance = l.tolerance;
        if (tolerance.kind == ChainToleranceKind::None) {
            out.problems.push_back({ChainProblemCode::NoTolerance, index, {}});
        } else {
            auto t = detail::toleranceDeviations(tolerance, r.nominal, r.upper, r.lower);
            if (!t) out.problems.push_back({ChainProblemCode::BadTolerance, index, t.error().message});
            else r.tolerance = t.value();
        }
        terms.push_back({r.direction, r.upper, r.lower, l.law.lambda, l.law.alpha});
        out.links.push_back(std::move(r));
    }
    out.closureError = out.nominal - out.sumNominal;
    if (measurable && !chain.links.empty() && std::abs(out.closureError) > 10 * kPositionTolerance)
        out.problems.push_back({ChainProblemCode::NotClosed, -1, {}});
    if (!out.problems.empty()) return out;

    out.calculation = calculateChain(terms, chain.risk);
    for (std::size_t i = 0; i < out.links.size(); ++i) {
        out.links[i].shareMaxMin = out.calculation.shareMaxMin[i];
        out.links[i].shareProbabilistic = out.calculation.shareProbabilistic[i];
    }
    if (chain.required)
        out.outPercent = outOfTolerancePercent(out.calculation.probabilistic.middle, out.calculation.sigma,
                                               chain.required->lower, chain.required->upper);
    return out;
}

namespace detail {

Result<double> toleranceDeviations(const ChainTolerance& t, double nominal, double& upper, double& lower) {
    upper = lower = 0.0;
    if (t.kind == ChainToleranceKind::Limits) {
        upper = t.upper;
        lower = t.lower;
    } else if (t.kind == ChainToleranceKind::Class) {
        auto d = drawing_v2::annotations::limitDeviations(nominal, t.cls);
        if (!d) return d.error();
        upper = d.value().upperUm / 1000.0;
        lower = d.value().lowerUm / 1000.0;
    }
    return upper - lower;
}

}  // namespace detail

}  // namespace bendcore::assembly_v2
