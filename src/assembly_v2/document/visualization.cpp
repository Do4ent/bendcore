// Colouring and sorting of assembly components by a property (docs/assembly/ANALYSIS.md, section 10).

#include <bendcore/assembly_v2/analysis.hpp>
#include <bendcore/assembly_v2/visualization.hpp>

#include <algorithm>
#include <cmath>
#include <map>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

namespace {

// Colour-blind safe categorical palette (Okabe-Ito and extensions).
const std::array<Rgb, 10> kPalette = {{
    {0.000, 0.447, 0.698}, {0.902, 0.624, 0.000}, {0.000, 0.620, 0.451}, {0.800, 0.475, 0.655},
    {0.337, 0.706, 0.914}, {0.835, 0.369, 0.000}, {0.941, 0.894, 0.259}, {0.498, 0.498, 0.498},
    {0.600, 0.200, 0.200}, {0.200, 0.400, 0.200},
}};
const Rgb kMissing{0.62, 0.62, 0.62};

struct Stop {
    double t;
    Rgb c;
};
const std::array<Stop, 5> kStops = {{
    {0.00, {0.12, 0.25, 0.70}},
    {0.25, {0.10, 0.60, 0.85}},
    {0.50, {0.20, 0.72, 0.38}},
    {0.75, {0.96, 0.82, 0.18}},
    {1.00, {0.85, 0.15, 0.12}},
}};

}  // namespace

Rgb scaleColor(double t) noexcept {
    t = std::clamp(t, 0.0, 1.0);
    for (std::size_t i = 1; i < kStops.size(); ++i) {
        if (t <= kStops[i].t) {
            const double u = (t - kStops[i - 1].t) / (kStops[i].t - kStops[i - 1].t);
            Rgb out{};
            for (int k = 0; k < 3; ++k) out[k] = kStops[i - 1].c[k] + u * (kStops[i].c[k] - kStops[i - 1].c[k]);
            return out;
        }
    }
    return kStops.back().c;
}

const std::vector<VisualizationProperty>& visualizationProperties() {
    static const std::vector<VisualizationProperty> list = {
        {"designation", false, ""}, {"name", false, ""},      {"material", false, ""},       {"note", false, ""},
        {"sectionCut", false, ""},  {"density", true, "kg/m^3"}, {"volume", true, "mm^3"}, {"mass", true, "kg"},
        {"count", true, "pcs"},
    };
    return list;
}

