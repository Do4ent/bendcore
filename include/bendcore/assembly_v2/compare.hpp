#pragma once

// Comparison of two assemblies (docs/assembly/ANALYSIS.md, section 8): composition (added, removed,
// replaced occurrences), placements (shift and rotation with a tolerance), configurations and suppression.

#include <bendcore/assembly_v2/assembly_document.hpp>

#include <string>
#include <vector>

namespace bendcore::assembly_v2 {

struct CompareOptions {
    double positionTolerance = 1e-6;  // mm: a smaller shift is not a move
    double angleTolerance = 1e-6;     // degrees: a smaller rotation is not a move
    // Parts with the same name and source are compared by volume (relative tolerance); different
    // values mean a changed geometry.
    double geometryTolerance = 1e-9;
};

enum class ChangeKind { Added, Removed, Changed };
const char* toString(ChangeKind kind) noexcept;

struct ComponentChange {
    ChangeKind kind = ChangeKind::Changed;
    // Occurrence names joined with '/': the name in B (current) for Added and Changed, in A (base) for Removed.
    std::string pathName;
    OccurrencePath pathA;  // path in A; empty for Added
    OccurrencePath pathB;  // path in B; empty for Removed
    DefinitionKind definitionKind = DefinitionKind::Part;
    std::string definitionA;     // definition names (empty when the occurrence is absent in that document)
    std::string definitionB;
    std::string configurationA;  // configuration of the part source ("" - as saved)
    std::string configurationB;
    bool replaced = false;             // the occurrence refers to another definition
    bool configurationChanged = false;
    bool suppressionChanged = false;
    bool suppressedA = false;
    bool suppressedB = false;
    bool geometryChanged = false;      // same definition name and source, another shape
    bool moved = false;
    // Placement relative to the parent assembly (for a top-level occurrence - the world one):
    // shift = positionB - positionA; rotation = qB * qA^-1 about `axis` by `angle` (degrees, 0..180).
    Vec3 shift = Vec3::Zero();
    double shiftDistance = 0.0;  // mm
    Vec3 axis = Vec3::UnitZ();
    double angle = 0.0;
    std::size_t parts = 0;  // Added/Removed: parts in the occurrence (1 for a part)
};

struct AssemblyComparison {
    // Matched occurrences are paired by the names along the path (the n-th of equal names pairs with
    // the n-th). Children of an added, removed or replaced occurrence are not listed separately.
    std::vector<ComponentChange> changes;
    std::size_t added = 0;
    std::size_t removed = 0;
    std::size_t changed = 0;    // matched with a difference
    std::size_t unchanged = 0;  // matched without a difference (the occurrences listed in nothing)
    std::string configurationA;  // active configuration of the assembly (designation)
    std::string configurationB;
    bool identical() const { return changes.empty() && configurationA == configurationB; }
};

// `base` (A) and `current` (B): the report says what happened to A to get B. Documents are only read.
// Errors: InvalidShape/OperationFailed of the volume computation.
kernel::Result<AssemblyComparison> compareAssemblies(const AssemblyDocument& base, const AssemblyDocument& current,
                                                     const CompareOptions& options = {});

}  // namespace bendcore::assembly_v2
