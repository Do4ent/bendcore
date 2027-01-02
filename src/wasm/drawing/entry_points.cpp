// Drawing WebAssembly module: entry points (docs/ui/DRAWING_UI.md).

#include "drawing_internal.hpp"

namespace dw {

std::string drawingInfo() {
    return guarded([]() -> json {
        return {{"occtVersion", OCC_VERSION_COMPLETE},
                {"liveDrawings", sessions().size()},
                {"formatVersion", dd::DrawingDocument::kFormatVersion},
                {"threads", bendcore::wasm::threadCount()},
                {"font", font() ? json({{"postScriptName", font()->postScriptName()}, {"source", font()->source()}}) : json(nullptr)}};
    });
}

// Built-in material library of the kernel (the list of the part page): the drawing picks the
// material of the model and the title block from it (docs/drawing/DRAWING_DOCUMENT.md).
std::string drawMaterialLibrary() {
    return guarded([]() -> json {
        json out = json::array();
        for (const bendcore::kernel::Material& m : bendcore::kernel::materialCatalogue())
            out.push_back({{"id", m.id},
                           {"name", m.name},
                           {"category", bendcore::kernel::toString(m.category)},
                           {"density", m.density},
                           {"color", {m.color.r, m.color.g, m.color.b}},
                           {"source", m.source},
                           {"verified", m.verified}});
        return out;
    });
}

// Materials of the user or of the project over the built-in ones (title block and specification);
// an empty text clears the level.
std::string drawLoadMaterials(std::string level, std::string text) {
    return guarded([&]() -> json {
        if (level != "user" && level != "project") throw std::invalid_argument("level must be 'user' or 'project'");
        const auto at = level == "user" ? bendcore::kernel::MaterialLevel::User : bendcore::kernel::MaterialLevel::Project;
        if (text.empty()) {
            bendcore::kernel::clearMaterialLevel(at);
            return 0;
        }
        return take(bendcore::kernel::loadMaterialLevel(at, text));
    });
}

std::string setFont(std::string bytes, std::string source) {
    return guarded([&]() -> json {
        std::vector<std::uint8_t> data(bytes.begin(), bytes.end());
        dv::TrueTypeFont f = take(dv::TrueTypeFont::fromBytes(std::move(data), source));
        font() = std::move(f);
        // Sessions keep a pointer to the font: rebind them to the new object.
        for (auto& [h, s] : sessions()) s->doc.setFont(&*font());
        return {{"postScriptName", font()->postScriptName()}, {"glyphs", font()->numGlyphs()}};
    });
}

std::string dispose(std::uint32_t handle) {
    return guarded([&]() -> json {
        session(handle);
        sessions().erase(handle);
        return nullptr;
    });
}

std::string documentDescribe(std::uint32_t handle) {
    return guarded([&]() -> json { return describe(session(handle)); });
}

std::string documentSave(std::uint32_t handle) {
    return guarded([&]() -> json { return take(session(handle).doc.toJson()); });
}

std::string modelSave(std::uint32_t handle) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        if (s.kind == dd::ModelKind::Part) return take(s.part->toJson());
        return take(s.assembly->toJson());
    });
}

// Configuration table of the part (docs/modeling/PART_DOCUMENT.md, "Таблица параметров"): the
// source of the group drawing (GOST 2.113).
json configurationTableJson(const m::PartDocument& part) {
    const m::ConfigurationTable& t = part.configurationTable();
    json columns = json::array();
    for (const m::ConfigurationColumn& c : t.columns)
        columns.push_back({{"kind", m::toString(c.kind)}, {"target", c.target}, {"title", m::columnTitle(c)}});
    json rows = json::array();
    for (std::size_t r = 0; r < t.rows.size(); ++r)
        rows.push_back({{"designation", t.rows[r].designation}, {"fullDesignation", part.configurationDesignation(r)},
                        {"name", t.rows[r].name}, {"cells", t.rows[r].cells}});
    return {{"columns", columns}, {"rows", rows}, {"active", t.active}};
}

std::string modelConfigurations(std::uint32_t handle) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        if (s.kind != dd::ModelKind::Part) raise({k::ErrorCode::Unsupported, "configurations: the drawing model is an assembly"});
        return configurationTableJson(*s.part);
    });
}

