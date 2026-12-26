// Drawing WebAssembly module: settings (docs/ui/DRAWING_UI.md).

#include "drawing_internal.hpp"

namespace dw {

// {textFont: "gost2304" | "truetype", projection: "firstAngle" | "thirdAngle" (projected views move
// to the opposite side of their parent), sheetStyle: "eskd" | "iso7200", zones: {enabled, fieldLength}} (undoable, part of the
// edit state) and, for an assembly,
// {dissolvedAssemblies: [component keys]} - sub-assemblies listed by their parts (GOST 2.106).
std::string setSettings(std::uint32_t handle, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        if (!s.shown) raise({k::ErrorCode::InvalidInput, "drawing: the session has no model snapshot"});
        const json j = parseArg(text, "settings");
        const dd::DrawingSettings backup = s.doc.settings();
        const std::set<std::string> dissolvedBackup = s.spec ? s.spec->settings().dissolved : std::set<std::string>{};
        const dd::GroupSpecificationSettings groupSpecBackup = s.spec ? s.spec->settings().group : dd::GroupSpecificationSettings{};
        dd::DrawingEditState before = dd::captureEditState(s.doc);
        bool resnap = false;
        try {
            if (j.contains("group")) {
                // Group drawing of a part (GOST 2.113): {enabled, mass, material, headers: {key: text}}.
                const json& g = j.at("group");
                if (!g.is_object()) throw InputError("group must be an object");
                dd::GroupDrawingSettings& gs = s.doc.settings().group;
                if (g.contains("enabled")) {
                    const bool on = boolOr(g, "enabled", gs.enabled);
                    if (on && s.kind != dd::ModelKind::Part)
                        raise({k::ErrorCode::Unsupported, "group drawing: only a part drawing can be a group drawing (GOST 2.113)"});
                    resnap = resnap || on != gs.enabled;
                    gs.enabled = on;
                }
                gs.mass = boolOr(g, "mass", gs.mass);
                gs.material = boolOr(g, "material", gs.material);
                if (g.contains("headers")) {
                    const json& h = g.at("headers");
                    if (!h.is_object()) throw InputError("group headers must be an object {key: text}");
                    for (const auto& [key, value] : h.items()) {
                        if (value.is_null() || (value.is_string() && value.get<std::string>().empty())) {
                            gs.headers.erase(key);
                        } else {
                            if (!value.is_string()) throw InputError("group header '" + key + "' must be a string");
                            gs.headers[key] = value.get<std::string>();
                        }
                    }
                }
            }
            if (j.contains("groupSpecification")) {
                // Group specification of an assembly (GOST 2.113): {enabled, layout, columnHeaders}.
                if (!s.spec) raise({k::ErrorCode::Unsupported, "a group specification needs an assembly model"});
                const json& g = j.at("groupSpecification");
                if (!g.is_object()) throw InputError("groupSpecification must be an object");
                dd::GroupSpecificationSettings& gs = s.spec->settings().group;
                gs.enabled = boolOr(g, "enabled", gs.enabled);
                if (g.contains("layout")) {
                    const std::string l = strOr(g, "layout");
                    if (l == "columns") gs.layout = an::GroupSpecLayout::Columns;
                    else if (l == "variableData") gs.layout = an::GroupSpecLayout::VariableData;
                    else throw InputError("group specification layout must be 'columns' or 'variableData'");
                }
                if (g.contains("columnHeaders")) {
                    std::vector<std::string> headers;
                    for (const json& h : g.at("columnHeaders")) {
                        if (!h.is_string()) throw InputError("columnHeaders must be strings");
                        headers.push_back(h.get<std::string>());
                    }
                    gs.columnHeaders = std::move(headers);
                }
            }
            if (j.contains("textFont")) {
                if (!j.at("textFont").is_string()) throw InputError("textFont must be a string");
                auto f = dv::textFontFromString(j.at("textFont").get<std::string>());
                if (!f) throw InputError("textFont must be 'gost2304' or 'truetype'");
                s.doc.settings().textFont = *f;
            }
            if (j.contains("sheetStyle")) s.doc.settings().sheetStyle = enumFrom(j.at("sheetStyle"), kSheetStyles, "sheet style");
            if (j.contains("zones")) {
                // Zone marking on the sheet margins (GOST 2.104, ISO 5457): {enabled, fieldLength}.
                const json& z = j.at("zones");
                if (!z.is_object()) throw InputError("zones must be an object {enabled, fieldLength}");
                dd::ZoneSettings& zs = s.doc.settings().zones;
                zs.enabled = boolOr(z, "enabled", zs.enabled);
                if (z.contains("fieldLength")) {
                    if (!z.at("fieldLength").is_number()) throw InputError("zones: fieldLength must be a number");
                    const double l = z.at("fieldLength").get<double>();
                    if (!(l >= 25.0 && l <= 75.0)) throw InputError("zones: the field length must be 25..75 mm");
                    zs.fieldLength = l;
                }
            }
            if (j.contains("projection")) s.doc.setProjectionMethod(enumFrom(j.at("projection"), kProjection, "projection method"));
            if (j.contains("dissolvedAssemblies")) {
                if (!s.spec) raise({k::ErrorCode::Unsupported, "dissolved sub-assemblies need an assembly model"});
                std::set<std::string> keys;
                for (const json& k : j.at("dissolvedAssemblies")) {
                    if (!k.is_string()) throw InputError("dissolvedAssemblies must be strings");
                    keys.insert(k.get<std::string>());
                }
                s.spec->settings().dissolved = std::move(keys);
            }
            if (j.contains("specificationMassInNote")) {
                // Mass of the parts in the "Note" column of the specification (GOST 2.106).
                if (!s.spec) raise({k::ErrorCode::Unsupported, "the mass in the specification notes needs an assembly model"});
                if (!j.at("specificationMassInNote").is_boolean()) throw InputError("specificationMassInNote must be a boolean");
                s.doc.settings().specificationMassInNote = j.at("specificationMassInNote").get<bool>();
            }
            // Switching the group drawing changes what the snapshot holds (every configuration).
            const dd::ModelSnapshot snap = resnap ? currentSnapshot(s) : *s.shown;
            json rep = updateReportJson(runUpdate(s, snap));
            s.history.record(std::move(before), "setSettings");
            return rep;
        } catch (...) {
            dd::restoreEditState(s.doc, before);
            s.doc.settings() = backup;
            if (s.spec) s.spec->settings().dissolved = dissolvedBackup;
            if (s.spec) s.spec->settings().group = groupSpecBackup;
            if (resnap) {
                try {
                    s.shown = currentSnapshot(s);
                } catch (...) {
                }
            }
            try {
                runUpdate(s, *s.shown);
            } catch (...) {
            }
            throw;
        }
    });
}

void register_settings() {
    emscripten::function("setSettings", &setSettings);
}

}  // namespace dw
