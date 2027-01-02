// Dimensions level 2 in the drawing document (format v5): items survive save/load, are recomputed
// from the model after a parameter change, go dangling with a reason when the element is gone, are
// refused in files older than v5 with a diagnosed error, and are exported to DXF. Reference: the flange
// of docs/modeling/REFERENCE_PARTS.md (N holes d = 10 on a circle BC/2 = 47,5, first on the x axis).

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

struct L2Setup {
    std::unique_ptr<bendcore::modeling::PartDocument> part = makeFlange();
    ModelSnapshot m = snapshotPart(*part, {"РД.03", "Фланец", "Сталь 20", 7850}).value();
    DrawingDocument d;
    L2Setup() {
        SheetDef sd;
        sd.id = "S1";
        sd.format = {GostFormat::A3, 1, Orientation::Landscape};
        ViewDef f;
        f.id = "F";
        ViewDef t;
        t.id = "T";
        t.kind = ViewKind::Projected;
        t.parent = "F";
        t.side = views::SheetSide::Below;
        sd.views = {f, t};
        d.sheets().push_back(std::move(sd));
        add();
    }
    annotations::Anchor hole(double deg) const {
        const double a = deg * kPi / 180;
        return anchorOn(m, ElementKind::Edge, circleEdge(m, {47.5 * std::cos(a), 47.5 * std::sin(a), 12}, 5), AnchorKind::Center);
    }
    void add() {
        auto& dims = d.sheets()[0].dimensions;
        auto centre = anchorOn(m, ElementKind::Edge, circleEdge(m, {0, 0, 12}, 60), AnchorKind::Center);
        DimensionItem cd = dimension("cd", "T", DimensionType::CircleDistance, {hole(180), hole(0)}, 8);
        cd.def.circleMode = annotations::CircleDistanceMode::Nearest;
        dims.push_back(cd);
        DimensionItem ord = dimension("ord", "T", DimensionType::Ordinate, {centre, hole(0)}, 12);
        ord.def.notation = annotations::DimensionNotation::Depth;
        dims.push_back(ord);
        DimensionItem half = dimension("half", "T", DimensionType::Horizontal, {centre, hole(0)}, -10);
        half.def.half = true;
        half.def.arrows = annotations::ArrowPlacement::Outside;
        half.def.textPlacement = annotations::TextPlacement::Extension;
        dims.push_back(half);
    }
};

}  // namespace

