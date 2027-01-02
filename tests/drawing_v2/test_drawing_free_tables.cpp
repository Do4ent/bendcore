// Free table of a sheet (W2-6): layout, borders of merged areas, wrap, transfer, properties, CSV and the three
// export formats. The expected numbers are computed here from the definitions, not from the code under test.

#include <bendcore/drawing_v2/export.hpp>
#include <bendcore/drawing_v2/free_table.hpp>
#include <bendcore/drawing_v2/stroke_font.hpp>
#include <bendcore/drawing_v2/truetype_font.hpp>

#include "test_support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

using namespace bendcore::drawing_v2;
using namespace bendcore::drawing_v2::annotations;

namespace {

Drawing makeDrawing() {
    auto s = gostSheet(GostFormat::A3, 1, Orientation::Landscape);
    auto d = Drawing::create(s.value());
    return std::move(d).value();
}

FreeTableDef grid(int rows, int cols, double width = 20.0) {
    FreeTableDef d;
    d.cells.assign(std::size_t(rows), std::vector<std::string>(std::size_t(cols)));
    d.columnWidths.assign(std::size_t(cols), width);
    return d;
}

struct Seg {
    LineSeg s;
    bool thick;
    std::string layer;
};

std::vector<Seg> segments(const Drawing& d) {
    std::vector<Seg> out;
    for (const Entity& e : d.entities())
        if (const auto* l = std::get_if<LineSeg>(&e.geometry)) out.push_back({*l, e.lineType == LineType::SolidThick, e.layer});
    return out;
}

std::vector<Text> texts(const Drawing& d) {
    std::vector<Text> out;
    for (const Entity& e : d.entities())
        if (const auto* t = std::get_if<Text>(&e.geometry)) out.push_back(*t);
    return out;
}

bool vertical(const Seg& s) { return std::abs(s.s.a.x - s.s.b.x) < 1e-9; }
double length(const Seg& s) { return std::hypot(s.s.b.x - s.s.a.x, s.s.b.y - s.s.a.y); }

FreeTableBox draw(Drawing& d, const FreeTableDef& def, Point2 topLeft = {100, 200}) {
    auto lay = freeTableLayout(def);
    EXPECT_TRUE(lay.ok()) << (lay.ok() ? "" : lay.error().message);
    auto box = addFreeTable(d, topLeft, def, lay.value(), wholeChunk(def), def.caption);
    EXPECT_TRUE(box.ok()) << (box.ok() ? "" : box.error().message);
    return box.value();
}

double textWidth(const std::string& s, double h) { return gostStrokeFont().textWidthMm(decodeUtf8(s).value(), h); }

}  // namespace

TEST(FreeTable, SizesEdgesAndCaption) {
    FreeTableDef def = grid(5, 4);
    def.columnWidths = {20, 30, 30, 20};
    Drawing d = makeDrawing();
    const FreeTableBox box = draw(d, def);
    EXPECT_NEAR(box.box.x1 - box.box.x0, 100.0, 1e-9);
    EXPECT_NEAR(box.box.y1 - box.box.y0, 35.0, 1e-9);
    ASSERT_EQ(box.columnEdges.size(), 5u);
    const double xs[] = {100, 120, 150, 180, 200};
    for (int i = 0; i < 5; ++i) EXPECT_NEAR(box.columnEdges[std::size_t(i)], xs[i], 1e-9);
    ASSERT_EQ(box.rowEdges.size(), 6u);
    for (int i = 0; i <= 5; ++i) EXPECT_NEAR(box.rowEdges[std::size_t(i)], 200.0 - 7.0 * i, 1e-9);
    const auto segs = segments(d);
    EXPECT_EQ(std::count_if(segs.begin(), segs.end(), [](const Seg& s) { return !vertical(s); }), 6);
    EXPECT_EQ(std::count_if(segs.begin(), segs.end(), vertical), 5);
    EXPECT_EQ(std::count_if(segs.begin(), segs.end(), [](const Seg& s) { return s.thick; }), 5);

    def.caption = "Спецификация крепежа";
    Drawing d2 = makeDrawing();
    const FreeTableBox b2 = draw(d2, def);
    EXPECT_NEAR(b2.captionY, b2.box.y1 + 2.0, 1e-9);
    auto lay = freeTableLayout(def).value();
    EXPECT_NEAR(freeTableChunkHeight(def, lay, wholeChunk(def), true), 43.0, 1e-9);
}

