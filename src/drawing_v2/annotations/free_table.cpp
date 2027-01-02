// Free table of a sheet: checks, measuring, word wrap and output (docs/drawing/SHEET_TABLES.md).

#include <bendcore/drawing_v2/free_table.hpp>

#include <bendcore/drawing_v2/stroke_font.hpp>
#include <bendcore/drawing_v2/view_sheet.hpp>

#include <algorithm>
#include <cmath>

namespace bendcore::drawing_v2::annotations {

namespace {

constexpr double kPad = 2.0;       // field of a column on both sides of a text, mm
constexpr double kMinWidth = 10.0;  // smallest automatic column, mm
constexpr double kLineStep = 1.5;  // step of the lines of a wrapped cell, in text heights
constexpr int kMaxSide = 500;      // rows or columns: a guard against absurd input

Error invalid(std::string m) { return Error{ErrorCode::InvalidInput, std::move(m)}; }

const TextMetrics& metricsOf(const TextMetrics* m) { return m ? *m : static_cast<const TextMetrics&>(gostStrokeFont()); }

double textWidth(const std::string& utf8, double h, const TextMetrics& tm) {
    auto u = decodeUtf8(utf8);
    return u ? tm.textWidthMm(u.value(), h) : 0.0;
}

// Splits on line breaks; CR is dropped, TAB counts as a space.
std::vector<std::string> paragraphs(const std::string& s) {
    std::vector<std::string> out(1);
    for (char ch : s) {
        if (ch == '\n') out.emplace_back();
        else if (ch == '\t') out.back() += ' ';
        else if (ch != '\r') out.back() += ch;
    }
    return out;
}

// Greedy wrap of one paragraph into lines of at most avail mm.
Result<std::vector<std::string>> wrap(const std::string& text, double avail, double h, const TextMetrics& tm) {
    if (textWidth(text, h, tm) <= avail + 1e-9) return std::vector<std::string>{text};
    std::vector<std::string> out;
    std::string line;
    std::size_t i = 0;
    while (i < text.size()) {
        const std::size_t j = std::min(text.find(' ', i), text.size());
        const std::string word = text.substr(i, j - i);
        i = j + 1;
        if (word.empty()) continue;
        if (textWidth(word, h, tm) > avail + 1e-9) return invalid("table: the word '" + word + "' does not fit the column");
        const std::string joined = line.empty() ? word : line + " " + word;
        if (textWidth(joined, h, tm) <= avail + 1e-9) {
            line = joined;
        } else {
            out.push_back(line);
            line = word;
        }
    }
    if (!line.empty() || out.empty()) out.push_back(line);
    return out;
}

// Index of the area each cell belongs to (row major): the index of its top left cell.
std::vector<int> areas(const FreeTableDef& def) {
    const int nr = def.rowCount(), nc = def.columnCount();
    std::vector<int> a(std::size_t(nr) * std::size_t(nc));
    for (std::size_t i = 0; i < a.size(); ++i) a[i] = int(i);
    for (const CellMerge& m : def.merges)
        for (int r = m.row; r < m.row + m.rows; ++r)
            for (int c = m.col; c < m.col + m.cols; ++c) a[std::size_t(r * nc + c)] = m.row * nc + m.col;
    return a;
}

const CellMerge* mergeAt(const FreeTableDef& def, int r, int c) {
    for (const CellMerge& m : def.merges)
        if (m.row == r && m.col == c) return &m;
    return nullptr;
}

}  // namespace

Status checkFreeTable(const FreeTableDef& def) {
    const int nr = def.rowCount(), nc = def.columnCount();
    auto bad = [](std::string m) { return Status::failure(ErrorCode::InvalidInput, std::move(m)); };
    if (nr == 0 || nc == 0) return bad("table: no rows or no columns");
    if (nr > kMaxSide || nc > kMaxSide) return bad("table: too many rows or columns");
    for (const auto& row : def.cells)
        if (int(row.size()) != nc) return bad("table: the rows have different lengths");
    if (def.headerRows < 0 || def.headerRows > nr) return bad("table: the number of header rows is out of range");
    auto sizesOk = [](const std::vector<double>& v) {
        return std::all_of(v.begin(), v.end(), [](double x) { return std::isfinite(x) && x >= 0.0; });
    };
    if (!def.columnWidths.empty() && int(def.columnWidths.size()) != nc) return bad("table: one width per column is needed");
    if (!def.rowHeights.empty() && int(def.rowHeights.size()) != nr) return bad("table: one height per row is needed");
    if (!sizesOk(def.columnWidths) || !sizesOk(def.rowHeights)) return bad("table: widths and heights must be finite and not negative");
    if (!def.align.empty() && int(def.align.size()) != nc) return bad("table: one alignment per column is needed");
    if (!(def.rowHeight > 0.0) || !std::isfinite(def.rowHeight) || !(def.textHeight > 0.0) || !std::isfinite(def.textHeight))
        return bad("table: row and text height must be positive");
    if (!std::isfinite(def.at.x) || !std::isfinite(def.at.y)) return bad("table: the point of the table is not finite");
    std::vector<char> covered(std::size_t(nr) * std::size_t(nc), 0);
    for (const CellMerge& m : def.merges) {
        if (m.row < 0 || m.col < 0 || m.rows < 1 || m.cols < 1 || m.rows > nr - m.row || m.cols > nc - m.col)
            return bad("table: a merged area is outside the table");
        if (m.row < def.headerRows && m.row + m.rows > def.headerRows) return bad("table: a merged area crosses the header");
        for (int r = m.row; r < m.row + m.rows; ++r)
            for (int c = m.col; c < m.col + m.cols; ++c) {
                if (covered[std::size_t(r * nc + c)]) return bad("table: merged areas overlap");
                covered[std::size_t(r * nc + c)] = 1;
                if ((r != m.row || c != m.col) && !def.cells[std::size_t(r)][std::size_t(c)].empty())
                    return bad("table: only the top left cell of a merged area may have text");
            }
    }
    return okStatus();
}

double FreeTableLayout::width() const {
    double w = 0.0;
    for (double x : widths) w += x;
    return w;
}

Result<FreeTableLayout> freeTableLayout(const FreeTableDef& def, const TextMetrics* font) {
    if (auto st = checkFreeTable(def); !st) return st.error();
    const TextMetrics& tm = metricsOf(font);
    const int nr = def.rowCount(), nc = def.columnCount();
    const double h = def.textHeight;
    auto glyphs = [&](const std::string& s) -> Status {
        auto u = decodeUtf8(s);
        if (!u) return u.error();
        for (char32_t cp : u.value())
            if (cp != U' ' && cp != U'\n' && cp != U'\r' && cp != U'\t' && !tm.hasGlyph(cp))
                return Status::failure(ErrorCode::InvalidInput, "table: '" + s + "' has a character outside the font");
        return okStatus();
    };
    if (auto st = glyphs(def.caption); !st) return st.error();
    for (const auto& row : def.cells)
        for (const std::string& c : row)
            if (auto st = glyphs(c); !st) return st.error();

    const std::vector<int> area = areas(def);
    auto isOwner = [&](int r, int c) { return area[std::size_t(r * nc + c)] == r * nc + c; };
    auto longest = [&](const std::string& s) {
        double w = 0.0;
        for (const std::string& p : paragraphs(s)) w = std::max(w, textWidth(p, h, tm));
        return w;
    };

    FreeTableLayout lay;
    lay.widths.assign(std::size_t(nc), 0.0);
    auto fixed = [&](int c) { return !def.columnWidths.empty() && def.columnWidths[std::size_t(c)] > 0.0; };
    for (int c = 0; c < nc; ++c) {
        if (fixed(c)) {
            lay.widths[std::size_t(c)] = def.columnWidths[std::size_t(c)];
            continue;
        }
        double w = kMinWidth;
        for (int r = 0; r < nr; ++r) {
            const CellMerge* m = mergeAt(def, r, c);
            if (!isOwner(r, c) || (m && m->cols > 1)) continue;
            w = std::max(w, longest(def.cells[std::size_t(r)][std::size_t(c)]) + 2.0 * kPad);
        }
        lay.widths[std::size_t(c)] = w;
    }
    // Merged cells over several columns: what is missing is shared equally by the automatic columns of the span.
    std::vector<CellMerge> wide;
    for (const CellMerge& m : def.merges)
        if (m.cols > 1) wide.push_back(m);
    std::stable_sort(wide.begin(), wide.end(), [](const CellMerge& a, const CellMerge& b) { return a.cols < b.cols; });
    for (const CellMerge& m : wide) {
        double have = 0.0;
        int autos = 0;
        for (int c = m.col; c < m.col + m.cols; ++c) {
            have += lay.widths[std::size_t(c)];
            if (!fixed(c)) ++autos;
        }
        const double need = longest(def.cells[std::size_t(m.row)][std::size_t(m.col)]) + 2.0 * kPad - have;
        if (need <= 0.0 || autos == 0) continue;
        for (int c = m.col; c < m.col + m.cols; ++c)
            if (!fixed(c)) lay.widths[std::size_t(c)] += need / autos;
    }

    lay.lines.assign(std::size_t(nr) * std::size_t(nc), {});
    lay.rowHeights.assign(std::size_t(nr), def.rowHeight);
    for (int r = 0; r < nr; ++r)
        if (!def.rowHeights.empty() && def.rowHeights[std::size_t(r)] > 0.0) lay.rowHeights[std::size_t(r)] = def.rowHeights[std::size_t(r)];
    std::vector<std::pair<CellMerge, std::size_t>> tall;  // merged over rows, with their number of lines
    for (int r = 0; r < nr; ++r)
        for (int c = 0; c < nc; ++c) {
            const std::string& s = def.cells[std::size_t(r)][std::size_t(c)];
            if (!isOwner(r, c) || s.empty()) continue;
            const CellMerge* m = mergeAt(def, r, c);
            const int cols = m ? m->cols : 1, rows = m ? m->rows : 1;
            double avail = -2.0 * kPad;
            for (int k = c; k < c + cols; ++k) avail += lay.widths[std::size_t(k)];
            std::vector<std::string>& lines = lay.lines[std::size_t(r * nc + c)];
            for (const std::string& p : paragraphs(s)) {
                auto w = wrap(p, avail, h, tm);
                if (!w) return w.error();
                lines.insert(lines.end(), w.value().begin(), w.value().end());
            }
            if (lines.size() < 2) continue;
            const double need = def.rowHeight + double(lines.size() - 1) * kLineStep * h;
            if (rows == 1) lay.rowHeights[std::size_t(r)] = std::max(lay.rowHeights[std::size_t(r)], need);
            else tall.push_back({*m, lines.size()});
        }
    // Areas over several rows grow their last row when the rows together are too low.
    for (const auto& [m, n] : tall) {
        double have = 0.0;
        for (int r = m.row; r < m.row + m.rows; ++r) have += lay.rowHeights[std::size_t(r)];
        const double need = def.rowHeight + double(n - 1) * kLineStep * h;
        if (need > have) lay.rowHeights[std::size_t(m.row + m.rows - 1)] += need - have;
    }
    return lay;
}

TableChunk wholeChunk(const FreeTableDef& def) { return {def.headerRows, def.rowCount() - 1}; }

double freeTableChunkHeight(const FreeTableDef& def, const FreeTableLayout& lay, const TableChunk& chunk, bool caption) {
    double sum = caption ? kTableCaptionRoom : 0.0;
    for (int r = 0; r < def.headerRows; ++r) sum += lay.rowHeights[std::size_t(r)];
    for (int r = chunk.firstRow; r <= chunk.lastRow; ++r) sum += lay.rowHeights[std::size_t(r)];
    return sum;
}

namespace {

// Positions of a merged area along one axis after inserting or removing; false: the area vanished.
bool shiftInsert(int& start, int& span, int at, int count) {
    if (at <= start) start += count;
    else if (at < start + span) span += count;
    return true;
}

bool shiftRemove(int& start, int& span, int at, int count) {
    const int removedBefore = std::max(0, std::min(start, at + count) - at);
    const int removedInside = std::max(0, std::min(start + span, at + count) - std::max(start, at));
    start -= removedBefore;
    span -= removedInside;
    return span > 0;
}

Status editError(const std::string& m) { return Status::failure(ErrorCode::InvalidInput, m); }

void pruneMerges(FreeTableDef& def) {
    std::erase_if(def.merges, [](const CellMerge& m) { return m.rows < 1 || m.cols < 1 || (m.rows == 1 && m.cols == 1); });
}

}  // namespace

Status insertTableRows(FreeTableDef& def, int at, int count) {
    if (at < 0 || at > def.rowCount() || count < 1 || count > kMaxSide - def.rowCount()) return editError("table: the rows to insert are out of range");
    const std::vector<std::string> empty(std::size_t(def.columnCount()));
    def.cells.insert(def.cells.begin() + at, std::size_t(count), empty);
    if (!def.rowHeights.empty()) def.rowHeights.insert(def.rowHeights.begin() + at, std::size_t(count), 0.0);
    for (CellMerge& m : def.merges) shiftInsert(m.row, m.rows, at, count);
    if (at < def.headerRows) def.headerRows += count;
    return okStatus();
}

Status insertTableColumns(FreeTableDef& def, int at, int count) {
    if (at < 0 || at > def.columnCount() || count < 1 || count > kMaxSide - def.columnCount())
        return editError("table: the columns to insert are out of range");
    for (auto& row : def.cells) row.insert(row.begin() + at, std::size_t(count), std::string());
    if (!def.columnWidths.empty()) def.columnWidths.insert(def.columnWidths.begin() + at, std::size_t(count), 0.0);
    if (!def.align.empty()) def.align.insert(def.align.begin() + at, std::size_t(count), HAlign::Center);
    for (CellMerge& m : def.merges) shiftInsert(m.col, m.cols, at, count);
    return okStatus();
}

Status removeTableRows(FreeTableDef& def, int at, int count) {
    if (at < 0 || count < 1 || at > def.rowCount() - count || count >= def.rowCount())
        return editError("table: the rows to remove are out of range");
    def.cells.erase(def.cells.begin() + at, def.cells.begin() + at + count);
    if (!def.rowHeights.empty()) def.rowHeights.erase(def.rowHeights.begin() + at, def.rowHeights.begin() + at + count);
    for (CellMerge& m : def.merges) shiftRemove(m.row, m.rows, at, count);
    pruneMerges(def);
    def.headerRows -= std::max(0, std::min(def.headerRows, at + count) - at);
    return okStatus();
}

Status removeTableColumns(FreeTableDef& def, int at, int count) {
    if (at < 0 || count < 1 || at > def.columnCount() - count || count >= def.columnCount())
        return editError("table: the columns to remove are out of range");
    for (auto& row : def.cells) row.erase(row.begin() + at, row.begin() + at + count);
    if (!def.columnWidths.empty()) def.columnWidths.erase(def.columnWidths.begin() + at, def.columnWidths.begin() + at + count);
    if (!def.align.empty()) def.align.erase(def.align.begin() + at, def.align.begin() + at + count);
    for (CellMerge& m : def.merges) shiftRemove(m.col, m.cols, at, count);
    pruneMerges(def);
    return okStatus();
}

Status mergeTableCells(FreeTableDef& def, const CellMerge& a) {
    if (a.row < 0 || a.col < 0 || a.rows < 1 || a.cols < 1 || a.rows > def.rowCount() - a.row || a.cols > def.columnCount() - a.col)
        return editError("table: a merged area is outside the table");
    if (a.rows == 1 && a.cols == 1) return editError("table: select more than one cell to merge");
    auto within = [&](const CellMerge& m) {
        return m.row >= a.row && m.col >= a.col && m.row + m.rows <= a.row + a.rows && m.col + m.cols <= a.col + a.cols;
    };
    auto apart = [&](const CellMerge& m) {
        return m.row >= a.row + a.rows || a.row >= m.row + m.rows || m.col >= a.col + a.cols || a.col >= m.col + m.cols;
    };
    for (const CellMerge& m : def.merges)
        if (!within(m) && !apart(m)) return editError("table: merged areas overlap");
    FreeTableDef out = def;
    std::erase_if(out.merges, within);
    std::string text;
    for (int r = a.row; r < a.row + a.rows; ++r)
        for (int c = a.col; c < a.col + a.cols; ++c) {
            std::string& cell = out.cells[std::size_t(r)][std::size_t(c)];
            if (!cell.empty()) text += (text.empty() ? "" : " ") + cell;
            cell.clear();
        }
    out.cells[std::size_t(a.row)][std::size_t(a.col)] = text;
    out.merges.push_back(a);
    if (auto st = checkFreeTable(out); !st) return st;
    def = std::move(out);
    return okStatus();
}

Status unmergeTableCells(FreeTableDef& def, int row, int col) {
    const std::size_t n = std::erase_if(def.merges, [&](const CellMerge& m) {
        return row >= m.row && row < m.row + m.rows && col >= m.col && col < m.col + m.cols;
    });
    if (n == 0) return editError("table: the cell is not merged");
    return okStatus();
}

Result<FreeTableBox> addFreeTable(Drawing& drawing, Point2 topLeft, const FreeTableDef& def, const FreeTableLayout& lay,
                                  const TableChunk& chunk, const std::string& caption) {
    const int nc = def.columnCount();
    if (int(lay.widths.size()) != nc || int(lay.rowHeights.size()) != def.rowCount())
        return invalid("table: the layout does not match the table");
    if (chunk.firstRow < def.headerRows || chunk.lastRow >= def.rowCount() || chunk.lastRow < chunk.firstRow - 1)
        return invalid("table: the part is outside the table");
    if (auto st = views::ensureViewLayers(drawing); !st) return st.error();
    if (!def.layer.empty() && !drawing.findLayer(def.layer))
        if (auto st = drawing.addLayer(Layer{def.layer, 7}); !st) return st.error();

    std::vector<int> rows;
    for (int r = 0; r < def.headerRows; ++r) rows.push_back(r);
    for (int r = chunk.firstRow; r <= chunk.lastRow; ++r) rows.push_back(r);
    const int n = int(rows.size());

    FreeTableBox box;
    const double top = topLeft.y - (caption.empty() ? 0.0 : kTableCaptionRoom);
    double x = topLeft.x;
    box.columnEdges.push_back(x);
    for (double w : lay.widths) box.columnEdges.push_back(x += w);
    double y = top;
    box.rowEdges.push_back(y);
    for (int r : rows) box.rowEdges.push_back(y -= lay.rowHeights[std::size_t(r)]);
    box.box = {topLeft.x, y, x, top};

    const std::vector<int> area = areas(def);
    auto areaOf = [&](int row, int c) { return area[std::size_t(row * nc + c)]; };
    const std::string visible = def.layer.empty() ? "VISIBLE" : def.layer;
    const std::string thin = def.layer.empty() ? "THIN" : def.layer;
    const std::string symbols = def.layer.empty() ? "SYMBOLS" : def.layer;
    auto line = [&](Point2 a, Point2 b, bool thick) {
        return drawing.add(Entity{LineSeg{a, b}, thick ? visible : thin, thick ? LineType::SolidThick : LineType::SolidThin});
    };
    // Borders are the longest runs of edges that separate different areas.
    for (int i = 0; i <= n; ++i) {
        const bool thick = i == 0 || i == n || i == def.headerRows;
        int start = -1;
        for (int c = 0; c <= nc; ++c) {
            const bool need = c < nc && (i == 0 || i == n || areaOf(rows[std::size_t(i - 1)], c) != areaOf(rows[std::size_t(i)], c));
            if (need && start < 0) start = c;
            if (!need && start >= 0) {
                const double ye = box.rowEdges[std::size_t(i)];
                if (auto st = line({box.columnEdges[std::size_t(start)], ye}, {box.columnEdges[std::size_t(c)], ye}, thick); !st) return st.error();
                start = -1;
            }
        }
    }
    for (int j = 0; j <= nc; ++j) {
        const bool outer = j == 0 || j == nc;
        int start = -1;
        for (int i = 0; i <= n; ++i) {
            const bool need = i < n && (outer || areaOf(rows[std::size_t(i)], j - 1) != areaOf(rows[std::size_t(i)], j));
            if (need && start < 0) start = i;
            if (!need && start >= 0) {
                const double xe = box.columnEdges[std::size_t(j)];
                if (auto st = line({xe, box.rowEdges[std::size_t(i)]}, {xe, box.rowEdges[std::size_t(start)]}, outer); !st) return st.error();
                start = -1;
            }
        }
    }

    auto text = [&](const std::string& s, Point2 p, HAlign h, VAlign v) -> Status {
        Text t;
        t.utf8 = s;
        t.height = def.textHeight;
        t.hAlign = h;
        t.vAlign = v;
        t.position = p;
        return drawing.add(Entity{t, symbols, LineType::SolidThin});
    };
    for (int i = 0; i < n; ++i) {
        const int r = rows[std::size_t(i)];
        for (int c = 0; c < nc; ++c) {
            const std::vector<std::string>& lines = lay.lines[std::size_t(r * nc + c)];
            if (lines.empty()) continue;
            const CellMerge* m = mergeAt(def, r, c);
            const int cols = m ? m->cols : 1, span = m ? m->rows : 1;
            const double xa = box.columnEdges[std::size_t(c)], xb = box.columnEdges[std::size_t(c + cols)];
            const double mid = 0.5 * (box.rowEdges[std::size_t(i)] + box.rowEdges[std::size_t(i + span)]);
            const HAlign al = r < def.headerRows || def.align.empty() ? HAlign::Center : def.align[std::size_t(c)];
            const double px = al == HAlign::Left ? xa + kPad : al == HAlign::Right ? xb - kPad : 0.5 * (xa + xb);
            for (std::size_t k = 0; k < lines.size(); ++k) {
                if (lines[k].empty()) continue;
                const double py = mid + (0.5 * double(lines.size() - 1) - double(k)) * kLineStep * def.textHeight;
                if (auto st = text(lines[k], {px, py}, al, VAlign::Middle); !st) return st.error();
            }
        }
    }
    if (!caption.empty()) {
        box.captionY = top + 2.0;
        if (auto st = text(caption, {topLeft.x, box.captionY}, HAlign::Left, VAlign::Baseline); !st) return st.error();
    }
    return box;
}

}  // namespace bendcore::drawing_v2::annotations
