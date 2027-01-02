// Free tables on the sheet of a drawing document (W2-6, docs/drawing/SHEET_TABLES.md): stack in the corner,
// properties, format, undo, transfer to columns and sheets, export. A3 landscape ESKD: frame x 20..415,
// y 5..292, title block 55 mm high (trTop 60), margin 15; the capacity of a column of tables is
// (292 - 15) - (60 + 15) - 60 = 142 mm.

#include "test_drawing_document_support.hpp"

#include <bendcore/drawing_v2/export.hpp>
#include <bendcore/drawing_v2/sheet_items.hpp>

#include <gtest/gtest.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>

using namespace ddtest;
using annotations::FreeTableDef;
using annotations::TableOverflow;
using annotations::TablePlacement;

namespace {

FreeTableDef table(int dataRows, std::vector<double> widths) {
    FreeTableDef d;
    d.columnWidths = widths;
    std::vector<std::string> head;
    for (std::size_t c = 0; c < widths.size(); ++c) head.push_back("G" + std::to_string(c + 1));
    d.cells.push_back(head);
    for (int r = 1; r <= dataRows; ++r) {
        std::vector<std::string> row(widths.size());
        row[0] = "row" + std::to_string(r);
        d.cells.push_back(row);
    }
    return d;
}

DrawingDocument sheets(int n, const Vec3& toward = {0, 0, 1}) {
    DrawingDocument d;
    for (int i = 1; i <= n; ++i) {
        SheetDef sd;
        sd.id = "S" + std::to_string(i);
        sd.format = {GostFormat::A3, 1, Orientation::Landscape};
        if (i == 1) {
            ViewDef f;
            f.id = "F";
            f.toward = toward;
            f.right = {1, 0, 0};
            sd.views = {f};
        }
        d.sheets().push_back(std::move(sd));
    }
    return d;
}

void add(DrawingDocument& d, const std::string& id, FreeTableDef def, std::size_t sheet = 0) {
    d.sheets()[sheet].freeTables.push_back({id, std::move(def)});
}

ModelSnapshot flange() {
    static auto part = makeFlange();
    return snapshotPart(*part, {"РД.03", "Фланец", "Сталь 20", 7850}).value();
}

UpdateReport update(DrawingDocument& d) {
    const ModelSnapshot m = flange();
    views::ViewCache cache;
    auto rep = d.update(m, cache);
    EXPECT_TRUE(rep.ok()) << (rep.ok() ? "" : rep.error().message);
    return rep.ok() ? rep.value() : UpdateReport{};
}

bool has(const std::vector<std::string>& list, const std::string& part) {
    return std::any_of(list.begin(), list.end(), [&](const std::string& s) { return s.find(part) != std::string::npos; });
}

// Extent of the table lines and texts of a drawing whose y lies above the views' area.
std::vector<Text> textsOf(const Drawing& d) {
    std::vector<Text> out;
    for (const Entity& e : d.entities())
        if (const auto* t = std::get_if<Text>(&e.geometry)) out.push_back(*t);
    return out;
}

const Text* textAt(const std::vector<Text>& ts, const std::string& s) {
    for (const Text& t : ts)
        if (t.utf8 == s) return &t;
    return nullptr;
}

int dataRows(const ComputedFreeTable& t) {
    int n = 0;
    for (const TablePart& p : t.parts) n += p.lastRow - p.firstRow + 1;
    return n;
}

}  // namespace

TEST(DrawingDocumentFreeTables, StackInTheCorner) {
    DrawingDocument d = sheets(1);
    add(d, "TB1", table(4, {20, 30, 30, 20}));
    add(d, "TB2", table(1, {20, 20}));
    update(d);
    const ComputedSheet& cs = d.computedSheets().at(0);
    ASSERT_EQ(cs.freeTables.size(), 2u);
    ASSERT_EQ(cs.freeTables[0].parts.size(), 1u);
    EXPECT_NEAR(cs.freeTables[0].parts[0].offset, 0.0, 1e-9);
    EXPECT_NEAR(cs.freeTables[0].parts[0].height, 35.0, 1e-9);
    EXPECT_NEAR(cs.freeTables[1].parts[0].offset, 38.0, 1e-9);
    const auto drawn = d.render(nullptr).value();
    bool left = false, bottom = false, second = false;
    for (const Entity& e : drawn.at(0).entities())
        if (const auto* l = std::get_if<LineSeg>(&e.geometry)) {
            left = left || (std::abs(l->a.x - 315.0) < 1e-9 && std::abs(l->b.x - 315.0) < 1e-9);
            bottom = bottom || (std::abs(l->a.y - 257.0) < 1e-9 && std::abs(l->a.x - 315.0) < 1e-9);
            second = second || (std::abs(l->a.y - 254.0) < 1e-9 && std::abs(l->a.x - 375.0) < 1e-9);
        }
    EXPECT_TRUE(left);
    EXPECT_TRUE(bottom);
    EXPECT_TRUE(second);
}

