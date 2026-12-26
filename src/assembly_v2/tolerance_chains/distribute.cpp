// Inverse problem of a dimension chain: distribution of the required tolerance of the closing link over the links
// (equal tolerances or one IT grade for all links; GOST 16320, stage F10).

#include <bendcore/assembly_v2/tolerance_chains.hpp>
#include <bendcore/drawing_v2/tolerances.hpp>

#include <cmath>
#include <cstdio>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

namespace {

constexpr double kMaxNominal = 500.0;  // mm: the unit of the method of equal grades i = 0.45 cbrt(D) + 0.001 D
constexpr double kEps = 1e-9;

Error invalid(std::string message) { return Error{ErrorCode::InvalidInput, std::move(message)}; }

std::string mm(double v) {
    char buffer[64];
    std::snprintf(buffer, sizeof buffer, "%.4f", v);
    return buffer;
}

// Closing tolerance of a set of tolerances T (mm) with the coefficients |xi|.
double closingTolerance(const std::vector<DistributeLink>& links, const std::vector<double>& tolerance,
                        DistributeMethod method, double risk) {
    double sum = 0.0, squares = 0.0;
    for (std::size_t i = 0; i < links.size(); ++i) {
        const double xi = links[i].coefficient;
        sum += std::abs(xi) * tolerance[i];
        squares += links[i].lambda * xi * xi * tolerance[i] * tolerance[i];
    }
    return method == DistributeMethod::MaxMin ? sum : risk * std::sqrt(squares);
}

void fieldDeviations(const std::string& field, double t, double& upper, double& lower) {
    if (field == "H") {
        upper = t;
        lower = 0.0;
    } else if (field == "h") {
        upper = 0.0;
        lower = -t;
    } else {
        upper = t / 2.0;
        lower = -t / 2.0;
    }
}

}  // namespace

Result<DistributeResult> distributeTolerance(double requiredT, const std::vector<DistributeLink>& links,
                                             DistributeMethod method, DistributeRule rule, double risk) {
    if (!std::isfinite(requiredT) || requiredT <= 0.0) return invalid("distribution: the required tolerance must be positive");
    if (!std::isfinite(risk) || risk <= 0.0) return invalid("distribution: the risk coefficient t must be positive");
    if (links.empty()) return invalid("distribution: the chain has no links");
    std::vector<double> tolerance(links.size(), 0.0);
    double fixedSum = 0.0, fixedSquares = 0.0;
    std::size_t freeCount = 0;
    for (std::size_t i = 0; i < links.size(); ++i) {
        const DistributeLink& l = links[i];
        if (!std::isfinite(l.coefficient) || !std::isfinite(l.lambda) || l.lambda <= 0.0)
            return invalid("distribution: the coefficient and lambda of a link must be finite and lambda positive");
        if (l.fixed) {
            const double t = l.fixedUpper - l.fixedLower;
            if (!std::isfinite(t) || t < 0.0) return invalid("distribution: a fixed link has invalid limit deviations");
            tolerance[i] = t;
            fixedSum += std::abs(l.coefficient) * t;
            fixedSquares += l.lambda * l.coefficient * l.coefficient * t * t;
            continue;
        }
        ++freeCount;
        if (l.field != "H" && l.field != "h" && l.field != "js")
            return invalid("distribution: the tolerance field of a link must be H, h or js");
        if (!(l.nominal > 0.0) || !std::isfinite(l.nominal)) return invalid("distribution: the nominal of a link must be positive");
        if (l.nominal > kMaxNominal)
            return invalid("distribution: links over 500 mm are not supported (the ISO 286 tables of the code reach 3150 mm; "
                           "the limit is deliberate)");
    }
    if (freeCount == 0) return invalid("distribution: every link is fixed, nothing to distribute");

    // Share of the required tolerance left for the free links.
    const double remainder = method == DistributeMethod::MaxMin
                                 ? requiredT - fixedSum
                                 : requiredT * requiredT - risk * risk * fixedSquares;  // squared, mm^2
    if (remainder <= kEps * kEps)
        return invalid("distribution: the fixed links use up the required tolerance (" +
                       mm(method == DistributeMethod::MaxMin ? fixedSum : risk * std::sqrt(fixedSquares)) + " mm of " +
                       mm(requiredT) + " mm)");

    DistributeResult out;
    double freeSum = 0.0, freeSquares = 0.0;  // sum |xi| and sum lambda xi^2 over the free links
    for (std::size_t i = 0; i < links.size(); ++i)
        if (!links[i].fixed) {
            freeSum += std::abs(links[i].coefficient);
            freeSquares += links[i].lambda * links[i].coefficient * links[i].coefficient;
        }
    if (freeSum <= 0.0) return invalid("distribution: the free links do not influence the closing link (xi = 0)");

    std::vector<std::string> classes(links.size());
    if (rule == DistributeRule::Equal) {
        const double t = method == DistributeMethod::MaxMin ? remainder / freeSum
                                                            : std::sqrt(remainder / (risk * risk * freeSquares));
        for (std::size_t i = 0; i < links.size(); ++i)
            if (!links[i].fixed) tolerance[i] = t;
    } else {
        // The largest grade whose table tolerances fit the remainder (IT18 downwards).
        int found = 0;
        double lastTotal = 0.0;
        double minimal = -1.0;
        for (int grade = 18; grade >= 1 && !found; --grade) {
            std::vector<double> t = tolerance;
            bool defined = true;
            for (std::size_t i = 0; i < links.size() && defined; ++i) {
                if (links[i].fixed) continue;
                auto it = drawing_v2::annotations::standardToleranceUm(links[i].nominal, grade);
                if (!it) defined = false;
                else t[i] = it.value() / 1000.0;
            }
            if (!defined) continue;
            const double total = closingTolerance(links, t, method, risk);
            lastTotal = total;
            minimal = total;
            if (total <= requiredT + kEps) {
                found = grade;
                tolerance = t;
            }
        }
        if (!found)
            return invalid("distribution: no IT grade fits; the smallest reachable tolerance of the closing link is " +
                           mm(minimal < 0.0 ? lastTotal : minimal) + " mm (IT1) against " + mm(requiredT) + " mm required");
        out.grade = found;
        // The estimate of the number of tolerance units a (GOST 16320), only for the report.
        double sumI = 0.0, squaresI = 0.0;
        for (std::size_t i = 0; i < links.size(); ++i) {
            if (links[i].fixed) continue;
            auto unit = drawing_v2::annotations::toleranceUnitUm(links[i].nominal);
            if (!unit) return unit.error();
            const double u = unit.value() / 1000.0;
            sumI += std::abs(links[i].coefficient) * u;
            squaresI += links[i].lambda * links[i].coefficient * links[i].coefficient * u * u;
        }
        // a = T_rem / (sum |xi| i) for max-min; t * sqrt(sum lambda xi^2 a^2 i^2) = T_rem otherwise.
        out.unitCount = method == DistributeMethod::MaxMin ? remainder / sumI : std::sqrt(remainder / (risk * risk * squaresI));
    }

    for (std::size_t i = 0; i < links.size(); ++i) {
        const DistributeLink& l = links[i];
        DistributeProposal p;
        p.fixed = l.fixed;
        p.nominal = l.nominal;
        p.coefficient = l.coefficient;
        if (l.fixed) {
            p.tolerance = tolerance[i];
            p.upper = l.fixedUpper;
            p.lower = l.fixedLower;
        } else if (rule == DistributeRule::SameGrade) {
            p.cls = l.field + std::to_string(out.grade);
            auto d = drawing_v2::annotations::limitDeviations(l.nominal, p.cls);
            if (!d) return d.error();
            p.upper = d.value().upperUm / 1000.0;
            p.lower = d.value().lowerUm / 1000.0;
            p.tolerance = p.upper - p.lower;
            tolerance[i] = p.tolerance;
        } else {
            p.tolerance = tolerance[i];
            fieldDeviations(l.field, tolerance[i], p.upper, p.lower);
        }
        out.links.push_back(std::move(p));
    }
    out.achieved = closingTolerance(links, tolerance, method, risk);
    out.reserve = requiredT - out.achieved;
    return out;
}

