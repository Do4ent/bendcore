// Planar and angular dimension chains with manual links (stage F10; docs/assembly/TOLERANCE_CHAINS.md, sections 3.4
// and 3.5). Planar: links are vectors in the plane of the chain, projected onto the closing vector. Angular: links
// are angles between directions or plane normals measured in the reference plane.

#include <bendcore/assembly_v2/occt_entities.hpp>
#include <bendcore/assembly_v2/tolerance_chains.hpp>

#include "chain_internal.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace bendcore::assembly_v2::detail {

using kernel::Result;

namespace {

constexpr double kPlaneTolerance = 1e-6;    // mm: a point off the plane of the chain
constexpr double kDirectionTolerance = 1e-6;  // cosine: an axis or a normal off the chain direction
constexpr double kClosureTolerance = 1e-5;    // mm or degrees

constexpr double kRadPerDeg = std::numbers::pi / 180.0;

bool isAxis(const Entity& e) { return e.type == EntityType::Axis || e.type == EntityType::Cylinder; }
bool isPoint(const Entity& e) { return e.type == EntityType::Point || e.type == EntityType::Sphere; }

// Every element of the chain in order: a, b, then from and to of every link.
struct Elements {
    std::vector<Entity> list;
    std::vector<int> owner;  // -1: the closing link, else the link index
};

// Resolves all elements; false when one is dangling (the problem is recorded).
bool resolve(const AssemblyDocument& doc, const ToleranceChain& chain, Elements& el, ChainEvaluation& out) {
    auto add = [&](const GeometryRef& ref, int owner) {
        auto e = doc.worldEntity(ref);
        if (!e) {
            out.problems.push_back({ChainProblemCode::Dangling, owner, e.error().message});
            return false;
        }
        Entity v = e.value();
        if (v.hasDirection()) v.direction = v.direction.normalized();
        el.list.push_back(v);
        el.owner.push_back(owner);
        return true;
    };
    bool ok = add(chain.a, -1);
    ok = add(chain.b, -1) && ok;
    for (std::size_t i = 0; i < chain.links.size(); ++i) {
        ok = add(chain.links[i].from, int(i)) && ok;
        ok = add(chain.links[i].to, int(i)) && ok;
    }
    return ok;
}

// Tolerance of a link with the problems of an unusable one recorded.
void linkTolerance(const ChainLink& l, int index, ChainLinkResult& r, bool angular, ChainEvaluation& out) {
    if (l.tolerance.kind == ChainToleranceKind::None) {
        out.problems.push_back({ChainProblemCode::NoTolerance, index, {}});
    } else if (angular && l.tolerance.kind == ChainToleranceKind::Class) {
        out.problems.push_back({ChainProblemCode::BadTolerance, index,
                                "an ISO 286 class is defined for lengths, not for angles: set limit deviations"});
    } else {
        auto t = toleranceDeviations(l.tolerance, r.nominal, r.upper, r.lower);
        if (!t) out.problems.push_back({ChainProblemCode::BadTolerance, index, t.error().message});
        else r.tolerance = t.value();
    }
}

void finish(ChainEvaluation& out, const std::vector<ChainTerm>& terms, const ToleranceChain& chain, std::size_t linkCount) {
    out.calculation = calculateChain(terms, chain.risk);
    for (std::size_t i = 0; i < linkCount; ++i) {
        out.links[i].shareMaxMin = out.calculation.shareMaxMin[i];
        out.links[i].shareProbabilistic = out.calculation.shareProbabilistic[i];
    }
    for (std::size_t k = 0; k < out.angleTerms.size(); ++k) {
        out.angleTerms[k].shareMaxMin = out.calculation.shareMaxMin[linkCount + k];
        out.angleTerms[k].shareProbabilistic = out.calculation.shareProbabilistic[linkCount + k];
    }
    if (chain.required)
        out.outPercent = outOfTolerancePercent(out.calculation.probabilistic.middle, out.calculation.sigma,
                                               chain.required->lower, chain.required->upper);
}

}  // namespace

