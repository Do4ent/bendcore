// Drawing WebAssembly module: sheets (docs/ui/DRAWING_UI.md).

#include "drawing_internal.hpp"

namespace dw {

std::string addSheet(std::uint32_t handle, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = text.empty() ? json::object() : parseArg(text, "sheet");
        return transaction(s, "addSheet", [&]() -> json {
            dd::SheetDef sd = newSheet(s.doc, j);
            const std::string id = sd.id;
            if (s.doc.findSheet(id)) throw InputError("sheet '" + id + "' already exists");
            s.doc.sheets().push_back(std::move(sd));
            return {{"id", id}};
        });
    });
}

std::string removeSheet(std::uint32_t handle, std::string id) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        return transaction(s, "removeSheet", [&]() -> json {
            auto& sh = s.doc.sheets();
            if (sh.size() == 1) throw InputError("the last sheet of a drawing cannot be removed");
            for (auto it = sh.begin(); it != sh.end(); ++it) {
                if (it->id == id) {
                    sh.erase(it);
                    return nullptr;
                }
            }
            throw InputError("unknown sheet '" + id + "'");
        });
    });
}

std::string setSheet(std::uint32_t handle, std::string id, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "sheet");
        return transaction(s, "setSheet", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, id);
            if (j.contains("format") || j.contains("multiplier") || j.contains("orientation")) sd.format = formatFrom(j, sd.format);
            if (j.contains("scale")) sd.scale = scaleFrom(j.at("scale"));
            if (j.contains("title")) titleApply(sd.title, j.at("title"));
            if (j.contains("technicalRequirements")) {
                std::vector<std::string> items;
                for (const json& t : j.at("technicalRequirements")) {
                    if (!t.is_string()) throw InputError("technical requirements must be strings");
                    if (!t.get<std::string>().empty()) items.push_back(t.get<std::string>());
                }
                sd.technicalRequirements = std::move(items);
            }
            // General tolerances (GOST 30893): {linear: 'f'|'m'|'c'|'v', geometric?: 'H'|'K'|'L'} or null to remove.
            if (j.contains("generalTolerances")) {
                const json& g = j.at("generalTolerances");
                if (g.is_null()) {
                    sd.generalTolerances.reset();
                } else {
                    an::GeneralTolerances gt;
                    const std::string lin = strOr(g, "linear");
                    if (lin == "f") gt.linear = an::LinearToleranceClass::F;
                    else if (lin == "m") gt.linear = an::LinearToleranceClass::M;
                    else if (lin == "c") gt.linear = an::LinearToleranceClass::C;
                    else if (lin == "v") gt.linear = an::LinearToleranceClass::V;
                    else throw InputError("general tolerance class must be f, m, c or v");
                    if (g.contains("geometric") && !g.at("geometric").is_null()) {
                        const std::string geo = strOr(g, "geometric");
                        gt.withGeometric = true;
                        if (geo == "H") gt.geometric = an::GeometricToleranceClass::H;
                        else if (geo == "K") gt.geometric = an::GeometricToleranceClass::K;
                        else if (geo == "L") gt.geometric = an::GeometricToleranceClass::L;
                        else throw InputError("geometric tolerance class must be H, K or L");
                    }
                    sd.generalTolerances = gt;
                }
            }
            if (j.contains("roughnessRemainder"))
                sd.roughnessRemainder = j.at("roughnessRemainder").is_null() ? std::nullopt
                                                                             : std::optional(roughFrom(j.at("roughnessRemainder")));
            if (j.contains("partsList")) sd.partsList = boolOr(j, "partsList", false);
            return nullptr;
        });
    });
}

void register_sheets() {
    emscripten::function("addSheet", &addSheet);
    emscripten::function("removeSheet", &removeSheet);
    emscripten::function("setSheet", &setSheet);
}

}  // namespace dw
