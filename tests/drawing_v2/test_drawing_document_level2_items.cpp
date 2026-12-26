// Sheet items of format v5 wired into the document: coordinate table, simplified hole notes, general
// tolerances in the technical requirements, ordinate dimension groups. Reference: the flange of
// docs/modeling/REFERENCE_PARTS.md (N = 6 holes d = 10 on a circle BC/2 = 47,5, first on the x axis; centre
// bore d0 = 40), viewed from above (view y = model y). The expected numbers are the construction formulas.

#include "test_drawing_document_support.hpp"

#include <bendcore/drawing_v2/export.hpp>

#include <gtest/gtest.h>

#include <nlohmann/json.hpp>

#include <cmath>
#include <filesystem>

using namespace ddtest;
using bendcore::modeling::ElementKind;
using annotations::AnchorKind;
using annotations::DimensionType;

namespace {

constexpr double kPi = 3.14159265358979323846;

struct Items {
    std::unique_ptr<bendcore::modeling::PartDocument> part = makeFlange();
    ModelSnapshot m = snapshotPart(*part, {"РД.03", "Фланец", "Сталь 20", 7850}).value();
    DrawingDocument d;
    Items() {
        SheetDef sd;
        sd.id = "S1";
        sd.format = {GostFormat::A3, 1, Orientation::Landscape};
        ViewDef f;
        f.id = "F";
        f.toward = {0, 0, 1};
        f.right = {1, 0, 0};
        sd.views = {f};
        d.sheets().push_back(std::move(sd));
        SheetDef& s = d.sheets()[0];
        // Coordinate table: origin - the centre of the disc, points - the holes at 0, 60 and 180 degrees.
        CoordinateTableItem ct;
        ct.id = "CT1";
        ct.view = "F";
        ct.def.origin = centre();
        ct.def.points = {hole(0), hole(60), hole(180)};
        s.coordinateTables.push_back(ct);
        HoleNotesItem hn;
        hn.id = "HN1";
        hn.view = "F";
        s.holeNotes.push_back(hn);
        s.generalTolerances = annotations::GeneralTolerances{};  // class m
        // Ordinates of the holes at 0 and 180 degrees from the centre along x, one group.
        const annotations::DimensionDef proto = [&] {
            annotations::DimensionDef def;
            def.type = DimensionType::Ordinate;
            def.offset = 12;
            def.offsetFrom = {centre(), hole(0), hole(180)};
            return def;
        }();
        for (int i = 0; i < 2; ++i) {
            DimensionItem di = dimension("o" + std::to_string(i), "F", DimensionType::Ordinate, {centre(), hole(i == 0 ? 0 : 180)}, 12);
            di.def.offsetFrom = proto.offsetFrom;
            di.group = "G1";
            di.groupMode = DimensionGroupMode::Ordinate;
            s.dimensions.push_back(std::move(di));
        }
    }
    annotations::Anchor centre() const {
        return anchorOn(m, ElementKind::Edge, circleEdge(m, {0, 0, 12}, 60), AnchorKind::Center);
    }
    annotations::Anchor hole(double deg) const {
        const double a = deg * kPi / 180;
        return anchorOn(m, ElementKind::Edge, circleEdge(m, {47.5 * std::cos(a), 47.5 * std::sin(a), 12}, 5), AnchorKind::Center);
    }
};

}  // namespace