// A border is needed exactly where the cells on the two sides belong to different areas.
static void checkBorders(const FreeTableDef& def) {
    Drawing d = makeDrawing();
    const FreeTableBox box = draw(d, def);
    const int nr = def.rowCount(), nc = def.columnCount();
    auto area = [&](int r, int c) {
        for (const CellMerge& m : def.merges)
            if (r >= m.row && r < m.row + m.rows && c >= m.col && c < m.col + m.cols) return m.row * nc + m.col;
        return r * nc + c;
    };
    const auto segs = segments(d);
    auto covered = [&](Point2 p) {
        for (const Seg& s : segs) {
            const double x0 = std::min(s.s.a.x, s.s.b.x), x1 = std::max(s.s.a.x, s.s.b.x);
            const double y0 = std::min(s.s.a.y, s.s.b.y), y1 = std::max(s.s.a.y, s.s.b.y);
            if (p.x >= x0 - 1e-9 && p.x <= x1 + 1e-9 && p.y >= y0 - 1e-9 && p.y <= y1 + 1e-9) return true;
        }
        return false;
    };
    for (int r = 0; r < nr; ++r)
        for (int c = 1; c < nc; ++c) {
            const Point2 mid{box.columnEdges[std::size_t(c)], 0.5 * (box.rowEdges[std::size_t(r)] + box.rowEdges[std::size_t(r + 1)])};
            EXPECT_EQ(covered(mid), area(r, c - 1) != area(r, c)) << "vertical r=" << r << " c=" << c;
        }
    for (int r = 1; r < nr; ++r)
        for (int c = 0; c < nc; ++c) {
            const Point2 mid{0.5 * (box.columnEdges[std::size_t(c)] + box.columnEdges[std::size_t(c + 1)]), box.rowEdges[std::size_t(r)]};
            EXPECT_EQ(covered(mid), area(r - 1, c) != area(r, c)) << "horizontal r=" << r << " c=" << c;
        }
}

TEST(FreeTable, MergedAreasHaveNoInnerBorders) {
    FreeTableDef a = grid(3, 3);
    a.merges = {{0, 0, 1, 2}};
    a.headerRows = 0;
    a.cells[0][0] = "Шапка";
    checkBorders(a);
    Drawing d = makeDrawing();
    const FreeTableBox box = draw(d, a);
    // The inner vertical at x0 + 20 starts below the merged row: one segment of 14 mm instead of 21.
    double len = 0.0;
    for (const Seg& s : segments(d))
        if (vertical(s) && std::abs(s.s.a.x - (box.box.x0 + 20.0)) < 1e-9) len += length(s);
    EXPECT_NEAR(len, 14.0, 1e-9);
    ASSERT_EQ(texts(d).size(), 1u);
    EXPECT_NEAR(texts(d)[0].position.x, box.box.x0 + 20.0, 1e-9);

    FreeTableDef b = grid(4, 4);
    b.merges = {{1, 1, 2, 2}};
    checkBorders(b);
}

TEST(FreeTable, AutomaticWidthsAndMergedShortage) {
    FreeTableDef d = grid(2, 2, 0.0);
    d.headerRows = 1;
    d.merges = {{0, 0, 1, 2}};
    const std::string title = "Очень длинный заголовок объединённой ячейки таблицы";
    d.cells[0][0] = title;
    d.cells[1] = {"1", "2"};
    const auto lay = freeTableLayout(d).value();
    EXPECT_NEAR(lay.widths[0], lay.widths[1], 1e-9);
    EXPECT_NEAR(lay.widths[0] + lay.widths[1], textWidth(title, 3.5) + 4.0, 1e-9);
    FreeTableDef e = grid(1, 2, 0.0);
    e.headerRows = 0;
    e.cells[0] = {"1", "Длинное содержимое графы"};
    const auto l2 = freeTableLayout(e).value();
    EXPECT_NEAR(l2.widths[0], 10.0, 1e-9);
    EXPECT_NEAR(l2.widths[1], textWidth(e.cells[0][1], 3.5) + 4.0, 1e-9);
}

