// Drawing WebAssembly module: creation (docs/ui/DRAWING_UI.md).

#include "drawing_internal.hpp"

namespace dw {

dd::SheetDef newSheet(const dd::DrawingDocument& doc, const json& opts) {
    dd::SheetDef sd;
    sd.id = strOr(opts, "id");
    if (sd.id.empty()) sd.id = freshId(doc, "S");
    dd::SheetFormat f;
    f.base = dv::GostFormat::A3;
    f.orientation = dv::Orientation::Landscape;
    sd.format = formatFrom(opts, f);
    if (opts.contains("scale")) sd.scale = scaleFrom(opts.at("scale"));
    if (opts.contains("title")) titleApply(sd.title, opts.at("title"));
    return sd;
}

std::uint32_t registerSession(std::unique_ptr<Session> s) {
    const std::uint32_t h = nextHandle()++;
    sessions()[h] = std::move(s);
    return h;
}

// Common part of create and load: snapshot, specification document of an assembly, first update.
void initialise(Session& s, bool forceSpec) {
    s.doc.setFont(&requireFont());
    if (s.kind == dd::ModelKind::Assembly || forceSpec) {
        if (!s.spec) {
            s.spec.emplace();
            s.spec->model() = s.doc.model();
        }
    }
    const dd::ModelSnapshot snap = currentSnapshot(s);
    runUpdate(s, snap);
}

std::unique_ptr<Session> sessionForModel(const std::string& kind, const std::string& modelJson, const json& opts) {
    auto s = std::make_unique<Session>();
    if (kind == "part") {
        s->kind = dd::ModelKind::Part;
        m::RebuildReport rep;
        s->part = std::make_unique<m::PartDocument>(take(m::PartDocument::fromJson(modelJson, registry(), &rep)));
        if (!rep.failed.empty()) raise({k::ErrorCode::OperationFailed, "part rebuild failed: feature '" + rep.failed.front() + "'"});
    } else if (kind == "assembly") {
        s->kind = dd::ModelKind::Assembly;
        asmv::LoadedAssembly loaded = take(asmv::AssemblyDocument::fromJson(modelJson, asmv::LoadOptions{}));
        s->assembly = std::make_shared<asmv::AssemblyDocument>(std::move(loaded.document));
    } else {
        throw InputError("model kind must be 'part' or 'assembly'");
    }
    (void)opts;
    return s;
}

std::string createDrawing(std::string kind, std::string modelJson, std::string optionsText) {
    return guarded([&]() -> json {
        const json opts = optionsText.empty() ? json::object() : parseArg(optionsText, "options");
        auto s = sessionForModel(kind, modelJson, opts);
        dd::ModelLink& link = s->doc.model();
        link.kind = s->kind;
        link.path = strOr(opts, "path", s->kind == dd::ModelKind::Part ? "part.json" : "assembly.json");
        if (opts.contains("properties")) propertiesApply(link.properties, opts.at("properties"));
        s->doc.sheets().push_back(newSheet(s->doc, opts.contains("sheet") ? opts.at("sheet") : json::object()));
        initialise(*s, false);
        const std::uint32_t h = registerSession(std::move(s));
        return {{"handle", h}};
    });
}

std::string loadDrawing(std::string drawingJson, std::string modelJson) {
    return guarded([&]() -> json {
        dd::DrawingDocument doc = take(dd::DrawingDocument::fromJson(drawingJson));
        const std::string kind = doc.model().kind == dd::ModelKind::Part ? "part" : "assembly";
        auto s = sessionForModel(kind, modelJson, json::object());
        s->doc = std::move(doc);
        std::vector<std::string> explodeWarnings;
        if (s->assembly) s->explode = dd::assemblyExplodeOptions(*s->assembly, s->doc.settings().assemblyExplode, explodeWarnings);
        initialise(*s, false);
        for (std::string& w : explodeWarnings) s->lastReport.warnings.push_back(std::move(w));
        const json report = updateReportJson(s->lastReport);
        const std::uint32_t h = registerSession(std::move(s));
        return {{"handle", h}, {"report", report}};
    });
}

void register_creation() {
    emscripten::function("createDrawing", &createDrawing);
    emscripten::function("loadDrawing", &loadDrawing);
}

}  // namespace dw
