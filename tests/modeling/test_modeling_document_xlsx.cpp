// Table of configurations in CSV and XLSX (docs/modeling/PART_DOCUMENT.md, "Таблица параметров"):
// export -> import returns the same table; the files this program writes are read by independent
// readers (Python: zipfile + ElementTree, openpyxl); files written by XlsxWriter (shared strings,
// numeric cells, deflate) are read; the built-in inflate agrees with zlib.

#include "modeling_document_test_util.hpp"

#include <bendcore/kernel/mesh_export.hpp>
#include <bendcore/modeling/configuration_table.hpp>

#include <nlohmann/json.hpp>

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>

using namespace bendcore::modeling;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {

ConfigurationTable sampleTable() {
    ConfigurationTable t;
    t.columns = {{ConfigurationColumnKind::Variable, "L"},
                 {ConfigurationColumnKind::Variable, "W"},
                 {ConfigurationColumnKind::Suppression, "Hole"},
                 {ConfigurationColumnKind::Material, ""}};
    t.rows = {
        {"АБВГ.715311.001", "Брусок <базовый> & «короткий»", {"40", "30", "0", "steel_s235"}},
        {"-01", "Брусок \"длинный\"", {"85.5", "W * 2 + 1", "1", ""}},
        {"-02", "", {"if(L > 50 and W <= 30, 10, 20)", "-7.25", "", "aluminium_6061"}},
        {"-03", "Строка\nс переводом", {"1e-3", "0.5", "да", ""}},
    };
    return t;
}

std::string tempPath(const char* name) { return (fs::temp_directory_path() / name).string(); }

std::string readFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

bool pythonAvailable() { return std::system("python3 -c \"import sys\" > /dev/null 2>&1") == 0; }

}  // namespace

TEST(ConfigurationXlsx, ExportImportReturnsTheSameTable) {
    const ConfigurationTable t = sampleTable();
    auto xlsx = configurationTableToXlsx(t);
    ASSERT_TRUE(xlsx.ok()) << xlsx.error().message;
    auto back = configurationTableFromXlsx(xlsx.value());
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value(), t);
    // Empty table: only the header.
    auto empty = configurationTableFromXlsx(configurationTableToXlsx(ConfigurationTable{}).value());
    ASSERT_TRUE(empty.ok()) << empty.error().message;
    EXPECT_TRUE(empty.value().empty());
}

TEST(ConfigurationXlsx, CsvAndXlsxAgree) {
    const ConfigurationTable t = sampleTable();
    auto csv = configurationTableFromCsv(configurationTableToCsv(t));
    ASSERT_TRUE(csv.ok()) << csv.error().message;
    auto xlsx = configurationTableFromXlsx(configurationTableToXlsx(t).value());
    ASSERT_TRUE(xlsx.ok());
    EXPECT_EQ(csv.value(), xlsx.value());
    EXPECT_EQ(csv.value(), t);
}

TEST(ConfigurationXlsx, CsvDecimalCommaRoundTrip) {
    const ConfigurationTable t = sampleTable();
    CsvOptions o;
    o.decimal = ',';
    auto back = configurationTableFromCsv(configurationTableToCsv(t, o));
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value(), t);
}

