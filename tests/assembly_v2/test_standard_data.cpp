// Standard tables as data (stage F5a, docs/assembly/STANDARD_DATA.md): the embedded files, the schema
// check in C++, tables of the user and the project over the built-in ones, the unit mass of a row
// against its model (massKg) and the update of inserted parts after a table changed.

#include <bendcore/assembly_v2/keys.hpp>
#include <bendcore/assembly_v2/project.hpp>
#include <bendcore/assembly_v2/standard_data.hpp>
#include <bendcore/assembly_v2/standard_parts.hpp>
#include <bendcore/kernel/json_schema.hpp>
#include <bendcore/kernel/shape.hpp>

#include <nlohmann/json.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <sstream>

using namespace bendcore::assembly_v2;
namespace f = bendcore::assembly_v2::fasteners;
using data::DataLevel;
using nlohmann::json;

namespace {

constexpr double kPi = std::numbers::pi;

struct Clean {
    ~Clean() {
        data::clearLevel(DataLevel::User);
        data::clearLevel(DataLevel::Project);
    }
};

// A table of one level with one row of the built-in table, changed by `edit`.
std::string tableWith(const std::string& id, const std::string& designation,
                      const std::function<void(json&)>& edit = [](json&) {}) {
    std::ifstream in(std::string(BENDCORE_SOURCE_DIR) + "/data/standards/" + id + ".json");
    json table = json::parse(in);
    json rows = json::array();
    for (const json& r : table["rows"])
        if (r["designation"] == designation) rows.push_back(r);
    EXPECT_EQ(rows.size(), 1u) << id << " " << designation;
    edit(rows[0]);
    table["rows"] = rows;
    return table.dump();
}

// Volume of a torus of an O-ring: 2 pi^2 R r^2.
double ringVolume(double d1, double d2) { return 2 * kPi * kPi * ((d1 + d2) / 2) * (d2 / 2) * (d2 / 2); }

// Model mass of a row, kg (parts with a length: the default length of a family, for bolts, screws
// and pins the shortest length of the row not below 5 d).
double modelMass(const data::StandardTable& table, const data::TableRow& row) {
    if (table.kind == "standardPart") {
        const auto family = f::standardFamilyFromId(table.tableId);
        const auto part = f::makeStandardPart(*family, row.designation);
        EXPECT_TRUE(part.ok()) << table.tableId << " " << row.designation;
        return part.ok() ? part.value().properties.mass : 0.0;
    }
    if (table.kind == "key") {
        f::KeySpec spec;
        spec.b = row.number("b");
        spec.h = row.number("h");
        for (double l : f::keyLengthSeries())
            if (l >= row.number("lMin")) {
                spec.l = l;
                break;
            }
        return f::makeKey(spec).value().properties.mass;
    }
    for (f::FastenerStandard s : f::allStandards()) {
        std::string name = f::toString(s);
        if (table.standards.front().designation != name) continue;
        f::FastenerSpec spec;
        spec.standard = s;
        spec.size = static_cast<int>(row.number("d"));
        spec.length = 5.0 * spec.size;
        for (double l : table.lengths)
            if (l >= 5.0 * spec.size) {
                spec.length = l;
                break;
            }
        const auto part = f::makeFastener(spec);
        EXPECT_TRUE(part.ok()) << table.tableId << " " << row.designation;
        return part.ok() ? part.value().properties.mass : 0.0;
    }
    ADD_FAILURE() << "massKg is not supported for the table " << table.tableId;
    return 0.0;
}

// Rows of the loaded tables whose model mass differs from massKg by more than 2 %.
std::vector<std::string> massMismatches() {
    std::vector<std::string> out;
    for (const std::string& id : data::tableIds()) {
        const auto table = data::table(id);
        for (const data::TableRow& row : table->rows) {
            if (!row.massKg) continue;
            const double m = modelMass(*table, row);
            if (std::abs(m - *row.massKg) > 0.02 * *row.massKg)
                out.push_back(id + " " + row.designation + ": model " + std::to_string(m) + " kg, table " +
                              std::to_string(*row.massKg) + " kg");
        }
    }
    return out;
}

}  // namespace

