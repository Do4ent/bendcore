// Drawing WebAssembly module: free tables (format kFmtFreeTables; docs/drawing/SHEET_TABLES.md).

#include "drawing_internal.hpp"

namespace dw {

namespace {

const Table<an::TablePlacement> kPlacements = {{an::TablePlacement::Corner, "corner"}, {an::TablePlacement::At, "at"}};
const Table<an::TableOverflow> kOverflows = {
    {an::TableOverflow::None, "none"}, {an::TableOverflow::Columns, "columns"}, {an::TableOverflow::Sheets, "sheets"}};
const Table<dv::HAlign> kAligns = {{dv::HAlign::Left, "left"}, {dv::HAlign::Center, "center"}, {dv::HAlign::Right, "right"}};

int intFrom(const json& v, const char* what) {
    if (!v.is_number()) throw InputError(std::string("'") + what + "' must be a number");
    const double d = v.get<double>();
    if (!(d >= 0.0 && d <= 100000.0) || d != std::floor(d)) throw InputError(std::string("'") + what + "' must be a non-negative integer");
    return int(d);
}

std::vector<double> numbersFrom(const json& j, const char* what) {
    if (j.is_null()) return {};
    if (!j.is_array()) throw InputError(std::string("'") + what + "' must be an array of numbers");
    std::vector<double> out;
    for (const json& v : j) {
        if (!v.is_number()) throw InputError(std::string("'") + what + "' must be an array of numbers");
        out.push_back(v.get<double>());
    }
    return out;
}

an::CellMerge areaFrom(const json& j) {
    return {intFrom(need(j, "row"), "row"), intFrom(need(j, "col"), "col"), j.contains("rows") ? intFrom(j.at("rows"), "rows") : 1,
            j.contains("cols") ? intFrom(j.at("cols"), "cols") : 1};
}

// The fields of a table from the arguments; absent fields stay. Returns true when shorter CSV rows were padded.
bool applyTable(an::FreeTableDef& d, const json& j) {
    bool padded = false;
    if (j.contains("cells") && j.contains("csv")) throw InputError("give the cells or the CSV text, not both");
    const bool newGrid = j.contains("cells") || j.contains("csv");
    if (j.contains("cells")) {
        const json& cells = j.at("cells");
        if (!cells.is_array()) throw InputError("'cells' must be an array of rows of strings");
        d.cells.clear();
        for (const json& row : cells) {
            if (!row.is_array()) throw InputError("'cells' must be an array of rows of strings");
            std::vector<std::string> r;
            for (const json& c : row) {
                if (!c.is_string()) throw InputError("'cells' must be an array of rows of strings");
                r.push_back(c.get<std::string>());
            }
            d.cells.push_back(std::move(r));
        }
    }
    if (j.contains("csv")) {
        const std::string delimiter = strOr(j, "delimiter");
        if (delimiter.size() > 1) throw InputError("the CSV delimiter is one character");
        const an::CsvGrid grid = take(an::parseCsv(strOr(j, "csv"), delimiter.empty() ? 0 : delimiter[0]));
        d.cells = grid.cells;
        padded = grid.padded;
    }
    if (newGrid) {
        // Sizes, alignment and merged areas belong to the grid they were made for.
        if (int(d.columnWidths.size()) != d.columnCount()) d.columnWidths.clear();
        if (int(d.align.size()) != d.columnCount()) d.align.clear();
        if (int(d.rowHeights.size()) != d.rowCount()) d.rowHeights.clear();
        d.merges.clear();
        d.headerRows = std::min(d.headerRows, d.rowCount());
    }
    if (j.contains("caption")) d.caption = strOr(j, "caption");
    if (j.contains("headerRows")) d.headerRows = intFrom(j.at("headerRows"), "headerRows");
    if (j.contains("columnWidths")) d.columnWidths = numbersFrom(j.at("columnWidths"), "columnWidths");
    if (j.contains("rowHeights")) d.rowHeights = numbersFrom(j.at("rowHeights"), "rowHeights");
    if (j.contains("rowHeight")) d.rowHeight = numOr(j, "rowHeight", d.rowHeight);
    if (j.contains("textHeight")) d.textHeight = numOr(j, "textHeight", d.textHeight);
    if (j.contains("merges")) {
        if (!j.at("merges").is_array()) throw InputError("'merges' must be an array");
        d.merges.clear();
        for (const json& m : j.at("merges")) d.merges.push_back(areaFrom(m));
    }
    if (j.contains("align")) {
        d.align.clear();
        if (!j.at("align").is_null()) {
            if (!j.at("align").is_array()) throw InputError("'align' must be an array");
            for (const json& a : j.at("align")) d.align.push_back(enumFrom(a, kAligns, "table alignment"));
        }
    }
    if (j.contains("placement")) d.placement = enumFrom(j.at("placement"), kPlacements, "table placement");
    if (j.contains("at")) d.at = point2From(j.at("at"), "at");
    if (j.contains("overflow")) d.overflow = enumFrom(j.at("overflow"), kOverflows, "table overflow");
    applyLayer(d.layer, j);
    return padded;
}

dd::FreeTableItem& tableOf(Session& s, const std::string& sheetId, const std::string& id) {
    for (dd::FreeTableItem& t : sheetOf(s, sheetId).freeTables)
        if (t.id == id) return t;
    throw InputError("unknown table '" + id + "'");
}

// One edit of one table as a transaction.
template <typename Edit>
std::string editTable(std::uint32_t handle, const std::string& sheetId, const std::string& id, const char* label, Edit&& edit) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        return transaction(s, label, [&]() -> json {
            edit(tableOf(s, sheetId, id).def);
            return nullptr;
        });
    });
}