Result<DistributeResult> distributeChainTolerance(const AssemblyDocument& doc, const ToleranceChain& chain,
                                                 const DistributeChainOptions& options) {
    if (chain.type == ChainType::Angular) return invalid("the distribution of tolerances is for linear and planar chains");
    // A link without a tolerance is still measurable: the nominals and coefficients come from the model.
    ToleranceChain probe = chain;
    for (ChainLink& l : probe.links)
        if (l.tolerance.kind == ChainToleranceKind::None) l.tolerance = {ChainToleranceKind::Contact, "", 0.0, 0.0};
    const ChainEvaluation m = evaluateToleranceChain(doc, probe);
    if (!m.ok())
        return invalid("the chain has problems: " + std::string(toString(m.problems[0].code)) + " " + m.problems[0].detail);
    double required = 0.0;
    if (options.requiredT) required = *options.requiredT;
    else if (chain.required) required = chain.required->upper - chain.required->lower;
    else return invalid("the closing link has no required tolerance: pass spec.requiredT");

    std::vector<DistributeLink> links;
    for (std::size_t i = 0; i < chain.links.size(); ++i) {
        DistributeLink l;
        l.nominal = m.links[i].nominal;
        l.coefficient = std::abs(m.links[i].coefficient);
        l.lambda = chain.links[i].law.lambda;
        l.fixed = (i < options.fixed.size() && options.fixed[i]) || chain.links[i].tolerance.kind == ChainToleranceKind::Contact;
        if (i < options.fields.size() && !options.fields[i].empty()) l.field = options.fields[i];
        if (l.fixed && chain.links[i].tolerance.kind != ChainToleranceKind::None) {
            l.fixedUpper = m.links[i].upper;
            l.fixedLower = m.links[i].lower;
        }
        links.push_back(std::move(l));
    }
    // The angular tolerance of a link is a term of the chain that is not distributed: a fixed pseudo-link whose
    // tolerance is its contribution |xi'| T_angle (mm) with the dispersion of its link.
    for (const ChainAngleTerm& t : m.angleTerms) {
        DistributeLink l;
        l.fixed = true;
        l.lambda = chain.links[std::size_t(t.link)].law.lambda;
        l.fixedUpper = t.tolerance / 2.0;
        l.fixedLower = -t.tolerance / 2.0;
        links.push_back(std::move(l));
    }
    auto r = distributeTolerance(required, links, options.method, options.rule, chain.risk);
    if (!r) return r;
    r.value().links.resize(chain.links.size());
    return r;
}

}  // namespace bendcore::assembly_v2