// The file is read by readers that are not ours.
TEST(ConfigurationXlsx, IndependentReadersSeeTheCells) {
    if (!pythonAvailable()) GTEST_SKIP() << "python3 is not available";
    const ConfigurationTable t = sampleTable();
    const std::string xlsxPath = tempPath("bendcore_table_out.xlsx");
    const std::string jsonPath = tempPath("bendcore_table_out.json");
    {
        std::ofstream out(xlsxPath, std::ios::binary | std::ios::trunc);
        out << configurationTableToXlsx(t).value();
    }
    const std::string cmd = "python3 -I \"" BENDCORE_XLSX_FIXTURES "/dump_xlsx.py\" \"" + xlsxPath + "\" > \"" + jsonPath + "\"";
    ASSERT_EQ(std::system(cmd.c_str()), 0) << cmd;
    const json j = json::parse(readFile(jsonPath));
    EXPECT_EQ(j.at("sheet"), "Configurations");
    const json& c = j.at("cells");
    auto text = [&](const char* ref) { return c.at(ref).at(1).get<std::string>(); };
    auto type = [&](const char* ref) { return c.at(ref).at(0).get<std::string>(); };
    EXPECT_EQ(text("A1"), "designation");
    EXPECT_EQ(text("B1"), "name");
    EXPECT_EQ(text("C1"), "L");
    EXPECT_EQ(text("E1"), "suppress:Hole");
    EXPECT_EQ(text("F1"), "material");
    EXPECT_EQ(text("A2"), "АБВГ.715311.001");
    EXPECT_EQ(text("B2"), "Брусок <базовый> & «короткий»");
    EXPECT_EQ(type("C2"), "n");
    EXPECT_EQ(text("C2"), "40");
    EXPECT_EQ(text("D3"), "W * 2 + 1");
    EXPECT_EQ(type("D3"), "s");
    EXPECT_EQ(type("D4"), "n");
    EXPECT_EQ(text("D4"), "-7.25");
    EXPECT_EQ(text("C4"), "if(L > 50 and W <= 30, 10, 20)");
    EXPECT_EQ(text("B5"), "Строка\nс переводом");
    EXPECT_EQ(text("C5"), "1e-3");  // a number in the exponent form: a numeric cell
    EXPECT_EQ(type("C5"), "n");
    EXPECT_EQ(type("E5"), "s") << "the word 'да' stays text";
    EXPECT_EQ(c.count("B4"), 0u) << "empty cells are not written";
    EXPECT_EQ(c.size(), 26u) << "6 header cells and 20 non-empty cells of the rows";
    // openpyxl, when installed, reads the same values.
    const std::string check = "python3 -I \"" BENDCORE_XLSX_FIXTURES "/check_openpyxl.py\" \"" + xlsxPath + "\"";
    EXPECT_EQ(std::system(check.c_str()), 0) << check;
    fs::remove(xlsxPath);
    fs::remove(jsonPath);
}

// A file written by another program: shared strings, numeric cells, trailing empty cells omitted,
// a second sheet that is not read.
TEST(ConfigurationXlsx, ReadsAForeignFile) {
    const std::string bytes = readFile(BENDCORE_XLSX_FIXTURES "/foreign_table.xlsx");
    ASSERT_FALSE(bytes.empty());
    auto t = configurationTableFromXlsx(bytes);
    ASSERT_TRUE(t.ok()) << t.error().message;
    const ConfigurationTable& table = t.value();
    ASSERT_EQ(table.columns.size(), 4u);
    EXPECT_EQ(columnTitle(table.columns[2]), "suppress:Hole");
    ASSERT_EQ(table.rows.size(), 4u);
    EXPECT_EQ(table.rows[0].designation, "АБВГ.715311.001");
    EXPECT_EQ(table.rows[0].name, "Брусок <базовый> & «короткий»");
    EXPECT_EQ(table.rows[0].cells, (std::vector<std::string>{"40", "30", "0", "steel_s235"}));
    EXPECT_EQ(table.rows[1].cells, (std::vector<std::string>{"85.5", "W * 2 + 1", "1", ""}));
    EXPECT_EQ(table.rows[2].name, "");
    EXPECT_EQ(table.rows[2].cells, (std::vector<std::string>{"if(L > 50, 10, 20)", "", "", ""}));
    EXPECT_EQ(table.rows[3].cells, (std::vector<std::string>{"7", "0.001", "да", "aluminium_6061"}));
}