TEST(FreeTable, WordWrap) {
    FreeTableDef d = grid(1, 1, 20.0);
    d.headerRows = 0;
    const std::string s = "болт гайка шайба винт шуруп штифт";
    d.cells[0][0] = s;
    const auto lay = freeTableLayout(d).value();
    const auto& lines = lay.lines[0];
    ASSERT_GE(lines.size(), 2u);
    std::string joined;
    for (const std::string& l : lines) {
        EXPECT_LE(textWidth(l, 3.5), 16.0 + 1e-9) << l;
        joined += (joined.empty() ? "" : " ") + l;
    }
    EXPECT_EQ(joined, s);
    EXPECT_NEAR(lay.rowHeights[0], 7.0 + double(lines.size() - 1) * 5.25, 1e-9);

    FreeTableDef bad = grid(1, 1, 10.0);
    bad.cells[0][0] = "Длинноеслово";
    auto r = freeTableLayout(bad);
    ASSERT_FALSE(r.ok());
    EXPECT_NE(r.error().message.find("does not fit the column"), std::string::npos);
}

TEST(FreeTable, Checks) {
    auto bad = [](FreeTableDef d, const char* part) {
        auto st = checkFreeTable(d);
        ASSERT_FALSE(st.ok()) << part;
        EXPECT_NE(st.error().message.find(part), std::string::npos) << st.error().message;
    };
    bad(FreeTableDef{}, "no rows");
    FreeTableDef d = grid(3, 3);
    d.cells[1].pop_back();
    bad(d, "different lengths");
    d = grid(3, 3);
    d.headerRows = 4;
    bad(d, "header rows");
    d = grid(3, 3);
    d.columnWidths[0] = -1;
    bad(d, "not negative");
    d = grid(3, 3);
    d.merges = {{2, 2, 2, 1}};
    bad(d, "outside");
    d = grid(3, 3);
    d.headerRows = 0;
    d.merges = {{0, 0, 2, 2}, {1, 1, 2, 2}};
    bad(d, "overlap");
    d = grid(3, 3);
    d.merges = {{1, 0, 2, 1}};
    d.cells[2][0] = "x";
    bad(d, "top left");
    d = grid(3, 3);
    d.merges = {{0, 0, 2, 1}};
    bad(d, "crosses the header");
    d = grid(2, 2);
    d.cells[0][0] = "☺";
    auto r = freeTableLayout(d);
    ASSERT_FALSE(r.ok());
    EXPECT_NE(r.error().message.find("outside the font"), std::string::npos);
}

TEST(FreeTable, Properties) {
    FreeTableDef d = grid(1, 2, 0.0);
    d.cells[0] = {"{designation}-{sheet}/{sheets}", "{{x}} {nope}"};
    std::vector<std::string> unknown;
    const std::map<std::string, std::string> v{{"designation", "АБВГ.123456.001"}, {"sheet", "2"}, {"sheets", "3"}};
    const auto out = substituteProperties(d, v, unknown).value();
    EXPECT_EQ(out.cells[0][0], "АБВГ.123456.001-2/3");
    EXPECT_EQ(out.cells[0][1], "{x} {nope}");
    EXPECT_EQ(unknown, std::vector<std::string>{"nope"});
    d.cells[0][0] = "{scale}";
    auto r = substituteProperties(d, v, unknown);
    ASSERT_FALSE(r.ok());
    EXPECT_NE(r.error().message.find("'scale' is not available"), std::string::npos);
}