TEST(StandardData, EmbeddedTablesAreTheFilesAndPassTheSchema) {
    std::size_t files = 0;
    for (const auto& e : std::filesystem::directory_iterator(std::string(BENDCORE_SOURCE_DIR) + "/data/standards"))
        files += e.path().extension() == ".json";
    const auto documents = data::builtInDocuments();
    EXPECT_EQ(documents.size(), files);
    for (const auto& [name, text] : documents) {
        std::ifstream in(std::string(BENDCORE_SOURCE_DIR) + "/data/standards/" + std::string(name) + ".json", std::ios::binary);
        std::ostringstream s;
        s << in.rdbuf();
        EXPECT_EQ(s.str(), text) << name;
        EXPECT_TRUE(bendcore::kernel::jsonSchemaViolations(text, data::tableSchema()).empty()) << name;
    }
    EXPECT_EQ(data::tableIds().size(), files);
}

TEST(StandardData, SchemaCheckReportsViolations) {
    using bendcore::kernel::jsonSchemaViolations;
    const char* schema = R"({"type":"object","required":["a"],"additionalProperties":false,
        "properties":{"a":{"type":"integer","minimum":1},"b":{"type":"string","pattern":"^x+$"}}})";
    EXPECT_TRUE(jsonSchemaViolations(R"({"a":2,"b":"xx"})", schema).empty());
    EXPECT_EQ(jsonSchemaViolations(R"({"a":0,"b":"y","c":1})", schema).size(), 3u);
    EXPECT_EQ(jsonSchemaViolations("{", schema).size(), 1u);
    EXPECT_EQ(jsonSchemaViolations("1", R"({"oneOf":[]})").size(), 1u);  // an unknown keyword is not skipped
}

TEST(StandardData, ProjectOverUserOverBuiltIn) {
    const Clean clean;
    const auto width = [](double b) { return [b](json& r) { r["values"]["B"] = b; }; };
    const auto builtIn = f::ballBearingRow(205).value().B;
    auto user = data::loadTable(DataLevel::User, tableWith("ball-radial", "205", width(17)));
    ASSERT_TRUE(user.ok) << (user.errors.empty() ? "" : user.errors.front());
    EXPECT_EQ(user.replaced, 1);
    EXPECT_EQ(user.added, 0);
    EXPECT_EQ(f::ballBearingRow(205).value().B, 17);
    ASSERT_TRUE(data::loadTable(DataLevel::Project, tableWith("ball-radial", "205", width(19))).ok);
    EXPECT_EQ(f::ballBearingRow(205).value().B, 19);
    EXPECT_STREQ(data::toString(data::table("ball-radial")->find("205")->level), "project");
    data::clearLevel(DataLevel::Project);
    EXPECT_EQ(f::ballBearingRow(205).value().B, 17);
    data::clearLevel(DataLevel::User);
    EXPECT_EQ(f::ballBearingRow(205).value().B, builtIn);
}

TEST(StandardData, UserRowAddsASize) {
    const Clean clean;
    const auto before = f::standardDesignations(f::StandardFamily::BallRadial).size();
    const auto report = data::loadTable(DataLevel::User, tableWith("ball-radial", "205", [](json& r) {
        r["designation"] = "313";
        r["aliases"] = {"6313"};
        r["values"] = {{"d", 65}, {"D", 140}, {"B", 33}, {"r", 2.1}};
    }));
    ASSERT_TRUE(report.ok) << (report.errors.empty() ? "" : report.errors.front());
    EXPECT_EQ(report.added, 1);
    EXPECT_EQ(f::standardDesignations(f::StandardFamily::BallRadial).size(), before + 1);
    EXPECT_TRUE(f::makeStandardPart(f::StandardFamily::BallRadial, "313").ok());
}

TEST(StandardData, BadTablesAreRefusedAsAWhole) {
    const Clean clean;
    const auto generation = data::generation();
    const auto errors = [&](const std::string& text) { return data::loadTable(DataLevel::User, text).errors; };
    EXPECT_FALSE(errors("{}").empty());
    EXPECT_FALSE(errors(tableWith("o-ring", "10x1.8", [](json& r) { r["values"]["d2"] = -1; })).empty());
    EXPECT_FALSE(errors(tableWith("o-ring", "10x1.8", [](json& r) { r["values"].erase("d2"); })).empty());
    EXPECT_FALSE(errors(tableWith("o-ring", "10x1.8", [](json& r) { r["values"]["x"] = 1; })).empty());
    EXPECT_FALSE(errors(tableWith("o-ring", "10x1.8", [](json& r) { r["verification"]["verified"] = true; })).empty());
    EXPECT_FALSE(errors(tableWith("split-pin-iso", "1", [](json& r) { r.erase("lengths"); })).empty());
    EXPECT_FALSE(errors(tableWith("ball-radial", "205", [](json& r) { r["designation"] = "abc"; })).empty());
    EXPECT_FALSE(errors(tableWith("ball-radial", "205", [](json& r) { r["aliases"] = {"6206"}; })).empty());
    json unknown = json::parse(tableWith("o-ring", "10x1.8"));
    unknown["tableId"] = "no-such-table";
    EXPECT_FALSE(errors(unknown.dump()).empty());
    EXPECT_EQ(data::generation(), generation);
}

