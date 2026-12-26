// Drawing WebAssembly module: sessions (docs/ui/DRAWING_UI.md).

#include "drawing_internal.hpp"

namespace dw {

std::map<std::uint32_t, std::unique_ptr<Session>>& sessions() {
    static std::map<std::uint32_t, std::unique_ptr<Session>> s;
    return s;
}

std::uint32_t& nextHandle() {
    static std::uint32_t n = 1;
    return n;
}

Session& session(std::uint32_t handle) {
    auto it = sessions().find(handle);
    if (it == sessions().end())
        throw InputError("unknown drawing handle " + std::to_string(handle) + " (never created or already disposed)");
    return *it->second;
}

// Snapshot of the rebuilt part: a group drawing (GOST 2.113) needs every configuration of the
// part's configuration table, a plain drawing - the active configuration only.
dd::ModelSnapshot partSnapshot(Session& s) {
    if (s.doc.settings().group.enabled) return take(dd::snapshotPartConfigurations(*s.part, s.doc.model().properties));
    return take(dd::snapshotPart(*s.part, s.doc.model().properties));
}

dd::ModelSnapshot currentSnapshot(Session& s) {
    if (s.kind == dd::ModelKind::Part) {
        const m::RebuildReport rep = s.part->rebuild();
        if (!rep.failed.empty())
            raise({k::ErrorCode::OperationFailed, "part rebuild failed: feature '" + rep.failed.front() + "'"});
        return partSnapshot(s);
    }
    return take(dd::snapshotAssembly(s.assembly, s.explode));
}

// Updates the drawing against snapshot; the specification document of an assembly first.
dd::UpdateReport runUpdate(Session& s, const dd::ModelSnapshot& snap) {
    const an::Specification* spec = nullptr;
    if (s.spec) {
        // The specification sheets use the text font of the drawing.
        s.spec->settings().textFont = s.doc.settings().textFont;
        // Mass of the parts in the "Note" column: a setting kept in the drawing file.
        s.spec->settings().massInNote = s.doc.settings().specificationMassInNote;
        take(s.spec->update(snap));
        spec = s.spec->specification();
    }
    dd::UpdateReport rep = take(s.doc.update(snap, *s.cache, spec));
    // Graph "Zone" of the specification (GOST 2.106): zones of the position numbers on the sheets.
    if (s.spec) s.spec->setPositionZones(s.doc.positionZones());
    s.shown = snap;
    s.lastReport = rep;
    return rep;
}

// Label of a history entry that carries a ModelStep: "<method>@<serial>".
std::string stepLabel(const std::string& method, std::uint64_t serial) { return method + "@" + std::to_string(serial); }

// The method name of a label and the serial of its ModelStep (0 when the entry has none).
std::string splitStepLabel(const std::string& label, std::uint64_t& serial) {
    serial = 0;
    const std::size_t at = label.rfind('@');
    if (at == std::string::npos || at + 1 >= label.size()) return label;
    for (std::size_t i = at + 1; i < label.size(); ++i)
        if (!std::isdigit(static_cast<unsigned char>(label[i]))) return label;
    serial = std::stoull(label.substr(at + 1));
    return label.substr(0, at);
}

// Records a model change in the history; the oldest steps are dropped with their entries (the
// history keeps 100 entries).
void recordModelStep(Session& s, dd::DrawingEditState before, const std::string& method, ModelStep step) {
    const std::uint64_t serial = s.nextModelStep++;
    s.modelSteps[serial] = std::move(step);
    s.history.record(std::move(before), stepLabel(method, serial));
    while (s.modelSteps.size() > 120) s.modelSteps.erase(s.modelSteps.begin());
}

// Replaces the part by the document `text` (rebuilt); the drawing is not touched.
void replacePart(Session& s, const std::string& text) {
    m::RebuildReport rep;
    auto doc = std::make_unique<m::PartDocument>(take(m::PartDocument::fromJson(text, registry(), &rep)));
    if (!rep.failed.empty()) raise({k::ErrorCode::OperationFailed, "part rebuild failed: feature '" + rep.failed.front() + "'"});
    s.part = std::move(doc);
}

// Puts the model to the state before (undo) or after (redo) the step.
void applyModelStep(Session& s, const ModelStep& st, bool forward) {
    const std::string& text = forward ? st.partAfter : st.partBefore;
    if (!text.empty() && s.kind == dd::ModelKind::Part) replacePart(s, text);
    const std::optional<dd::ModelSnapshot>& shown = forward ? st.shownAfter : st.shownBefore;
    if (shown) s.shown = *shown;
}

json updateReportJson(const dd::UpdateReport& r) {
    json dims = json::array();
    for (const dd::DimensionReport& d : r.dimensions) {
        dims.push_back({{"sheet", d.sheet},
                        {"id", d.id},
                        {"state", d.state == an::DimensionState::Ok ? "ok" : "dangling"},
                        {"oldValue", d.oldValue ? json(*d.oldValue) : json(nullptr)},
                        {"newValue", d.newValue},
                        {"changed", d.changed},
                        {"method", m::toString(d.method)},
                        {"reason", d.reason}});
    }
    json balloons = json::array();
    for (const dd::BalloonReport& b : r.balloons) {
        json placed = json::array();
        for (const auto& [pos, def] : b.placed) placed.push_back({{"position", pos}, {"definition", def}});
        json moved = json::array();
        for (const auto& [def, view] : b.movedTo) moved.push_back({{"definition", def}, {"view", view}});
        balloons.push_back({{"sheet", b.sheet}, {"view", b.view}, {"placed", placed}, {"withoutBalloon", b.withoutBalloon},
                            {"movedTo", moved}, {"line", an::toString(b.line)}, {"ordered", b.ordered}, {"crossings", b.crossings},
                            {"shelfHits", b.shelfHits}, {"lineCount", b.lineCount}, {"outOfOrder", b.outOfOrder}});
    }
    return {{"modelChanged", r.modelChanged}, {"previousHash", r.previousHash}, {"currentHash", r.currentHash},
            {"revision", r.revision},         {"viewsComputed", r.viewsComputed}, {"viewsFromCache", r.viewsFromCache},
            {"dimensions", dims},             {"stale", r.stale},               {"dangling", r.dangling},
            {"balloons", balloons},           {"warnings", r.warnings}};
}

dd::SheetDef& sheetOf(Session& s, const std::string& id) {
    dd::SheetDef* sh = s.doc.findSheet(id);
    if (!sh) throw InputError("unknown sheet '" + id + "'");
    return *sh;
}

const dd::ComputedSheet& computedSheetOf(Session& s, const std::string& id) {
    for (const dd::ComputedSheet& cs : s.doc.computedSheets())
        if (cs.id == id) return cs;
    throw InputError("sheet '" + id + "' is not computed");
}

const dd::ComputedView& computedViewOf(const dd::ComputedSheet& cs, const std::string& id) {
    for (const dd::ComputedView& v : cs.views)
        if (v.id == id) return v;
    throw InputError("unknown view '" + id + "' on sheet '" + cs.id + "'");
}

// Underlay of a sheet as the UI sees it: placement, source, entity count and the bounds in
// sheet mm (DXF bounds moved by position and scale).
json underlayJson(const dd::UnderlayItem& u) {
    json j = {{"id", u.id}, {"source", u.source}, {"position", json::array({u.position.x, u.position.y})},
              {"scale", u.scale}, {"entities", u.entities.size()}};
    if (auto b = dd::underlayBounds(u))
        j["bounds"] = {{"min", json::array({u.position.x + u.scale * b->x0, u.position.y + u.scale * b->y0})},
                       {"max", json::array({u.position.x + u.scale * b->x1, u.position.y + u.scale * b->y1})}};
    return j;
}

// Identifier not used by any sheet, view or annotation of the document: prefix + number.
std::string freshId(const dd::DrawingDocument& doc, const std::string& prefix) {
    std::set<std::string> used;
    for (const dd::SheetDef& s : doc.sheets()) {
        used.insert(s.id);
        for (const auto& v : s.views) used.insert(v.id);
        // Every kind of sheet element (dd::sheetItemIds walks the registry of kinds).
        for (const std::string& id : dd::sheetItemIds(s)) used.insert(id);
    }
    for (int i = 1;; ++i) {
        std::string id = prefix + std::to_string(i);
        if (!used.count(id)) return id;
    }
}

}  // namespace dw
