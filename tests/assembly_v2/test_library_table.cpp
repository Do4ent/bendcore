// Size tables of the user library (stage F5b, docs/assembly/FASTENERS.md, 18.2): the rows of a
// library table become the configuration table of a part with variables; the volumes of the sizes
// are compared with pi/4 (D^2 - d^2) s; a table of another part, an unknown variable and a standard
// table loader refusal are errors; the library file is a data file of the project set.

#include <bendcore/assembly_v2/assembly_document.hpp>
#include <bendcore/assembly_v2/library_table.hpp>
#include <bendcore/assembly_v2/project.hpp>
#include <bendcore/assembly_v2/standard_data.hpp>
#include <bendcore/modeling/part_document.hpp>
#include <bendcore/modeling/part_features.hpp>

#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>

#include <nlohmann/json.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <numbers>
#include <sstream>

using namespace bendcore::assembly_v2;
using nlohmann::json;
using bendcore::kernel::ErrorCode;
namespace m = bendcore::modeling;

namespace {

std::string fixture(const std::string& name) {
    std::ifstream in(std::string(BENDCORE_SOURCE_DIR) + "/tests/assembly-fixtures/" + name, std::ios::binary);
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

const std::string kSource = "library/Шайба.part.json";

double finalVolume(const m::PartDocument& doc) {
    const m::NamedShape s = doc.finalShape();
    if (s.isNull()) return 0.0;
    GProp_GProps p;
    BRepGProp::VolumeProperties(s.shape(), p);
    return std::abs(p.Mass());
}

}  // namespace

TEST(LibraryTable, RowsBecomeSizesWithTheVolumeOfAWasher) {
    const std::string part = fixture("library_washer.json");
    const auto text = library::applyTable(part, fixture("library_washer_table.json"), kSource);
    ASSERT_TRUE(text.ok()) << text.error().message;
    auto loaded = m::PartDocument::fromJson(text.value(), m::partRegistry());
    ASSERT_TRUE(loaded.ok());
    m::PartDocument doc = std::move(loaded).value();
    const m::ConfigurationTable& table = doc.configurationTable();
    ASSERT_EQ(table.rows.size(), 3u);
    ASSERT_EQ(table.columns.size(), 3u);
    EXPECT_EQ(table.rows[1].designation, "Ш8");
    EXPECT_EQ(table.rows[1].name, "Шайба 8");
    struct Size {
        const char* designation;
        double D, d, s;
    };
    for (const Size& z : {Size{"Ш6", 12, 6.4, 1.6}, Size{"Ш8", 16, 8.4, 1.6}, Size{"Ш10", 20, 10.5, 2}}) {
        ASSERT_TRUE(doc.activateConfiguration(z.designation).ok()) << z.designation;
        doc.rebuild();
        const double expected = std::numbers::pi / 4 * (z.D * z.D - z.d * z.d) * z.s;
        EXPECT_NEAR(finalVolume(doc), expected, 1e-9 * expected) << z.designation;
    }
    for (const m::ConfigurationCheck& c : doc.checkConfigurations()) EXPECT_TRUE(c.ok) << c.designation;
    // Applying the table again to the result gives the same document: the round trip of a library file.
    const auto again = library::applyTable(text.value(), fixture("library_washer_table.json"), kSource);
    ASSERT_TRUE(again.ok());
    EXPECT_EQ(again.value(), text.value());
}

TEST(LibraryTable, UnknownVariableWrongTableIdAndBadRowsAreErrors) {
    const std::string part = fixture("library_washer.json");
    const json good = json::parse(fixture("library_washer_table.json"));
    const auto apply = [&](const json& table, const std::string& source = kSource) {
        return library::applyTable(part, table.dump(), source);
    };
    json unknown = good;
    unknown["rows"][1]["values"]["width"] = 3;
    auto r = apply(unknown);
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::InvalidInput);
    EXPECT_NE(r.error().message.find("\"width\""), std::string::npos) << r.error().message;
    EXPECT_NE(r.error().message.find("Ш8"), std::string::npos) << r.error().message;
    // The table names another part.
    json other = good;
    other["tableId"] = "library/Втулка.part.json";
    r = apply(other);
    ASSERT_FALSE(r.ok());
    EXPECT_NE(r.error().message.find("tableId"), std::string::npos);
    EXPECT_FALSE(apply(good, "library/Втулка.part.json").ok());
    // Structure.
    json wrongFormat = good;
    wrongFormat["format"] = "bendcore-standard-table";
    EXPECT_FALSE(apply(wrongFormat).ok());
    json empty = good;
    empty["rows"] = json::array();
    EXPECT_FALSE(apply(empty).ok());
    json twice = good;
    twice["rows"][2]["designation"] = "Ш6";
    EXPECT_FALSE(apply(twice).ok());
    json text = good;
    text["rows"][0]["values"]["D"] = "12";
    EXPECT_FALSE(apply(text).ok());
    json noVerification = good;
    noVerification["rows"][0].erase("verification");
    EXPECT_FALSE(apply(noVerification).ok());
    json verifiedWithoutClause = good;
    verifiedWithoutClause["rows"][0]["verification"]["verified"] = true;
    EXPECT_FALSE(apply(verifiedWithoutClause).ok());
    EXPECT_EQ(library::applyTable(part, "{", kSource).error().code, ErrorCode::ParseError);
    // A size that does not rebuild (a washer of zero thickness) is refused with its designation.
    json broken = good;
    broken["rows"][1]["values"]["s"] = 0;
    r = apply(broken);
    ASSERT_FALSE(r.ok()) << "a washer of zero thickness must not pass";
    EXPECT_NE(r.error().message.find("Ш8"), std::string::npos) << r.error().message;
}

