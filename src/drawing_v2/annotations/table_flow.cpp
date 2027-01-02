// Transfer of a table that does not fit (parts for columns and sheets) and the properties in the cells
// (docs/drawing/SHEET_TABLES.md).

#include <bendcore/drawing_v2/free_table.hpp>

#include <algorithm>

namespace bendcore::drawing_v2::annotations {

std::string continuedCaption(const std::string& caption, bool russian) {
    std::string out = russian ? "Продолжение таблицы" : "Table continued";
    if (!caption.empty()) out += russian ? " «" + caption + "»" : " \"" + caption + "\"";
    return out;
}

TableFit fitTableChunk(const FreeTableDef& def, const FreeTableLayout& lay, int firstRow, double height, bool caption) {
    const int nr = def.rowCount();
    TableFit out{{firstRow, firstRow - 1}, false};
    double used = freeTableChunkHeight(def, lay, out.chunk, caption);
    if (used > height + 1e-9) return out;
    out.fits = firstRow >= nr;
    // Row r and r + 1 stay together when a merged area covers both.
    std::vector<char> tied(std::size_t(std::max(nr, 1)), 0);
    for (const CellMerge& m : def.merges)
        for (int r = m.row; r + 1 < m.row + m.rows; ++r) tied[std::size_t(r)] = 1;
    for (int row = firstRow; row < nr;) {
        int end = row;
        double block = lay.rowHeights[std::size_t(row)];
        while (end + 1 < nr && tied[std::size_t(end)]) block += lay.rowHeights[std::size_t(++end)];
        if (used + block > height + 1e-9) break;
        used += block;
        out.chunk.lastRow = end;
        out.fits = true;
        row = end + 1;
    }
    return out;
}

Result<std::vector<TableChunk>> splitRows(const FreeTableDef& def, const FreeTableLayout& lay, double height, int firstRow) {
    using R = Result<std::vector<TableChunk>>;
    std::vector<TableChunk> out;
    int row = std::max(firstRow, def.headerRows);
    do {
        const bool caption = row > def.headerRows || !def.caption.empty();
        const TableFit fit = fitTableChunk(def, lay, row, height, caption);
        if (!fit.fits) return R::failure(ErrorCode::InvalidInput, "table: a merged cell is taller than the column");
        out.push_back(fit.chunk);
        row = fit.chunk.lastRow + 1;
    } while (row < def.rowCount());
    return out;
}

Result<FreeTableDef> substituteProperties(const FreeTableDef& def, const std::map<std::string, std::string>& values,
                                          std::vector<std::string>& unknown) {
    using R = Result<FreeTableDef>;
    std::string refused;
    auto apply = [&](const std::string& s) {
        std::string out;
        for (std::size_t i = 0; i < s.size(); ++i) {
            const char ch = s[i];
            if ((ch == '{' || ch == '}') && i + 1 < s.size() && s[i + 1] == ch) {
                out += ch;
                ++i;
                continue;
            }
            const std::size_t end = ch == '{' ? s.find('}', i + 1) : std::string::npos;
            if (end == std::string::npos) {
                out += ch;
                continue;
            }
            const std::string name = s.substr(i + 1, end - i - 1);
            const auto it = values.find(name);
            if (it != values.end()) {
                out += it->second;
            } else {
                if ((name == "scale" || name == "date") && refused.empty()) refused = name;
                if (std::find(unknown.begin(), unknown.end(), name) == unknown.end()) unknown.push_back(name);
                out += s.substr(i, end - i + 1);
            }
            i = end;
        }
        return out;
    };
    FreeTableDef out = def;
    out.caption = apply(def.caption);
    for (auto& row : out.cells)
        for (std::string& cell : row) cell = apply(cell);
    if (!refused.empty()) return R::failure(ErrorCode::InvalidInput, "table: the property '" + refused + "' is not available in a table");
    return out;
}

}  // namespace bendcore::drawing_v2::annotations
