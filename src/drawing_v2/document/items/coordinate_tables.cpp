// Coordinate tables (ISO 129-1, clause 7): points of the model from an origin, numbered on the view.

#include "item_kind.hpp"

#include <bendcore/drawing_v2/coordinate_table.hpp>

namespace bendcore::drawing_v2::document::items {
using namespace ser;

namespace {

void toJson(const SheetDef& s, json& js) {
    if (s.coordinateTables.empty()) return;
    json cs = json::array();
    for (const CoordinateTableItem& c : s.coordinateTables) {
        cs.push_back({{"id", c.id},
                      {"view", c.view},
                      {"origin", anchorsJson({c.def.origin})},
                      {"points", anchorsJson(c.def.points)},
                      {"caption", c.def.caption},
                      {"decimals", c.def.decimals}});
    }
    js["coordinateTables"] = std::move(cs);
}

void fromJson(const json& js, SheetDef& s, int version) {
    if (!js.contains("coordinateTables")) return;
    if (version < 5) fail("coordinate tables need format version 5");
    for (const json& jc : js.at("coordinateTables")) {
        CoordinateTableItem c;
        c.id = str(jc, "id");
        c.view = str(jc, "view");
        auto origin = anchorsFrom(jc.at("origin"), version);
        if (origin.size() != 1) fail("coordinate table '" + c.id + "': the origin must be a single anchor");
        c.def.origin = origin.front();
        c.def.points = anchorsFrom(jc.at("points"), version);
        if (jc.contains("caption")) c.def.caption = str(jc, "caption");
        c.def.decimals = integer(jc, "decimals", 2);
        s.coordinateTables.push_back(std::move(c));
    }
}

Status validate(const SheetDef& s, ValidateEnv& env) {
    for (const CoordinateTableItem& c : s.coordinateTables) {
        if (c.id.empty() || !env.annotationIds.insert(c.id).second)
            return invalid("drawing: empty or duplicate annotation id '" + c.id + "'");
        auto it = env.views.find(c.view);
        if (it == env.views.end()) return invalid("drawing: coordinate table '" + c.id + "' refers to unknown view '" + c.view + "'");
        const ViewKind k = it->second->kind;
        if (k == ViewKind::Axonometric || k == ViewKind::Detail || k == ViewKind::Section || k == ViewKind::Flat)
            return invalid("drawing: coordinate table '" + c.id + "': the view '" + c.view + "' must be an orthogonal view of the model");
        if (c.def.points.empty()) return invalid("drawing: coordinate table '" + c.id + "' has no points");
        if (c.def.decimals < 0 || c.def.decimals > 4) return invalid("drawing: coordinate table '" + c.id + "': decimals must be 0..4");
    }
    return okStatus();
}

Status resolve(UpdateCtx& u, SheetCtx& c) {
    for (CoordinateTableItem& item : c.sd.coordinateTables) {
        const std::string tag = c.sd.id + "/" + item.id;
        std::string broken;
        auto rebind = [&](annotations::Anchor& a) {
            auto rb = annotations::rebindRef(a.ref, u.binding);
            if (!rb.ok && broken.empty()) broken = "reference is broken: " + rb.detail;
        };
        rebind(item.def.origin);
        for (annotations::Anchor& a : item.def.points) rebind(a);
        if (!broken.empty()) {
            u.report.dangling.push_back(tag + ": " + broken);
            c.cs.coordinateTables.emplace_back(std::nullopt);
            continue;
        }
        auto table = annotations::buildCoordinateTable(item.def, u.binding, c.projected.at(item.view));
        if (!table) {
            u.report.dangling.push_back(tag + ": " + table.error().message);
            c.cs.coordinateTables.emplace_back(std::nullopt);
            continue;
        }
        c.tablesHeight += annotations::tableHeight(table.value().spec) + 3.0;
        c.cs.coordinateTables.emplace_back(std::move(table).value());
    }
    return std::monostate{};
}

Status render(RenderEnv& e) {
    for (std::size_t i = 0; i < e.cs.coordinateTables.size(); ++i) {
        if (!e.cs.coordinateTables[i]) continue;
        const annotations::CoordinateTable& t = *e.cs.coordinateTables[i];
        const CoordinateTableItem& def = e.sd.coordinateTables[i];
        const std::string tag = "sheet '" + e.cs.id + "', coordinate table '" + def.id + "': ";
        if (auto st = annotations::renderCoordinateMarks(e.d, e.byId.at(def.view)->sheetView, t, e.style); !st)
            return Error{st.error().code, tag + st.error().message};
        auto table = annotations::addTable(e.d, e.layout.frame, e.tableTop, t.spec, e.metrics);
        if (!table) return Error{table.error().code, tag + table.error().message};
        e.cornerFrame.x1 = std::min(e.cornerFrame.x1, table.value().box.x0);
        e.tableTop = table.value().box.y0 - 3.0;
    }
    return std::monostate{};
}

void collectIds(const SheetDef& s, std::vector<std::string>& ids) {
    for (const auto& item : s.coordinateTables) ids.push_back(item.id);
}

std::size_t eraseByView(SheetDef& s, const std::set<std::string>& views) {
    return std::erase_if(s.coordinateTables, [&](const auto& item) { return views.count(item.view) > 0; });
}

std::size_t eraseById(SheetDef& s, const std::string& id) {
    return std::erase_if(s.coordinateTables, [&](const auto& item) { return item.id == id; });
}

}  // namespace

extern const SheetItemKind coordinateTablesKind;
const SheetItemKind coordinateTablesKind = {
    "coordinateTables", toJson, fromJson, validate,
    ResolveStage::Tables, 2, resolve,
    RenderSlot::Tables, 3, render,
    collectIds,
    eraseByView,
    eraseById};

}  // namespace bendcore::drawing_v2::document::items
