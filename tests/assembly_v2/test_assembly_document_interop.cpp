// Exchange of level 2 (D3): pack and unpack of a project with its documents, the reference
// manager, hierarchical glTF, STEP by display states and STEP as a set of files.

#include "assembly_document_helpers.hpp"

#include <bendcore/assembly_v2/analysis.hpp>
#include <bendcore/assembly_v2/project.hpp>
#include <bendcore/kernel/mesh_formats.hpp>
#include <bendcore/kernel/xcaf_io.hpp>
#include <bendcore/modeling/basic_features.hpp>
#include <bendcore/modeling/naming.hpp>
#include <bendcore/modeling/part_document.hpp>

#include <BRepAdaptor_Surface.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <GeomAbs_SurfaceType.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;
using bendcore::kernel::ErrorCode;
namespace fs = std::filesystem;
namespace modeling = bendcore::modeling;
namespace pr = bendcore::assembly_v2::project;
namespace k = bendcore::kernel;
using json = nlohmann::json;

namespace {

constexpr double kPi = 3.14159265358979323846;

fs::path testDir(const std::string& name) {
    const fs::path dir = fs::path(BENDCORE_ASSEMBLY_TEST_TMP) / name;
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}

void writeText(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary);
    out << text;
    ASSERT_TRUE(out.good()) << p;
}

std::string readText(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

std::string cylinderPart(double radius, double height) {
    modeling::PartDocument doc(modeling::basic::basicRegistry());
    modeling::FeatureSpec spec;
    spec.type = "Cylinder";
    spec.id = "Body";
    spec.parameters = {{"radius", std::to_string(radius)}, {"height", std::to_string(height)}};
    EXPECT_TRUE(doc.addFeature(spec).ok());
    EXPECT_TRUE(doc.rebuild().failed.empty());
    return doc.toJson().value();
}

LoadOptions optionsAt(const fs::path& dir) { return fileLoadOptions(modeling::basic::basicRegistry(), dir.string()); }

// The project on disk: main.bcasm.json with parts/shaft.bcpart.json and a subassembly
// pair/pair.bcasm.json of two pins (parts/pin.bcpart.json), used twice; a drawing of the shaft.
void writeProject(const fs::path& dir) {
    writeText(dir / "parts" / "shaft.bcpart.json", cylinderPart(10, 50));
    writeText(dir / "parts" / "pin.bcpart.json", cylinderPart(4, 20));
    fs::create_directories(dir / "pair");
    const PartResolver resolver = filePartResolver(modeling::basic::basicRegistry(), (dir / "pair").string());
    AssemblyDocument pair("Pair");
    const auto pin = pair.addPartFromSource("Pin", "../parts/pin.bcpart.json", resolver);
    ASSERT_TRUE(pin) << pin.error().message;
    ASSERT_TRUE(pair.addOccurrence(pin.value(), Transform::fromTranslation(Vec3(0, 0, 0))));
    ASSERT_TRUE(pair.addOccurrence(pin.value(), Transform::fromTranslation(Vec3(30, 0, 0))));
    writeText(dir / "pair" / "pair.bcasm.json", pair.toJson().value());

    AssemblyDocument main("Main");
    const PartResolver root = filePartResolver(modeling::basic::basicRegistry(), dir.string());
    const auto shaft = main.addPartFromSource("Shaft", "parts/shaft.bcpart.json", root);
    ASSERT_TRUE(shaft) << shaft.error().message;
    ASSERT_TRUE(main.addOccurrence(shaft.value(), Transform::fromTranslation(Vec3(0, 0, 10))));
    const auto sub = main.addSubassemblyFromSource("Pair", "pair/pair.bcasm.json", optionsAt(dir));
    ASSERT_TRUE(sub) << sub.error().message;
    ASSERT_TRUE(main.addOccurrence(sub.value(), Transform::fromTranslation(Vec3(100, 0, 0))));
    ASSERT_TRUE(main.addOccurrence(sub.value(), Transform::fromTranslation(Vec3(0, 100, 0))));
    writeText(dir / "main.bcasm.json", main.toJson().value());

    const json drawing{{"format", "bendcore-drawing-file"}, {"version", 1}, {"modelName", "shaft.bcpart.json"},
                       {"drawing", "{}"}, {"model", cylinderPart(10, 50)}};
    writeText(dir / "shaft.bcdrw.json", drawing.dump());
}

std::vector<pr::ProjectFile> filesOf(const fs::path& dir) {
    std::vector<pr::ProjectFile> files;
    for (const auto& e : fs::recursive_directory_iterator(dir))
        if (e.is_regular_file()) files.push_back({e.path().lexically_relative(dir).generic_string(), readText(e.path())});
    std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.path < b.path; });
    return files;
}

