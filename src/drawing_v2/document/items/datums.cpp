// Datums (GOST 2.308).

#include "edge_placement.hpp"

namespace bendcore::drawing_v2::document::items {
using namespace ser;

namespace {

void toJson(const SheetDef& s, json& js) {
    json dms = json::array();
    for (const DatumItem& dm : s.datums)
        dms.push_back({{"id", dm.id}, {"view", dm.view}, {"edge", refJson(dm.edge)}, {"at", dm.at}, {"letter", dm.letter}});
    js["datums"] = std::move(dms);
}

void fromJson(const json& js, SheetDef& s, int /*version*/) {
    if (js.contains("datums")) {
        for (const json& jdm : js.at("datums")) {
            DatumItem dm;
            dm.id = str(jdm, "id");
            dm.view = str(jdm, "view");
            dm.edge = refFrom(field(jdm, "edge"));
            dm.at = num(jdm, "at", 0.5);
            dm.letter = str(jdm, "letter");
            s.datums.push_back(std::move(dm));
        }
    }
}

Status validate(const SheetDef& s, ValidateEnv& env) {
    auto& seen = env.views;
    auto& annIds = env.annotationIds;
    for (const DatumItem& d : s.datums) {
        if (d.id.empty() || !annIds.insert(d.id).second) return invalid("drawing: empty or duplicate annotation id '" + d.id + "'");
        if (!seen.count(d.view)) return invalid("drawing: datum '" + d.id + "' refers to unknown view '" + d.view + "'");
        if (d.edge.kind != modeling::ElementKind::Edge) return invalid("drawing: datum '" + d.id + "' must reference an edge");
        if (d.letter.empty()) return invalid("drawing: datum '" + d.id + "' has no letter");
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
    // 6б. Обозначения баз (ГОСТ 2.308): треугольник на линии снаружи вида.
    for (DatumItem& di : sd.datums) {
        const ComputedView& cv = cs.views[indexOf.at(di.view)];
        std::string reason;
        auto pl = placeOnEdge(binding, cv, di.edge, di.at, reason);
        if (!pl) {
            report.dangling.push_back(sd.id + "/" + di.id + ": " + reason);
            cs.datums.emplace_back(std::nullopt);
            continue;
        }
        auto g = annotations::datumSymbol(pl->tip, pl->angleDeg, di.letter, 5.0, style);
        if (!g) return Error{g.error().code, "sheet '" + sd.id + "', datum '" + di.id + "': " + g.error().message};
        cs.datums.emplace_back(std::move(g).value());
    }
    return std::monostate{};
}

Status render(RenderEnv& e) {
    Drawing& d = e.d;
    const ComputedSheet& cs = e.cs;
    const annotations::AnnotationStyle& style = e.style;
    for (const auto& g : cs.datums) {
        if (!g) continue;
        if (auto st = annotations::renderSymbol(d, *g, style); !st) return st.error();
    }
    return std::monostate{};
}

void collectIds(const SheetDef& s, std::vector<std::string>& ids) {
    for (const auto& item : s.datums) ids.push_back(item.id);
}

std::size_t eraseByView(SheetDef& s, const std::set<std::string>& views) {
    return std::erase_if(s.datums, [&](const auto& item) { return views.count(item.view) > 0; });
}

std::size_t eraseById(SheetDef& s, const std::string& id) {
    return std::erase_if(s.datums, [&](const auto& item) { return item.id == id; });
}

}  // namespace

extern const SheetItemKind datumsKind;
const SheetItemKind datumsKind = {
    "datums", toJson, fromJson, validate,
    ResolveStage::Marks, 2, resolve,
    RenderSlot::Marks, 4, render,
    collectIds,
    eraseByView,
    eraseById};

}  // namespace bendcore::drawing_v2::document::items
