#pragma once

// Visualization of an assembly (docs/assembly/ANALYSIS.md, section 10): colouring and sorting of the
// components by mass, material, quantity or an arbitrary property, with a legend (a scale for numbers).

#include <bendcore/assembly_v2/assembly_document.hpp>

#include <array>
#include <optional>
#include <string>
#include <vector>

namespace bendcore::assembly_v2 {

using Rgb = std::array<double, 3>;  // 0..1

// Keys of the property mode: {key, numeric, unit}.
struct VisualizationProperty {
    std::string key;
    bool numeric = false;
    std::string unit;
};
// designation, name, material, note, sectionCut (text); density, volume, mass, count (numbers).
const std::vector<VisualizationProperty>& visualizationProperties();

struct VisualizedComponent {
    OccurrencePath path;       // the part
    std::string pathName;
    DefinitionId definition = 0;
    std::string label;        // the value as text ("" - no value)
    std::optional<double> value;  // numeric modes: the value; empty - unknown (a part without a mass)
    std::size_t category = 0; // text modes: index into VisualizationLegend::categories
    bool hasValue = false;
    Rgb color{0.6, 0.6, 0.6};
    std::size_t rank = 0;     // position in the sorted list (0 - first)
};

struct LegendCategory {
    std::string label;        // "" - no value
    Rgb color;
    std::size_t count = 0;    // components
};

struct LegendStop {
    double t = 0.0;  // 0..1 along the scale
    Rgb color;
};

struct VisualizationLegend {
    bool numeric = false;
    std::string unit;                       // kg | mm^3 | kg/m^3 | pcs
    double minimum = 0.0;                   // numeric: the scale ends
    double maximum = 0.0;
    std::vector<LegendStop> stops;          // numeric: the gradient
    std::vector<LegendCategory> categories; // text: sorted by label; the "no value" category is last
    Rgb missingColor{0.6, 0.6, 0.6};
};

struct VisualizationReport {
    VisualizationSettings settings;
    VisualizationLegend legend;
    // Components in the order of the document; `order` lists their indices sorted by value (the direction is
    // settings.descending; components without a value are last).
    std::vector<VisualizedComponent> components;
    std::vector<std::size_t> order;
};

// The expansion of the document (placedParts) handles subassemblies, suppression and the active
// configuration. Mass mode: the mass of the part (kg; a part without a mass has no value); quantity:
// the number of occurrences of the same definition in the whole assembly. Errors: InvalidInput - mode None,
// unknown property key; errors of the mass computation.
kernel::Result<VisualizationReport> visualizeAssembly(const AssemblyDocument& document, const VisualizationSettings& settings);

// The scale: the colour at t in [0, 1] (blue - green - yellow - red).
Rgb scaleColor(double t) noexcept;

}  // namespace bendcore::assembly_v2