// ---- positions of springs (F5b): the built-in table is empty, the rows come from a person

namespace {

// Table of one level of the table "spring-position" with the given rows.
std::string positionTable(const std::vector<json>& rows) {
    std::ifstream in(std::string(BENDCORE_SOURCE_DIR) + "/data/standards/spring-position.json");
    json table = json::parse(in);
    table["rows"] = rows;
    return table.dump();
}

json positionRow(const std::string& designation, double F3, double d, double D1, double c1, double s3) {
    return {{"designation", designation},
            {"series", "1-1"},
            {"values", {{"F3", F3}, {"d", d}, {"D1", D1}, {"c1", c1}, {"s3", s3}}},
            {"verification", {{"verified", false}, {"verifiedBy", nullptr}, {"verifiedAt", nullptr}, {"clause", nullptr}}}};
}

}  // namespace

TEST(StandardSpringPositions, BuiltInTableIsEmptyAndInventsNothing) {
    const auto table = data::table("spring-position");
    ASSERT_TRUE(table != nullptr);
    EXPECT_EQ(table->kind, "springPosition");
    EXPECT_TRUE(table->rows.empty());
    EXPECT_FALSE(table->verification.verified);
    EXPECT_TRUE(f::springPositions().empty());
    EXPECT_FALSE(f::springPosition("13766-1").has_value());
    const auto missing = f::makeSpringAtPosition(f::StandardFamily::CompressionSpring, "13766-1", 6);
    ASSERT_FALSE(missing.ok());
    EXPECT_EQ(missing.error().code, bendcore::kernel::ErrorCode::Unsupported);
    // The products keep their keys d x D1 x n and the geometry of the earlier stages.
    const auto part = f::makeStandardPart(f::StandardFamily::CompressionSpring, "2x20x6");
    ASSERT_TRUE(part.ok());
    EXPECT_NEAR(*part.value().dimension("c1"), 78500.0 * 16 / (8 * 18 * 18 * 18), 1e-9);  // 26.92 N/mm
}

TEST(StandardSpringPositions, ConsistentRowsLoadAndBuildTheSpring) {
    const Clean clean;
    // d = 2, D1 = 20 (D = 18): c1 = G d^4 / (8 D^3) = 26.92 N/mm; the standard prints 26.9 and s3 to 2 digits.
    const double c1 = 78500.0 * 16 / (8 * 18 * 18 * 18);
    EXPECT_NEAR(c1, 26.92, 5e-3);
    const auto report = data::loadTable(DataLevel::User, positionTable({positionRow("13766-1", 80.0, 2, 20, 26.9, 2.97),
                                                                         positionRow("13766-2", 409.0, 3, 21, 136.3, 3.0)}));
    ASSERT_TRUE(report.ok) << (report.errors.empty() ? "" : report.errors.front());
    EXPECT_EQ(report.added, 2);
    const auto positions = f::springPositions();
    ASSERT_EQ(positions.size(), 2u);
    for (const f::SpringPosition& p : positions) {
        const f::SpringPositionCheck check = f::checkSpringPosition(p);
        EXPECT_TRUE(check.issues.empty()) << p.designation;
        EXPECT_LT(std::abs(check.c1Deviation), data::kSpringPositionTolerance);
        EXPECT_LT(std::abs(check.s3Deviation), data::kSpringPositionTolerance);
        const double D = p.D1 - p.d;
        EXPECT_NEAR(check.c1Formula, 78500.0 * std::pow(p.d, 4) / (8 * D * D * D), 1e-12);
        EXPECT_NEAR(check.s3Formula, p.F3 / p.c1, 1e-12);
    }
    EXPECT_EQ(f::springPositionKey(positions[0], 6), "2x20x6");
    // The spring of the position: the same key, the stiffness of the model is the printed one within the rounding.
    const auto spring = f::makeSpringAtPosition(f::StandardFamily::CompressionSpring, "13766-1", 6);
    ASSERT_TRUE(spring.ok()) << spring.error().message;
    EXPECT_EQ(spring.value().key, "2x20x6");
    EXPECT_NEAR(*spring.value().dimension("c1"), positions[0].c1, 0.01 * positions[0].c1);
    // A spring that is not in the table of the family is refused with the list, not invented.
    EXPECT_FALSE(f::makeSpringAtPosition(f::StandardFamily::CompressionSpring, "13766-1", 99).ok());
    EXPECT_FALSE(f::makeSpringAtPosition(f::StandardFamily::BallRadial, "13766-1", 6).ok());
}