TEST(DrawingDocumentLevel2Items, ValuesFromModelAndRecomputeOnChange) {
    Items s;
    views::ViewCache cache;
    auto rep = s.d.update(s.m, cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    ASSERT_TRUE(rep.value().dangling.empty()) << rep.value().dangling.front();
    const auto& cs = s.d.computedSheets().at(0);
    ASSERT_EQ(cs.coordinateTables.size(), 1u);
    ASSERT_TRUE(cs.coordinateTables[0]);
    const auto& t = *cs.coordinateTables[0];
    ASSERT_EQ(t.rows.size(), 3u);
    // Point k of the bolt circle: (R cos a, R sin a) from the centre, R = BC / 2 = 47,5.
    const double angles[3] = {0, 60, 180};
    for (int i = 0; i < 3; ++i) {
        EXPECT_EQ(t.rows[i].mark, std::to_string(i + 1));
        EXPECT_NEAR(t.rows[i].x, 47.5 * std::cos(angles[i] * kPi / 180), 1e-6) << i;
        EXPECT_NEAR(t.rows[i].y, 47.5 * std::sin(angles[i] * kPi / 180), 1e-6) << i;
    }
    // Hole notes: six holes d = 10 and the bore d0 = 40; the through word is dropped.
    ASSERT_TRUE(cs.holeNotes[0]);
    std::vector<std::string> notes;
    for (const auto& n : annotations::simplifiedHoleNotes(*cs.holeNotes[0])) notes.push_back(n.text);
    EXPECT_NE(std::find(notes.begin(), notes.end(), "6 отв. ⌀10"), notes.end());
    EXPECT_NE(std::find(notes.begin(), notes.end(), "⌀40"), notes.end());
    // Ordinates from the centre: R and -R, associative.
    EXPECT_NEAR(dimensionResult(s.d, "S1", "o0")->value, 47.5, 1e-6);
    EXPECT_NEAR(std::abs(dimensionResult(s.d, "S1", "o1")->value), 47.5, 1e-6);
    // BC 95 -> 100: the holes move out, the table and the ordinates follow.
    setVariable(*s.part, "BC", 100);
    ASSERT_TRUE(s.part->rebuild().failed.empty());
    s.m = snapshotPart(*s.part, {"РД.03", "Фланец", "Сталь 20", 7850}).value();
    rep = s.d.update(s.m, cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    EXPECT_TRUE(rep.value().dangling.empty());
    const auto& t2 = *s.d.computedSheets().at(0).coordinateTables[0];
    EXPECT_NEAR(t2.rows[1].x, 50.0 * std::cos(kPi / 3), 1e-6);
    EXPECT_NEAR(t2.rows[1].y, 50.0 * std::sin(kPi / 3), 1e-6);
    EXPECT_NEAR(dimensionResult(s.d, "S1", "o0")->value, 50.0, 1e-6);
}

TEST(DrawingDocumentLevel2Items, SaveLoadKeepsEveryItem) {
    Items s;
    auto js = s.d.toJson();
    ASSERT_TRUE(js.ok()) << js.error().message;
    const auto j = nlohmann::json::parse(js.value());
    const auto& sheet = j.at("sheets")[0];
    EXPECT_EQ(sheet.at("coordinateTables")[0].at("points").size(), 3u);
    EXPECT_EQ(sheet.at("holeNotes")[0].at("id"), "HN1");
    EXPECT_EQ(sheet.at("generalTolerances").at("linear"), "m");
    EXPECT_FALSE(sheet.at("generalTolerances").contains("geometric"));
    EXPECT_EQ(sheet.at("dimensions")[0].at("groupMode"), "ordinate");
    auto back = DrawingDocument::fromJson(js.value());
    ASSERT_TRUE(back.ok()) << back.error().message;
    const SheetDef& b = back.value().sheets()[0];
    ASSERT_EQ(b.coordinateTables.size(), 1u);
    EXPECT_EQ(b.coordinateTables[0].def.points.size(), 3u);
    EXPECT_EQ(b.coordinateTables[0].def.decimals, 2);
    ASSERT_EQ(b.holeNotes.size(), 1u);
    ASSERT_TRUE(b.generalTolerances.has_value());
    EXPECT_EQ(b.generalTolerances->linear, annotations::LinearToleranceClass::M);
    EXPECT_EQ(b.dimensions[1].groupMode, DimensionGroupMode::Ordinate);
    EXPECT_EQ(back.value().toJson().value(), js.value());
    // The class with geometric tolerances and the IT14 line survive.
    Items g;
    g.d.sheets()[0].generalTolerances = annotations::GeneralTolerances{annotations::LinearToleranceClass::C, true,
                                                                       annotations::GeometricToleranceClass::L, true};
    auto gj = g.d.toJson();
    ASSERT_TRUE(gj.ok());
    auto gb = DrawingDocument::fromJson(gj.value());
    ASSERT_TRUE(gb.ok()) << gb.error().message;
    const auto& gt = *gb.value().sheets()[0].generalTolerances;
    EXPECT_EQ(gt.linear, annotations::LinearToleranceClass::C);
    EXPECT_TRUE(gt.withGeometric);
    EXPECT_EQ(gt.geometric, annotations::GeometricToleranceClass::L);
    EXPECT_TRUE(gt.includeIt14Line);
}

TEST(DrawingDocumentLevel2Items, OlderFilesAndBadItemsAreRefused) {
    Items s;
    const auto base = nlohmann::json::parse(s.d.toJson().value());
    for (const char* key : {"coordinateTables", "holeNotes", "generalTolerances"}) {
        auto j = base;
        j["version"] = 4;
        for (const char* other : {"coordinateTables", "holeNotes", "generalTolerances"})
            if (std::string(other) != key) j["sheets"][0].erase(other);
        j["sheets"][0]["dimensions"] = nlohmann::json::array();
        auto r = DrawingDocument::fromJson(j.dump());
        ASSERT_FALSE(r.ok()) << key;
        EXPECT_NE(r.error().message.find("format version 5"), std::string::npos) << key << ": " << r.error().message;
    }
    // Group mode ordinate in a v4 file.
    auto j = base;
    j["version"] = 4;
    for (const char* key : {"coordinateTables", "holeNotes", "generalTolerances"}) j["sheets"][0].erase(key);
    for (auto& dj : j["sheets"][0]["dimensions"]) {
        dj["type"] = "horizontal";
        dj.erase("ordinateY");
    }
    auto r = DrawingDocument::fromJson(j.dump());
    ASSERT_FALSE(r.ok());
    EXPECT_NE(r.error().message.find("needs format version 5"), std::string::npos) << r.error().message;
    // validate(): unknown view, empty point list, a view that cannot carry the items.
    Items bad;
    bad.d.sheets()[0].coordinateTables[0].view = "nope";
    EXPECT_FALSE(bad.d.validate().ok());
    Items none;
    none.d.sheets()[0].coordinateTables[0].def.points.clear();
    EXPECT_FALSE(none.d.validate().ok());
    Items iso;
    iso.d.sheets()[0].views[0].kind = ViewKind::Axonometric;
    EXPECT_FALSE(iso.d.validate().ok());
    Items dup;
    dup.d.sheets()[0].holeNotes[0].id = "CT1";
    EXPECT_FALSE(dup.d.validate().ok());
    // A file from the future stays an error.
    auto f = base;
    f["version"] = DrawingDocument::kFormatVersion + 1;
    EXPECT_FALSE(DrawingDocument::fromJson(f.dump()).ok());
}

TEST(DrawingDocumentLevel2Items, DanglingWhenTheElementIsGoneAndExportCarriesTheItems) {
    Items s;
    views::ViewCache cache;
    ASSERT_TRUE(s.d.update(s.m, cache).ok());
    auto sheets = s.d.render(dv2test::systemFont());
    ASSERT_TRUE(sheets.ok()) << sheets.error().message;
    const std::string dir = dv2test::outPath("level2_items_doc");
    std::filesystem::create_directories(dir);
    // DXF: point numbers, the table header and rows, the hole note, the general tolerances line.
    ASSERT_TRUE(saveToFile(dir + "/items.dxf", writeDxf(sheets.value()[0]).value()).ok());
    const DxfContent dxf = readDxf(dir + "/items.dxf");
    for (const char* text : {"1", "2", "3", "X", "Y", "6 отв. ⌀10", "Общие допуски по ГОСТ 30893.1-m", "Таблица координат"})
        EXPECT_TRUE(hasText(dxf, text)) << text;
    // SVG and PDF carry the same texts.
    auto svg = writeSvg(sheets.value()[0], SvgOptions{});
    ASSERT_TRUE(svg.ok()) << svg.error().message;
    for (const char* text : {"6 отв. ⌀10", "Общие допуски по ГОСТ 30893.1-m", "Таблица координат"})
        EXPECT_NE(svg.value().find(text), std::string::npos) << text;
    auto pdf = writePdf(sheets.value()[0], PdfOptions{});
    ASSERT_TRUE(pdf.ok()) << pdf.error().message;
    EXPECT_EQ(pdf.value().rfind("%PDF-", 0), 0u);
    ASSERT_TRUE(saveToFile(dir + "/items.pdf", pdf.value()).ok());
#ifdef BENDCORE_PDFTOTEXT
    int code = 0;
    const std::string out = dv2test::runCommand(std::string(BENDCORE_PDFTOTEXT) + " -enc UTF-8 " + dir + "/items.pdf - 2>&1", &code);
    EXPECT_EQ(code, 0) << out;
    // The GOST stroke font draws the text as paths: the PDF carries no extractable text, the page exists.
    EXPECT_TRUE(out.empty() || out.find("Error") == std::string::npos) << out;
#endif
    // A model without the holes: the table, the notes and the ordinates go dangling with a reason.
    auto plain = makeBracket();
    const ModelSnapshot other = snapshotPart(*plain, {"РД.01", "Кронштейн", "Сталь 45", 7850}).value();
    auto rep = s.d.update(other, cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    EXPECT_FALSE(s.d.computedSheets().at(0).coordinateTables[0].has_value());
    EXPECT_FALSE(rep.value().dangling.empty());
    EXPECT_EQ(dimensionResult(s.d, "S1", "o0")->state, annotations::DimensionState::Dangling);
}