TEST(ConfigurationXlsx, Errors) {
    auto notZip = configurationTableFromXlsx("this is not a zip file at all, just text");
    ASSERT_FALSE(notZip.ok());
    EXPECT_NE(notZip.error().message.find("XLSX"), std::string::npos) << notZip.error().message;
    // A zip without a workbook.
    auto zip = bendcore::kernel::writeZip({{"readme.txt", "hello"}}, bendcore::kernel::ZipMethod::Stored);
    ASSERT_TRUE(zip.ok());
    EXPECT_FALSE(configurationTableFromXlsx(zip.value()).ok());
    // A header that is not a table of configurations: the error names the XLSX row.
    ConfigurationTable t = sampleTable();
    std::string good = configurationTableToXlsx(t).value();
    auto entries = bendcore::kernel::readZip(good).value();
    for (auto& e : entries) {
        if (e.name == "xl/worksheets/sheet1.xml") {
            const auto at = e.data.find(">designation<");
            ASSERT_NE(at, std::string::npos);
            e.data.replace(at, std::string(">designation<").size(), ">code<");
        }
    }
    auto bad = bendcore::kernel::writeZip(entries, bendcore::kernel::ZipMethod::Stored);
    ASSERT_TRUE(bad.ok());
    auto r = configurationTableFromXlsx(bad.value());
    ASSERT_FALSE(r.ok());
    EXPECT_NE(r.error().message.find("XLSX row 1"), std::string::npos) << r.error().message;
    // An error value in a cell.
    for (auto& e : entries) {
        if (e.name == "xl/worksheets/sheet1.xml") {
            e.data.replace(e.data.find(">code<"), 6, ">designation<");
            const auto at = e.data.find("<c r=\"C2\"><v>40</v></c>");
            ASSERT_NE(at, std::string::npos);
            e.data.replace(at, std::string("<c r=\"C2\"><v>40</v></c>").size(), "<c r=\"C2\" t=\"e\"><v>#DIV/0!</v></c>");
        }
    }
    auto errCell = bendcore::kernel::writeZip(entries, bendcore::kernel::ZipMethod::Stored);
    auto r2 = configurationTableFromXlsx(errCell.value());
    ASSERT_FALSE(r2.ok());
    EXPECT_NE(r2.error().message.find("C2"), std::string::npos) << r2.error().message;
    // A repeated column is found as in CSV.
    ConfigurationTable dup = t;
    dup.columns.push_back(dup.columns[0]);
    for (auto& row : dup.rows) row.cells.push_back("1");
    auto rd = configurationTableFromXlsx(configurationTableToXlsx(dup).value());
    ASSERT_FALSE(rd.ok());
    EXPECT_NE(rd.error().message.find("repeated"), std::string::npos) << rd.error().message;
}

// The built-in decoder agrees with zlib on stored, fixed and dynamic blocks.
TEST(ConfigurationXlsx, BuiltInInflateAgreesWithZlib) {
    using namespace bendcore::kernel;
    if (!zipDeflateAvailable()) GTEST_SKIP() << "the build has no zlib to compare with";
    std::mt19937 rng(12345);
    std::string random(5000, '\0');
    for (char& c : random) c = static_cast<char>(rng());
    std::string text;
    for (int i = 0; i < 400; ++i) text += "if(L > " + std::to_string(i) + ", W * 2 + 1, Брусок №" + std::to_string(i * 7) + ") ";
    std::string runs(100000, 'a');
    std::string mixed;
    for (int i = 0; i < 2000; ++i) mixed += (i % 3 == 0 ? std::string(rng() % 40, 'x') : std::to_string(rng()));
    const std::vector<std::string> samples = {"", "a", "hello hello hello hello", random, text, runs, mixed};
    for (const std::string& data : samples) {
        auto zip = writeZip({{"d", data}}, ZipMethod::Deflate);
        ASSERT_TRUE(zip.ok());
        // Local header: 30 bytes + name + data of the compressed size (at offset 18).
        const std::string& z = zip.value();
        std::uint32_t csize = 0;
        std::memcpy(&csize, z.data() + 18, 4);
        const std::string_view packed(z.data() + 30 + 1, csize);
        auto out = inflateRawBuiltin(packed, data.size());
        ASSERT_TRUE(out.ok()) << out.error().message << " (size " << data.size() << ")";
        EXPECT_EQ(out.value(), data);
    }
    // Damaged streams fail with ParseError.
    auto zip = writeZip({{"d", text}}, ZipMethod::Deflate);
    std::uint32_t csize = 0;
    std::memcpy(&csize, zip.value().data() + 18, 4);
    std::string packed = zip.value().substr(31, csize);
    EXPECT_FALSE(inflateRawBuiltin(packed.substr(0, packed.size() / 2), text.size()).ok());
    EXPECT_FALSE(inflateRawBuiltin(packed, text.size() + 1).ok());
    packed[packed.size() / 3] ^= 0x5A;
    auto broken = inflateRawBuiltin(packed, text.size());
    EXPECT_TRUE(!broken.ok() || broken.value() != text);
}