TEST(StandardSpringPositions, InconsistentOrIncompleteRowsAreRefused) {
    const Clean clean;
    const auto errors = [&](const std::vector<json>& rows) { return data::loadTable(DataLevel::User, positionTable(rows)); };
    // c1 typed with a wrong digit (263.9 against 26.92), s3 that does not follow F3 / c1, D1 not larger than d.
    EXPECT_FALSE(errors({positionRow("13766-1", 80.0, 2, 20, 263.9, 0.3)}).ok);
    EXPECT_FALSE(errors({positionRow("13766-1", 80.0, 2, 20, 26.92, 2.0)}).ok);
    EXPECT_FALSE(errors({positionRow("13766-1", 80.0, 2, 2, 26.92, 2.97)}).ok);
    EXPECT_EQ(errors({positionRow("13766-1", 80.0, 2, 20, 26.92, 2.0)}).errors.size(), 1u);
    json noF3 = positionRow("13766-1", 80.0, 2, 20, 26.92, 2.97);
    noF3["values"].erase("F3");
    EXPECT_FALSE(errors({noF3}).ok);
    json extra = positionRow("13766-1", 80.0, 2, 20, 26.92, 2.97);
    extra["values"]["x"] = 1;
    EXPECT_FALSE(errors({extra}).ok);
    json noSeries = positionRow("13766-1", 80.0, 2, 20, 26.92, 2.97);
    noSeries.erase("series");
    EXPECT_FALSE(errors({noSeries}).ok);
    EXPECT_FALSE(errors({positionRow("13766-1", -80.0, 2, 20, 26.92, 2.97)}).ok);
    EXPECT_TRUE(f::springPositions().empty());
    // The rounding of the standard passes, the exact values pass too.
    EXPECT_TRUE(errors({positionRow("13766-1", 80.0, 2, 20, 26.92, 2.972)}).ok);
}

TEST(StandardData, MassOfRowsAgainstTheModel) {
    // The built-in rows that a person has filled.
    EXPECT_TRUE(massMismatches().empty()) << massMismatches().front();
    // The check itself, against the torus formula: rubber 1300 kg/m^3.
    const Clean clean;
    const double mass = ringVolume(10, 1.8) * 1e-9 * f::kRubberDensity;
    const auto with = [&](double m) { return tableWith("o-ring", "10x1.8", [m](json& r) { r["massKg"] = m; }); };
    ASSERT_TRUE(data::loadTable(DataLevel::User, with(mass)).ok);
    EXPECT_TRUE(massMismatches().empty());
    ASSERT_TRUE(data::loadTable(DataLevel::User, with(mass * 1.05)).ok);
    ASSERT_EQ(massMismatches().size(), 1u);
}