struct Snapshot {
    std::vector<std::string> paths;
    std::vector<std::array<double, 3>> positions;
    double volume = 0.0;
};

Snapshot snapshot(const AssemblyDocument& doc) {
    Snapshot s;
    const auto placed = doc.placedParts();
    EXPECT_TRUE(placed) << placed.error().message;
    for (const PlacedOccurrence& p : placed.value()) {
        s.paths.push_back(p.pathName);
        const Vec3 t = p.world.position;
        s.positions.push_back({t.x(), t.y(), t.z()});
        s.volume += volumeOf(p.shape);
    }
    return s;
}

AssemblyDocument open(const fs::path& dir, const std::string& file, LoadReport* report = nullptr) {
    auto loaded = AssemblyDocument::fromJson(readText(dir / file), optionsAt(dir));
    EXPECT_TRUE(loaded) << loaded.error().message;
    if (report) *report = loaded.value().report;
    return std::move(loaded.value().document);
}

TEST(AssemblyInterop, ReferencesOfAProject) {
    const fs::path dir = testDir("interop_refs");
    writeProject(dir);
    const auto refs = pr::references(filesOf(dir));
    ASSERT_TRUE(refs) << refs.error().message;
    std::vector<std::string> list;
    for (const pr::Reference& r : refs.value()) {
        EXPECT_FALSE(r.missing) << r.from << " -> " << r.reference;
        list.push_back(r.from + " " + r.kind + " " + r.target);
    }
    for (const char* expected : {"main.bcasm.json part parts/shaft.bcpart.json",
                                 "main.bcasm.json subassembly pair/pair.bcasm.json",
                                 "pair/pair.bcasm.json part parts/pin.bcpart.json",
                                 "shaft.bcdrw.json drawing-model parts/shaft.bcpart.json"})
        EXPECT_NE(std::find(list.begin(), list.end(), expected), list.end()) << expected;
}

TEST(AssemblyInterop, PackUnpackElsewhereAndOpen) {
    const fs::path dir = testDir("interop_pack");
    writeProject(dir);
    const Snapshot before = snapshot(open(dir, "main.bcasm.json"));
    ASSERT_EQ(before.paths.size(), 5u);
    EXPECT_NEAR(before.volume, kPi * 100 * 50 + 4 * kPi * 16 * 20, 1e-6);

    pr::PackOptions o;
    o.prefix = "Заказ7_";
    o.suffix = "_A";
    const auto archive = pr::pack(filesOf(dir), "main.bcasm.json", o);
    ASSERT_TRUE(archive) << archive.error().message;
    const auto package = pr::unpack(archive.value());
    ASSERT_TRUE(package) << package.error().message;
    EXPECT_EQ(package.value().root, "Заказ7_main_A.bcasm.json");
    std::vector<std::string> names;
    for (const auto& f : package.value().files) names.push_back(f.path);
    std::sort(names.begin(), names.end());
    EXPECT_EQ(names, (std::vector<std::string>{"pair/Заказ7_pair_A.bcasm.json", "parts/Заказ7_pin_A.bcpart.json",
                                               "parts/Заказ7_shaft_A.bcpart.json", "Заказ7_main_A.bcasm.json",
                                               "Заказ7_shaft_A.bcdrw.json"}));

    const fs::path out = testDir("interop_unpacked");
    for (const auto& f : package.value().files) writeText(out / f.path, f.data);
    fs::remove_all(dir);  // nothing may still come from the source folder
    LoadReport report;
    const AssemblyDocument again = open(out, package.value().root, &report);
    for (const SourceDiagnostic& s : report.sources)
        EXPECT_TRUE(s.status == SourceStatus::Loaded || s.status == SourceStatus::AssemblyLoaded)
            << s.name << " " << toString(s.status) << " " << s.message;
    const Snapshot after = snapshot(again);
    EXPECT_EQ(after.paths, before.paths);
    ASSERT_EQ(after.positions.size(), before.positions.size());
    for (std::size_t i = 0; i < after.positions.size(); ++i)
        for (int c = 0; c < 3; ++c) EXPECT_NEAR(after.positions[i][c], before.positions[i][c], 1e-12);
    EXPECT_NEAR(after.volume, before.volume, 1e-9);
    const auto refs = pr::references(filesOf(out));
    ASSERT_TRUE(refs);
    for (const pr::Reference& r : refs.value()) EXPECT_FALSE(r.missing) << r.from << " -> " << r.reference;
    EXPECT_NE(readText(out / "Заказ7_shaft_A.bcdrw.json").find("Заказ7_shaft_A.bcpart.json"), std::string::npos);
}

