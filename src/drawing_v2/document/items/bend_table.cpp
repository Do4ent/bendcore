// Bend table of a flat pattern view (GOST 2.109).

#include "item_kind.hpp"

namespace bendcore::drawing_v2::document::items {
using namespace ser;

namespace {

void toJson(const SheetDef& s, json& js) {
    // Таблица гибов развёртки и таблицы отверстий — необязательные поля (версия формата не меняется).
    if (s.bendTable) js["bendTable"] = {{"view", s.bendTable->view}};
}

void fromJson(const json& js, SheetDef& s, int /*version*/) {
    if (js.contains("bendTable") && !js.at("bendTable").is_null()) s.bendTable = BendTableDef{str(js.at("bendTable"), "view")};
}

Status validate(const SheetDef& s, ValidateEnv& env) {
    auto& seen = env.views;
    if (s.bendTable) {
        auto it = seen.find(s.bendTable->view);
        if (it == seen.end()) return invalid("drawing: the bend table refers to unknown view '" + s.bendTable->view + "'");
        if (it->second->kind != ViewKind::Flat) return invalid("drawing: the bend table refers to view '" + s.bendTable->view + "' that is not a flat pattern");
    }
    return okStatus();
}

Status resolve(UpdateCtx& u, SheetCtx& c) {
    SheetDef& sd = c.sd;
    ComputedSheet& cs = c.cs;
    auto& frames = c.frames;
    auto& indexOf = c.indexOf;
    auto& tablesHeight = c.tablesHeight;
    const ModelSnapshot& model = u.model;
    UpdateReport& report = u.report;
    if (sd.bendTable) {
        const ViewDef& bv = sd.views[indexOf.at(sd.bendTable->view)];
        const auto lines = annotations::flatBendLines(model.flat->pattern, frames.at(bv.id), bv.flatFlip);
        if (lines.empty()) {
            report.warnings.push_back("sheet '" + sd.id + "': the flat pattern has no bends, the bend table is not drawn");
        } else {
            cs.bendTable = annotations::bendTableSpec(lines);
            tablesHeight += annotations::tableHeight(*cs.bendTable) + 3.0;
        }
    }
    return std::monostate{};
}

Status render(RenderEnv& e) {
    Drawing& d = e.d;
    const ComputedSheet& cs = e.cs;
    const TextMetrics* metrics = e.metrics;
    Rect& cornerFrame = e.cornerFrame;
    double& tableTop = e.tableTop;
    if (cs.bendTable) {
        auto table = annotations::addTable(d, e.layout.frame, tableTop, *cs.bendTable, metrics);
        if (!table) return Error{table.error().code, "sheet '" + cs.id + "', bend table: " + table.error().message};
        cornerFrame.x1 = std::min(cornerFrame.x1, table.value().box.x0);
        tableTop = table.value().box.y0 - 3.0;
    }
    return std::monostate{};
}

std::size_t eraseByView(SheetDef& s, const std::set<std::string>& views) {
    if (!s.bendTable || !views.count(s.bendTable->view)) return 0;
    s.bendTable.reset();
    return 1;
}

}  // namespace

extern const SheetItemKind bendTableKind;
const SheetItemKind bendTableKind = {
    "bendTable", toJson, fromJson, validate,
    ResolveStage::Tables, 0, resolve,
    RenderSlot::Tables, 1, render,
    nullptr,
    eraseByView,
    nullptr};

}  // namespace bendcore::drawing_v2::document::items
