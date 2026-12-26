// Thread dimensions (GOST 2.311, 2.307).

#include "item_kind.hpp"

namespace bendcore::drawing_v2::document::items {
using namespace ser;

namespace {

void toJson(const SheetDef& s, json& js) {
    if (!s.threadNotes.empty()) {
        json tn = json::array();
        for (const ThreadNoteItem& t : s.threadNotes)
            tn.push_back({{"id", t.id}, {"view", t.view}, {"face", refJson(t.face)}, {"offset", t.def.offset},
                          {"toleranceField", t.def.toleranceField}, {"leaderAngleDeg", t.def.leaderAngleDeg},
                          {"textShift", t.def.textShift}});
        for (std::size_t i = 0; i < s.threadNotes.size(); ++i)
            if (s.threadNotes[i].def.leader) {
                tn[i]["leader"] = true;
                tn[i]["leaderLength"] = s.threadNotes[i].def.leaderLength;
            }
        js["threadNotes"] = std::move(tn);
    }
}

void fromJson(const json& js, SheetDef& s, int /*version*/) {
    if (js.contains("threadNotes")) {
        for (const json& jt : js.at("threadNotes")) {
            ThreadNoteItem t;
            t.id = str(jt, "id");
            t.view = str(jt, "view");
            t.face = refFrom(field(jt, "face"));
            t.def.offset = num(jt, "offset", 10.0);
            if (jt.contains("toleranceField")) t.def.toleranceField = str(jt, "toleranceField");
            t.def.leaderAngleDeg = num(jt, "leaderAngleDeg", 45.0);
            t.def.textShift = num(jt, "textShift", 0.0);
            t.def.leader = flag(jt, "leader", false);
            t.def.leaderLength = num(jt, "leaderLength", 12.0);
            s.threadNotes.push_back(std::move(t));
        }
    }
}

Status validate(const SheetDef& s, ValidateEnv& env) {
    auto& seen = env.views;
    auto& annIds = env.annotationIds;
    for (const ThreadNoteItem& t : s.threadNotes) {
        if (t.id.empty() || !annIds.insert(t.id).second) return invalid("drawing: empty or duplicate annotation id '" + t.id + "'");
        if (!seen.count(t.view)) return invalid("drawing: thread '" + t.id + "' refers to unknown view '" + t.view + "'");
        if (t.face.kind != modeling::ElementKind::Face) return invalid("drawing: thread '" + t.id + "' must reference a face");
        if (!std::isfinite(t.def.offset) || !std::isfinite(t.def.leaderAngleDeg) || !std::isfinite(t.def.textShift))
            return invalid("drawing: thread '" + t.id + "' has a non-finite placement");
        for (char c : t.def.toleranceField) {
            if (!std::isalnum(static_cast<unsigned char>(c)))
                return invalid("drawing: thread '" + t.id + "': tolerance field '" + t.def.toleranceField + "' must be letters and digits (6H, 6g)");
        }
    }
    return okStatus();
}

Status resolve(UpdateCtx& u, SheetCtx& c) {
    SheetDef& sd = c.sd;
    ComputedSheet& cs = c.cs;
    auto& indexOf = c.indexOf;
    UpdateReport& report = u.report;
    annotations::AnnotationStyle& style = u.style;
    const ModelBinding& binding = u.binding;
    const std::vector<modeling::ThreadInfo>& threadInfos = u.threadInfos;
    // Размеры резьбы: грань по ссылке → резьба на виде → размер с обозначением (ГОСТ 2.311, п. 5).
    cs.threadNotes.clear();
    for (ThreadNoteItem& tn : sd.threadNotes) {
        const ComputedView& cv = cs.views[indexOf.at(tn.view)];
        ModelRef ref;
        ref.kind = annotations::RefKind::Face;
        ref.persistent = tn.face;
        auto rb = annotations::rebindRef(ref, binding);
        const annotations::ThreadImage* image = nullptr;
        if (rb.ok) {
            for (const annotations::ThreadImage& t : cv.threads) {
                if (std::find(t.faces.begin(), t.faces.end(), ref.index) != t.faces.end()) image = &t;
            }
        }
        DimensionResult res;
        if (!image || image->aspect == annotations::ThreadAspect::Oblique) {
            res.state = DimensionState::Dangling;
            const bool isThread = rb.ok && std::any_of(threadInfos.begin(), threadInfos.end(),
                                                       [&](const modeling::ThreadInfo& t) { return t.face == ref.index; });
            res.reason = !rb.ok      ? "reference is broken: " + rb.detail
                         : !isThread ? "the face carries no thread"
                         : image     ? "thread dimensions are not placed on an axonometric view '" + tn.view + "'"
                                     : "the thread is not shown in view '" + tn.view + "'";
            report.dangling.push_back(sd.id + "/" + tn.id + ": " + res.reason);
        } else {
            auto r = annotations::threadDimension(*image, cv.sheetView, tn.def, style);
            if (!r) return Error{r.error().code, "sheet '" + sd.id + "', thread '" + tn.id + "': " + r.error().message};
            res = std::move(r).value();
            tn.face = ref.persistent;
        }
        cs.threadNotes.push_back(std::move(res));
    }
    return std::monostate{};
}

Status render(RenderEnv& e) {
    Drawing& d = e.d;
    const ComputedSheet& cs = e.cs;
    const SheetDef& sd = e.sd;
    const annotations::AnnotationStyle& style = e.style;
    for (std::size_t ti = 0; ti < cs.threadNotes.size(); ++ti) {
        if (cs.threadNotes[ti].state != DimensionState::Ok) continue;
        if (auto st = annotations::renderDimension(d, cs.threadNotes[ti], style); !st)
            return Error{st.error().code, "sheet '" + cs.id + "', thread '" + sd.threadNotes[ti].id + "': " + st.error().message};
    }
    return std::monostate{};
}

void collectIds(const SheetDef& s, std::vector<std::string>& ids) {
    for (const auto& item : s.threadNotes) ids.push_back(item.id);
}

std::size_t eraseByView(SheetDef& s, const std::set<std::string>& views) {
    return std::erase_if(s.threadNotes, [&](const auto& item) { return views.count(item.view) > 0; });
}

std::size_t eraseById(SheetDef& s, const std::string& id) {
    return std::erase_if(s.threadNotes, [&](const auto& item) { return item.id == id; });
}

}  // namespace

extern const SheetItemKind threadNotesKind;
const SheetItemKind threadNotesKind = {
    "threadNotes", toJson, fromJson, validate,
    ResolveStage::Positions, 2, resolve,
    RenderSlot::Marks, 1, render,
    collectIds,
    eraseByView,
    eraseById};

}  // namespace bendcore::drawing_v2::document::items