// Sets one cell of the part's configuration table and rebuilds the part; the drawing is not
// updated (see checkModel / updateFromModel). A configuration that does not build restores the cell.
std::string modelSetConfigurationCell(std::uint32_t handle, int row, int column, std::string value) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        if (s.kind != dd::ModelKind::Part) raise({k::ErrorCode::Unsupported, "configurations: the drawing model is an assembly"});
        const m::ConfigurationTable before = s.part->configurationTable();
        const std::string partBefore = take(s.part->toJson());
        if (row < 0 || std::size_t(row) >= before.rows.size()) throw InputError("no configuration row " + std::to_string(row));
        if (column < 0 || std::size_t(column) >= before.columns.size()) throw InputError("no configuration column " + std::to_string(column));
        if (auto st = s.part->setConfigurationCell(std::size_t(row), std::size_t(column), value); !st) raise(st.error());
        s.part->rebuild();
        for (const m::ConfigurationCheck& c : s.part->checkConfigurations()) {
            if (c.ok) continue;
            s.part->setConfigurationTable(before);
            s.part->rebuild();
            raise({k::ErrorCode::OperationFailed, "configuration '" + c.designation + "' does not build: " +
                                                      (c.problems.empty() ? std::string("unknown problem") : c.problems.front())});
        }
        json out = stalenessJson(s.doc.checkModel(partSnapshot(s)));
        out["configurations"] = configurationTableJson(*s.part);
        recordModelStep(s, dd::captureEditState(s.doc), "setConfigurationCell", ModelStep{partBefore, take(s.part->toJson()), std::nullopt, std::nullopt});
        return out;
    });
}

std::string modelVariables(std::uint32_t handle) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        if (s.kind != dd::ModelKind::Part) raise({k::ErrorCode::Unsupported, "variables: the drawing model is an assembly"});
        json out = json::array();
        for (const auto& [name, expr] : s.part->variables()) {
            auto v = s.part->variableValue(name);
            out.push_back({{"name", name}, {"expression", expr}, {"value", v ? json(v.value()) : json(nullptr)},
                           {"error", v ? json(nullptr) : json(v.error().message)}});
        }
        return out;
    });
}

json stalenessJson(const dd::StalenessReport& r) {
    return {{"modelChanged", r.modelChanged}, {"storedHash", r.storedHash}, {"currentHash", r.currentHash},
            {"staleViews", r.staleViews}, {"dimensions", r.dimensions}};
}

// Sets a part variable and rebuilds the part; the drawing is not updated (see checkModel).
std::string modelSetVariable(std::uint32_t handle, std::string name, std::string expression) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        if (s.kind != dd::ModelKind::Part) raise({k::ErrorCode::Unsupported, "variables: the drawing model is an assembly"});
        std::string previous;
        for (const auto& [n, e] : s.part->variables())
            if (n == name) previous = e;
        if (previous.empty()) throw InputError("unknown variable '" + name + "'");
        const std::string partBefore = take(s.part->toJson());
        if (auto st = s.part->setVariable(name, expression); !st) raise(st.error());
        const m::RebuildReport rep = s.part->rebuild();
        if (!rep.failed.empty()) {
            // Restore the variable: a drawing needs a valid model.
            s.part->setVariable(name, previous);
            s.part->rebuild();
            raise({k::ErrorCode::OperationFailed,
                   "variable " + name + " = " + expression + ": the part does not rebuild (feature '" + rep.failed.front() + "')"});
        }
        const dd::ModelSnapshot snap = partSnapshot(s);
        json out = stalenessJson(s.doc.checkModel(snap));
        recordModelStep(s, dd::captureEditState(s.doc), "setVariable", ModelStep{partBefore, take(s.part->toJson()), std::nullopt, std::nullopt});
        return out;
    });
}

std::string checkModel(std::uint32_t handle) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        return stalenessJson(s.doc.checkModel(currentSnapshot(s)));
    });
}