TEST(AssemblyInterop, RenameRetargetAndMissingFiles) {
    const fs::path dir = testDir("interop_rename");
    writeProject(dir);
    auto files = filesOf(dir);
    const auto renamed = pr::renameFiles(files, {{"parts/pin.bcpart.json", "lib/dowel.bcpart.json"}});
    ASSERT_TRUE(renamed) << renamed.error().message;
    EXPECT_EQ(renamed.value().changed, (std::vector<std::string>{"pair/pair.bcasm.json", "lib/dowel.bcpart.json"}));
    const auto refs = pr::references(renamed.value().files);
    ASSERT_TRUE(refs);
    bool found = false;
    for (const pr::Reference& r : refs.value())
        if (r.from == "pair/pair.bcasm.json") {
            EXPECT_EQ(r.reference, "../lib/dowel.bcpart.json");
            EXPECT_EQ(r.target, "lib/dowel.bcpart.json");
            found = true;
        }
    EXPECT_TRUE(found);

    // Replace the path: the assembly takes another document for the shaft.
    files.push_back({"parts/long.bcpart.json", cylinderPart(10, 80)});
    const auto swapped = pr::retarget(files, "parts/shaft.bcpart.json", "parts/long.bcpart.json");
    ASSERT_TRUE(swapped) << swapped.error().message;
    const fs::path out = testDir("interop_retarget");
    for (const auto& f : swapped.value().files) writeText(out / f.path, f.data);
    EXPECT_NEAR(snapshot(open(out, "main.bcasm.json")).volume, kPi * 100 * 80 + 4 * kPi * 16 * 20, 1e-6);

    // A file that is not in the set: listed as missing, refused by the packaging.
    std::vector<pr::ProjectFile> without;
    for (const auto& f : filesOf(dir))
        if (f.path != "parts/pin.bcpart.json") without.push_back(f);
    const auto refused = pr::pack(without, "main.bcasm.json");
    ASSERT_FALSE(refused);
    EXPECT_NE(refused.error().message.find("pin.bcpart.json"), std::string::npos);
    pr::PackOptions allow;
    allow.allowMissing = true;
    EXPECT_TRUE(pr::pack(without, "main.bcasm.json", allow));
    EXPECT_FALSE(pr::renameFiles(files, {{"parts/pin.bcpart.json", "main.bcasm.json"}}));
    EXPECT_FALSE(pr::renameFiles(files, {{"parts/pin.bcpart.json", "../x.json"}}));
    EXPECT_FALSE(pr::unpack("not a zip"));
    const auto evil = k::writeZip({{"../evil.json", "{}"}}, k::ZipMethod::Stored);
    ASSERT_TRUE(evil);
    EXPECT_FALSE(pr::unpack(evil.value()));
}

