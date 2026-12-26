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
