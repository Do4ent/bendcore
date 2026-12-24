#pragma once

// Data of the stored tolerance chains (stage E3, assembly format v30; docs/assembly/TOLERANCE_CHAINS.md).
// Included by assembly_document.hpp after GeometryRef; the calculation lives in tolerance_chains.hpp.

#include <optional>
#include <string>
#include <vector>

namespace bendcore::assembly_v2 {

// None: no tolerance assigned (the calculation refuses); Class: ISO 286 / GOST 25347 class applied to the
// measured length; Limits: explicit limit deviations; Contact: a mate contact, zero deviations.
enum class ChainToleranceKind { None, Class, Limits, Contact };

struct ChainTolerance {
    ChainToleranceKind kind = ChainToleranceKind::None;
    std::string cls;      // Class: "H12", "js11"
    double upper = 0.0;   // Limits: mm
    double lower = 0.0;   // Limits: mm
    bool operator==(const ChainTolerance&) const = default;
};

// Distribution of a link: lambda is the relative dispersion (sigma / (T/2))^2: normal 1/9, triangular 1/6,
// uniform 1/3; alpha the relative asymmetry (GOST 16320).
struct ChainLaw {
    double lambda = 1.0 / 9.0;
    double alpha = 0.0;
    bool operator==(const ChainLaw&) const = default;
};

enum class ChainLinkKind { Mate, Part, Manual };

struct ChainLink {
    std::string name;
    ChainLinkKind kind = ChainLinkKind::Manual;
    MateId mate = 0;         // Mate
    std::string dimension;   // Part: "<feature>/<parameter or cN>", empty when no part dimension matches
    GeometryRef from;        // the link is walked from -> to; its sign follows the positions in the model
    GeometryRef to;
    ChainTolerance tolerance;
    ChainLaw law;
};

struct ChainRequirement {
    double upper = 0.0;  // required limit deviations of the closing link, mm
    double lower = 0.0;
    bool operator==(const ChainRequirement&) const = default;
};

struct ToleranceChain {
    std::string id;    // "Chain001"; empty on add - assigned
    std::string name;  // empty - the id
    GeometryRef a;     // the closing link: from element a to element b
    GeometryRef b;
    std::optional<ChainRequirement> required;
    double risk = 3.0;  // t of GOST 16320
    std::vector<ChainLink> links;
};

// Tolerance of a part dimension, remembered per definition and reused when a chain is built.
struct DimensionTolerance {
    DefinitionId definition = 0;
    std::string dimension;
    ChainTolerance tolerance;
};

}  // namespace bendcore::assembly_v2