TEST(AssemblyInterop, BindSourcesOfEmbeddedParts) {
    const fs::path dir = testDir("interop_bind");
    const std::string part = cylinderPart(6, 12);
    auto doc = modeling::PartDocument::fromJson(part, modeling::basic::basicRegistry());
    ASSERT_TRUE(doc);
    auto data = partDataFromDocument(doc.value());
    ASSERT_TRUE(data);
    AssemblyDocument a("Embedded");
    const auto def = a.addPart("Disk", data.value());
    ASSERT_TRUE(def);
    ASSERT_TRUE(a.addOccurrence(def.value(), Transform::identity()));
    std::vector<pr::ProjectFile> files{{"a.bcasm.json", a.toJson().value()}, {"disk.bcpart.json", part}};
    const auto bound = pr::bindSources(files, {{"a.bcasm.json", static_cast<std::uint32_t>(def.value()), "disk.bcpart.json"}});
    ASSERT_TRUE(bound) << bound.error().message;
    for (const auto& f : bound.value().files) writeText(dir / f.path, f.data);
    LoadReport report;
    open(dir, "a.bcasm.json", &report);
    ASSERT_EQ(report.sources.size(), 1u);
    EXPECT_EQ(report.sources.front().status, SourceStatus::Loaded) << report.sources.front().message;
}

// Column-major 4x4 of a glTF node (matrix, or translation/rotation/scale).
std::array<double, 16> nodeMatrix(const json& n) {
    std::array<double, 16> m{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    if (n.contains("matrix")) {
        for (int i = 0; i < 16; ++i) m[i] = n["matrix"][i].get<double>();
        return m;
    }
    std::array<double, 4> q{0, 0, 0, 1};
    if (n.contains("rotation"))
        for (int i = 0; i < 4; ++i) q[i] = n["rotation"][i].get<double>();
    const double x = q[0], y = q[1], z = q[2], w = q[3];
    m = {1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w), 0,
         2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w), 0,
         2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y), 0,
         0, 0, 0, 1};
    if (n.contains("translation"))
        for (int i = 0; i < 3; ++i) m[12 + i] = n["translation"][i].get<double>();
    return m;
}

std::array<double, 16> multiply(const std::array<double, 16>& a, const std::array<double, 16>& b) {
    std::array<double, 16> r{};
    for (int c = 0; c < 4; ++c)
        for (int row = 0; row < 4; ++row)
            for (int i = 0; i < 4; ++i) r[c * 4 + row] += a[i * 4 + row] * b[c * 4 + i];
    return r;
}

TEST(AssemblyInterop, GltfKeepsTheTreeAndInstances) {
    const fs::path dir = testDir("interop_gltf");
    writeProject(dir);
    const AssemblyDocument doc = open(dir, "main.bcasm.json");
    const auto x = doc.toXcaf();
    ASSERT_TRUE(x) << x.error().message;
    k::GltfExportOptions o;
    o.binary = false;
    o.hierarchy = true;
    const auto text = k::exportGltf(x.value(), o);
    ASSERT_TRUE(text) << text.error().message;
    const json g = json::parse(text.value());
    // Tree: root; shaft, two subassembly nodes; two pins under each of them.
    ASSERT_EQ(g["nodes"].size(), 8u);
    // Two parts, so two meshes: the four pins share one.
    ASSERT_EQ(g["meshes"].size(), 2u);
    ASSERT_EQ(g["scenes"][0]["nodes"].size(), 1u);
    std::vector<std::array<double, 3>> origins;
    std::map<int, int> uses;
    std::function<void(int, const std::array<double, 16>&)> visit = [&](int index, const std::array<double, 16>& parent) {
        const json& n = g["nodes"][index];
        const auto world = multiply(parent, nodeMatrix(n));
        if (n.contains("mesh")) {
            ++uses[n["mesh"].get<int>()];
            origins.push_back({world[12], world[13], world[14]});
        }
        if (n.contains("children"))
            for (const json& c : n["children"]) visit(c.get<int>(), world);
    };
    visit(g["scenes"][0]["nodes"][0].get<int>(), {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1});
    std::vector<int> counts;
    for (const auto& [mesh, n] : uses) counts.push_back(n);
    std::sort(counts.begin(), counts.end());
    EXPECT_EQ(counts, (std::vector<int>{1, 4}));
    // Millimetres, Z up -> metres, Y up: (x, y, z) -> (x, z, -y) / 1000.
    std::vector<std::array<double, 3>> expected;
    for (const auto& p : {std::array<double, 3>{0, 0, 10}, {100, 0, 0}, {130, 0, 0}, {0, 100, 0}, {30, 100, 0}})
        expected.push_back({p[0] / 1000, p[2] / 1000, -p[1] / 1000});
    ASSERT_EQ(origins.size(), expected.size());
    for (const auto& e : expected)
        EXPECT_TRUE(std::any_of(origins.begin(), origins.end(), [&](const auto& p) {
            return std::abs(p[0] - e[0]) + std::abs(p[1] - e[1]) + std::abs(p[2] - e[2]) < 1e-9;
        })) << e[0] << " " << e[1] << " " << e[2];
}

