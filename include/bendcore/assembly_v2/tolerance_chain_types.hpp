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

// Linear: one axis, links are projected onto it (stage E3). Planar: links are vectors in one plane, projected onto
// the closing vector (stage F10). Angular: links are angles between directions or plane normals (stage F10).
// Planar and angular chains have manual links only.
enum class ChainType { Linear, Planar, Angular };
const char* toString(ChainType type) noexcept;

struct ChainLink {
    std::string name;
    ChainLinkKind kind = ChainLinkKind::Manual;
    MateId mate = 0;         // Mate
    std::string dimension;   // Part: "<feature>/<parameter or cN>", empty when no part dimension matches
    GeometryRef from;        // the link is walked from -> to; its sign follows the positions in the model
    GeometryRef to;
    ChainTolerance tolerance;
    ChainLaw law;
    // Planar chains: tolerance of the direction of the link vector, degrees (kind Limits or Contact). It is a second,
    // separate term of the chain with the coefficient -L*sin(theta) per radian.
    std::optional<ChainTolerance> angle;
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
    ChainType type = ChainType::Linear;
};

// Tolerance of a part dimension, remembered per definition and reused when a chain is built.
struct DimensionTolerance {
    DefinitionId definition = 0;
    std::string dimension;
    ChainTolerance tolerance;
};

}  // namespace bendcore::assembly_v2