TEST(FreeTable, SplitRows) {
    FreeTableDef d = grid(41, 2);
    const auto lay = freeTableLayout(d).value();
    // A column of 142 mm: header and 19 rows without a caption, header, caption and 18 rows for a continuation.
    const auto c = splitRows(d, lay, 142.0, 1).value();
    ASSERT_EQ(c.size(), 3u);
    EXPECT_EQ(c[0], (TableChunk{1, 19}));
    EXPECT_EQ(c[1], (TableChunk{20, 37}));
    EXPECT_EQ(c[2], (TableChunk{38, 40}));
    FreeTableDef n = grid(40, 2);
    n.headerRows = 0;
    const auto c2 = splitRows(n, freeTableLayout(n).value(), 148.0, 0).value();
    ASSERT_EQ(c2.size(), 2u);
    EXPECT_EQ(c2[0], (TableChunk{0, 20}));
    // A merged area of three rows is not cut: it moves to the next column as a whole.
    FreeTableDef m = grid(41, 2);
    m.merges = {{18, 0, 3, 1}};
    const auto c3 = splitRows(m, freeTableLayout(m).value(), 142.0, 1).value();
    EXPECT_EQ(c3[0], (TableChunk{1, 17}));
    EXPECT_EQ(c3[1].firstRow, 18);
    m.merges = {{1, 0, 30, 1}};
    auto r = splitRows(m, freeTableLayout(m).value(), 142.0, 1);
    ASSERT_FALSE(r.ok());
    EXPECT_NE(r.error().message.find("merged cell is taller"), std::string::npos);
    EXPECT_EQ(continuedCaption("Крепёж", true), "Продолжение таблицы «Крепёж»");
    EXPECT_EQ(continuedCaption("", false), "Table continued");
}

namespace {

struct CsvCase {
    std::string text;
    char delimiter;
};

const std::vector<CsvCase>& csvCases() {
    static const std::vector<CsvCase> cases = {
        {"a;b\n1;2\n", ';'},
        {"\"x;y\";z\r\n\"a\"\"b\";\"line1\nline2\"", ';'},
        {"a,b,c\n1,2", ','},
        {"a\tb\n\"t\tq\"\t2\n", '\t'},
        {"Поз.,Наименование\n1,\"Болт М8, цинк\"\n", ','},
        {"\"a,b\";c\nd;e\n", ';'},
        {"x;;y\n;;\n", ';'},
        {"one\ntwo\n", ';'},
    };
    return cases;
}

}  // namespace

TEST(FreeTable, Csv) {
    const auto a = parseCsv("a;b\n1;2\n").value();
    EXPECT_EQ(a.delimiter, ';');
    EXPECT_EQ(a.cells, (std::vector<std::vector<std::string>>{{"a", "b"}, {"1", "2"}}));
    const auto b = parseCsv("\"x;y\";z\r\n\"a\"\"b\";\"line1\nline2\"").value();
    EXPECT_EQ(b.cells, (std::vector<std::vector<std::string>>{{"x;y", "z"}, {"a\"b", "line1\nline2"}}));
    const auto c = parseCsv("\xEF\xBB\xBF" "a,b,c\n1,2").value();
    EXPECT_TRUE(c.padded);
    EXPECT_EQ(c.cells, (std::vector<std::vector<std::string>>{{"a", "b", "c"}, {"1", "2", ""}}));
    auto e = parseCsv("\"abc");
    ASSERT_FALSE(e.ok());
    EXPECT_NE(e.error().message.find("unterminated quote at line 1"), std::string::npos);
    EXPECT_FALSE(parseCsv("").ok());
    EXPECT_FALSE(parseCsv("a", '#').ok());
}

TEST(FreeTable, CsvAgreesWithPython) {
    const char* py = std::getenv("BENDCORE_PYTHON_EZDXF");
    if (!py || !*py) GTEST_SKIP() << "set BENDCORE_PYTHON_EZDXF";
    const std::string script =
        "import sys, csv, io\n"
        "t = open(sys.argv[1], encoding='utf-8-sig', newline='').read()\n"
        "rows = list(csv.reader(io.StringIO(t, newline=''), delimiter=chr(int(sys.argv[2]))))\n"
        "n = max(len(r) for r in rows)\n"
        "for r in rows:\n"
        "    print('\\x1f'.join(c.replace('\\r\\n', '\\n').replace('\\n', '\\\\n') for c in r + [''] * (n - len(r))))\n";
    ASSERT_TRUE(saveToFile(dv2test::outPath("csv_check.py"), script).ok());
    int i = 0;
    for (const CsvCase& k : csvCases()) {
        const std::string path = dv2test::outPath("csv_" + std::to_string(i++) + ".csv");
        ASSERT_TRUE(saveToFile(path, k.text).ok());
        const auto grid = parseCsv(k.text).value();
        EXPECT_EQ(grid.delimiter, k.delimiter) << k.text;
        std::string mine;
        for (const auto& row : grid.cells) {
            for (std::size_t c = 0; c < row.size(); ++c) {
                std::string cell;
                for (char ch : row[c]) cell += ch == '\n' ? std::string("\\n") : std::string(1, ch);
                mine += (c ? "\x1f" : "") + cell;
            }
            mine += '\n';
        }
        int code = 0;
        const std::string out = dv2test::runCommand(
            std::string(py) + " " + dv2test::outPath("csv_check.py") + " " + path + " " + std::to_string(int(k.delimiter)), &code);
        ASSERT_EQ(code, 0) << out;
        EXPECT_EQ(mine, out) << k.text;
    }
}