TEST(LibraryTable, StandardTableLoaderRefusesALibraryTable) {
    // A library table is not a standard table: a wrong tableId (no built-in table of that id) and
    // the format are both refused, nothing is loaded.
    const auto generation = data::generation();
    const auto report = data::loadTable(data::DataLevel::User, fixture("library_washer_table.json"));
    EXPECT_FALSE(report.ok);
    EXPECT_FALSE(report.errors.empty());
    json wrongId = json::parse(fixture("library_washer_table.json"));
    wrongId["tableId"] = "o-ring";
    EXPECT_FALSE(data::loadTable(data::DataLevel::User, wrongId.dump()).ok);
    EXPECT_EQ(data::generation(), generation);
}

TEST(LibraryFile, IsADataFileOfTheProjectSetAndSurvivesPacking) {
    json file = {{"format", "bendcore-library"}, {"formatVersion", 1}};
    file["items"] = json::array({{{"source", kSource}, {"text", fixture("library_washer.json")},
                                  {"table", json::parse(fixture("library_washer_table.json"))}}});
    const project::ProjectFile library{"library.bclib.json", file.dump()};
    EXPECT_EQ(project::fileKind(library), project::FileKind::Data);
    AssemblyDocument doc("set");
    const auto text = doc.toJson();
    ASSERT_TRUE(text.ok());
    const std::vector<project::ProjectFile> files = {{"a.bcasm.json", text.value()}, library};
    // The references do not take the item sources for files of the set.
    const auto refs = project::references(files);
    ASSERT_TRUE(refs.ok());
    EXPECT_TRUE(refs.value().empty());
    project::PackOptions options;
    options.prefix = "p_";
    options.suffix = "_v2";
    const auto packed = project::pack(files, "a.bcasm.json", options);
    ASSERT_TRUE(packed.ok()) << packed.error().message;
    const auto unpacked = project::unpack(packed.value());
    ASSERT_TRUE(unpacked.ok());
    std::vector<std::string> paths;
    for (const auto& f : unpacked.value().files) paths.push_back(f.path);
    std::sort(paths.begin(), paths.end());
    // The prefix and the suffix go in front of the document extension and the strings of the items stay.
    EXPECT_EQ(paths, (std::vector<std::string>{"p_a_v2.bcasm.json", "p_library_v2.bclib.json"}));
    for (const auto& f : unpacked.value().files)
        if (f.path == "p_library_v2.bclib.json") EXPECT_EQ(json::parse(f.data), json::parse(file.dump()));
}
