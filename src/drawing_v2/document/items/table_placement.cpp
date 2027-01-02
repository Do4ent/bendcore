// Columns and sheets of the tables of the top right corner (docs/drawing/SHEET_TABLES.md, "Transfer").

#include "table_placement.hpp"

#include <bendcore/drawing_v2/gears.hpp>

#include <functional>
#include <numeric>

namespace bendcore::drawing_v2::document::items {

using annotations::FreeTableDef;
using annotations::FreeTableLayout;
using annotations::TableChunk;
using annotations::TableSpec;

namespace {

constexpr double kGap = 3.0;             // between tables and between columns, mm
constexpr double kGearRow = 8.0;         // row of the gear table (addGearTable)
constexpr double kGearWidth = 110.0;     // width of the gear table (addGearTable)
constexpr double kRemainderRoom = 25.0;  // the room the corner roughness sign takes (computeRegions)

// What a column engine needs to know about one table.
struct FlowTable {
    int rows = 0;                // data rows: [firstRow, rows)
    double width = 0.0;
    std::string caption;         // own caption
    bool russian = true;
    // Largest part from row that fits in room (with a caption of the given presence): last row and height.
    std::function<bool(int row, double room, bool caption, int& last, double& height)> fit;
};

struct Flow {
    std::vector<TablePart> parts;
    int nextRow = 0;
    bool complete = false;
    bool tooTall = false;  // an empty column takes nothing: a row or a merged area is taller than the column
};

struct Geometry {
    Rect2 frame;
    double capacity = 0.0;
    double column0Reserve = 0.0;
};

Geometry geometryOf(const UpdateCtx& u, const SheetCtx& c) {
    const FrameAndTitle f = computeFrameAndTitleTop(c.cs.sheet, c.sd, u.settings, u.style, c.groupTableRoom);
    return {f.frame, tableColumnCapacity(f, u.settings), c.sd.roughnessRemainder && !c.sd.gearTable ? kRemainderRoom : 0.0};
}

double columnRight(double frameX1, const std::vector<double>& widths, std::size_t column) {
    double x = frameX1;
    for (std::size_t j = 0; j < column && j < widths.size(); ++j) x -= widths[j] + kGap;
    return x;
}

Flow flow(const Geometry& g, TableColumns& cols, const FlowTable& t, int startRow, bool continued) {
    Flow out;
    int row = startRow;
    for (std::size_t k = cols.used.size() - 1;;) {
        if (k >= 1) {
            const double have = k < cols.width.size() ? cols.width[k] : 0.0;
            if (columnRight(g.frame.x1, cols.width, k) - std::max(have, t.width) < g.frame.x0 + kMinViewsWidth - 1e-9) break;
        }
        if (k == cols.used.size()) {
            cols.used.push_back(0.0);
            cols.width.push_back(0.0);
        }
        const double room = g.capacity - cols.used[k] - (k == 0 ? g.column0Reserve : 0.0);
        const std::string caption = continued ? annotations::continuedCaption(t.caption, t.russian) : t.caption;
        int last = row - 1;
        double height = 0.0;
        if (t.fit(row, room, !caption.empty(), last, height)) {
            out.parts.push_back({int(k), row, last, cols.used[k], height, caption});
            cols.used[k] += height + kGap;
            cols.width[k] = std::max(cols.width[k], t.width);
            row = last + 1;
            continued = true;
            if (row >= t.rows) {
                out.complete = true;
                break;
            }
        } else if (k >= 1 && cols.used[k] <= 0.0) {
            out.tooTall = true;
            break;
        }
        ++k;
    }
    out.nextRow = row;
    return out;
}

// Columns left unused at the end of a failed attempt are dropped, so that they do not look occupied.
void trim(TableColumns& cols) {
    while (cols.used.size() > 1 && cols.used.back() <= 0.0) {
        cols.used.pop_back();
        cols.width.pop_back();
    }
}

bool russianSheet(const SheetDef& sd) { return sd.title.language.empty() || sd.title.language.compare(0, 2, "ru") == 0; }

double columnZeroHeight(const std::vector<TablePart>& parts) {
    double h = 0.0;
    for (const TablePart& p : parts)
        if (p.column == 0) h += p.height + kGap;
    return h;
}

FlowTable freeFlow(const FreeTableDef& def, const FreeTableLayout& lay, bool russian) {
    FlowTable t;
    t.rows = def.rowCount();
    t.width = lay.width();
    t.caption = def.caption;
    t.russian = russian;
    t.fit = [&def, &lay](int row, double room, bool caption, int& last, double& height) {
        const annotations::TableFit f = annotations::fitTableChunk(def, lay, row, room, caption);
        if (!f.fits) return false;
        last = f.chunk.lastRow;
        height = annotations::freeTableChunkHeight(def, lay, f.chunk, caption);
        return true;
    };
    return t;
}

}  // namespace

double tablesBandHeight(const TableColumns& columns) {
    if (columns.used.size() < 2) return 0.0;
    return *std::max_element(columns.used.begin(), columns.used.end());
}

Status beginTableColumns(UpdateCtx& u, SheetCtx& c) {
    const SheetDef& sd = c.sd;
    if (sd.gearTable && sd.gearTable->gear < u.model.gears.size()) {
        auto rows = annotations::gearTableRows(u.model.gears[sd.gearTable->gear].gear, *sd.gearTable);
        if (rows) {
            c.tableColumns.used[0] = kGearRow * double(rows.value().size()) + kGap;
            c.tableColumns.width[0] = kGearWidth;
        }
    }
    const auto it = u.tableCarry.find(c.si);
    if (it == u.tableCarry.end()) return okStatus();
    for (const TableCarry& carry : it->second) {
        auto table = placeFreeTable(u, c, carry.id, carry.def, carry.nextRow, carry.continued);
        if (!table) return table.error();
        c.cs.carriedTableHeight += columnZeroHeight(table.value().parts);
        table.value().carried = true;
        c.cs.carriedTables.push_back(std::move(table).value());
    }
    return okStatus();
}

void placeStackTable(UpdateCtx& u, SheetCtx& c, const std::string& key, const TableSpec& spec) {
    const Geometry g = geometryOf(u, c);
    const double height = annotations::tableHeight(spec);
    const std::vector<double> widths = annotations::tableColumnWidths(spec, u.style.font);
    const double width = std::accumulate(widths.begin(), widths.end(), 0.0);
    // The table keeps its old place unless that place would end in an error: below the frame, or no room left
    // for the views.
    bool secondary = false, anyGroup = false;
    for (const ViewDef& v : c.sd.views) anyGroup = anyGroup || isGroupView(v);
    for (const ViewDef& v : c.sd.views) secondary = secondary || (!isGroupView(v) && !isOverlay(v) && anyGroup);
    auto viewsFit = [&](double tables) {
        return computeRegions(c.cs.sheet, c.sd, u.settings, secondary, u.style, c.groupTableRoom, tables).group.valid();
    };
    const bool tooLow = c.tableColumns.used[0] + height > g.frame.y1 - g.frame.y0 + 1e-9;
    const bool noViews = viewsFit(c.tablesHeight) && !viewsFit(c.tablesHeight + height + kGap);
    if (tooLow || noViews) {
        FlowTable t;
        t.rows = int(spec.rows.size());
        t.width = width;
        t.caption = spec.caption;
        t.russian = russianSheet(c.sd);
        t.fit = [&spec](int row, double room, bool caption, int& last, double& h) {
            const double base = spec.rowHeight + (caption ? annotations::kTableCaptionRoom : 0.0);
            const int data = int(spec.rows.size()) - row;
            const int n = std::min(data, int(std::floor((room - base) / spec.rowHeight + 1e-9)));
            if (base > room + 1e-9 || (data > 0 && n < 1)) return false;
            last = row + std::max(n, 0) - 1;
            h = base + spec.rowHeight * double(std::max(n, 0));
            return true;
        };
        TableColumns columns = c.tableColumns;
        Flow f = flow(g, columns, t, 0, false);
        if (f.complete) {
            c.tableColumns = std::move(columns);
            c.tablesHeight += columnZeroHeight(f.parts);
            c.cs.tableFlows[key] = std::move(f.parts);
            return;
        }
        // No columns to split into: the old path reports the error.
    }
    c.tableColumns.used[0] += height + kGap;
    c.tableColumns.width[0] = std::max(c.tableColumns.width[0], width);
    c.tablesHeight += height + kGap;
}

Result<ComputedFreeTable> placeFreeTable(UpdateCtx& u, SheetCtx& c, const std::string& id, const FreeTableDef& raw,
                                         int startRow, bool continued) {
    const std::string tag = "sheet '" + c.sd.id + "', table '" + id + "': ";
    auto failed = [&](const Error& e) { return Error{e.code, tag + e.message}; };
    const TitleValues tv = u.titleValues(c.sd);
    const std::map<std::string, std::string> values{
        {"designation", tv.designation}, {"name", tv.name},           {"material", tv.material},
        {"mass", tv.mass},               {"organization", tv.organization}, {"developer", tv.developer},
        {"sheet", std::to_string(c.si + 1)}, {"sheets", std::to_string(u.sheetCount)}};
    std::vector<std::string> unknown;
    auto def = annotations::substituteProperties(raw, values, unknown);
    if (!def) return failed(def.error());
    for (const std::string& name : unknown)
        u.report.warnings.push_back("sheet '" + c.sd.id + "', table '" + id + "': unknown property '" + name + "'");
    auto lay = annotations::freeTableLayout(def.value(), u.style.font);
    if (!lay) return failed(lay.error());

    ComputedFreeTable out{id, std::move(def).value(), std::move(lay).value(), {}, false};
    const FreeTableDef& d = out.def;
    const Geometry g = geometryOf(u, c);
    const TableChunk whole{std::max(startRow, d.headerRows), d.rowCount() - 1};
    const double width = out.layout.width();
    const bool ownCaption = !d.caption.empty();
    const double wholeHeight = annotations::freeTableChunkHeight(d, out.layout, whole, ownCaption);
    const std::string outside = "sheet '" + c.sd.id + "': table '" + id + "' does not fit the frame";

    if (d.placement == annotations::TablePlacement::At) {
        if (d.at.x < g.frame.x0 - 1e-9 || d.at.x + width > g.frame.x1 + 1e-9 || d.at.y > g.frame.y1 + 1e-9 ||
            d.at.y - wholeHeight < g.frame.y0 - 1e-9)
            u.report.warnings.push_back(outside);
        out.parts.push_back({-1, whole.firstRow, whole.lastRow, 0.0, wholeHeight, d.caption});
        return out;
    }
    TableColumns& cols = c.tableColumns;
    if (d.overflow == annotations::TableOverflow::None) {
        const double room = g.capacity - cols.used[0] - g.column0Reserve;
        if (wholeHeight > room + 1e-9 || width > g.frame.x1 - g.frame.x0 + 1e-9) u.report.warnings.push_back(outside);
        out.parts.push_back({0, whole.firstRow, whole.lastRow, cols.used[0], wholeHeight, d.caption});
        // Only the room that is left is reserved: a table that does not fit is a warning, not an error of the views.
        c.tablesHeight += std::max(0.0, std::min(wholeHeight + kGap, room));
        cols.used[0] += wholeHeight + kGap;
        cols.width[0] = std::max(cols.width[0], width);
        return out;
    }

    const bool russian = russianSheet(c.sd);
    const FlowTable t = freeFlow(d, out.layout, russian);
    Flow f = flow(g, cols, t, std::max(startRow, d.headerRows), continued);
    trim(cols);
    if (f.tooTall) return failed(Error{ErrorCode::InvalidInput, "table: a row or a merged cell is taller than the column"});
    c.tablesHeight += columnZeroHeight(f.parts);
    out.parts = f.parts;
    if (f.complete) return out;
    if (d.overflow == annotations::TableOverflow::Columns) {
        u.report.warnings.push_back("sheet '" + c.sd.id + "': table '" + id + "' does not fit the columns, rows not drawn: " +
                                    std::to_string(d.rowCount() - f.nextRow));
        return out;
    }
    const bool next = continued || !f.parts.empty();
    if (c.si + 1 < std::size_t(u.sheetCount)) {
        u.tableCarry[c.si + 1].push_back({id, raw, f.nextRow, next});
        return out;
    }
    // The sheets to add: fill empty sheets of the same size as this one until the rows are used up.
    int sheets = 0;
    for (int row = f.nextRow; row < d.rowCount() && sheets < 1000;) {
        TableColumns empty;
        const Flow more = flow(g, empty, t, row, true);
        ++sheets;
        if (more.nextRow == row) break;
        row = more.nextRow;
    }
    u.report.tableSheetsNeeded = std::max(u.report.tableSheetsNeeded, sheets);
    u.report.warnings.push_back("sheet '" + c.sd.id + "': table '" + id + "' needs more sheets: " + std::to_string(sheets));
    return out;
}

void locateFreeTables(UpdateCtx& u, SheetCtx& c) {
    const Geometry g = geometryOf(u, c);
    auto locate = [&](ComputedFreeTable& t) {
        const double width = t.layout.width();
        for (TablePart& p : t.parts) {
            p.topLeft = t.def.at;
            if (p.column >= 0)
                p.topLeft = {columnRight(g.frame.x1, c.tableColumns.width, std::size_t(p.column)) - width, g.frame.y1 - p.offset};
        }
    };
    for (ComputedFreeTable& t : c.cs.carriedTables) locate(t);
    for (ComputedFreeTable& t : c.cs.freeTables) locate(t);
}

Status renderStackTable(RenderEnv& e, const std::string& key, const TableSpec& spec) {
    const auto it = e.cs.tableFlows.find(key);
    if (it == e.cs.tableFlows.end()) {
        auto table = annotations::addTable(e.d, e.layout.frame, e.tableTop, spec, e.metrics);
        if (!table) return table.error();
        e.cornerFrame.x1 = std::min(e.cornerFrame.x1, table.value().box.x0);
        e.tableTop = table.value().box.y0 - kGap;
        return okStatus();
    }
    for (const TablePart& p : it->second) {
        TableSpec part = spec;
        part.caption = p.caption;
        part.rows.assign(spec.rows.begin() + p.firstRow, spec.rows.begin() + p.lastRow + 1);
        part.groupStarts.clear();
        for (std::size_t g : spec.groupStarts)
            if (g > std::size_t(p.firstRow) && g <= std::size_t(p.lastRow)) part.groupStarts.push_back(g - std::size_t(p.firstRow));
        Rect frame = e.layout.frame;
        frame.x1 = columnRight(e.layout.frame.x1, e.cs.tableColumnWidths, std::size_t(p.column));
        auto table = annotations::addTable(e.d, frame, e.layout.frame.y1 - p.offset, part, e.metrics);
        if (!table) return table.error();
        e.cornerFrame.x1 = std::min(e.cornerFrame.x1, table.value().box.x0);
        if (p.column == 0) e.tableTop = std::min(e.tableTop, table.value().box.y0 - kGap);
    }
    return okStatus();
}

Status renderFreeTable(RenderEnv& e, const ComputedFreeTable& t) {
    for (const TablePart& p : t.parts) {
        auto box = annotations::addFreeTable(e.d, p.topLeft, t.def, t.layout, {p.firstRow, p.lastRow}, p.caption);
        if (!box) return Error{box.error().code, "sheet '" + e.cs.id + "', table '" + t.id + "': " + box.error().message};
        if (p.column < 0) continue;
        e.cornerFrame.x1 = std::min(e.cornerFrame.x1, box.value().box.x0);
        if (p.column == 0 && !t.carried) e.tableTop = std::min(e.tableTop, box.value().box.y0 - kGap);
    }
    return okStatus();
}

}  // namespace bendcore::drawing_v2::document::items
