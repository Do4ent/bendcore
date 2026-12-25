#pragma once

// Representations of an assembly for large models (docs/assembly/LARGE_ASSEMBLIES.md): the rules that
// exclude components; stored in the assembly file (format v23). Paths are occurrence paths from
// the top level.

#include <cstdint>
#include <string>
#include <vector>

namespace bendcore::assembly_v2 {

struct SimplifyRules {
    double minSize = 0.0;          // mm: parts whose bounding box diagonal is smaller are excluded; 0: off
    bool excludeFasteners = false;  // parts of the fastener library
    bool excludeInternal = false;   // parts that get no pixel of the ID buffer in any of the 26 views (visibility.hpp)
    std::vector<std::vector<std::uint32_t>> exclude;  // excluded by hand
    std::vector<std::vector<std::uint32_t>> keep;     // never excluded by the rules above
    bool operator==(const SimplifyRules&) const = default;
};

struct SimplifiedRepresentation {
    std::uint32_t id = 0;  // 0 when added: assigned
    std::string name;      // empty: "Representation<id>"
    SimplifyRules rules;
    bool operator==(const SimplifiedRepresentation&) const = default;
};

}  // namespace bendcore::assembly_v2