Result<VisualizationReport> visualizeAssembly(const AssemblyDocument& document, const VisualizationSettings& settings) {
    if (settings.mode == VisualizationMode::None) return Error{ErrorCode::InvalidInput, "no visualization mode is set"};
    // The mode and the property reduce to one key.
    std::string key;
    switch (settings.mode) {
        case VisualizationMode::Mass: key = "mass"; break;
        case VisualizationMode::Material: key = "material"; break;
        case VisualizationMode::Count: key = "count"; break;
        default: key = settings.property; break;
    }
    const auto& props = visualizationProperties();
    auto pit = std::find_if(props.begin(), props.end(), [&](const VisualizationProperty& p) { return p.key == key; });
    if (pit == props.end()) return Error{ErrorCode::InvalidInput, "unknown visualization property '" + key + "'"};
    const VisualizationProperty prop = *pit;

    auto placed = document.placedParts();
    if (!placed) return placed.error();

    std::map<OccurrencePath, MassNode> massOf;
    if (key == "mass" || key == "volume") {
        auto mass = computeAssemblyMass(document);
        if (!mass) return mass.error();
        for (const MassNode& n : mass.value().nodes)
            if (n.kind == DefinitionKind::Part) massOf[n.path] = n;
    }
    std::map<DefinitionId, std::size_t> quantity;
    for (const PlacedOccurrence& p : placed.value()) ++quantity[p.definition];

    VisualizationReport rep;
    rep.settings = settings;
    rep.legend.numeric = prop.numeric;
    rep.legend.unit = prop.unit;
    rep.legend.missingColor = kMissing;

    for (const PlacedOccurrence& p : placed.value()) {
        const Definition& d = document.definition(p.definition);
        VisualizedComponent c;
        c.path = p.path;
        c.pathName = p.pathName;
        c.definition = p.definition;
        if (key == "mass") {
            auto it = massOf.find(p.path);
            if (it != massOf.end() && it->second.mass) c.value = it->second.mass->mass;
        } else if (key == "volume") {
            auto it = massOf.find(p.path);
            if (it != massOf.end()) c.value = it->second.volume;
        } else if (key == "count") {
            c.value = static_cast<double>(quantity[p.definition]);
        } else if (key == "density") {
            if (d.properties.density) c.value = *d.properties.density;
        } else if (key == "designation") {
            c.label = d.properties.designation;
        } else if (key == "name") {
            c.label = d.properties.name.empty() ? d.name : d.properties.name;
        } else if (key == "material") {
            c.label = d.properties.material;
        } else if (key == "note") {
            c.label = d.properties.note;
        } else if (key == "sectionCut") {
            c.label = d.properties.sectionCut ? (*d.properties.sectionCut ? "cut" : "uncut") : "";
        }
        if (prop.numeric) {
            c.hasValue = c.value.has_value();
        } else {
            c.hasValue = !c.label.empty();
        }
        rep.components.push_back(std::move(c));
    }

    if (prop.numeric) {
        bool any = false;
        double lo = 0.0, hi = 0.0;
        for (const VisualizedComponent& c : rep.components) {
            if (!c.value) continue;
            if (!any) lo = hi = *c.value;
            lo = std::min(lo, *c.value);
            hi = std::max(hi, *c.value);
            any = true;
        }
        rep.legend.minimum = lo;
        rep.legend.maximum = hi;
        for (std::size_t i = 0; i < kStops.size(); ++i) rep.legend.stops.push_back({kStops[i].t, kStops[i].c});
        for (VisualizedComponent& c : rep.components) {
            if (!c.value) {
                c.color = kMissing;
                c.label.clear();
                continue;
            }
            const double t = hi > lo ? (*c.value - lo) / (hi - lo) : 0.5;
            c.color = scaleColor(t);
        }
    } else {
        // Categories sorted by label; the "no value" one is last.
        std::vector<std::string> labels;
        for (const VisualizedComponent& c : rep.components)
            if (c.hasValue && std::find(labels.begin(), labels.end(), c.label) == labels.end()) labels.push_back(c.label);
        std::sort(labels.begin(), labels.end());
        std::map<std::string, std::size_t> index;
        for (const std::string& l : labels) {
            index[l] = rep.legend.categories.size();
            rep.legend.categories.push_back({l, kPalette[rep.legend.categories.size() % kPalette.size()], 0});
        }
        std::size_t missingIndex = rep.legend.categories.size();
        bool anyMissing = false;
        for (VisualizedComponent& c : rep.components) {
            if (c.hasValue) {
                c.category = index[c.label];
                c.color = rep.legend.categories[c.category].color;
                ++rep.legend.categories[c.category].count;
            } else {
                if (!anyMissing) {
                    rep.legend.categories.push_back({"", kMissing, 0});
                    anyMissing = true;
                }
                c.category = missingIndex;
                c.color = kMissing;
                ++rep.legend.categories[missingIndex].count;
            }
        }
    }

    // Sorted list: by value (numbers) or by label (text); equal values by name; no value - last.
    rep.order.resize(rep.components.size());
    for (std::size_t i = 0; i < rep.order.size(); ++i) rep.order[i] = i;
    const bool desc = settings.descending;
    std::stable_sort(rep.order.begin(), rep.order.end(), [&](std::size_t x, std::size_t y) {
        const VisualizedComponent& a = rep.components[x];
        const VisualizedComponent& b = rep.components[y];
        if (a.hasValue != b.hasValue) return a.hasValue;
        if (a.hasValue) {
            if (prop.numeric) {
                if (*a.value != *b.value) return desc ? *a.value > *b.value : *a.value < *b.value;
            } else if (a.label != b.label) {
                return desc ? a.label > b.label : a.label < b.label;
            }
        }
        return a.pathName < b.pathName;
    });
    for (std::size_t r = 0; r < rep.order.size(); ++r) rep.components[rep.order[r]].rank = r;
    return rep;
}

}  // namespace bendcore::assembly_v2