TEST(AssemblyInterop, StepSetKeepsMassAndPositions) {
    const fs::path dir = testDir("interop_stepset");
    writeProject(dir);
    const AssemblyDocument doc = open(dir, "main.bcasm.json");
    const Snapshot before = snapshot(doc);
    const auto set = doc.exportStepSet("main", {k::StepSchema::AP242});
    ASSERT_TRUE(set) << set.error().message;
    EXPECT_GE(set.value().size(), 3u);
    const auto back = AssemblyDocument::importStepSet(set.value(), "main.stp");
    ASSERT_TRUE(back) << back.error().message;
    const Snapshot after = snapshot(back.value());
    ASSERT_EQ(after.paths.size(), before.paths.size());
    EXPECT_NEAR(after.volume, before.volume, 1e-6 * before.volume);
    for (std::size_t i = 0; i < before.positions.size(); ++i)
        EXPECT_TRUE(std::any_of(after.positions.begin(), after.positions.end(), [&](const auto& p) {
            return std::abs(p[0] - before.positions[i][0]) + std::abs(p[1] - before.positions[i][1]) +
                       std::abs(p[2] - before.positions[i][2]) < 1e-7;
        }));
}

TEST(AssemblyInterop, StepByDisplayState) {
    const fs::path dir = testDir("interop_display");
    writeProject(dir);
    AssemblyDocument doc = open(dir, "main.bcasm.json");
    const auto placed = doc.placedParts().value();
    ASSERT_EQ(placed.size(), 5u);
    DisplayState red;  // the first pin of the first subassembly red, the shaft hidden
    red.name = "Red";
    DisplayEntry colour;
    colour.path = placed[1].path;
    colour.color = k::AssemblyColor{1, 0, 0, 1};
    DisplayEntry hidden;
    hidden.path = placed[0].path;
    hidden.visible = false;
    red.entries = {colour, hidden};
    ASSERT_TRUE(doc.addDisplayState(red));
    DisplayState all;
    all.name = "All";
    ASSERT_TRUE(doc.addDisplayState(all));

    DisplayExportOptions o;
    o.state = "Red";
    o.stateLayers = true;
    const auto step = doc.exportStepDisplay(o, {k::StepSchema::AP242});
    ASSERT_TRUE(step) << step.error().message;
    const auto back = k::readStepAssembly(step.value());
    ASSERT_TRUE(back) << back.error().message;
    const auto flat = k::flattenAssembly(back.value());
    ASSERT_TRUE(flat);
    ASSERT_EQ(flat.value().size(), 4u);  // the shaft is hidden
    int reds = 0;
    for (const k::PlacedPart& p : flat.value()) {
        const auto& def = back.value().definitions[p.definition];
        const bool isRed = p.color && p.color->r > 0.99 && p.color->g < 0.01;
        if (isRed) ++reds;
        EXPECT_NE(std::find(def.layers.begin(), def.layers.end(), "Red"), def.layers.end()) << p.path;
        EXPECT_NE(std::find(def.layers.begin(), def.layers.end(), "All"), def.layers.end()) << p.path;
    }
    EXPECT_EQ(reds, 1);

    o.omitHidden = false;
    const auto everything = doc.toXcafDisplay(o);
    ASSERT_TRUE(everything);
    EXPECT_EQ(k::flattenAssembly(everything.value()).value().size(), 5u);
    o.state = "nope";
    EXPECT_FALSE(doc.toXcafDisplay(o));
}

}  // namespace