TEST(DrawingDocumentDimensionsLevel2, ValuesFromModelAndRecomputeOnChange) {
    L2Setup s;
    views::ViewCache cache;
    auto rep = s.d.update(s.m, cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    ASSERT_TRUE(rep.value().dangling.empty()) << rep.value().dangling.front();
    // BC = 95 (two holes on the x axis, d = 10): nearest gap 95 - 5 - 5 = 85; the ordinate of the hole from the
    // centre is BC/2 = 47.5; the half dimension is twice that, 95.
    EXPECT_NEAR(dimensionResult(s.d, "S1", "cd")->value, 85.0, 1e-6);
    EXPECT_NEAR(dimensionResult(s.d, "S1", "ord")->value, 47.5, 1e-6);
    EXPECT_NEAR(dimensionResult(s.d, "S1", "half")->value, 95.0, 1e-6);
    EXPECT_EQ(dimensionResult(s.d, "S1", "ord")->text, "глуб. 47,5");
    // BC 95 -> 100: the holes move out (the reference parts name the variable BC).
    setVariable(*s.part, "BC", 100);
    ASSERT_TRUE(s.part->rebuild().failed.empty());
    s.m = snapshotPart(*s.part, {"РД.03", "Фланец", "Сталь 20", 7850}).value();
    rep = s.d.update(s.m, cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    EXPECT_TRUE(rep.value().dangling.empty());
    EXPECT_NEAR(dimensionResult(s.d, "S1", "cd")->value, 90.0, 1e-6);
    EXPECT_NEAR(dimensionResult(s.d, "S1", "ord")->value, 50.0, 1e-6);
    EXPECT_NEAR(dimensionResult(s.d, "S1", "half")->value, 100.0, 1e-6);
}

TEST(DrawingDocumentDimensionsLevel2, SaveLoadKeepsEveryField) {
    L2Setup s;
    auto js = s.d.toJson();
    ASSERT_TRUE(js.ok()) << js.error().message;
    const auto j = nlohmann::json::parse(js.value());
    EXPECT_EQ(j.at("version"), DrawingDocument::kFormatVersion);
    EXPECT_GE(DrawingDocument::kFormatVersion, 5);
    const auto& ds = j.at("sheets")[0].at("dimensions");
    EXPECT_EQ(ds[0].at("type"), "circleDistance");
    EXPECT_EQ(ds[0].at("circleMode"), "nearest");
    EXPECT_EQ(ds[1].at("type"), "ordinate");
    EXPECT_EQ(ds[1].at("notation"), "depth");
    EXPECT_FALSE(ds[1].contains("half"));  // optional fields are written only when set
    EXPECT_TRUE(ds[2].at("half").get<bool>());
    EXPECT_EQ(ds[2].at("arrows"), "outside");
    EXPECT_EQ(ds[2].at("textPlacement"), "extension");
    auto back = DrawingDocument::fromJson(js.value());
    ASSERT_TRUE(back.ok()) << back.error().message;
    const auto& b = back.value().sheets()[0].dimensions;
    ASSERT_EQ(b.size(), 3u);
    EXPECT_EQ(b[0].def.circleMode, annotations::CircleDistanceMode::Nearest);
    EXPECT_EQ(b[1].def.notation, annotations::DimensionNotation::Depth);
    EXPECT_TRUE(b[2].def.half);
    EXPECT_EQ(b[2].def.arrows, annotations::ArrowPlacement::Outside);
    EXPECT_EQ(b[2].def.textPlacement, annotations::TextPlacement::Extension);
    EXPECT_EQ(back.value().toJson().value(), js.value());
}

TEST(DrawingDocumentDimensionsLevel2, OlderFileWithLevel2ContentIsRefused) {
    L2Setup s;
    auto j = nlohmann::json::parse(s.d.toJson().value());
    // A v4 file cannot carry a v5 dimension type or field.
    j["version"] = 4;
    auto r = DrawingDocument::fromJson(j.dump());
    ASSERT_FALSE(r.ok());
    EXPECT_NE(r.error().message.find("needs format version 5"), std::string::npos) << r.error().message;
    j["sheets"][0]["dimensions"].erase(0);  // drop the circleDistance item: the ordinate remains
    r = DrawingDocument::fromJson(j.dump());
    ASSERT_FALSE(r.ok());
    EXPECT_NE(r.error().message.find("ordinate"), std::string::npos) << r.error().message;
    auto k = nlohmann::json::parse(s.d.toJson().value());
    k["version"] = 4;
    auto& ds = k["sheets"][0]["dimensions"];
    ds.erase(0);
    ds.erase(0);  // only the half dimension: type horizontal, but with v5 fields
    r = DrawingDocument::fromJson(k.dump());
    ASSERT_FALSE(r.ok());
    EXPECT_NE(r.error().message.find("needs format version 5"), std::string::npos) << r.error().message;
    // A v4 file with a v4 dimension still reads.
    ds[0].erase("half");
    ds[0].erase("arrows");
    ds[0].erase("textPlacement");
    EXPECT_TRUE(DrawingDocument::fromJson(k.dump()).ok());
    // A file from the future stays an error on kFormatVersion + 1.
    auto f = nlohmann::json::parse(s.d.toJson().value());
    f["version"] = DrawingDocument::kFormatVersion + 1;
    EXPECT_FALSE(DrawingDocument::fromJson(f.dump()).ok());
}

TEST(DrawingDocumentDimensionsLevel2, MissingElementMakesDimensionDanglingAndExportHasLines) {
    L2Setup s;
    views::ViewCache cache;
    ASSERT_TRUE(s.d.update(s.m, cache).ok());
    auto sheets = s.d.render(dv2test::systemFont());
    ASSERT_TRUE(sheets.ok()) << sheets.error().message;
    const std::string dir = dv2test::outPath("dimensions_level2_doc");
    std::filesystem::create_directories(dir);
    const std::string path = dir + "/level2.dxf";
    ASSERT_TRUE(saveToFile(path, writeDxf(sheets.value()[0]).value()).ok());
    const DxfContent dxf = readDxf(path);
    EXPECT_TRUE(hasText(dxf, "глуб. 47,5"));
    EXPECT_TRUE(hasText(dxf, "85"));
    // The half dimension: 95 mm at the sheet scale, one arrow; the nearest-gap dimension line is 85 * scale long.
    EXPECT_TRUE(hasText(dxf, "95"));
    // A hole removed from the model (N = 6 -> a plain flange without holes) -> dangling with a reason.
    auto plain = makeBracket();
    const ModelSnapshot other = snapshotPart(*plain, {"РД.01", "Кронштейн", "Сталь 45", 7850}).value();
    auto rep = s.d.update(other, cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    EXPECT_EQ(rep.value().dangling.size(), 3u);
    EXPECT_EQ(dimensionResult(s.d, "S1", "cd")->state, annotations::DimensionState::Dangling);
    EXPECT_FALSE(dimensionResult(s.d, "S1", "cd")->reason.empty());
}