TEST(DrawingDocumentFreeTables, PropertiesOfTheSheet) {
    DrawingDocument d = sheets(3);
    d.model().properties = {"РД.03", "Фланец", "Сталь 20", 7850};
    FreeTableDef t = table(1, {60, 60});
    t.cells[0] = {"{designation}-{sheet}/{sheets}", "{name}"};
    t.cells[1] = {"{material}", "{nope}"};
    add(d, "TB1", t, 1);
    const UpdateReport rep = update(d);
    EXPECT_TRUE(has(rep.warnings, "sheet 'S2', table 'TB1': unknown property 'nope'"));
    const auto& def = d.computedSheets().at(1).freeTables.at(0).def;
    EXPECT_EQ(def.cells[0][0], "РД.03-2/3");
    EXPECT_EQ(def.cells[0][1], "Фланец");
    EXPECT_EQ(def.cells[1][0], "Сталь 20");
    EXPECT_EQ(def.cells[1][1], "{nope}");
    d.sheets()[1].freeTables[0].def.cells[1][0] = "{scale}";
    const ModelSnapshot m = flange();
    views::ViewCache cache;
    auto bad = d.update(m, cache);
    ASSERT_FALSE(bad.ok());
    EXPECT_NE(bad.error().message.find("'scale' is not available"), std::string::npos);
}

TEST(DrawingDocumentFreeTables, FileFormatAndUndo) {
    DrawingDocument d = sheets(1);
    FreeTableDef t = table(2, {0, 30});
    t.caption = "Крепёж";
    t.merges = {{1, 1, 2, 1}};
    t.align = {HAlign::Left, HAlign::Right};
    t.overflow = TableOverflow::Columns;
    t.layer = "TAB";
    add(d, "TB1", t);
    FreeTableDef at = table(1, {20});
    at.placement = TablePlacement::At;
    at.at = {100, 200};
    add(d, "TB2", at);
    const std::string text = d.toJson().value();
    const auto j = nlohmann::json::parse(text);
    EXPECT_GE(DrawingDocument::kFormatVersion, DrawingDocument::kFmtFreeTables);
    EXPECT_EQ(j.at("version"), DrawingDocument::kFormatVersion);
    const auto& list = j.at("sheets")[0].at("freeTables");
    EXPECT_FALSE(list[0].contains("headerRows"));
    EXPECT_FALSE(list[0].contains("textHeight"));
    EXPECT_FALSE(list[0].contains("placement"));
    EXPECT_FALSE(list[1].contains("overflow"));
    EXPECT_EQ(list[1].at("at"), nlohmann::json::array({100.0, 200.0}));
    const auto back = DrawingDocument::fromJson(text);
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value().toJson().value(), text);
    auto old = j;
    old["version"] = DrawingDocument::kFmtFreeTables - 1;
    auto refused = DrawingDocument::fromJson(old.dump());
    ASSERT_FALSE(refused.ok());
    EXPECT_NE(refused.error().message.find("free tables need format version " + std::to_string(DrawingDocument::kFmtFreeTables)),
              std::string::npos)
        << refused.error().message;

    DrawingHistory history;
    history.record(captureEditState(d), "remove a table");
    EXPECT_EQ(document::eraseSheetItem(d.sheets()[0], "TB1"), 1u);
    ASSERT_TRUE(history.undo(d).ok());
    EXPECT_EQ(d.toJson().value(), text);
    ASSERT_TRUE(history.redo(d).ok());
    EXPECT_EQ(d.sheets()[0].freeTables.size(), 1u);
    // A table is not bound to a view: removing the view leaves it.
    EXPECT_EQ(document::eraseSheetItemsOfViews(d.sheets()[0], {"F"}), 0u);
}