TEST(StandardData, UpdateStandardPartsRebuildsChangedOnes) {
    const Clean clean;
    AssemblyDocument doc("update");
    const auto ring = f::makeStandardPart(f::StandardFamily::ORing, "10x1.8");
    ASSERT_TRUE(ring.ok());
    const auto ringId = f::addStandardPart(doc, ring.value());
    ASSERT_TRUE(ringId.ok());
    f::FastenerSpec spec;
    spec.standard = f::FastenerStandard::Iso7089;
    spec.size = 10;
    const auto washer = f::makeFastener(spec);
    spec.standard = f::FastenerStandard::Iso4032;
    const auto nut = f::makeFastener(spec);
    ASSERT_TRUE(washer.ok() && nut.ok());
    const auto washerId = f::addFastenerPart(doc, washer.value());
    const auto nutId = f::addFastenerPart(doc, nut.value());
    const auto washerAt = doc.addOccurrence(washerId.value(), Transform{});
    Transform up;
    up.position = Vec3(0, 0, 5);
    const auto nutAt = doc.addOccurrence(nutId.value(), up);
    ASSERT_TRUE(doc.addOccurrence(ringId.value(), Transform{}).ok());
    ASSERT_TRUE(washerAt.ok() && nutAt.ok());
    const auto face = [](OccurrenceId occ, const char* role) {
        return GeometryRef{{occ}, ElementRef::named(ElementKind::Face, f::faceName(role)), EntityUse::Auto};
    };
    ASSERT_TRUE(doc.addMate(MateSpec::coincident(face(nutAt.value(), f::roles::kBearing), face(washerAt.value(), f::roles::kTop),
                                                 Alignment::AntiAligned))
                    .ok());
    ASSERT_TRUE(f::outdatedStandardParts(doc).empty());

    // The record survives the file.
    const auto text = doc.toJson();
    ASSERT_TRUE(text.ok());
    auto loaded = AssemblyDocument::fromJson(text.value(), LoadOptions{});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    doc = std::move(loaded).value().document;
    ASSERT_TRUE(doc.definitionInfo(ringId.value()).standard);
    EXPECT_EQ(*doc.definitionInfo(ringId.value()).standard, *ring.value().standard);
    EXPECT_EQ(doc.definitionInfo(washerId.value()).standard->table, "plain-washer-iso7089");
    EXPECT_TRUE(f::outdatedStandardParts(doc).empty());

    // New section of the ring and thickness of the washer: the version of the tables is not raised.
    ASSERT_TRUE(data::loadTable(DataLevel::User, tableWith("o-ring", "10x1.8", [](json& r) { r["values"]["d2"] = 2.0; })).ok);
    ASSERT_TRUE(data::loadTable(DataLevel::Project, tableWith("plain-washer-iso7089", "10", [](json& r) { r["values"]["h"] = 3.0; })).ok);
    EXPECT_EQ(f::outdatedStandardParts(doc), (std::vector<DefinitionId>{ringId.value(), washerId.value()}));
    const auto revision = doc.definitionInfo(ringId.value()).revision;
    const auto report = f::updateStandardParts(doc);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().updated.size(), 2u);
    EXPECT_TRUE(report.value().failed.empty());
    EXPECT_TRUE(report.value().brokenMates.empty());
    EXPECT_GT(doc.definitionInfo(ringId.value()).revision, revision);
    const auto properties = bendcore::kernel::Shape(doc.definitionInfo(ringId.value()).shape).volumeProperties();
    EXPECT_NEAR(properties.value().volume, ringVolume(10, 2.0), 1e-6 * ringVolume(10, 2.0));
    EXPECT_TRUE(f::outdatedStandardParts(doc).empty());
    // The mate holds on the thicker washer.
    ASSERT_TRUE(doc.solve().ok());
    const auto top = doc.worldEntity(face(washerAt.value(), f::roles::kTop));
    const auto bearing = doc.worldEntity(face(nutAt.value(), f::roles::kBearing));
    ASSERT_TRUE(top.ok() && bearing.ok());
    EXPECT_NEAR((bearing.value().point - top.value().point).dot(top.value().direction), 0.0, 1e-7);

    // A row that is no longer there is reported and the part is kept.
    data::clearLevel(DataLevel::User);
    ASSERT_TRUE(data::loadTable(DataLevel::User, tableWith("o-ring", "10x1.8", [](json& r) { r["designation"] = "9x9"; })).ok);
    EXPECT_TRUE(f::outdatedStandardParts(doc).size() == 1u);  // the ring: the built-in row differs again
}

TEST(StandardData, ProjectSetPacksItsDataFiles) {
    AssemblyDocument doc("set");
    const auto text = doc.toJson();
    ASSERT_TRUE(text.ok());
    const std::vector<project::ProjectFile> files = {
        {"a.bcasm.json", text.value()},
        {"materials.json", R"({"format":"bendcore-materials","version":2,"materials":[]})"},
        {"o-ring.json", tableWith("o-ring", "10x1.8")},
        {"notes.json", R"({"format":"something"})"},
    };
    EXPECT_EQ(project::fileKind(files[1]), project::FileKind::Data);
    EXPECT_EQ(project::fileKind(files[2]), project::FileKind::Data);
    const auto packed = project::pack(files, "a.bcasm.json", {});
    ASSERT_TRUE(packed.ok()) << packed.error().message;
    const auto unpacked = project::unpack(packed.value());
    ASSERT_TRUE(unpacked.ok()) << unpacked.error().message;
    std::vector<std::string> paths;
    for (const auto& f : unpacked.value().files) paths.push_back(f.path);
    std::sort(paths.begin(), paths.end());
    EXPECT_EQ(paths, (std::vector<std::string>{"a.bcasm.json", "materials.json", "o-ring.json"}));
}