// ------------------------------------------------------------------------------- PMI in a STEP set

namespace {

// Plate 80 x 60 x 20 with a through hole of diameter 12, as a part document with the saved
// measurement "Width" between its faces x = 0 and x = 80.
struct PmiPlate {
    modeling::PartDocument document{modeling::partRegistry()};
    static constexpr double volume = 80.0 * 60.0 * 20.0 - kPi * 36.0 * 20.0;
};

PmiPlate makePmiPlate(bool withMeasurement = true) {
    PmiPlate plate;
    modeling::PartDocument& doc = plate.document;
    modeling::FeatureSpec box;
    box.type = "Box";
    box.id = "Base";
    box.parameters = {{"length", "80"}, {"width", "60"}, {"height", "20"}};
    EXPECT_TRUE(doc.addFeature(box).ok());
    EXPECT_TRUE(doc.rebuild().failed.empty());
    modeling::NamedShape shape = doc.finalShape();
    TopoDS_Shape top;
    for (TopExp_Explorer e(shape.shape(), TopAbs_FACE); e.More(); e.Next()) {
        BRepAdaptor_Surface s(TopoDS::Face(e.Current()), false);
        if (s.GetType() == GeomAbs_Plane && std::abs(s.Plane().Axis().Direction().Z()) > 0.9 && s.Plane().Location().Z() > 10.0)
            top = e.Current();
    }
    auto topRef = modeling::makeReference(shape, top);
    EXPECT_TRUE(topRef.ok());
    modeling::FeatureSpec hole;
    hole.type = "Hole";
    hole.id = "Bore";
    hole.parameters = {{"diameter", "12"}, {"x", "40"}, {"y", "30"}, {"z", "20"}};
    hole.references = {{"face", {topRef.value()}}};
    hole.options = {{"end", "through"}};
    EXPECT_TRUE(doc.addFeature(hole).ok());
    EXPECT_TRUE(doc.rebuild().failed.empty());
    if (!withMeasurement) return plate;
    shape = doc.finalShape();
    std::vector<modeling::TopoReference> sides;
    for (TopExp_Explorer e(shape.shape(), TopAbs_FACE); e.More(); e.Next()) {
        BRepAdaptor_Surface s(TopoDS::Face(e.Current()), false);
        if (s.GetType() == GeomAbs_Plane && std::abs(s.Plane().Axis().Direction().X()) > 0.9) {
            auto r = modeling::makeReference(shape, e.Current());
            EXPECT_TRUE(r.ok());
            sides.push_back(r.value());
        }
    }
    EXPECT_EQ(sides.size(), 2u);
    EXPECT_TRUE(doc.addMeasurement(modeling::MeasurementType::Distance, sides[0], sides[1], "Width").ok());
    // The wall of the bore: its radius (6) is written as the diameter 12.
    TopoDS_Shape wall;
    for (TopExp_Explorer e(shape.shape(), TopAbs_FACE); e.More(); e.Next()) {
        if (BRepAdaptor_Surface(TopoDS::Face(e.Current()), false).GetType() == GeomAbs_Cylinder) wall = e.Current();
    }
    auto wallRef = modeling::makeReference(shape, wall);
    EXPECT_TRUE(wallRef.ok());
    EXPECT_TRUE(doc.addMeasurement(modeling::MeasurementType::Radius, wallRef.value(), std::nullopt, "Bore").ok());
    return plate;
}

DefinitionId addPlate(AssemblyDocument& doc, modeling::PartDocument& part, const std::string& name) {
    auto data = partDataFromDocument(static_cast<const modeling::PartDocument&>(part));
    EXPECT_TRUE(data.ok());
    data.value().document = std::make_shared<const std::string>(part.toJson().value());
    return doc.addPart(name, data.value()).value();
}

double volumeOfShape(const TopoDS_Shape& shape) {
    GProp_GProps props;
    BRepGProp::VolumeProperties(shape, props);
    return props.Mass();
}

}  // namespace

