// Free tables of a sheet (format kFmtFreeTables, W2-6; docs/drawing/SHEET_TABLES.md).

#include "table_placement.hpp"

#include <cmath>

namespace bendcore::drawing_v2::document::items {
using namespace ser;
using annotations::CellMerge;
using annotations::FreeTableDef;
using annotations::TableOverflow;
using annotations::TablePlacement;

namespace {

const std::vector<std::pair<HAlign, const char*>> kAligns = {{HAlign::Left, "left"}, {HAlign::Center, "center"}, {HAlign::Right, "right"}};
const std::vector<std::pair<TablePlacement, const char*>> kPlacements = {{TablePlacement::Corner, "corner"}, {TablePlacement::At, "at"}};
const std::vector<std::pair<TableOverflow, const char*>> kOverflows = {
    {TableOverflow::None, "none"}, {TableOverflow::Columns, "columns"}, {TableOverflow::Sheets, "sheets"}};

void toJson(const SheetDef& s, json& js) {
    if (s.freeTables.empty()) return;
    json list = json::array();
    for (const FreeTableItem& t : s.freeTables) {
        const FreeTableDef& d = t.def;
        const FreeTableDef def;  // the defaults are not written
        json j = {{"id", t.id}, {"cells", d.cells}};
        if (!d.caption.empty()) j["caption"] = d.caption;
        if (d.headerRows != def.headerRows) j["headerRows"] = d.headerRows;
        if (!d.columnWidths.empty()) j["columnWidths"] = d.columnWidths;
        if (!d.rowHeights.empty()) j["rowHeights"] = d.rowHeights;
        if (d.rowHeight != def.rowHeight) j["rowHeight"] = d.rowHeight;
        if (!d.merges.empty()) {
            json ms = json::array();
            for (const CellMerge& m : d.merges) ms.push_back({{"row", m.row}, {"col", m.col}, {"rows", m.rows}, {"cols", m.cols}});
            j["merges"] = std::move(ms);
        }
        if (!d.align.empty()) {
            json as = json::array();
            for (HAlign a : d.align) as.push_back(enumName(a, kAligns));
            j["align"] = std::move(as);
        }
        if (d.textHeight != def.textHeight) j["textHeight"] = d.textHeight;
        if (d.placement != def.placement) {
            j["placement"] = enumName(d.placement, kPlacements);
            j["at"] = pt(d.at);
        }
        if (d.overflow != def.overflow) j["overflow"] = enumName(d.overflow, kOverflows);
        if (!d.layer.empty()) j["layer"] = d.layer;
        list.push_back(std::move(j));
    }
    js["freeTables"] = std::move(list);
}

std::vector<double> numbers(const json& j, const char* name) {
    std::vector<double> out;
    if (!j.contains(name)) return out;
    if (!j.at(name).is_array()) fail(std::string("'") + name + "' must be an array");
    for (const json& v : j.at(name)) {
        if (!v.is_number()) fail(std::string("'") + name + "' must hold numbers");
        out.push_back(v.get<double>());
    }
    return out;
}

void fromJson(const json& js, SheetDef& s, int version) {
    if (!js.contains("freeTables")) return;
    if (version < kFmtFreeTables) fail("free tables need format version " + std::to_string(kFmtFreeTables));
    if (!js.at("freeTables").is_array()) fail("freeTables must be an array");
    for (const json& j : js.at("freeTables")) {
        FreeTableItem t;
        t.id = str(j, "id");
        FreeTableDef& d = t.def;
        if (!field(j, "cells").is_array()) fail("the cells of a table must be an array of rows");
        for (const json& row : j.at("cells")) {
            if (!row.is_array()) fail("the cells of a table must be an array of rows");
            std::vector<std::string> r;
            for (const json& cell : row) {
                if (!cell.is_string()) fail("a cell of a table must be a string");
                r.push_back(cell.get<std::string>());
            }
            d.cells.push_back(std::move(r));
        }
        d.caption = str(j, "caption");
        d.headerRows = integer(j, "headerRows", d.headerRows);
        d.columnWidths = numbers(j, "columnWidths");
        d.rowHeights = numbers(j, "rowHeights");
        d.rowHeight = num(j, "rowHeight", d.rowHeight);
        if (j.contains("merges")) {
            if (!j.at("merges").is_array()) fail("'merges' must be an array");
            for (const json& m : j.at("merges"))
                d.merges.push_back({integer(m, "row", 0), integer(m, "col", 0), integer(m, "rows", 1), integer(m, "cols", 1)});
        }
        if (j.contains("align")) {
            if (!j.at("align").is_array()) fail("'align' must be an array");
            for (const json& a : j.at("align")) d.align.push_back(enumValue(a, kAligns, "table alignment"));
        }
        d.textHeight = num(j, "textHeight", d.textHeight);
        if (j.contains("placement")) d.placement = enumValue(j.at("placement"), kPlacements, "table placement");
        if (d.placement == TablePlacement::At) d.at = ptFrom(field(j, "at"));
        if (j.contains("overflow")) d.overflow = enumValue(j.at("overflow"), kOverflows, "table overflow");
        d.layer = str(j, "layer");
        s.freeTables.push_back(std::move(t));
    }
}

Status validate(const SheetDef& s, ValidateEnv& env) {
    for (const FreeTableItem& t : s.freeTables) {
        if (t.id.empty() || !env.annotationIds.insert(t.id).second)
            return invalid("drawing: empty or duplicate annotation id '" + t.id + "'");
        if (auto st = annotations::checkFreeTable(t.def); !st) return invalid("drawing: '" + t.id + "': " + st.error().message);
        if (!layerNameOk(t.def.layer))
            return invalid("drawing: '" + t.id + "': the layer name must be ASCII letters, digits, '_' or '-' (31 characters at most)");
        if (t.def.placement == TablePlacement::At) {
            const auto sheet = gostSheet(s.format.base, s.format.multiplier, s.format.orientation);
            if (!sheet) continue;  // the format of the sheet is reported by the sheet checks
            if (t.def.at.x < 0 || t.def.at.y < 0 || t.def.at.x > sheet.value().widthMm || t.def.at.y > sheet.value().heightMm)
                return invalid("drawing: '" + t.id + "': the point of the table is outside the sheet");
        }
    }
    return okStatus();
}

Status resolve(UpdateCtx& u, SheetCtx& c) {
    for (const FreeTableItem& item : c.sd.freeTables) {
        auto table = placeFreeTable(u, c, item.id, item.def, item.def.headerRows, false);
        if (!table) return table.error();
        c.cs.freeTables.push_back(std::move(table).value());
    }
    return std::monostate{};
}

Status render(RenderEnv& e) {
    for (const ComputedFreeTable& t : e.cs.carriedTables)
        if (auto st = renderFreeTable(e, t); !st) return st;
    for (const ComputedFreeTable& t : e.cs.freeTables)
        if (auto st = renderFreeTable(e, t); !st) return st;
    return std::monostate{};
}

void collectIds(const SheetDef& s, std::vector<std::string>& ids) {
    for (const auto& item : s.freeTables) ids.push_back(item.id);
}

// A table is not bound to a view: removing views leaves it.
std::size_t eraseByView(SheetDef&, const std::set<std::string>&) { return 0; }

std::size_t eraseById(SheetDef& s, const std::string& id) {
    return std::erase_if(s.freeTables, [&](const auto& item) { return item.id == id; });
}

}  // namespace

extern const SheetItemKind freeTablesKind;
const SheetItemKind freeTablesKind = {
    "freeTables", toJson, fromJson, validate,
    ResolveStage::Tables, 4, resolve,
    RenderSlot::Tables, 5, render,
    collectIds,
    eraseByView,
    eraseById};

}  // namespace bendcore::drawing_v2::document::items
