// Placement of the tables of the top right corner in columns and over sheets (docs/drawing/SHEET_TABLES.md,
// "Transfer"). Internal header.
#pragma once

#include "item_kind.hpp"

namespace bendcore::drawing_v2::document::items {

// Starts the columns of a sheet: the gear table occupies the top of column 0, then the rows transferred from
// earlier sheets are placed.
Status beginTableColumns(UpdateCtx& u, SheetCtx& c);

// Height of the band kept free above the views when the tables take more than one column (0: one column).
double tablesBandHeight(const TableColumns& columns);

// A table of the bend, hole or coordinate kind. Where the table fits as it always did it only reserves its height
// (drawn by addTable at render); where that would fail it is split into columns (ComputedSheet::tableFlows[key]).
void placeStackTable(UpdateCtx& u, SheetCtx& c, const std::string& key, const annotations::TableSpec& spec);

// A free table: substitution of the properties, measuring and placement; rows that do not fit are transferred.
Result<ComputedFreeTable> placeFreeTable(UpdateCtx& u, SheetCtx& c, const std::string& id,
                                         const annotations::FreeTableDef& raw, int startRow, bool continued);

// Sets the corner of every part of the free tables, once the widths of all columns are known.
void locateFreeTables(UpdateCtx& u, SheetCtx& c);

// Draw a table of the bend, hole or coordinate kind and advance the stack of the corner.
Status renderStackTable(RenderEnv& e, const std::string& key, const annotations::TableSpec& spec);

// Draw the parts of a free table.
Status renderFreeTable(RenderEnv& e, const ComputedFreeTable& table);

}  // namespace bendcore::drawing_v2::document::items