TEST(AssemblyInterop, StepSetWritesTheNominalDimensionsOfTheSavedMeasurements) {
    PmiPlate plate = makePmiPlate();
    AssemblyDocument doc("Unit");
    const DefinitionId def = addPlate(doc, plate.document, "Plate");
    ASSERT_TRUE(doc.addOccurrence(def, Transform::identity(), "plate"));
    // The measurement is the stored one: 80 between the end faces, the hole is Ø12 by construction.
    ASSERT_NEAR(volumeOfShape(doc.definition(def).shape), PmiPlate::volume, 1e-6 * PmiPlate::volume);

    std::vector<std::string> warnings;
    const auto set = doc.exportStepSet("unit", {k::StepSchema::AP242}, true, &warnings);
    ASSERT_TRUE(set) << set.error().message;
    EXPECT_TRUE(warnings.empty()) << (warnings.empty() ? "" : warnings.front());
    const auto back = AssemblyDocument::importStepSet(set.value(), "unit.stp");
    ASSERT_TRUE(back) << back.error().message;
    const Definition* imported = nullptr;
    for (const Definition& d : back.value().definitions())
        if (d.kind == DefinitionKind::Part) imported = &d;
    ASSERT_NE(imported, nullptr);
    EXPECT_NEAR(volumeOfShape(imported->shape), PmiPlate::volume, 1e-6 * PmiPlate::volume);
    ASSERT_EQ(imported->importedDimensions.size(), 2u);  // the two saved measurements, nothing else is invented
    std::map<k::PmiDimensionType, double> byType;
    for (const ImportedDimension& d : imported->importedDimensions) {
        byType[d.type] = d.value;
        EXPECT_FALSE(d.tolerance);  // the part stores no tolerances
    }
    ASSERT_TRUE(byType.count(k::PmiDimensionType::LinearDistance));
    ASSERT_TRUE(byType.count(k::PmiDimensionType::Diameter));
    EXPECT_NEAR(byType[k::PmiDimensionType::LinearDistance], 80.0, 1e-6);
    EXPECT_NEAR(byType[k::PmiDimensionType::Diameter], 12.0, 1e-6);
    const auto placed = back.value().placedParts();
    ASSERT_TRUE(placed);
    EXPECT_EQ(placed.value().size(), 1u);

    // Without the option the result is what it was: no dimension in the files, none read back.
    const auto plain = doc.exportStepSet("unit", {k::StepSchema::AP242});
    ASSERT_TRUE(plain) << plain.error().message;
    for (const k::StepFile& f : plain.value()) EXPECT_EQ(f.data.find("DIMENSIONAL_"), std::string::npos) << f.name;
    const auto plainBack = AssemblyDocument::importStepSet(plain.value(), "unit.stp");
    ASSERT_TRUE(plainBack) << plainBack.error().message;
    for (const Definition& d : plainBack.value().definitions()) EXPECT_TRUE(d.importedDimensions.empty());
    // PMI needs AP242.
    EXPECT_EQ(doc.exportStepSet("unit", {k::StepSchema::AP214}, true).error().code, ErrorCode::InvalidInput);
}

TEST(AssemblyInterop, StepSetPmiOfAPartWithoutMeasurementsIsEmptyAndUnchanged) {
    PmiPlate plate = makePmiPlate(false);
    AssemblyDocument doc("Unit");
    ASSERT_TRUE(doc.addOccurrence(addPlate(doc, plate.document, "Plate"), Transform::identity(), "plate"));
    std::vector<std::string> warnings;
    const auto withPmi = doc.exportStepSet("unit", {k::StepSchema::AP242}, true, &warnings);
    const auto without = doc.exportStepSet("unit", {k::StepSchema::AP242});
    ASSERT_TRUE(withPmi) << withPmi.error().message;
    ASSERT_TRUE(without);
    EXPECT_TRUE(warnings.empty());
    ASSERT_EQ(withPmi.value().size(), without.value().size());
    for (std::size_t i = 0; i < withPmi.value().size(); ++i) EXPECT_EQ(withPmi.value()[i].name, without.value()[i].name);
}
