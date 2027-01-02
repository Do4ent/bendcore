#pragma once

// Saved geometry analyses of a part (PART_LEVEL2_PLAN B6; docs/modeling/ANALYSIS_LEVEL2.md): the
// parameters of an analysis kept in the document like a saved section or measurement. An analysis is not
// an operation of the tree: it changes nothing and is computed on request against the current final
// shape (or a step of the tree). Elements (faces, edges) are kept as topological references and found
// again at every run; an element that cannot be found makes the analysis dangling with the reason.
// Written with format version 19 (a document without saved analyses keeps its lower version).

#include <bendcore/modeling/geometry_analysis.hpp>
#include <bendcore/modeling/naming.hpp>

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace bendcore::modeling {

enum class AnalysisKind { Draft, Thickness, Curvature, Comb, Zebra, Check, Compare, Undercut };

const char* toString(AnalysisKind kind) noexcept;
std::optional<AnalysisKind> analysisKindFromString(std::string_view text) noexcept;

// Parameters by name. The names each kind accepts are listed in docs/modeling/ANALYSIS_LEVEL2.md; an
// unknown name is refused. Texts: "target" (final | before:<id> | after:<id>, default final), "direction"
// (axis | vector | face | edge | datum), "axis" ("+Z"), "datum" (id of a datum plane or axis feature),
// "against" (compare: before:<id> | after:<id>), "quantity" (curvature: gaussian | mean).
struct SavedAnalysis {
    std::string id;    // "Analysis001"
    std::string name;  // empty: the id
    AnalysisKind kind = AnalysisKind::Draft;
    std::map<std::string, double> numbers;
    std::map<std::string, std::string> texts;
    // Faces or edges: the face or edge that gives the direction (draft, undercut), the faces to analyse
    // (thickness), the edges of the comb.
    std::vector<TopoReference> elements;
};

struct AnalysisInfo {
    SavedAnalysis saved;
    bool dangling = false;
    std::string reason;
    std::vector<std::size_t> elementIndices;  // indices of `saved.elements` in the target shape
};

// Result of a run: the result structure of the kind (zebra has none: it is drawn by the viewer).
using AnalysisRun = std::variant<std::monostate, analysis::DraftResult, analysis::ThicknessResult,
                                 analysis::CurvatureResult, analysis::CombResult, analysis::CheckResult,
                                 analysis::CompareResult, analysis::UndercutResult>;

// Checks the names and values of the parameters: InvalidInput with the first problem.
kernel::Result<std::monostate> validateAnalysis(const SavedAnalysis& value);

}  // namespace bendcore::modeling