void check(const bendcore::drawing_v2::Status& st) {
    if (!st) raise(st.error());
}

}  // namespace

// Adds a free table: {id?, caption?, cells? | csv?, delimiter?, headerRows?, columnWidths?, rowHeights?, rowHeight?, textHeight?,
// merges?, align?, placement?: corner | at, at?, overflow?: none | columns | sheets, layer?}. Returns {id, csvPadded?}.
std::string addFreeTable(std::uint32_t handle, std::string sheetId, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "table");
        return transaction(s, "addFreeTable", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            dd::FreeTableItem item;
            item.id = strOr(j, "id");
            if (item.id.empty()) item.id = freshId(s.doc, "TB");
            const bool padded = applyTable(item.def, j);
            json result = {{"id", item.id}};
            if (padded) result["csvPadded"] = true;
            sd.freeTables.push_back(std::move(item));
            return result;
        });
    });
}

std::string setFreeTable(std::uint32_t handle, std::string sheetId, std::string id, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "table");
        return transaction(s, "setFreeTable", [&]() -> json {
            const bool padded = applyTable(tableOf(s, sheetId, id).def, j);
            return padded ? json{{"csvPadded", true}} : json(nullptr);
        });
    });
}

std::string setFreeTableCell(std::uint32_t handle, std::string sheetId, std::string id, int row, int col, std::string text) {
    return editTable(handle, sheetId, id, "setFreeTableCell", [&](an::FreeTableDef& d) {
        if (row < 0 || row >= d.rowCount() || col < 0 || col >= d.columnCount()) throw InputError("the cell is outside the table");
        d.cells[std::size_t(row)][std::size_t(col)] = text;
    });
}

std::string mergeFreeTableCells(std::uint32_t handle, std::string sheetId, std::string id, std::string text) {
    return editTable(handle, sheetId, id, "mergeFreeTableCells",
                     [&](an::FreeTableDef& d) { check(an::mergeTableCells(d, areaFrom(parseArg(text, "cell area")))); });
}

std::string unmergeFreeTableCells(std::uint32_t handle, std::string sheetId, std::string id, int row, int col) {
    return editTable(handle, sheetId, id, "unmergeFreeTableCells",
                     [&](an::FreeTableDef& d) { check(an::unmergeTableCells(d, row, col)); });
}

std::string insertFreeTableRows(std::uint32_t handle, std::string sheetId, std::string id, int at, int count) {
    return editTable(handle, sheetId, id, "insertFreeTableRows",
                     [&](an::FreeTableDef& d) { check(an::insertTableRows(d, at, count)); });
}