ChainEvaluation evaluatePlanarChain(const AssemblyDocument& doc, const ToleranceChain& chain) {
    ChainEvaluation out;
    out.type = ChainType::Planar;
    out.unit = "mm";
    if (chain.links.empty()) out.problems.push_back({ChainProblemCode::NoLinks, -1, {}});
    Elements el;
    if (!resolve(doc, chain, el, out)) return out;

    bool supported = true;
    for (std::size_t k = 0; k < el.list.size(); ++k) {
        if (!isAxis(el.list[k]) && !isPoint(el.list[k])) {
            out.problems.push_back({ChainProblemCode::UnsupportedElement, el.owner[k],
                                    "a planar chain takes axes, cylinders and points: a plane face has no reference point"});
            supported = false;
        }
    }
    if (!supported) return out;

    // Normal of the plane of the chain: the first axis, else the first three non-collinear points.
    Vec3 n = Vec3::Zero();
    for (const Entity& e : el.list)
        if (isAxis(e)) {
            n = e.direction;
            break;
        }
    if (n.norm() < 0.5) {
        std::vector<Vec3> pts;
        for (const Entity& e : el.list) {
            if (pts.size() >= 3) break;
            if (pts.empty() || (e.point - pts.front()).norm() > kPlaneTolerance) {
                if (pts.size() == 2) {
                    const Vec3 c = (pts[1] - pts[0]).cross(e.point - pts[0]);
                    if (c.norm() <= kPlaneTolerance) continue;
                }
                pts.push_back(e.point);
            }
        }
        if (pts.size() < 3) {
            out.problems.push_back({ChainProblemCode::UnsupportedElement, -1,
                                    "no plane of the chain: it needs an axis or three non-collinear points"});
            return out;
        }
        n = (pts[1] - pts[0]).cross(pts[2] - pts[0]).normalized();
    }

    // The sign of the normal is canonical (the largest component positive), not that of the axis entity: the sign of
    // the angular term of a link with asymmetric limits does not depend on how an axis happens to be oriented.
    {
        int k = 0;
        for (int i = 1; i < 3; ++i)
            if (std::abs(n[i]) > std::abs(n[k]) + 1e-9) k = i;
        if (n[k] < 0.0) n = -n;
    }

    // Every axis along n, every point at one height along n.
    bool planeOk = true;
    double height = 0.0;
    bool haveHeight = false;
    for (std::size_t k = 0; k < el.list.size(); ++k) {
        const Entity& e = el.list[k];
        bool bad = false;
        if (isAxis(e)) bad = std::abs(std::abs(e.direction.dot(n)) - 1.0) > kDirectionTolerance;
        else {
            const double h = e.point.dot(n);
            if (!haveHeight) {
                height = h;
                haveHeight = true;
            }
            bad = std::abs(h - height) > kPlaneTolerance;
        }
        if (bad) {
            out.problems.push_back({ChainProblemCode::NotCoplanar, el.owner[k], {}});
            planeOk = false;
        }
    }
    if (!planeOk) return out;

    auto inPlane = [&](const Entity& e) { return Vec3(e.point - e.point.dot(n) * n); };
    const Vec3 closingVec = inPlane(el.list[1]) - inPlane(el.list[0]);
    const double closingLength = closingVec.norm();
    if (closingLength < kPlaneTolerance) {
        out.problems.push_back({ChainProblemCode::UnsupportedElement, -1, "the closing link has zero length: no direction of the chain"});
        return out;
    }
    const Vec3 d = closingVec / closingLength;
    for (int k = 0; k < 3; ++k) out.axis[k] = d[k];
    out.nominal = closingLength;

    std::vector<ChainTerm> terms;
    std::vector<ChainTerm> angleTerms;
    Vec3 sum = Vec3::Zero();
    for (std::size_t i = 0; i < chain.links.size(); ++i) {
        const ChainLink& l = chain.links[i];
        const int index = int(i);
        ChainLinkResult r;
        r.name = l.name;
        r.kind = l.kind;
        r.dimension = l.dimension;
        const Vec3 v = inPlane(el.list[2 + 2 * i + 1]) - inPlane(el.list[2 + 2 * i]);
        const double length = v.norm();
        sum += v;
        r.nominal = length;
        if (length < kPlaneTolerance) {
            out.problems.push_back({ChainProblemCode::UnsupportedElement, index, "the link has zero length"});
            out.links.push_back(std::move(r));
            continue;
        }
        const double xi = v.dot(d) / length;
        r.coefficient = xi;
        r.direction = xi < 0.0 ? -1 : 1;
        out.sumNominal += v.dot(d);
        linkTolerance(l, index, r, false, out);
        terms.push_back({r.direction, r.upper, r.lower, l.law.lambda, l.law.alpha, std::abs(xi)});
        out.links.push_back(std::move(r));
        if (l.angle && l.angle->kind != ChainToleranceKind::None) {
            ChainAngleTerm a;
            a.link = index;
            a.coefficient = n.cross(v).dot(d);
            if (l.angle->kind == ChainToleranceKind::Class) {
                out.problems.push_back({ChainProblemCode::BadTolerance, index,
                                        "an ISO 286 class is defined for lengths, not for angles: set limit deviations"});
            } else {
                double up = 0.0, lo = 0.0;
                auto t = toleranceDeviations(*l.angle, 0.0, up, lo);
                if (!t) out.problems.push_back({ChainProblemCode::BadTolerance, index, t.error().message});
                a.upper = up;
                a.lower = lo;
                a.tolerance = std::abs(a.coefficient) * (up - lo) * kRadPerDeg;
            }
            out.angleTerms.push_back(a);
            angleTerms.push_back({a.coefficient < 0.0 ? -1 : 1, a.upper * kRadPerDeg, a.lower * kRadPerDeg, l.law.lambda,
                                  l.law.alpha, std::abs(a.coefficient)});
        }
    }
    out.closureError = (closingVec - sum).norm();
    if (out.problems.empty() && !chain.links.empty() && out.closureError > kClosureTolerance)
        out.problems.push_back({ChainProblemCode::NotClosed, -1, {}});
    if (!out.problems.empty()) return out;
    terms.insert(terms.end(), angleTerms.begin(), angleTerms.end());
    finish(out, terms, chain, chain.links.size());
    return out;
}

