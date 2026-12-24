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

// T_max-min = sum T_i; T_prob = t * sqrt(sum lambda_i T_i^2).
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

enum class ChainProblemCode { NoLinks, Dangling, NotParallel, NoTolerance, BadTolerance, NotClosed };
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
};

struct ChainEvaluation {
    double nominal = 0.0;        // closing link measured in the model, mm
    double sumNominal = 0.0;     // signed sum of the link nominals
    double closureError = 0.0;   // nominal - sumNominal
    double axis[3] = {0, 0, 1};  // direction of the chain
    std::vector<ChainLinkResult> links;
    std::vector<ChainProblem> problems;  // not empty: no results below
    ChainCalculation calculation;
    std::optional<double> outPercent;  // with a required tolerance of the closing link
    bool ok() const { return problems.empty(); }
};

ChainEvaluation evaluateToleranceChain(const AssemblyDocument& doc, const ToleranceChain& chain);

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
