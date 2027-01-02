#pragma once

// Free table of a drawing sheet (W2-6, docs/drawing/SHEET_TABLES.md): arbitrary content, merged cells,
// column widths, word wrap, transfer to further columns and sheets, and CSV input. Pure functions: nothing
// here knows about the document or the sheet.

#include <bendcore/drawing_v2/model.hpp>
#include <bendcore/drawing_v2/sheet_tables.hpp>
#include <bendcore/drawing_v2/text_font.hpp>

#include <map>
#include <string>
#include <vector>

namespace bendcore::drawing_v2::annotations {

enum class TablePlacement { Corner, At };
enum class TableOverflow { None, Columns, Sheets };

struct CellMerge {
    int row = 0;
    int col = 0;
    int rows = 1;
    int cols = 1;
    bool operator==(const CellMerge&) const = default;
};

struct FreeTableDef {
    std::string caption;                          // above the table; empty: none
    std::vector<std::vector<std::string>> cells;  // UTF-8; all rows have the same length
    int headerRows = 1;                           // rows repeated in every transferred part
    std::vector<double> columnWidths;             // mm of the sheet; empty or one per column, 0: by content
    std::vector<double> rowHeights;               // mm; empty or one per row, 0: rowHeight
    double rowHeight = 7.0;
    std::vector<CellMerge> merges;                // the text belongs to the top left cell
    std::vector<HAlign> align;                    // data rows; empty or one per column (header: centre)
    double textHeight = 3.5;                      // GOST 2.304
    TablePlacement placement = TablePlacement::Corner;
    Point2 at{0.0, 0.0};                          // top left corner of the block for placement At
    TableOverflow overflow = TableOverflow::None;
    std::string layer;                            // empty: VISIBLE / THIN / SYMBOLS

    int rowCount() const { return int(cells.size()); }
    int columnCount() const { return cells.empty() ? 0 : int(cells.front().size()); }
};

// Structural checks (no font, no sheet): grid, header rows, sizes, merges.
Status checkFreeTable(const FreeTableDef& def);

struct FreeTableLayout {
    std::vector<double> widths;      // per column, mm
    std::vector<double> rowHeights;  // per row, mm
    // Wrapped text lines of the cells that own text (row major, one entry per cell; empty for covered cells).
    std::vector<std::vector<std::string>> lines;
    double width() const;
};

// Measures the table: automatic widths, word wrap, row heights. Errors: InvalidInput - a check of
// checkFreeTable, a character outside the font, a word that does not fit a column.
Result<FreeTableLayout> freeTableLayout(const FreeTableDef& def, const TextMetrics* font = nullptr);

// A part of a table: the header rows and the rows [firstRow, lastRow] (indexes in cells, not before headerRows).
// lastRow == firstRow - 1: a table without data rows.
struct TableChunk {
    int firstRow = 0;
    int lastRow = -1;
    bool operator==(const TableChunk&) const = default;
};

// The whole table as one part.
TableChunk wholeChunk(const FreeTableDef& def);

// Room above the grid taken by the caption, mm (the same as addTable).
inline constexpr double kTableCaptionRoom = 8.0;

// Height of a part: header rows, its data rows and the caption if there is one, mm.
double freeTableChunkHeight(const FreeTableDef& def, const FreeTableLayout& lay, const TableChunk& chunk, bool caption);

struct FreeTableBox {
    Rect box;                         // the grid without the caption
    double captionY = 0.0;            // baseline of the caption (0: none)
    std::vector<double> columnEdges;  // columns + 1
    std::vector<double> rowEdges;     // from the top down
};

// Draws a part of the table; topLeft is the top left corner of the block (the caption is inside it).
// Borders between two cells of one merged area are not drawn.
Result<FreeTableBox> addFreeTable(Drawing& drawing, Point2 topLeft, const FreeTableDef& def, const FreeTableLayout& lay,
                                  const TableChunk& chunk, const std::string& caption);

// CSV text (UTF-8). delimiter 0: the first of ';', TAB, ',' found outside quotes in the first record.
struct CsvGrid {
    std::vector<std::vector<std::string>> cells;  // rectangular
    char delimiter = ';';
    bool padded = false;  // shorter rows were filled with empty cells
};
Result<CsvGrid> parseCsv(std::string_view text, char delimiter = 0);

// --- editing of the grid (free_table.cpp) ---

// Inserts count empty rows (columns) before the index at (0 ... size). Merged areas move or grow; a row inserted in
// the header is a header row. Errors: InvalidInput - the index or the count is out of range.
Status insertTableRows(FreeTableDef& def, int at, int count);
Status insertTableColumns(FreeTableDef& def, int at, int count);
// Removes the rows (columns) [at, at + count); at least one row (column) remains. Merged areas shrink or vanish.
Status removeTableRows(FreeTableDef& def, int at, int count);
Status removeTableColumns(FreeTableDef& def, int at, int count);
// Joins the area into one cell; the texts of its cells are gathered in the top left one. Areas inside it are
// replaced. Errors: InvalidInput - outside the table, one cell, or it cuts another merged area or the header.
Status mergeTableCells(FreeTableDef& def, const CellMerge& area);
// Splits the merged area that holds the cell. Errors: InvalidInput - the cell is not in a merged area.
Status unmergeTableCells(FreeTableDef& def, int row, int col);

// --- transfer (table_flow.cpp) ---

// The largest part that starts at firstRow (a data row) and fits in height mm (header rows and, with caption, the
// caption room included). Merged areas are not cut. lastRow == firstRow - 1: nothing fits (or, for a table
// without data rows, only the header, if it fits: then fits is true).
struct TableFit {
    TableChunk chunk;
    bool fits = false;
};
TableFit fitTableChunk(const FreeTableDef& def, const FreeTableLayout& lay, int firstRow, double height, bool caption);

// Splits the data rows from firstRow into parts of at most height mm. The part that starts the table carries its
// own caption (if any), every other one the caption of a transferred part. Errors: InvalidInput - an area (with
// the header) taller than a column.
Result<std::vector<TableChunk>> splitRows(const FreeTableDef& def, const FreeTableLayout& lay, double height,
                                          int firstRow);

// The caption of a transferred part: "Table continued" in the language of the sheet plus the own caption.
std::string continuedCaption(const std::string& caption, bool russian);

// Replaces {name} by the value of the property and {{ }} by braces in the caption and the cells. Unknown names
// stay as typed and are listed in unknown. Errors: InvalidInput - {scale} and {date} (not available in a table).
Result<FreeTableDef> substituteProperties(const FreeTableDef& def, const std::map<std::string, std::string>& values,
                                          std::vector<std::string>& unknown);

}  // namespace bendcore::drawing_v2::annotations
