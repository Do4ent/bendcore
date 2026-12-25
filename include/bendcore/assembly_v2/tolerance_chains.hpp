#pragma once

// Tolerance (dimension) chains of an assembly (stage E3; docs/assembly/TOLERANCE_CHAINS.md): terms of GOST 16319,
// methods of GOST 16320 (maximum-minimum and probabilistic). The chain is one-dimensional: every element is
// projected onto the axis of the closing link.

#include <bendcore/assembly_v2/assembly_document.hpp>

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace bendcore::modeling {
class FeatureRegistry;
}

namespace bendcore::assembly_v2 {

// ---- calculation (pure arithmetic)

struct ChainTerm {
    int direction = 1;   // +1 increasing link, -1 decreasing link
    double upper = 0.0;  // limit deviations of the link, mm
    double lower = 0.0;
    double lambda = 1.0 / 9.0;
    double alpha = 0.0;
    // Modulus of the influence coefficient xi = direction * coefficient (stage F10): 1 for linear and angular links,
    // |v.d| for a planar link, |xi'| for the angular tolerance term of a planar link. Last field: older aggregate
    // initializers keep working.
    double coefficient = 1.0;
};

struct ChainMethodResult {
    double upper = 0.0;      // limit deviations of the closing link, mm
    double lower = 0.0;
    double tolerance = 0.0;  // upper - lower
    double middle = 0.0;     // coordinate of the middle of the tolerance field
};

struct ChainCalculation {
    ChainMethodResult maxMin;
    ChainMethodResult probabilistic;
    double sigma = 0.0;              // standard deviation of the closing link, mm
    std::vector<double> shareMaxMin;  // contribution of every link, %
    std::vector<double> shareProbabilistic;
};

// xi_i = direction_i * coefficient_i. ES = sum xi (xi > 0 ? ES_i : EI_i), EI symmetrically,
// T_max-min = sum |xi_i| T_i; T_prob = t * sqrt(sum lambda_i T_i^2).
ChainCalculation calculateChain(const std::vector<ChainTerm>& terms, double risk);

// Percent of assemblies whose closing deviation (normal law, mean `mean`, standard deviation `sigma`) is outside
// [lower, upper].
double outOfTolerancePercent(double mean, double sigma, double lower, double upper);

// ---- model

// A dimension of a part that a chain link can carry: a linear sketch dimension or a length parameter.
struct PartDimension {
    std::string key;    // "Sketch001/c3", "Extrude001/distance"
    std::string label;  // "Sketch001: DistanceX", "Extrude001: distance"
    double value = 0.0;  // mm
};

// Dimensions of a part document (it is loaded and rebuilt).
kernel::Result<std::vector<PartDimension>> partDimensions(const std::string& documentText,
                                                          std::shared_ptr<const modeling::FeatureRegistry> registry);

struct ChainBuildOptions {
    // Without a registry the links carry no part dimensions (they are measured in the model).
    std::shared_ptr<const modeling::FeatureRegistry> registry;
};

// Chain between two elements: the shortest path through part dimensions (preferred) and mates. The links of the
// tolerances remembered for the part dimensions are filled in. The chain is not added to the document.
kernel::Result<ToleranceChain> buildToleranceChain(const AssemblyDocument& doc, GeometryRef a, GeometryRef b,
                                                   const ChainBuildOptions& options = {});

// A manual link between two elements (its nominal is measured in the model).
kernel::Result<ChainLink> manualChainLink(const AssemblyDocument& doc, GeometryRef from, GeometryRef to);

enum class ChainProblemCode {
    NoLinks, Dangling, NotParallel, NoTolerance, BadTolerance, NotClosed,
    NotCoplanar,        // planar and angular chains: an element is not in the plane of the chain
    UnsupportedElement  // a plane face in a planar chain, a point in an angular chain, a degenerate closing link
};
const char* toString(ChainProblemCode code) noexcept;

struct ChainProblem {
    ChainProblemCode code = ChainProblemCode::NoLinks;
    int link = -1;  // -1: the closing link or the chain as a whole
    std::string detail;
};

struct ChainLinkResult {
    std::string name;
    ChainLinkKind kind = ChainLinkKind::Manual;
    std::string dimension;
    double nominal = 0.0;  // length of the link measured in the model, mm (>= 0)
    int direction = 1;     // +1 increasing, -1 decreasing
    double upper = 0.0;
    double lower = 0.0;
    double tolerance = 0.0;
    double shareMaxMin = 0.0;
    double shareProbabilistic = 0.0;
    double coefficient = 1.0;  // signed influence coefficient xi (linear: +-1; planar: v.d / |v| projection factor)
};

// Planar chains: the angular tolerance of the direction of a link as a separate term of the chain.
struct ChainAngleTerm {
    int link = 0;               // index of the link
    double coefficient = 0.0;   // signed xi' = (n x v).d, mm per radian
    double upper = 0.0;         // limit deviations of the direction, degrees
    double lower = 0.0;
    double tolerance = 0.0;     // |xi'| * T_angle, mm: the contribution to the closing tolerance (max-min)
    double shareMaxMin = 0.0;
    double shareProbabilistic = 0.0;
};

struct ChainEvaluation {
    double nominal = 0.0;        // closing link measured in the model, mm
    double sumNominal = 0.0;     // signed sum of the link nominals
    double closureError = 0.0;   // nominal - sumNominal
    double axis[3] = {0, 0, 1};  // direction of the chain
    std::vector<ChainLinkResult> links;
    ChainType type = ChainType::Linear;
    std::string unit = "mm";             // unit of the nominals and deviations of links and the closing link: mm or deg
    std::vector<ChainAngleTerm> angleTerms;  // planar chains
    std::vector<ChainProblem> problems;  // not empty: no results below
    ChainCalculation calculation;
    std::optional<double> outPercent;  // with a required tolerance of the closing link
    bool ok() const { return problems.empty(); }
};

ChainEvaluation evaluateToleranceChain(const AssemblyDocument& doc, const ToleranceChain& chain);

// ---- inverse problem (stage F10, docs/assembly/TOLERANCE_CHAINS.md)

enum class DistributeMethod { MaxMin, Probabilistic };
enum class DistributeRule { Equal, SameGrade };

struct DistributeLink {
    double nominal = 0.0;       // mm, 0 < L <= 500
    double coefficient = 1.0;   // |xi|
    double lambda = 1.0 / 9.0;
    bool fixed = false;         // the tolerance is known and is subtracted from the required one
    double fixedUpper = 0.0;    // fixed links: limit deviations, mm
    double fixedLower = 0.0;
    std::string field = "js";   // free links: "H", "h" or "js"
};

struct DistributeProposal {
    bool fixed = false;
    double nominal = 0.0;
    double coefficient = 1.0;
    double tolerance = 0.0;  // mm
    double upper = 0.0;      // limit deviations, mm
    double lower = 0.0;
    std::string cls;         // "js10"; empty for fixed links and the equal rule (the tolerance is not an IT value)
};

struct DistributeResult {
    std::vector<DistributeProposal> links;
    int grade = 0;                // sameGrade: the IT grade of the free links (0 for the equal rule)
    double unitCount = 0.0;       // sameGrade: the estimate a = T / (sum |xi| i), tolerance units
    double achieved = 0.0;        // tolerance of the closing link with the proposal: sum |xi| T or t * sqrt(sum lambda xi^2 T^2), mm
    double reserve = 0.0;         // required - achieved, mm
};

// Distribution of the required tolerance of the closing link over the links (GOST 16320 inverse problem). Pure
// arithmetic: no document, no geometry. Errors: no free link, nothing left after the fixed links (the message names
// the fixed sum), L > 500 mm (not supported), no IT grade fits (the message names the smallest reachable tolerance).
kernel::Result<DistributeResult> distributeTolerance(double requiredT, const std::vector<DistributeLink>& links,
                                                     DistributeMethod method, DistributeRule rule, double risk);

struct DistributeChainOptions {
    DistributeMethod method = DistributeMethod::MaxMin;
    DistributeRule rule = DistributeRule::Equal;
    std::optional<double> requiredT;     // tolerance of the closing link, mm; empty - the required one of the chain
    std::vector<bool> fixed;             // per link; missing entries are free. Contact links are always kept.
    std::vector<std::string> fields;     // per link: "H", "h" or "js"; missing or empty entries are "js"
};

// The inverse problem for a stored linear or planar chain: nominals and coefficients are measured in the model.
// The angular tolerances of the links of a planar chain are kept: their contribution is subtracted from the
// required tolerance like that of a fixed link and is included in `achieved` and `reserve`. The result has one
// proposal per link. Errors: an angular chain, a chain with problems (links without a tolerance are measurable),
// no required tolerance, and those of distributeTolerance.
kernel::Result<DistributeResult> distributeChainTolerance(const AssemblyDocument& doc, const ToleranceChain& chain,
                                                          const DistributeChainOptions& options);

// ---- report

// CSV (comma separated, UTF-8) of the table of the chain; russian: headers in Russian with a comma decimal mark
// inside quoted cells.
std::string toleranceChainCsv(const AssemblyDocument& doc, const ToleranceChain& chain, const ChainEvaluation& e,
                              bool russian);

enum class ChainSheetFormat { Svg, Dxf };
// A drawing sheet with the table of the chain (drawing_v2::annotations::addTable).
kernel::Result<std::string> toleranceChainSheet(const ToleranceChain& chain, const ChainEvaluation& e,
                                                ChainSheetFormat format, bool russian);

}  // namespace bendcore::assembly_v2
