#pragma once

// Helpers shared by the pattern sources (patterns.cpp, patterns_level2.cpp).

#include <bendcore/assembly_v2/assembly_document.hpp>

#include <type_traits>
#include <variant>

namespace bendcore::assembly_v2 {

namespace pattern_detail {

inline const std::vector<std::string>& skipOf(const PatternSpec& spec) {
    return std::visit([](const auto& s) -> const std::vector<std::string>& { return s.skip; }, spec);
}

inline OccurrenceId seedOf(const PatternSpec& spec) {
    return std::visit([](const auto& s) { return s.seed; }, spec);
}

inline std::optional<OccurrenceId> referenceOf(const PatternSpec& spec) {
    return std::visit(
        [](const auto& s) -> std::optional<OccurrenceId> {
            if constexpr (std::is_same_v<std::decay_t<decltype(s)>, FeaturePatternSpec>) return s.seedHole.path.empty() ? std::nullopt : std::optional<OccurrenceId>(s.seedHole.path[0]);
            else return s.reference;
        },
        spec);
}

}  // namespace pattern_detail

using pattern_detail::referenceOf;
using pattern_detail::seedOf;
using pattern_detail::skipOf;

// Argument checks of the level-2 kinds (curve, chain, points, table); InvalidInput with the reason.
Status checkLevel2(const PatternSpec& spec);

}  // namespace bendcore::assembly_v2
