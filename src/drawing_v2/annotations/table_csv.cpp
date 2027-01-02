// CSV input of a free table (RFC 4180 with a selectable delimiter; docs/drawing/SHEET_TABLES.md).

#include <bendcore/drawing_v2/free_table.hpp>

#include <algorithm>

namespace bendcore::drawing_v2::annotations {

namespace {

constexpr std::size_t kMaxCsv = 1u << 20;  // 1 MiB of text

// The first of ';', TAB, ',' outside quotes in the first record; ';' when there is none.
char detectDelimiter(std::string_view t) {
    bool quoted = false, semi = false, tab = false, comma = false;
    for (char ch : t) {
        if (ch == '"') quoted = !quoted;
        else if (!quoted && (ch == '\n' || ch == '\r')) break;
        else if (!quoted) {
            semi = semi || ch == ';';
            tab = tab || ch == '\t';
            comma = comma || ch == ',';
        }
    }
    return semi ? ';' : tab ? '\t' : comma ? ',' : ';';
}

}  // namespace

Result<CsvGrid> parseCsv(std::string_view text, char delimiter) {
    using R = Result<CsvGrid>;
    if (text.size() > kMaxCsv) return R::failure(ErrorCode::InvalidInput, "CSV: the text is too long");
    if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
    if (delimiter != 0 && delimiter != ';' && delimiter != ',' && delimiter != '\t' && delimiter != '|')
        return R::failure(ErrorCode::InvalidInput, "CSV: the delimiter must be ';', ',', TAB or '|'");
    CsvGrid g;
    g.delimiter = delimiter ? delimiter : detectDelimiter(text);
    std::vector<std::string> row;
    std::string cell;
    bool quoted = false, cellStarted = false;
    int line = 1, quoteLine = 1;
    auto endCell = [&] {
        row.push_back(cell);
        cell.clear();
        cellStarted = false;
    };
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char ch = text[i];
        if (quoted) {
            if (ch == '"' && i + 1 < text.size() && text[i + 1] == '"') {
                cell += '"';
                ++i;
            } else if (ch == '"') {
                quoted = false;
            } else {
                if (ch == '\n') ++line;
                if (!(ch == '\r' && i + 1 < text.size() && text[i + 1] == '\n')) cell += ch;
            }
        } else if (ch == '"' && !cellStarted) {
            quoted = true;
            cellStarted = true;
            quoteLine = line;
        } else if (ch == g.delimiter) {
            endCell();
        } else if (ch == '\n' || (ch == '\r' && i + 1 < text.size() && text[i + 1] == '\n')) {
            if (ch == '\r') ++i;
            ++line;
            endCell();
            g.cells.push_back(std::move(row));
            row.clear();
        } else {
            cell += ch;
            cellStarted = true;
        }
    }
    if (quoted) return R::failure(ErrorCode::InvalidInput, "CSV: unterminated quote at line " + std::to_string(quoteLine));
    if (cellStarted || !row.empty()) {
        endCell();
        g.cells.push_back(std::move(row));
    }
    if (g.cells.empty()) return R::failure(ErrorCode::InvalidInput, "CSV: no rows");
    std::size_t width = 0;
    for (const auto& r : g.cells) width = std::max(width, r.size());
    for (auto& r : g.cells) {
        if (r.size() == width) continue;
        g.padded = true;
        r.resize(width);
    }
    return g;
}

}  // namespace bendcore::drawing_v2::annotations