TEST(DrawingDocumentFreeTables, ColumnsOfOneSheet) {
    DrawingDocument d = sheets(1);
    FreeTableDef t = table(40, {20, 20, 20});
    t.overflow = TableOverflow::Columns;
    add(d, "TB1", t);
    const UpdateReport rep = update(d);
    EXPECT_FALSE(has(rep.warnings, "TB1"));
    const ComputedSheet& cs = d.computedSheets().at(0);
    const auto& parts = cs.freeTables.at(0).parts;
    // 19 rows without a caption (7 + 19*7 = 140), then 18 with the caption of a continuation (8 + 7 + 126 = 141).
    ASSERT_EQ(parts.size(), 3u);
    const int counts[] = {19, 18, 3};
    for (int k = 0; k < 3; ++k) {
        EXPECT_EQ(parts[std::size_t(k)].column, k);
        EXPECT_EQ(parts[std::size_t(k)].lastRow - parts[std::size_t(k)].firstRow + 1, counts[k]);
    }
    EXPECT_EQ(parts[0].caption, "");
    EXPECT_EQ(parts[1].caption, "Продолжение таблицы");
    // Right edge of column k: 415 - k*(60 + 3); the header texts are the middles of the columns.
    const auto drawn = d.render(nullptr).value();
    std::vector<double> x;
    for (const Text& tx : textsOf(drawn.at(0)))
        if (tx.utf8 == "G1") x.push_back(tx.position.x);
    ASSERT_EQ(x.size(), 3u);
    for (int k = 0; k < 3; ++k) EXPECT_NEAR(x[std::size_t(k)], 415.0 - 63.0 * k - 50.0, 1e-9);
    // Every row is drawn once.
    const auto texts = textsOf(drawn.at(0));
    for (int r = 1; r <= 40; ++r)
        EXPECT_EQ(std::count_if(texts.begin(), texts.end(), [&](const Text& t) { return t.utf8 == "row" + std::to_string(r); }), 1) << r;
    // The views stay below the band of the tallest column (141 + 3 mm).
    const views::Box2 b = cs.views.at(0).sheetView.sheetBounds();
    EXPECT_LE(b.maxY, 292.0 - 15.0 - 144.0 + 1e-6);
}

TEST(DrawingDocumentFreeTables, FollowingSheets) {
    FreeTableDef t = table(100, {50, 50});
    t.overflow = TableOverflow::Sheets;
    t.cells[0][1] = "{sheet}/{sheets}";
    DrawingDocument d = sheets(3);
    add(d, "TB1", t);
    const UpdateReport rep = update(d);
    EXPECT_EQ(rep.tableSheetsNeeded, 0);
    // Two columns fit beside 100 mm of views: 19 + 18, then 18 + 18, then 18 + 9.
    const auto& s1 = d.computedSheets().at(0).freeTables.at(0);
    const auto& s2 = d.computedSheets().at(1).carriedTables.at(0);
    const auto& s3 = d.computedSheets().at(2).carriedTables.at(0);
    EXPECT_EQ(dataRows(s1), 37);
    EXPECT_EQ(dataRows(s2), 36);
    EXPECT_EQ(dataRows(s3), 27);
    EXPECT_EQ(s1.parts.size(), 2u);
    for (const auto* s : {&s2, &s3})
        for (const TablePart& p : s->parts) EXPECT_EQ(p.caption, "Продолжение таблицы");
    EXPECT_EQ(s2.def.cells[0][1], "2/3");
    EXPECT_EQ(s3.def.cells[0][1], "3/3");
    const auto drawn = d.render(nullptr).value();
    std::size_t rows = 0;
    for (const Drawing& page : drawn)
        for (const Text& tx : textsOf(page)) rows += tx.utf8.rfind("row", 0) == 0 ? 1 : 0;
    EXPECT_EQ(rows, 100u);
    EXPECT_NE(textAt(textsOf(drawn.at(1)), "2/3"), nullptr);

    // A table of the second sheet stands below the transferred rows.
    add(d, "TB2", table(1, {20}), 1);
    update(d);
    const auto& carried = d.computedSheets().at(1).carriedTables.at(0);
    EXPECT_NEAR(d.computedSheets().at(1).freeTables.at(0).parts.at(0).offset, carried.parts.at(0).height + 3.0, 1e-9);

    // Without the following sheets: 63 rows are left, a sheet takes 36: two more sheets.
    DrawingDocument one = sheets(1);
    add(one, "TB1", t);
    const UpdateReport r1 = update(one);
    EXPECT_EQ(r1.tableSheetsNeeded, 2);
    EXPECT_TRUE(has(r1.warnings, "table 'TB1' needs more sheets: 2"));
}