// Draws the assembly exploded: {view: index | null, progress?: number} (null: assembled; progress omitted: the
// full course). The views show the explode lines (GOST 2.303 thin dash-dot) when the view has them on.
std::string setAssemblyExplode(std::uint32_t handle, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        if (s.kind != dd::ModelKind::Assembly) raise({k::ErrorCode::Unsupported, "an exploded view belongs to an assembly drawing"});
        const json j = parseArg(text, "options");
        dd::AssemblySnapshotOptions options;
        if (j.contains("view") && !j.at("view").is_null()) {
            if (!j.at("view").is_number_unsigned()) throw InputError("options.view must be a view index or null");
            options.explodedView = j.at("view").get<std::uint32_t>();
        }
        if (j.contains("progress")) {
            if (!j.at("progress").is_number()) throw InputError("options.progress must be a number");
            options.progress = j.at("progress").get<double>();
        }
        std::optional<dd::AssemblyExplodeSetting> setting;
        if (options.explodedView) {
            const auto& views = s.assembly->explodedViews();
            if (*options.explodedView < views.size()) {
                setting = dd::AssemblyExplodeSetting{views[*options.explodedView].name, *options.explodedView, std::nullopt};
                if (options.progress >= 0.0) setting->progress = options.progress;
            }
        }
        const dd::AssemblySnapshotOptions backup = s.explode;
        dd::DrawingEditState before = dd::captureEditState(s.doc);
        const auto previous = s.doc.settings().assemblyExplode;
        try {
            s.explode = options;
            s.doc.settings().assemblyExplode = setting;
            const dd::ModelSnapshot snap = currentSnapshot(s);
            json rep = updateReportJson(runUpdate(s, snap));
            s.history.record(std::move(before), "setAssemblyExplode");
            return rep;
        } catch (...) {
            s.explode = backup;
            s.doc.settings().assemblyExplode = previous;
            throw;
        }
    });
}

std::string updateFromModel(std::uint32_t handle) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const dd::ModelSnapshot snap = currentSnapshot(s);
        dd::DrawingEditState before = dd::captureEditState(s.doc);
        std::optional<dd::ModelSnapshot> shownBefore = s.shown;
        const dd::UpdateReport rep = runUpdate(s, snap);
        // An update that changed the shown model is a step of the history: the drawing and the
        // snapshot it shows go back together.
        if (rep.modelChanged) recordModelStep(s, std::move(before), "updateFromModel", ModelStep{"", "", std::move(shownBefore), s.shown});
        return updateReportJson(rep);
    });
}

std::string setModelProperties(std::uint32_t handle, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "properties");
        if (s.kind != dd::ModelKind::Part)
            raise({k::ErrorCode::Unsupported, "model properties of an assembly come from its root definition"});
        const dd::ModelProperties backup = s.doc.model().properties;
        dd::DrawingEditState before = dd::captureEditState(s.doc);
        try {
            propertiesApply(s.doc.model().properties, j);
            const dd::ModelSnapshot snap = partSnapshot(s);
            json rep = updateReportJson(runUpdate(s, snap));
            s.history.record(std::move(before), "setModelProperties");
            return rep;
        } catch (...) {
            s.doc.model().properties = backup;
            throw;
        }
    });
}

void register_entry_points() {
    emscripten::function("drawingInfo", &drawingInfo);
    emscripten::function("drawMaterialLibrary", &drawMaterialLibrary);
    emscripten::function("drawLoadMaterials", &drawLoadMaterials);
    emscripten::function("setFont", &setFont);
    emscripten::function("dispose", &dispose);
    emscripten::function("describe", &documentDescribe);
    emscripten::function("save", &documentSave);
    emscripten::function("modelSave", &modelSave);
    emscripten::function("modelVariables", &modelVariables);
    emscripten::function("modelSetVariable", &modelSetVariable);
    emscripten::function("modelConfigurations", &modelConfigurations);
    emscripten::function("modelSetConfigurationCell", &modelSetConfigurationCell);
    emscripten::function("setModelProperties", &setModelProperties);
    emscripten::function("checkModel", &checkModel);
    emscripten::function("setAssemblyExplode", &setAssemblyExplode);
    emscripten::function("updateFromModel", &updateFromModel);
}

}  // namespace dw