std::string insertFreeTableColumns(std::uint32_t handle, std::string sheetId, std::string id, int at, int count) {
    return editTable(handle, sheetId, id, "insertFreeTableColumns",
                     [&](an::FreeTableDef& d) { check(an::insertTableColumns(d, at, count)); });
}

std::string removeFreeTableRows(std::uint32_t handle, std::string sheetId, std::string id, int at, int count) {
    return editTable(handle, sheetId, id, "removeFreeTableRows",
                     [&](an::FreeTableDef& d) { check(an::removeTableRows(d, at, count)); });
}

std::string removeFreeTableColumns(std::uint32_t handle, std::string sheetId, std::string id, int at, int count) {
    return editTable(handle, sheetId, id, "removeFreeTableColumns",
                     [&](an::FreeTableDef& d) { check(an::removeTableColumns(d, at, count)); });
}

// The tables of a sheet for describe(): the definition and where the parts are (also on later sheets).
json freeTablesJson(const Session& s, const dd::SheetDef& sd) {
    json out = json::array();
    const auto& computed = s.doc.computedSheets();
    for (std::size_t i = 0; i < sd.freeTables.size(); ++i) {
        const dd::FreeTableItem& t = sd.freeTables[i];
        const an::FreeTableDef& d = t.def;
        json jm = json::array(), ja = json::array(), chunks = json::array();
        for (const an::CellMerge& m : d.merges) jm.push_back({{"row", m.row}, {"col", m.col}, {"rows", m.rows}, {"cols", m.cols}});
        for (dv::HAlign a : d.align) ja.push_back(enumName(a, kAligns));
        json jt = {{"id", t.id},           {"caption", d.caption},       {"cells", d.cells},
                   {"headerRows", d.headerRows}, {"columnWidths", d.columnWidths}, {"rowHeights", d.rowHeights},
                   {"rowHeight", d.rowHeight},   {"textHeight", d.textHeight},     {"merges", jm},
                   {"align", ja},              {"placement", enumName(d.placement, kPlacements)}, {"at", pointJson(d.at)},
                   {"overflow", enumName(d.overflow, kOverflows)}, {"layer", d.layer}, {"state", nullptr}};
        for (const dd::ComputedSheet& cs : computed) {
            auto add = [&](const dd::ComputedFreeTable& ct) {
                if (ct.id != t.id) return;
                for (const dd::TablePart& p : ct.parts)
                    chunks.push_back({{"sheet", cs.id},
                                      {"column", p.column},
                                      {"firstRow", p.firstRow},
                                      {"lastRow", p.lastRow},
                                      {"box", json::array({p.topLeft.x, p.topLeft.y - p.height, p.topLeft.x + ct.layout.width(), p.topLeft.y})}});
            };
            if (cs.id == sd.id) {
                for (const dd::ComputedFreeTable& ct : cs.freeTables) {
                    if (ct.id != t.id) continue;
                    jt["state"] = "ok";
                    jt["width"] = ct.layout.width();
                    jt["columnSizes"] = ct.layout.widths;
                    jt["rowSizes"] = ct.layout.rowHeights;
                    add(ct);
                }
            }
            for (const dd::ComputedFreeTable& ct : cs.carriedTables) add(ct);
        }
        jt["chunks"] = std::move(chunks);
        out.push_back(std::move(jt));
    }
    return out;
}

void register_free_tables() {
    emscripten::function("addFreeTable", &addFreeTable);
    emscripten::function("setFreeTable", &setFreeTable);
    emscripten::function("setFreeTableCell", &setFreeTableCell);
    emscripten::function("mergeFreeTableCells", &mergeFreeTableCells);
    emscripten::function("unmergeFreeTableCells", &unmergeFreeTableCells);
    emscripten::function("insertFreeTableRows", &insertFreeTableRows);
    emscripten::function("insertFreeTableColumns", &insertFreeTableColumns);
    emscripten::function("removeFreeTableRows", &removeFreeTableRows);
    emscripten::function("removeFreeTableColumns", &removeFreeTableColumns);
}

}  // namespace dw