TEST(DrawingDocumentFreeTables, NoTransferAndThePoint) {
    DrawingDocument d = sheets(1);
    add(d, "TB1", table(25, {20}));  // 26*7 = 182 > 142
    FreeTableDef at = table(40, {20});
    at.placement = TablePlacement::At;
    at.at = {30, 100};
    add(d, "TB2", at);
    const UpdateReport rep = update(d);
    EXPECT_TRUE(has(rep.warnings, "table 'TB1' does not fit the frame"));
    EXPECT_TRUE(has(rep.warnings, "table 'TB2' does not fit the frame"));
    EXPECT_EQ(d.computedSheets().at(0).freeTables.at(0).parts.size(), 1u);
    ASSERT_TRUE(d.render(nullptr).ok());
    d.sheets()[0].freeTables[1].def.at = {500, 100};
    EXPECT_FALSE(d.validate().ok());
}

// A coordinate table too long for the frame was an error; now it goes to columns.
TEST(DrawingDocumentFreeTables, CoordinateTableInColumns) {
    DrawingDocument d = sheets(1);
    const ModelSnapshot m = flange();
    auto hole = [&](int k) {
        const double a = k * 60.0 * 3.14159265358979323846 / 180.0;
        return anchorOn(m, bendcore::modeling::ElementKind::Edge, circleEdge(m, {47.5 * std::cos(a), 47.5 * std::sin(a), 12}, 5, 1e-5),
                        annotations::AnchorKind::Center);
    };
    CoordinateTableItem ct;
    ct.id = "CT1";
    ct.view = "F";
    ct.def.origin = hole(0);
    for (int i = 0; i < 45; ++i) ct.def.points.push_back(hole(i % 6));  // 46 rows of 7 mm + caption: 330 mm
    d.sheets()[0].coordinateTables.push_back(ct);
    views::ViewCache cache;
    auto rep = d.update(m, cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    const ComputedSheet& cs = d.computedSheets().at(0);
    const auto it = cs.tableFlows.find("coordinate:0");
    ASSERT_NE(it, cs.tableFlows.end());
    ASSERT_GE(it->second.size(), 3u);
    int rows = 0;
    for (const TablePart& p : it->second) rows += p.lastRow - p.firstRow + 1;
    EXPECT_EQ(rows, 45);
    auto drawn = d.render(nullptr);
    ASSERT_TRUE(drawn.ok()) << drawn.error().message;
}

TEST(DrawingDocumentFreeTables, ExportOfEverySheet) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    FreeTableDef t = table(100, {50, 50});
    t.overflow = TableOverflow::Sheets;
    DrawingDocument d = sheets(3);
    add(d, "TB1", t);
    update(d);
    const auto drawn = d.render(font).value();
    ASSERT_EQ(drawn.size(), 3u);
    const int expected[] = {37, 36, 27};
    for (int i = 0; i < 3; ++i) {
        const std::string base = dv2test::outPath("free_tables_s" + std::to_string(i + 1));
        PdfOptions po;
        po.font = font;
        ASSERT_TRUE(saveToFile(base + ".dxf", writeDxf(drawn[std::size_t(i)]).value()).ok());
        ASSERT_TRUE(saveToFile(base + ".pdf", writePdf(drawn[std::size_t(i)], po).value()).ok());
        ASSERT_TRUE(saveToFile(base + ".svg", writeSvg(drawn[std::size_t(i)]).value()).ok());
        dv2test::parsePdf(dv2test::readFile(base + ".pdf"));
        const DxfContent dxf = readDxf(base + ".dxf");
        EXPECT_EQ(std::count_if(dxf.texts.begin(), dxf.texts.end(), [](const std::string& s) { return s.rfind("row", 0) == 0; }),
                  expected[i])
            << i;
        EXPECT_EQ(ezdxfCheck(base + ".dxf", "row" + std::to_string(i == 0 ? 1 : i == 1 ? 38 : 74)), "");
    }
}
