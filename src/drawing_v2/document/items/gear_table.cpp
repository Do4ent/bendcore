// Gear parameter table (GOST 2.403).

#include "item_kind.hpp"

namespace bendcore::drawing_v2::document::items {
using namespace ser;

namespace {

void toJson(const SheetDef& s, json& js) {
    if (s.gearTable)
        js["gearTable"] = {{"gear", s.gearTable->gear},
                           {"accuracy", s.gearTable->accuracy},
                           {"matingTeeth", s.gearTable->matingTeeth},
                           {"matingDesignation", s.gearTable->matingDesignation},
                           {"centerDistance", s.gearTable->centerDistance},
                           {"commonNormal", s.gearTable->commonNormal}};
}

void fromJson(const json& js, SheetDef& s, int /*version*/) {
    if (js.contains("gearTable") && !js.at("gearTable").is_null()) {
        const json& jg = js.at("gearTable");
        annotations::GearTableDef g;
        const int index = integer(jg, "gear", 0);
        if (index < 0) fail("'gear' must be a non-negative integer");
        g.gear = static_cast<std::size_t>(index);
        if (jg.contains("accuracy")) g.accuracy = str(jg, "accuracy");
        g.matingTeeth = integer(jg, "matingTeeth", 0);
        if (jg.contains("matingDesignation")) g.matingDesignation = str(jg, "matingDesignation");
        g.centerDistance = num(jg, "centerDistance", 0.0);
        g.commonNormal = flag(jg, "commonNormal", true);
        s.gearTable = std::move(g);
    }
}

Status resolve(UpdateCtx& u, SheetCtx& c) {
    SheetDef& sd = c.sd;
    ComputedSheet& cs = c.cs;
    const ModelSnapshot& model = u.model;
    // Таблица параметров зубчатого венца (ГОСТ 2.403) по венцу модели.
    cs.gearTable.clear();
    if (sd.gearTable) {
        if (sd.gearTable->gear >= model.gears.size())
            return invalid("sheet '" + sd.id + "': gear table refers to gear #" + std::to_string(sd.gearTable->gear + 1) +
                           ", the model has " + std::to_string(model.gears.size()));
        auto rows = annotations::gearTableRows(model.gears[sd.gearTable->gear].gear, *sd.gearTable);
        if (!rows) return Error{rows.error().code, "sheet '" + sd.id + "', gear table: " + rows.error().message};
        cs.gearTable = std::move(rows).value();
    }
    return std::monostate{};
}

Status render(RenderEnv& e) {
    Drawing& d = e.d;
    const ComputedSheet& cs = e.cs;
    const TextMetrics* metrics = e.metrics;
    Rect& cornerFrame = e.cornerFrame;
    double& tableTop = e.tableTop;
    if (!cs.gearTable.empty()) {
        auto table = annotations::addGearTable(d, e.layout.frame, cs.gearTable, metrics);
        if (!table) return Error{table.error().code, "sheet '" + cs.id + "', gear table: " + table.error().message};
        cornerFrame.x1 = table.value().box.x0;  // знак «остальное» — левее таблицы
        tableTop = table.value().box.y0 - 3.0 - cs.carriedTableHeight;
    }
    return std::monostate{};
}

}  // namespace

extern const SheetItemKind gearTableKind;
const SheetItemKind gearTableKind = {
    "gearTable", toJson, fromJson, nullptr,
    ResolveStage::Positions, 1, resolve,
    RenderSlot::Tables, 0, render,
    nullptr,
    nullptr,
    nullptr};

}  // namespace bendcore::drawing_v2::document::items