TEST(FreeTable, ExportThreeFormats) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    FreeTableDef def = grid(3, 3, 0.0);
    def.caption = "Таблица";
    def.cells = {{"Поз.", "Наименование", "Кол."}, {"1", "Болт М8", "4"}, {"", "Гайка", "4"}};
    def.merges = {{1, 0, 2, 1}};
    for (const std::string layer : {std::string(), std::string("TAB")}) {
        Drawing d = makeDrawing();
        def.layer = layer;
        draw(d, def);
        const std::size_t lines = segments(d).size();
        const auto dxf = writeDxf(d).value();
        const auto parsed = dv2test::parseDxf(dxf);
        std::size_t count = 0;
        for (const auto& o : *parsed.section("ENTITIES"))
            if (o.type == "LINE") {
                ++count;
                if (!layer.empty()) EXPECT_EQ(o.first(8).value_or(""), "TAB");
            }
        EXPECT_EQ(count, lines);
        PdfOptions po;
        po.font = font;
        const auto pdf = writePdf(d, po).value();
        dv2test::parsePdf(pdf);
        const auto svg = writeSvg(d).value();
        const std::string tag = layer.empty() ? "default" : "layer";
        ASSERT_TRUE(saveToFile(dv2test::outPath("free_table_" + tag + ".dxf"), dxf).ok());
        ASSERT_TRUE(saveToFile(dv2test::outPath("free_table_" + tag + ".pdf"), pdf).ok());
        ASSERT_TRUE(saveToFile(dv2test::outPath("free_table_" + tag + ".svg"), svg).ok());
        EXPECT_NE(svg.find("Наименование"), std::string::npos);
        const char* py = std::getenv("BENDCORE_PYTHON_EZDXF");
        if (!py || !*py) continue;
        const std::string script =
            "import sys, ezdxf, pypdf\n"
            "doc = ezdxf.readfile(sys.argv[1])\n"
            "t = [ezdxf.decode_dxf_unicode(e.dxf.text) for e in doc.modelspace().query('TEXT')]\n"
            "p = pypdf.PdfReader(sys.argv[2]).pages[0].extract_text()\n"
            "print(len(doc.audit().errors), len(doc.modelspace().query('LINE')), all(x in t for x in ('Наименование', 'Болт М8', 'Гайка', 'Таблица')),\n"
            "      all(x in p for x in ('Наименование', 'Болт', 'Гайка')))\n";
        ASSERT_TRUE(saveToFile(dv2test::outPath("free_table_check.py"), script).ok());
        int code = 0;
        const std::string out = dv2test::runCommand(std::string(py) + " " + dv2test::outPath("free_table_check.py") + " " +
                                                        dv2test::outPath("free_table_" + tag + ".dxf") + " " +
                                                        dv2test::outPath("free_table_" + tag + ".pdf"),
                                                    &code);
        ASSERT_EQ(code, 0) << out;
        EXPECT_EQ(out, "0 " + std::to_string(lines) + " True True\n");
    }
    // A hidden layer: nothing in PDF and SVG, frozen in DXF.
    Drawing d = makeDrawing();
    def.layer = "TAB";
    draw(d, def);
    Layer l = *d.findLayer("TAB");
    l.visible = false;
    ASSERT_TRUE(d.setLayer(l).ok());
    EXPECT_EQ(writeSvg(d).value().find("Наименование"), std::string::npos);
    const auto dxf = dv2test::parseDxf(writeDxf(d).value());
    bool frozen = false;
    for (const auto& o : *dxf.section("TABLES"))
        if (o.type == "LAYER" && o.first(2).value_or("") == "TAB") frozen = (std::stoi(o.first(70).value_or("0")) & 1) != 0;
    EXPECT_TRUE(frozen);
}
