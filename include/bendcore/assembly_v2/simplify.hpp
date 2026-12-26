#pragma once

// Simplification of large assemblies (docs/assembly/LARGE_ASSEMBLIES.md): exclusion rules,
// visibility from outside by a software ID buffer, shrinkwrap envelope (union, outer shells, removal of small and
// invisible features with BRepAlgoAPI_Defeaturing) and STEP export for a supplier.

#include <bendcore/assembly_v2/assembly_document.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace bendcore::assembly_v2 {

enum class ExclusionReason { Small, Fastener, Internal, Listed };
const char* toString(ExclusionReason reason) noexcept;

struct Exclusion {
    OccurrencePath path;
    ExclusionReason reason = ExclusionReason::Listed;
};

// Parts excluded by the rules. Sizes, fastener marks and visibility come from the geometry
// caches (built where missing), so a lightweight document is not hydrated if it has them.
kernel::Result<std::vector<Exclusion>> evaluateRules(const AssemblyDocument& document, const SimplifyRules& rules);

struct ShrinkwrapOptions {
    SimplifyRules rules;
    // Faces groups whose bounding box diagonal is smaller (holes, slots) and groups invisible from
    // outside are removed with defeaturing when that does not reduce the volume. 0: only invisible.
    double minFeature = 0.0;
    bool removeInvisible = true;
};

struct ShrinkwrapResult {
    TopoDS_Shape shape;  // frame of the wrapped occurrence (top level: world)
    double volume = 0.0;
    std::size_t bodies = 0;           // part occurrences wrapped
    std::size_t solids = 0;           // solids of the result
    std::size_t facesBefore = 0;      // faces of the union
    std::size_t facesAfter = 0;
    std::size_t featuresRemoved = 0;  // face groups removed by defeaturing
    std::vector<Exclusion> excluded;
};

// Envelope of the parts of a top-level occurrence (0: the whole assembly).
kernel::Result<ShrinkwrapResult> shrinkwrap(const AssemblyDocument& document, OccurrenceId occurrence,
                                            const ShrinkwrapOptions& options = {});
// The same for the occurrence at any depth (the shell is in the frame of that occurrence); the occurrence may be
// suppressed (it is, after replaceWithShrinkwrap). An empty path: the whole assembly.
kernel::Result<ShrinkwrapResult> shrinkwrapAt(const AssemblyDocument& document, const OccurrencePath& source,
                                              const ShrinkwrapOptions& options = {});

struct ShrinkwrapReplacement {
    OccurrenceId occurrence = 0;  // the new envelope part; the wrapped occurrence is suppressed
    DefinitionId definition = 0;
    ShrinkwrapResult result;
};
// Inserts the envelope as a part at the place of a top-level occurrence and suppresses the
// occurrence (reversible; its mates stay).
kernel::Result<ShrinkwrapReplacement> replaceWithShrinkwrap(AssemblyDocument& document, OccurrenceId occurrence,
                                                            const ShrinkwrapOptions& options = {});

// ---- stale shells (format v36)

// FNV-1a stamp of the composition under `source`: for every unsuppressed part below it (suppressed branches are not
// part of the composition) the occurrence path relative to `source`, the definition, its revision and the placement
// relative to the frame of `source` (quantized to 0.1 um and 1e-7). It is computed without the B-reps, so moving the
// whole source does not change it, while adding, removing, replacing, suppressing, editing or moving a part inside
// does. 0: the path does not lead to an occurrence.
std::uint64_t shrinkwrapStamp(const AssemblyDocument& document, const OccurrencePath& source);

enum class ShrinkwrapState { Current, Stale, SourceMissing };
const char* toString(ShrinkwrapState state) noexcept;

struct ShrinkwrapStatus {
    DefinitionId definition = 0;  // the shell
    std::string name;
    OccurrencePath source;
    ShrinkwrapState state = ShrinkwrapState::Current;
    std::string message;
};

// State of every shell that has a record. A source that is gone (removed, dissolved) is `SourceMissing`, not an
// error: the shell stays a part, only the update is refused. Computed from the stamps only (no B-rep is parsed).
std::vector<ShrinkwrapStatus> shrinkwrapStale(const AssemblyDocument& document);

struct ShrinkwrapUpdate {
    DefinitionId definition = 0;
    ShrinkwrapResult result;
    ReplaceReport replace;  // mates of the shell re-checked against the new geometry
};
// Wraps the source again with the recorded options and puts the result into the shell (replacePartGeometry: the
// occurrences of the shell, their placements and mates stay; the mates are re-checked). The record gets the current
// stamp. Errors: InvalidInput when the definition has no record or the source is missing.
kernel::Result<ShrinkwrapUpdate> updateShrinkwrap(AssemblyDocument& document, DefinitionId definition);

struct SupplierOptions {
    SimplifyRules rules;
    double minFeature = 0.0;  // mm: features (holes, fillets, bosses) smaller are removed from the parts
    kernel::AssemblyWriteOptions step;
};
struct SupplierExport {
    std::string step;
    std::size_t parts = 0;             // part occurrences written
    std::size_t definitions = 0;       // unique parts written
    std::size_t featuresRemoved = 0;   // over the unique parts
    std::vector<Exclusion> excluded;
};
// STEP of the assembly without the excluded parts and with the small features removed (flat list
// of components; the document is not changed).
kernel::Result<SupplierExport> exportSupplierStep(const AssemblyDocument& document, const SupplierOptions& options = {});

}  // namespace bendcore::assembly_v2
