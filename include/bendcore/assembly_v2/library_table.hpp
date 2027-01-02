#pragma once

// Size tables of the user library (stage F5b, docs/assembly/FASTENERS.md, 18.2). A library part
// is a part document with variables; its sizes are the rows of a table of its own, given next to the
// part in the library file: {format "bendcore-library-table", tableId = the source name of the part,
// rows [{designation, name?, values {variable: number}, verification}]}. It is not a table of
// data/standards: the standard tables are checked against the built-in table of the same id
// (data::loadTable refuses a library table), the library tables against the variables of the part.

#include <bendcore/kernel/result.hpp>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace bendcore::assembly_v2::library {

inline constexpr const char* kTableFormat = "bendcore-library-table";

struct TableRow {
    std::string designation;
    std::string name;  // empty: the designation
    std::vector<std::pair<std::string, double>> values;  // variable name and value, in the order of the file
    bool verified = false;
};

struct Table {
    std::string tableId;  // the source name of the part
    std::vector<TableRow> rows;
};

// Structure of the document (the schema data/library/schema/library_table.schema.json, the same rules).
// ParseError: not JSON; InvalidInput: a violation, with the path of the row or field.
kernel::Result<Table> parseTable(std::string_view json);

// The part document with its configuration table made of the rows: every key of `values` must be a
// variable of the part (InvalidInput naming the key and the row), the table must name this part
// (`source`: InvalidInput on another tableId), a row that lacks a key keeps the base value of the
// variable. Rows are checked by the part document (expressions) and built one by one (every size
// must rebuild).
kernel::Result<std::string> applyTable(std::string_view partJson, std::string_view tableJson, const std::string& source);

}  // namespace bendcore::assembly_v2::library
