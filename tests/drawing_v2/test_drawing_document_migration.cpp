// Format migration: stored v1, v2 and v3 files (made on the revision before the v4 `models[]`
// change) open and give the same sheets as before; the writer saves the current version.
#include "test_drawing_document_support.hpp"
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <sstream>

#include "test_support.hpp"

using namespace ddtest;

namespace {
std::string slurp(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}
std::string fixture(const std::string& name) { return std::string(BENDCORE_DRAWING_V2_FIXTURES) + "/" + name; }
}  // namespace

TEST(DrawingDocumentMigration, StoredFilesKeepTheirSheets) {
    std::filesystem::create_directories(dv2test::outPath("migration"));
    for (int v = 1; v <= 3; ++v) {
        const std::string name = "migration_v" + std::to_string(v);
        int version = 0;
        auto d = DrawingDocument::loadFile(fixture(name + ".drawing.json"), &version);
        ASSERT_TRUE(d.ok()) << name << ": " << d.error().message;
        EXPECT_EQ(version, v);
        EXPECT_EQ(d.value().model().path, v == 1 ? "bracket_part.json" : "bracket_part.json");
        // Sheets are compared as JSON: the writer's text for them is independent of the model link.
        auto written = nlohmann::json::parse(d.value().toJson().value());
        const std::string sheets = written.at("sheets").dump(1);
        std::ofstream(dv2test::outPath("migration/" + name + ".sheets.json")) << sheets;
        EXPECT_EQ(sheets, slurp(fixture(name + ".sheets.json"))) << name;
        EXPECT_EQ(written.at("version"), DrawingDocument::kFormatVersion);
        // save -> load -> save is a fixed point
        auto again = DrawingDocument::fromJson(d.value().toJson().value());
        ASSERT_TRUE(again.ok()) << again.error().message;
        EXPECT_EQ(again.value().toJson().value(), d.value().toJson().value());
    }
}

namespace {
nlohmann::json v3Json() { return nlohmann::json::parse(slurp(fixture("migration_v3.drawing.json"))); }
}  // namespace

TEST(DrawingDocumentMigration, WriterKeepsModelAndModelsInV4) {
    int version = 0;
    auto d = DrawingDocument::loadFile(fixture("migration_v3.drawing.json"), &version);
    ASSERT_TRUE(d.ok()) << d.error().message;
    ASSERT_EQ(d.value().models().size(), 1u);
    auto j = nlohmann::json::parse(d.value().toJson().value());
    EXPECT_GE(DrawingDocument::kFormatVersion, 4);
    ASSERT_TRUE(j.contains("model"));
    ASSERT_TRUE(j.contains("models"));
    ASSERT_EQ(j["models"].size(), 1u);
    EXPECT_EQ(j["models"][0], j["model"]);
    EXPECT_EQ(j["model"]["path"], "bracket_part.json");
}

TEST(DrawingDocumentMigration, ReaderBranches) {
    // v4 written with only "model": read as before.
    auto j = v3Json();
    j["version"] = 4;
    auto only = DrawingDocument::fromJson(j.dump());
    ASSERT_TRUE(only.ok()) << only.error().message;
    EXPECT_EQ(only.value().model().path, "bracket_part.json");
    // v4 with both: "model" stands for models[0] (the writer keeps them equal).
    j["models"] = nlohmann::json::array({j["model"]});
    j["models"][0]["path"] = "from_models.json";
    auto both = DrawingDocument::fromJson(j.dump());
    ASSERT_TRUE(both.ok()) << both.error().message;
    EXPECT_EQ(both.value().model().path, "bracket_part.json");
    // v4 with the list only.
    nlohmann::json listed = j;
    listed.erase("model");
    auto fromList = DrawingDocument::fromJson(listed.dump());
    ASSERT_TRUE(fromList.ok()) << fromList.error().message;
    EXPECT_EQ(fromList.value().model().path, "from_models.json");
    // v3 ignores "models" even if present.
    j["version"] = 3;
    auto v3 = DrawingDocument::fromJson(j.dump());
    ASSERT_TRUE(v3.ok()) << v3.error().message;
    EXPECT_EQ(v3.value().model().path, "bracket_part.json");
    // Two models, an empty list and a view index out of range are diagnosed.
    j["version"] = 4;
    j["models"] = nlohmann::json::array({j["model"], j["model"]});
    auto two = DrawingDocument::fromJson(j.dump());
    ASSERT_FALSE(two.ok());
    EXPECT_NE(two.error().message.find("one linked model"), std::string::npos) << two.error().message;
    j["models"] = nlohmann::json::array();
    EXPECT_FALSE(DrawingDocument::fromJson(j.dump()).ok());
    j = v3Json();
    j["version"] = 4;
    j["sheets"][0]["views"][0]["model"] = 1;
    auto range = DrawingDocument::fromJson(j.dump());
    ASSERT_FALSE(range.ok());
    EXPECT_NE(range.error().message.find("model index 1"), std::string::npos) << range.error().message;
    // A view index in a v3 file is not allowed.
    j["version"] = 3;
    EXPECT_FALSE(DrawingDocument::fromJson(j.dump()).ok());
}

TEST(DrawingDocumentMigration, FutureVersionIsAnError) {
    auto j = v3Json();
    j["version"] = DrawingDocument::kFormatVersion + 1;
    auto r = DrawingDocument::fromJson(j.dump());
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, bendcore::kernel::ErrorCode::Unsupported);
}

TEST(DrawingDocumentMigration, UndoRestoresModelProperties) {
    auto d = DrawingDocument::loadFile(fixture("migration_v3.drawing.json"));
    ASSERT_TRUE(d.ok());
    DrawingDocument& doc = d.value();
    doc.model().properties.name = "before";
    DrawingEditState before = captureEditState(doc);
    ASSERT_EQ(before.properties.size(), 1u);
    doc.model().properties.name = "after";
    DrawingHistory history;
    history.record(before, "rename");
    ASSERT_TRUE(history.undo(doc).ok());
    EXPECT_EQ(doc.models()[0].properties.name, "before");
    ASSERT_TRUE(history.redo(doc).ok());
    EXPECT_EQ(doc.models()[0].properties.name, "after");
}
