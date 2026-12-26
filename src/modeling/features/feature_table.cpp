// Импорт таблиц операций из CSV (docs/modeling/PATTERNS_LEVEL2.md, «Импорт CSV»).

#include <bendcore/modeling/feature_table.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace bendcore::modeling {

namespace {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

std::string trim(std::string s) {
    auto notSpace = [](unsigned char c) { return !std::isspace(c); };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), notSpace));
    s.erase(std::find_if(s.rbegin(), s.rend(), notSpace).base(), s.end());
    return s;
}

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

// Число в нормальной форме; нет — пустая строка в text.
bool parseNumber(std::string text, char delimiter, std::string& normal) {
    text = trim(std::move(text));
    if (text.empty()) return false;
    if (delimiter != ',') std::replace(text.begin(), text.end(), ',', '.');
    char* end = nullptr;
    const double v = std::strtod(text.c_str(), &end);
    if (end == text.c_str() || *end != '\0' || !std::isfinite(v)) return false;
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%.12g", v);
    normal = buf;
    return true;
}

// Строки CSV с кавычками.
std::vector<std::vector<std::string>> splitRows(std::string_view text, char delimiter) {
    std::vector<std::vector<std::string>> rows;
    std::vector<std::string> row;
    std::string cell;
    bool quoted = false, any = false;
    auto endCell = [&] {
        row.push_back(cell);
        cell.clear();
    };
    auto endRow = [&] {
        endCell();
        const bool blank = std::all_of(row.begin(), row.end(), [](const std::string& c) { return trim(c).empty(); });
        if (!blank) rows.push_back(row);
        row.clear();
        any = false;
    };
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (quoted) {
            if (c == '"') {
                if (i + 1 < text.size() && text[i + 1] == '"') {
                    cell += '"';
                    ++i;
                } else {
                    quoted = false;
                }
            } else {
                cell += c;
            }
            continue;
        }
        if (c == '"') {
            quoted = true;
            any = true;
        } else if (c == delimiter) {
            endCell();
            any = true;
        } else if (c == '\n') {
            endRow();
        } else if (c == '\r') {
            if (i + 1 < text.size() && text[i + 1] == '\n') ++i;
            endRow();
        } else {
            cell += c;
            any = true;
        }
    }
    if (any || !cell.empty() || !row.empty()) endRow();
    return rows;
}

}  // namespace

Result<CsvTable> parseCsvTable(std::string_view text, std::size_t maxRows) {
    using R = Result<CsvTable>;
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF && static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF)
        text.remove_prefix(3);
    // Разделитель по первой непустой строке.
    char delimiter = ',';
    {
        std::size_t start = 0;
        while (start < text.size() && std::isspace(static_cast<unsigned char>(text[start]))) ++start;
        std::size_t end = text.find_first_of("\r\n", start);
        if (end == std::string_view::npos) end = text.size();
        const std::string_view first = text.substr(start, end - start);
        if (first.find(';') != std::string_view::npos) delimiter = ';';
        else if (first.find('\t') != std::string_view::npos) delimiter = '\t';
    }
    auto rows = splitRows(text, delimiter);
    if (rows.empty()) return R::failure(ErrorCode::ParseError, "CSV is empty");
    const std::size_t width = rows.front().size();
    for (std::size_t r = 0; r < rows.size(); ++r)
        if (rows[r].size() != width)
            return R::failure(ErrorCode::ParseError, "CSV row " + std::to_string(r + 1) + " has " + std::to_string(rows[r].size()) +
                                                         " cells, the first row has " + std::to_string(width));
    CsvTable out;
    std::string normal;
    bool header = false;
    for (const std::string& c : rows.front()) {
        if (!trim(c).empty() && !parseNumber(c, delimiter, normal)) header = true;
    }
    std::size_t first = 0;
    if (header) {
        for (const std::string& c : rows.front()) out.header.push_back(trim(c));
        first = 1;
    }
    if (rows.size() - first > maxRows)
        return R::failure(ErrorCode::ParseError, "CSV has " + std::to_string(rows.size() - first) + " rows, the limit is " + std::to_string(maxRows));
    for (std::size_t r = first; r < rows.size(); ++r) {
        std::vector<std::string> row;
        for (std::size_t c = 0; c < rows[r].size(); ++c) {
            if (trim(rows[r][c]).empty()) {
                row.emplace_back();
            } else if (parseNumber(rows[r][c], delimiter, normal)) {
                row.push_back(normal);
            } else {
                return R::failure(ErrorCode::ParseError, "CSV row " + std::to_string(r + 1) + ", column " + std::to_string(c + 1) +
                                                             ": '" + trim(rows[r][c]) + "' is not a number");
            }
        }
        out.rows.push_back(std::move(row));
    }
    if (out.rows.empty()) return R::failure(ErrorCode::ParseError, "CSV has a header and no rows");
    return out;
}

Result<FeatureTable> tableFromCsv(std::string_view text, const std::vector<std::string>& fixedColumns, std::size_t maxRows) {
    using R = Result<FeatureTable>;
    auto csv = parseCsvTable(text, maxRows);
    if (!csv) return csv.error();
    CsvTable& t = csv.value();
    FeatureTable out;
    if (fixedColumns.empty()) {
        if (t.header.empty()) return R::failure(ErrorCode::ParseError, "CSV needs a header row with the column names");
        out.columns = t.header;
        out.rows = std::move(t.rows);
        return out;
    }
    out.columns = fixedColumns;
    std::vector<std::size_t> target(t.rows.front().size());
    if (t.header.empty()) {
        if (target.size() > fixedColumns.size())
            return R::failure(ErrorCode::ParseError, "CSV has " + std::to_string(target.size()) + " columns, the table has " +
                                                         std::to_string(fixedColumns.size()));
        for (std::size_t c = 0; c < target.size(); ++c) target[c] = c;
    } else {
        std::vector<bool> used(fixedColumns.size(), false);
        for (std::size_t c = 0; c < t.header.size(); ++c) {
            auto it = std::find_if(fixedColumns.begin(), fixedColumns.end(), [&](const std::string& f) { return lower(f) == lower(t.header[c]); });
            if (it == fixedColumns.end())
                return R::failure(ErrorCode::ParseError, "CSV column '" + t.header[c] + "' is not a column of the table");
            const std::size_t k = static_cast<std::size_t>(it - fixedColumns.begin());
            if (used[k]) return R::failure(ErrorCode::ParseError, "CSV column '" + t.header[c] + "' is repeated");
            used[k] = true;
            target[c] = k;
        }
    }
    for (const auto& row : t.rows) {
        std::vector<std::string> cells(fixedColumns.size());
        for (std::size_t c = 0; c < row.size(); ++c) cells[target[c]] = row[c];
        out.rows.push_back(std::move(cells));
    }
    return out;
}

}  // namespace bendcore::modeling
