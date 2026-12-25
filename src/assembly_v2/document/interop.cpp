// Exchange of level 2 (D3): STEP by display states and STEP as a set of files.

#include <bendcore/assembly_v2/assembly_document.hpp>

#include <BRepBuilderAPI_Copy.hxx>

#include <algorithm>
#include <functional>
#include <map>
#include <set>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

namespace {

// Base colour of a component without any colour when a state only changes its transparency.
constexpr kernel::AssemblyColor kNeutral{0.72, 0.74, 0.76, 1.0};

struct Look {
    bool visible = true;
    std::optional<kernel::AssemblyColor> color;
    double opacity = 1.0;
    std::vector<std::string> layers;
};

std::string key(const std::optional<kernel::AssemblyColor>& c) {
    if (!c) return "-";
    return std::to_string(c->r) + "," + std::to_string(c->g) + "," + std::to_string(c->b) + "," + std::to_string(c->alpha);
}

}  // namespace

Result<kernel::AssemblyDocument> AssemblyDocument::toXcafDisplay(const DisplayExportOptions& display) const {
    std::vector<std::vector<OccurrencePath>> componentPaths;
    auto source = toXcaf(&componentPaths);
    if (!source) return source.error();
    const kernel::AssemblyDocument& x = source.value();

    // Appearance of every part occurrence: the chosen state, and membership in the state layers.
    std::map<OccurrencePath, Look> looks;
    auto chosen = resolveDisplay(display.state);
    if (!chosen) return chosen.error();
    for (const ResolvedDisplay& r : chosen.value()) {
        Look& look = looks[r.path];
        look.visible = r.visible;
        look.color = r.color;
        look.opacity = r.opacity;
    }
    if (display.stateLayers) {
        for (const DisplayState& state : displayStates_) {
            auto resolved = resolveDisplay(state.name);
            if (!resolved) return resolved.error();
            for (const ResolvedDisplay& r : resolved.value())
                if (r.visible) looks[r.path].layers.push_back(state.name);
        }
    }

    kernel::AssemblyDocument out;
    std::map<std::string, std::size_t> made;  // content key -> definition of the result
    // Builds the definition `index` seen at `path`; nullopt: nothing of it is visible.
    std::function<std::optional<std::size_t>(std::size_t, const OccurrencePath&, std::optional<kernel::AssemblyColor>)> build =
        [&](std::size_t index, const OccurrencePath& path,
            std::optional<kernel::AssemblyColor> componentColor) -> std::optional<std::size_t> {
        const kernel::AssemblyDefinition& d = x.definitions[index];
        kernel::AssemblyDefinition copy = d;
        std::string content = std::to_string(index);
        if (d.kind == kernel::DefinitionKind::Part) {
            const auto it = looks.find(path);
            const Look look = it == looks.end() ? Look{} : it->second;
            if (display.omitHidden && !look.visible) return std::nullopt;
            const bool recolour = look.color.has_value() || look.opacity < 1.0;
            if (recolour) {
                kernel::AssemblyColor c = look.color ? *look.color
                                          : componentColor ? *componentColor
                                          : d.color ? *d.color : kNeutral;
                c.alpha = std::min(c.alpha, look.opacity);
                copy.color = c;
                if (look.color) copy.faceColors.clear();
                else for (kernel::FaceColor& f : copy.faceColors) f.color.alpha = std::min(f.color.alpha, look.opacity);
            }
            copy.layers = look.layers;
            content += "|" + (recolour ? key(copy.color) : std::string("=")) + "|";
            for (const std::string& l : look.layers) content += l + '\x1f';
        } else {
            copy.components.clear();
            const std::vector<OccurrencePath>& relative = componentPaths.at(index);
            for (std::size_t k = 0; k < d.components.size(); ++k) {
                OccurrencePath childPath = path;
                childPath.insert(childPath.end(), relative.at(k).begin(), relative.at(k).end());
                const auto child = build(d.components[k].definition, childPath,
                                         d.components[k].color ? d.components[k].color : componentColor);
                if (!child) continue;
                kernel::AssemblyComponent c = d.components[k];
                c.definition = *child;
                // The colour of the state is on the definition; the component must not override it.
                const auto leaf = looks.find(childPath);
                if (leaf != looks.end() && (leaf->second.color || leaf->second.opacity < 1.0)) c.color.reset();
                content += "|" + std::to_string(k) + ":" + std::to_string(*child) + (c.color ? "c" : "");
                copy.components.push_back(std::move(c));
            }
            if (copy.components.empty()) return std::nullopt;
        }
        const auto known = made.find(content);
        if (known != made.end()) return known->second;
        // A second appearance of one part needs its own shape: XCAF keys prototypes by shape.
        if (d.kind == kernel::DefinitionKind::Part) {
            const bool shared = std::any_of(out.definitions.begin(), out.definitions.end(), [&](const auto& o) {
                return o.kind == kernel::DefinitionKind::Part && o.shape.occt().IsPartner(copy.shape.occt());
            });
            if (shared) copy.shape = kernel::Shape(BRepBuilderAPI_Copy(copy.shape.occt(), true, false).Shape());
        }
        const std::size_t at = out.definitions.size();
        out.definitions.push_back(std::move(copy));
        made[content] = at;
        return at;
    };
    const auto top = build(x.roots.front(), {}, std::nullopt);
    if (!top) return Error{ErrorCode::InvalidInput, "every component is hidden in the display state: nothing to export"};
    out.roots = {*top};
    return out;
}

Result<std::string> AssemblyDocument::exportStepDisplay(const DisplayExportOptions& display,
                                                        const kernel::AssemblyWriteOptions& options) const {
    auto x = toXcafDisplay(display);
    if (!x) return x.error();
    return kernel::writeStepAssembly(x.value(), options);
}

Result<std::vector<kernel::StepFile>> AssemblyDocument::exportStepSet(const std::string& stem,
                                                                      const kernel::AssemblyWriteOptions& options, bool pmi,
                                                                      std::vector<std::string>* warnings) const {
    if (pmi && options.schema != kernel::StepSchema::AP242)
        return Error{ErrorCode::InvalidInput, "PMI (dimensions and tolerances) can be written only with the STEP AP242 schema"};
    PmiExport exported;
    auto x = toXcaf(nullptr, pmi ? &exported : nullptr);
    if (!x) return x.error();
    if (warnings) *warnings = std::move(exported.warnings);
    return kernel::writeStepAssemblySet(x.value(), stem, options);
}

Result<AssemblyDocument> AssemblyDocument::importStepSet(const std::vector<kernel::StepFile>& files,
                                                         const std::string& mainName, bool pmi) {
    kernel::StepSetReadOptions read;
    read.pmi = pmi;
    auto x = kernel::readStepAssemblySet(files, mainName, read);
    if (!x) return x.error();
    return fromXcaf(x.value());
}

}  // namespace bendcore::assembly_v2
