#pragma once

// Simplification of large assemblies (docs/assembly/LARGE_ASSEMBLIES.md): exclusion rules,
// visibility from outside by rays, shrinkwrap envelope (union, outer shells, removal of small and
// invisible features with BRepAlgoAPI_Defeaturing) and STEP export for a supplier.

#include <bendcore/assembly_v2/assembly_document.hpp>

#include <cstddef>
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

struct ShrinkwrapReplacement {
    OccurrenceId occurrence = 0;  // the new envelope part; the wrapped occurrence is suppressed
    DefinitionId definition = 0;
    ShrinkwrapResult result;
};
// Inserts the envelope as a part at the place of a top-level occurrence and suppresses the
// occurrence (reversible; its mates stay).
kernel::Result<ShrinkwrapReplacement> replaceWithShrinkwrap(AssemblyDocument& document, OccurrenceId occurrence,
                                                            const ShrinkwrapOptions& options = {});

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