namespace {

// Angle from direction u to direction w counted counter-clockwise about n, degrees in [0, modulus).
double angleAbout(const Vec3& u, const Vec3& w, const Vec3& n, double modulus) {
    double a = std::atan2(u.cross(w).dot(n), u.dot(w)) / kRadPerDeg;
    a = std::fmod(a, modulus);
    if (a < 0.0) a += modulus;
    if (modulus - a < 1e-9) a = 0.0;
    return a;
}

}  // namespace

ChainEvaluation evaluateAngularChain(const AssemblyDocument& doc, const ToleranceChain& chain) {
    ChainEvaluation out;
    out.type = ChainType::Angular;
    out.unit = "deg";
    if (chain.links.empty()) out.problems.push_back({ChainProblemCode::NoLinks, -1, {}});
    Elements el;
    if (!resolve(doc, chain, el, out)) return out;

    bool supported = true;
    bool anyLine = false;
    for (std::size_t k = 0; k < el.list.size(); ++k) {
        const Entity& e = el.list[k];
        if (!e.hasDirection()) {
            out.problems.push_back({ChainProblemCode::UnsupportedElement, el.owner[k],
                                    "an angular chain takes axes, cylinders and plane faces"});
            supported = false;
        }
        if (isAxis(e)) anyLine = true;
    }
    if (!supported) return out;
    // A straight line has no sense: an angle with a line is defined modulo 180 degrees; an angle between two plane
    // normals is oriented and lies in [0, 360). The closure of a chain with a line anywhere is taken modulo 180.
    const double chainModulus = anyLine ? 180.0 : 360.0;
    const auto pairModulus = [&](std::size_t from, std::size_t to) {
        return isAxis(el.list[from]) || isAxis(el.list[to]) ? 180.0 : 360.0;
    };

    // Reference plane: the normal of the plane spanned by the directions of the closing link, else of the first link
    // with non-parallel directions, else any plane through the direction of the closing link.
    Vec3 n = el.list[0].direction.cross(el.list[1].direction);
    for (std::size_t i = 0; i < chain.links.size() && n.norm() < kDirectionTolerance; ++i)
        n = el.list[2 + 2 * i].direction.cross(el.list[3 + 2 * i].direction);
    if (n.norm() < kDirectionTolerance) {
        Vec3 u, w;
        perpendicularBasis(el.list[0].direction, u, w);
        n = u;
    }
    n.normalize();
    for (int k = 0; k < 3; ++k) out.axis[k] = n[k];

    bool planeOk = true;
    for (std::size_t k = 0; k < el.list.size(); ++k)
        if (std::abs(el.list[k].direction.dot(n)) > kDirectionTolerance) {
            out.problems.push_back({ChainProblemCode::NotCoplanar, el.owner[k], {}});
            planeOk = false;
        }
    if (!planeOk) return out;

    out.nominal = angleAbout(el.list[0].direction, el.list[1].direction, n, pairModulus(0, 1));
    std::vector<ChainTerm> terms;
    double sum = 0.0;
    for (std::size_t i = 0; i < chain.links.size(); ++i) {
        const ChainLink& l = chain.links[i];
        ChainLinkResult r;
        r.name = l.name;
        r.kind = l.kind;
        r.nominal = angleAbout(el.list[2 + 2 * i].direction, el.list[3 + 2 * i].direction, n, pairModulus(2 + 2 * i, 3 + 2 * i));
        sum += r.nominal;
        linkTolerance(l, int(i), r, true, out);
        terms.push_back({1, r.upper, r.lower, l.law.lambda, l.law.alpha, 1.0});
        out.links.push_back(std::move(r));
    }
    out.sumNominal = sum;
    double err = std::fmod(out.nominal - sum, chainModulus);
    if (err > chainModulus / 2.0) err -= chainModulus;
    if (err <= -chainModulus / 2.0) err += chainModulus;
    out.closureError = err;
    if (out.problems.empty() && !chain.links.empty() && std::abs(err) > kClosureTolerance)
        out.problems.push_back({ChainProblemCode::NotClosed, -1, {}});
    if (!out.problems.empty()) return out;
    finish(out, terms, chain, chain.links.size());
    return out;
}

}  // namespace bendcore::assembly_v2::detail
