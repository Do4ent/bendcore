// Short notes of identical holes (one note per group) (GOST 2.318): "2 отв. ⌀6,6" instead of a dimension per hole.

#include "item_kind.hpp"

namespace bendcore::drawing_v2::document::items {
using namespace ser;

namespace {

void toJson(const SheetDef& s, json& js) {
    if (s.holeNotes.empty()) return;
    json ns = json::array();
    for (const HoleNotesItem& n : s.holeNotes) {
        json jn = {{"id", n.id}, {"view", n.view}, {"threadTolerance", n.threadTolerance}, {"decimals", n.decimals}};
        if (n.face) jn["face"] = refJson(*n.face);
        ns.push_back(std::move(jn));
    }
    js["holeNotes"] = std::move(ns);
}

void fromJson(const json& js, SheetDef& s, int version) {
    if (!js.contains("holeNotes")) return;
    if (version < 5) fail("simplified hole notes need format version 5");
    for (const json& jn : js.at("holeNotes")) {
        HoleNotesItem n;
        n.id = str(jn, "id");
        n.view = str(jn, "view");
        if (jn.contains("face") && !jn.at("face").is_null()) n.face = refFrom(jn.at("face"));
        if (jn.contains("threadTolerance")) n.threadTolerance = str(jn, "threadTolerance");
        n.decimals = integer(jn, "decimals", 2);
        s.holeNotes.push_back(std::move(n));
    }
}

Status validate(const SheetDef& s, ValidateEnv& env) {
    for (const HoleNotesItem& n : s.holeNotes) {
        if (n.id.empty() || !env.annotationIds.insert(n.id).second)
            return invalid("drawing: empty or duplicate annotation id '" + n.id + "'");
        auto it = env.views.find(n.view);
        if (it == env.views.end()) return invalid("drawing: hole notes '" + n.id + "' refer to unknown view '" + n.view + "'");
        const ViewKind k = it->second->kind;
        if (k == ViewKind::Axonometric || k == ViewKind::Detail || k == ViewKind::Section || k == ViewKind::Flat)
            return invalid("drawing: hole notes '" + n.id + "': the view '" + n.view + "' must be an orthogonal view of the model");
        if (n.decimals < 0 || n.decimals > 4) return invalid("drawing: hole notes '" + n.id + "': decimals must be 0..4");
        if (n.face && n.face->kind != modeling::ElementKind::Face) return invalid("drawing: hole notes '" + n.id + "' must reference a face");
        for (char c : n.threadTolerance)
            if (!std::isalnum(static_cast<unsigned char>(c)))
                return invalid("drawing: hole notes '" + n.id + "': thread tolerance field must be letters and digits (6H)");
    }
    return okStatus();
}

Status resolve(UpdateCtx& u, SheetCtx& c) {
    for (HoleNotesItem& item : c.sd.holeNotes) {
        const ViewDef& hv = c.sd.views[c.indexOf.at(item.view)];
        const std::string tag = c.sd.id + "/" + item.id;
        annotations::HoleRecognitionOptions ro;
        ro.threadTolerance = item.threadTolerance;
        ro.decimals = item.decimals;
        if (item.face) {
            ModelRef ref;
            ref.kind = annotations::RefKind::Face;
            ref.persistent = *item.face;
            const auto rb = annotations::rebindRef(ref, u.binding);
            if (!rb.ok) {
                u.report.dangling.push_back(tag + ": reference is broken: " + rb.detail);
                c.cs.holeNotes.emplace_back(std::nullopt);
                continue;
            }
            ro.face = ref.index;
            item.face = ref.persistent;
        }
        auto rec = annotations::recognizeHoles(u.binding.topology(), u.threadInfos, c.frames.at(hv.id), ro);
        if (!rec) return Error{rec.error().code, "sheet '" + c.sd.id + "', hole notes '" + item.id + "': " + rec.error().message};
        if (rec.value().holes.empty()) {
            u.report.dangling.push_back(tag + ": no round holes on " + (item.face ? "the face" : "the faces turned to the viewer of view '" + item.view + "'"));
            c.cs.holeNotes.emplace_back(std::nullopt);
            continue;
        }
        c.cs.holeNotes.emplace_back(std::move(rec).value());
    }
    return std::monostate{};
}

Status render(RenderEnv& e) {
    for (std::size_t i = 0; i < e.cs.holeNotes.size(); ++i) {
        if (!e.cs.holeNotes[i]) continue;
        const HoleNotesItem& def = e.sd.holeNotes[i];
        RenderOptions ro;
        auto notes = annotations::renderSimplifiedHoleNotes(e.d, e.byId.at(def.view)->sheetView, *e.cs.holeNotes[i], ro, e.metrics);
        if (!notes) return Error{notes.error().code, "sheet '" + e.cs.id + "', hole notes '" + def.id + "': " + notes.error().message};
    }
    return std::monostate{};
}

void collectIds(const SheetDef& s, std::vector<std::string>& ids) {
    for (const auto& item : s.holeNotes) ids.push_back(item.id);
}

std::size_t eraseByView(SheetDef& s, const std::set<std::string>& views) {
    return std::erase_if(s.holeNotes, [&](const auto& item) { return views.count(item.view) > 0; });
}

std::size_t eraseById(SheetDef& s, const std::string& id) {
    return std::erase_if(s.holeNotes, [&](const auto& item) { return item.id == id; });
}

}  // namespace

extern const SheetItemKind holeNotesKind;
const SheetItemKind holeNotesKind = {
    "holeNotes", toJson, fromJson, validate,
    ResolveStage::Tables, 3, resolve,
    RenderSlot::Tables, 4, render,
    collectIds,
    eraseByView,
    eraseById};

}  // namespace bendcore::drawing_v2::document::items
