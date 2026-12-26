#pragma once

// Standard dimension tables as data (stage F5a, docs/assembly/STANDARD_DATA.md). The tables of
// data/standards/*.json are compiled into the program; tables of the user and of the project with the
// same schema are loaded over them at run time. The priority is "project, user, built-in": a row with
// the same designation replaces the row below as a whole, other rows are added. Every function that
// reads a table (hexBoltRow, standardDimensions, pipeSizes, ...) reads the merged tables.

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace bendcore::assembly_v2::data {

enum class DataLevel { BuiltIn, User, Project };
const char* toString(DataLevel level) noexcept;  // "builtin", "user", "project"
std::optional<DataLevel> dataLevelFromString(std::string_view text) noexcept;

// Check of a table or a row against the printed standard, entered by a person into the JSON.
struct Verification {
    bool verified = false;
    std::string verifiedBy, verifiedAt, clause;
};

struct TableRow {
    std::string designation;
    std::vector<std::string> aliases;
    std::string series;  // straight-sided splines
    std::vector<std::pair<std::string, double>> values;  // in the order of the file
    std::vector<double> lengths;
    std::vector<std::string> strengthClasses;
    std::vector<double> finePitches;
    std::optional<double> massKg;  // unit mass by the standard
    Verification verification;
    DataLevel level = DataLevel::BuiltIn;  // the level that supplied the row

    std::optional<double> value(std::string_view key) const;
    // value(key), 0 when absent (every required value is checked at load).
    double number(std::string_view key) const;
};

struct StandardReference {
    std::string designation, edition;  // edition empty: not stated
};

struct StandardTable {
    std::string tableId, family, kind;
    std::vector<StandardReference> standards;
    int tableVersion = 1;  // the largest of the merged levels
    std::string source, note;
    std::vector<double> lengths;
    Verification verification;
    DataLevel level = DataLevel::BuiltIn;  // the highest level that contributed
    std::vector<TableRow> rows;

    // Row with this designation or alias; nullptr when absent.
    const TableRow* find(std::string_view key) const;
};

// Shear modulus of spring steel, MPa (GOST 13765 stiffness formula c1 = G d^4 / (8 D^3)).
inline constexpr double kSpringShearModulus = 78500.0;
// Relative tolerance of the self-consistency of a spring position: the standard prints c1 and s3
// rounded to two or three significant digits, so the printed c1 and s3 = F3 / c1 differ from the
// exact values by up to about 2 %; 5 % catches a typed digit and still passes every rounded row.
inline constexpr double kSpringPositionTolerance = 0.05;
// Violations of the self-consistency of a row of a "springPosition" table (empty: consistent):
// D1 > d, c1 = G d^4 / (8 (D1 - d)^3) and s3 = F3 / c1 within kSpringPositionTolerance.
std::vector<std::string> springPositionIssues(const TableRow& row);

// Identifiers of the built-in tables, sorted.
std::vector<std::string> tableIds();
// The merged table. The pointer stays valid after later loads. nullptr: no such table.
std::shared_ptr<const StandardTable> table(const std::string& tableId);
// Changes with every load or removal (caches of derived rows compare it).
std::uint64_t generation() noexcept;

// Digest of the data of a row and of the table lengths: inserted parts keep it, so that a changed
// table is detected also when its version was not raised.
std::string rowDigest(const StandardTable& table, const TableRow& row);

struct LoadReport {
    bool ok = false;
    std::vector<std::string> errors;  // schema and rule violations; nothing is loaded when not empty
    std::string tableId;
    int replaced = 0;  // rows that replace a row of a lower level
    int added = 0;
};

// Loads a user or project table (schema data/standards/schema/standard_table.schema.json); it
// replaces the table of the same id loaded before at that level. Nothing changes on errors.
LoadReport loadTable(DataLevel level, std::string_view json);
// Removes the tables of a level (a level without tables is left as it is).
void clearLevel(DataLevel level);
bool removeTable(DataLevel level, const std::string& tableId);
// Ids of the tables loaded at a level.
std::vector<std::string> loadedTables(DataLevel level);

// The schema of the tables and the embedded documents (tests compare them with the files).
std::string_view tableSchema() noexcept;
std::vector<std::pair<std::string_view, std::string_view>> builtInDocuments();

}  // namespace bendcore::assembly_v2::data
