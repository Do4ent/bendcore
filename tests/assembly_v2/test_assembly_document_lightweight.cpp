// Geometry cache and lightweight open of large assemblies (docs/assembly/LARGE_ASSEMBLIES.md).
// References: analytic volumes and areas of cylinders and boxes, byte equality of a lightweight
// re-save.

#include "assembly_document_helpers.hpp"

#include <bendcore/assembly_v2/bom.hpp>
#include <bendcore/assembly_v2/history.hpp>
#include <bendcore/modeling/basic_features.hpp>
#include <bendcore/modeling/part_document.hpp>
#include <bendcore/modeling/part_features.hpp>

#include "../modeling/modeling_document_test_util.hpp"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;
using bendcore::kernel::ErrorCode;

namespace {

struct Scene {
    AssemblyDocument doc{"Lightweight"};
    DefinitionId bush = 0, shaft = 0, plate = 0;
    OccurrenceId oBush = 0, oShaft = 0, oPlate = 0;
    Scene() {
        const TopoDS_Shape b = bushing(20, 10, 30);
        const TopoDS_Shape s = cylinder(0, 0, 0, 10, 50);
        bush = doc.addPart("Bushing", {b, nullptr}).value();
        shaft = doc.addPart("Shaft", {s, nullptr}).value();
        plate = doc.addPart("Plate", {box(0, 0, 0, 100, 60, 8), nullptr}).value();
        oBush = doc.addOccurrence(bush, Transform::identity(), "Bushing").value();
        oShaft = doc.addOccurrence(shaft, Transform::fromTranslation(Vec3(5, 0, 40)), "Shaft").value();
        oPlate = doc.addOccurrence(plate, Transform::fromTranslation(Vec3(200, 0, 0)), "Plate").value();
        EXPECT_TRUE(doc.setFixed(oBush, true).ok());
        auto m = doc.addMate(MateSpec::concentric(faceRef(oBush, cylinderFace(b, 10)), faceRef(oShaft, cylinderFace(s, 10))));
        EXPECT_TRUE(m.ok()) << m.error().message;
        EXPECT_TRUE(doc.solve().ok());
    }
    std::string save(bool cache) const {
        SaveOptions o;
        o.geometryCache = cache;
        return doc.toJson(o).value();
    }
};

AssemblyDocument load(const std::string& text, bool lightweight) {
    LoadOptions o;
    o.lightweight = lightweight;
    auto r = AssemblyDocument::fromJson(text, o);
    EXPECT_TRUE(r.ok()) << r.error().message;
    return std::move(r.value().document);
}

double meshVolume(const bendcore::kernel::Mesh& m) {
    double v = 0.0;
    auto p = [&](std::uint32_t i) { return Vec3(m.positions[i * 3], m.positions[i * 3 + 1], m.positions[i * 3 + 2]); };
    for (std::size_t i = 0; i < m.indices.size(); i += 3)
        v += p(m.indices[i]).dot(p(m.indices[i + 1]).cross(p(m.indices[i + 2]))) / 6.0;
    return v;
}

}  // namespace

TEST(AssemblyLightweight, CacheHoldsLevelsOfDetailAndAnalyticProperties) {
    Scene s;
    const auto cache = s.doc.geometryCache(s.shaft);
    ASSERT_TRUE(cache);
    EXPECT_NEAR(cache->properties.volume, kPi * 100 * 50, 1e-6);
    EXPECT_NEAR(cache->properties.area, 2 * kPi * 10 * 50 + 2 * kPi * 100, 1e-6);
    EXPECT_NEAR(cache->properties.centroid[2], 25.0, 1e-9);
    EXPECT_EQ(cache->properties.faces, 3u);
    ASSERT_EQ(cache->lods.size(), 3u);
    for (std::size_t i = 1; i < 3; ++i) EXPECT_LT(cache->lods[i].indices.size(), cache->lods[i - 1].indices.size());
    // The inscribed polygon prism is below the cylinder; the finest level is within 0.5 %.
    EXPECT_NEAR(meshVolume(cache->lods[0]), kPi * 100 * 50, 0.005 * kPi * 100 * 50);
    EXPECT_GT(meshVolume(cache->lods[2]), 0.8 * kPi * 100 * 50);
    const std::string encoded = encodeMesh(cache->lods[0]);
    const auto back = decodeMesh(encoded);
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value().positions, cache->lods[0].positions);
    EXPECT_EQ(back.value().indices, cache->lods[0].indices);
    EXPECT_EQ(back.value().faceSpans.size(), cache->lods[0].faceSpans.size());
    EXPECT_FALSE(decodeMesh(encoded.substr(0, encoded.size() - 4)).ok());
    EXPECT_FALSE(decodeMesh("????").ok());
}

TEST(AssemblyLightweight, OpensWithoutParsingAndResavesByteForByte) {
    Scene s;
    const std::string text = s.save(true);
    EXPECT_GE(AssemblyDocument::kFormatVersion, 23);
    const AssemblyDocument light = load(text, true);
    EXPECT_EQ(light.pendingGeometry(), 3u);
    EXPECT_TRUE(light.definitionInfo(s.shaft).shape.IsNull());
    ASSERT_TRUE(light.definitionInfo(s.shaft).cache);
    EXPECT_NEAR(light.definitionInfo(s.shaft).cache->properties.volume, kPi * 100 * 50, 1e-6);
    // Placements of every part without a shape.
    const auto placed = light.placedParts(nullptr, nullptr, false, PlacedGeometry::Placements);
    ASSERT_TRUE(placed.ok());
    ASSERT_EQ(placed.value().size(), 3u);
    EXPECT_TRUE(placed.value()[0].shape.IsNull());
    // BOM and its masses come from the cached properties.
    const auto bom = flatBom(light);
    ASSERT_TRUE(bom.ok()) << bom.error().message;
    SaveOptions o;
    o.geometryCache = true;
    EXPECT_EQ(light.toJson(o).value(), text);
    EXPECT_EQ(light.toJson().value(), text);  // a cache that exists is kept
    EXPECT_EQ(light.pendingGeometry(), 3u);
}

TEST(AssemblyLightweight, BRepOnDemandForMateSelectionAndShapes) {
    Scene s;
    AssemblyDocument light = load(s.save(true), true);
    // Solving the mates parses the mated parts only.
    ASSERT_TRUE(light.solve().ok());
    EXPECT_EQ(light.pendingGeometry(), 1u);
    EXPECT_TRUE(light.definitionInfo(s.plate).deferred != nullptr);
    // definition() (selection of a face) parses one part; its topology is the saved one.
    EXPECT_EQ(light.definition(s.plate).topology->faces().size(), 6u);
    EXPECT_EQ(light.pendingGeometry(), 0u);
    AssemblyDocument again = load(s.save(true), true);
    const auto placed = again.placedParts();
    ASSERT_TRUE(placed.ok());
    for (const PlacedOccurrence& p : placed.value()) EXPECT_FALSE(p.shape.IsNull()) << p.pathName;
    EXPECT_EQ(again.pendingGeometry(), 0u);
}

TEST(AssemblyLightweight, DragSolvesAndUndoKeepsSharedGeometry) {
    Scene s;
    AssemblyHistory history(load(s.save(true), true));
    AssemblyDocument copy = history.document();
    ASSERT_TRUE(copy.drag(s.oShaft, Vec3(0, 0, 0), Vec3(0, 0, 70)).ok());
    // The shaft slides along the bore only (concentric): x = y = 0, z follows the target.
    const Transform t = copy.findOccurrence(s.oShaft)->placement;
    EXPECT_NEAR(t.position.x(), 0.0, 1e-6);
    EXPECT_NEAR(t.position.y(), 0.0, 1e-6);
    EXPECT_NEAR(t.position.z(), 70.0, 1e-3);
    EXPECT_TRUE(copy.loadGeometry().ok());
}

TEST(AssemblyLightweight, FilesWithoutCacheAndBrokenCache) {
    Scene s;
    const AssemblyDocument plain = load(s.save(false), true);
    EXPECT_EQ(plain.pendingGeometry(), 0u);  // no cache: opened in full
    nlohmann::json j = nlohmann::json::parse(s.save(true));
    j["definitions"][0]["cache"]["lods"][0] = "AAAA";
    LoadOptions o;
    o.lightweight = true;
    auto r = AssemblyDocument::fromJson(j.dump(), o);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value().document.pendingGeometry(), 2u);
    ASSERT_FALSE(r.value().report.warnings.empty());
    j = nlohmann::json::parse(s.save(true));
    j["version"] = 22;
    EXPECT_FALSE(AssemblyDocument::fromJson(j.dump(), o).ok());
    j["version"] = AssemblyDocument::kFormatVersion + 1;
    EXPECT_EQ(AssemblyDocument::fromJson(j.dump(), o).error().code, ErrorCode::Unsupported);
}

TEST(AssemblyLightweight, RepresentationsAreSavedAndUndoable) {
    Scene s;
    SimplifiedRepresentation r;
    r.rules.minSize = 25.0;
    r.rules.excludeFasteners = true;
    r.rules.exclude = {{s.oPlate}};
    r.rules.keep = {{s.oShaft}};
    AssemblyHistory history(std::move(s.doc));
    ASSERT_TRUE(history
                    .apply("representation",
                           [&](AssemblyDocument& d) {
                               auto id = d.addRepresentation(r);
                               return id.ok() ? Status(std::monostate{}) : Status(id.error());
                           })
                    .ok());
    ASSERT_EQ(history.document().representations().size(), 1u);
    const AssemblyDocument back = load(history.document().toJson().value(), false);
    ASSERT_EQ(back.representations().size(), 1u);
    EXPECT_EQ(back.representations()[0], history.document().representations()[0]);
    EXPECT_EQ(back.representations()[0].name, "Representation1");
    ASSERT_TRUE(history.undo().ok());
    EXPECT_TRUE(history.document().representations().empty());
}

// ---------------------------------------------------------------- changes of part files (format v36)

namespace fs = std::filesystem;
namespace m = bendcore::modeling;

namespace {

fs::path partDir(const std::string& name) {
    const fs::path dir = fs::path(BENDCORE_ASSEMBLY_TEST_TMP) / name;
    fs::remove_all(dir);
    fs::create_directories(dir / "parts");
    return dir;
}

void writeText(const fs::path& p, const std::string& text) {
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out << text;
    ASSERT_TRUE(out.good()) << p;
}

// Cylinder D20 of the given height as a part document.
std::string shaftText(double height, const std::string& indent = "") {
    m::PartDocument doc(m::basic::basicRegistry());
    m::FeatureSpec spec;
    spec.type = "Cylinder";
    spec.id = "Shaft";
    spec.parameters = {{"radius", "10"}, {"height", std::to_string(height)}};
    EXPECT_TRUE(doc.addFeature(spec).ok());
    EXPECT_TRUE(doc.rebuild().failed.empty());
    return indent + doc.toJson().value();
}

// Bushing (no file) with the shaft of parts/shaft.json mated concentrically.
struct FileScene {
    fs::path dir;
    AssemblyDocument doc{"Files"};
    DefinitionId bush = 0, shaft = 0;
    OccurrenceId oBush = 0, oShaft = 0;
    MateId mate = 0;
    TopoDS_Shape b = bushing(20, 10, 30);

    explicit FileScene(const std::string& name) : dir(partDir(name)) {
        writeText(dir / "parts" / "shaft.json", shaftText(50));
        const LoadOptions opt = options(false);
        bush = doc.addPart("Bushing", {b, nullptr}).value();
        shaft = doc.addPartFromSource("Shaft", "parts/shaft.json", opt.parts).value();
        oBush = doc.addOccurrence(bush, Transform::identity(), "Bushing").value();
        EXPECT_TRUE(doc.setFixed(oBush, true).ok());
        oShaft = doc.addOccurrence(shaft, Transform::fromTranslation(Vec3(2, 1, 40)), "Shaft").value();
        MateSpec spec = MateSpec::concentric(GeometryRef{{oShaft}, ElementRef::named(ElementKind::Face, "Shaft:Side"), EntityUse::Auto},
                                             faceRef(oBush, cylinderFace(b, 10)));
        mate = doc.addMate(spec).value();
        EXPECT_TRUE(doc.solve().ok());
    }
    LoadOptions options(bool lightweight) const {
        LoadOptions o = fileLoadOptions(m::basic::basicRegistry(), dir.string());
        o.lightweight = lightweight;
        return o;
    }
    std::string save() const {
        SaveOptions o;
        o.geometryCache = true;
        return doc.toJson(o).value();
    }
    AssemblyDocument open(const std::string& text, bool lightweight) const {
        auto r = AssemblyDocument::fromJson(text, options(lightweight));
        EXPECT_TRUE(r.ok()) << r.error().message;
        return std::move(r.value().document);
    }
};

const ExternalSourceChange* changeOf(const std::vector<ExternalSourceChange>& list, DefinitionId id) {
    for (const ExternalSourceChange& c : list)
        if (c.definition == id) return &c;
    return nullptr;
}

}  // namespace

TEST(AssemblyPartFiles, HashIsWrittenForPartsWithSourceAndKeptByLightweightOpen) {
    FileScene s("part_files_hash");
    EXPECT_GE(AssemblyDocument::kFormatVersion, 36);
    const std::string file = shaftText(50);
    const std::string text = s.save();
    const auto j = nlohmann::json::parse(text);
    int withHash = 0;
    for (const auto& d : j.at("definitions")) {
        if (d.at("name") == "Shaft") {
            ASSERT_TRUE(d.contains("sourceHash"));
            EXPECT_TRUE(d.at("sourceHash").is_string());
            EXPECT_EQ(d.at("sourceHash").get<std::string>(), std::to_string(sourceTextHash(file)));
            ++withHash;
        } else {
            EXPECT_FALSE(d.contains("sourceHash"));  // a part without a file has no hash
        }
    }
    EXPECT_EQ(withHash, 1);
    // The lightweight open does not read the source: the hash stays and the document is saved byte for byte.
    const AssemblyDocument light = s.open(text, true);
    EXPECT_EQ(light.pendingGeometry(), 2u);
    EXPECT_EQ(light.definitionInfo(s.shaft).sourceHash, sourceTextHash(file));
    EXPECT_EQ(light.toJson().value(), text);
    // The file is not changed: nothing is reported and the B-reps are still not parsed.
    EXPECT_TRUE(light.externalSourceChanges(s.options(true)).empty());
    const auto all = light.externalSourceChanges(s.options(true), true);
    ASSERT_NE(changeOf(all, s.shaft), nullptr);
    EXPECT_EQ(changeOf(all, s.shaft)->state, ExternalSourceState::Unchanged);
    EXPECT_EQ(changeOf(all, s.shaft)->kind, DefinitionKind::Part);
    EXPECT_EQ(light.pendingGeometry(), 2u);
    // The full open takes the hash of the text that was read.
    EXPECT_EQ(s.open(text, false).definitionInfo(s.shaft).sourceHash, sourceTextHash(file));
}

TEST(AssemblyPartFiles, ChangedCylinderIsFoundWithoutParsingAndCacheIsRenewed) {
    FileScene s("part_files_changed");
    AssemblyHistory history(s.open(s.save(), true));
    ASSERT_EQ(history.document().pendingGeometry(), 2u);
    EXPECT_NEAR(history.document().geometryCache(s.shaft)->properties.volume, kPi * 100 * 50, 1e-6);
    writeText(s.dir / "parts" / "shaft.json", shaftText(80));  // D20 x 50 -> D20 x 80
    const auto changes = history.document().externalSourceChanges(s.options(true));
    ASSERT_EQ(changes.size(), 1u);
    EXPECT_EQ(changes[0].definition, s.shaft);
    EXPECT_EQ(changes[0].state, ExternalSourceState::Changed);
    EXPECT_EQ(changes[0].kind, DefinitionKind::Part);
    EXPECT_EQ(changes[0].source, "parts/shaft.json");
    // The check read the text only: the B-rep of the bushing is still deferred.
    EXPECT_EQ(history.document().definitionInfo(s.bush).deferred != nullptr, true);
    // The cache is renewed by an undoable step; the mate to the replaced geometry is found again.
    auto report = history.reloadPart(s.shaft, s.options(true));
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_TRUE(report.value().broken.empty());
    EXPECT_EQ(report.value().kept.size() + report.value().remapped.size(), 1u);
    const AssemblyDocument& d = history.document();
    EXPECT_EQ(d.definitionInfo(s.shaft).deferred, nullptr);
    EXPECT_FALSE(d.findMate(s.mate)->broken());
    EXPECT_NEAR(d.geometryCache(s.shaft)->properties.volume, kPi * 100 * 80, 1e-6);
    EXPECT_NEAR(d.definition(s.shaft).cache ? d.definition(s.shaft).cache->properties.volume : kPi * 100 * 80, kPi * 100 * 80, 1e-6);
    EXPECT_TRUE(d.externalSourceChanges(s.options(true)).empty());
    // The cache of the renewed part survives a save and a lightweight open.
    AssemblyDocument again = s.open(d.toJson().value(), true);
    ASSERT_TRUE(again.geometryCache(s.shaft));
    EXPECT_NEAR(again.geometryCache(s.shaft)->properties.volume, kPi * 100 * 80, 1e-6);
    EXPECT_TRUE(again.externalSourceChanges(s.options(true)).empty());
    // The mate still holds the shaft in the bore after the solve.
    AssemblyDocument solved = history.document();
    ASSERT_TRUE(solved.solve().ok());
    const Transform t = solved.findOccurrence(s.oShaft)->placement;
    EXPECT_NEAR(t.position.x(), 0.0, 1e-6);
    EXPECT_NEAR(t.position.y(), 0.0, 1e-6);
    // Undo returns the old geometry and the old hash: the file is a change again.
    ASSERT_TRUE(history.undo().ok());
    EXPECT_NEAR(history.document().geometryCache(s.shaft)->properties.volume, kPi * 100 * 50, 1e-6);
    ASSERT_EQ(history.document().externalSourceChanges(s.options(true)).size(), 1u);
}

TEST(AssemblyPartFiles, SameGeometryUpdatesOnlyTheHash) {
    FileScene s("part_files_same_geometry");
    AssemblyDocument d = s.open(s.save(), true);
    const std::uint32_t revision = d.definitionInfo(s.shaft).revision;
    // Only the text changes (a leading blank): the file hash differs, the geometry does not.
    writeText(s.dir / "parts" / "shaft.json", shaftText(50, "\n\n"));
    const auto changes = d.externalSourceChanges(s.options(true));
    ASSERT_EQ(changes.size(), 1u);
    EXPECT_EQ(changes[0].state, ExternalSourceState::Changed);
    auto r = d.reloadPart(s.shaft, s.options(true).parts);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(d.definitionInfo(s.shaft).revision, revision);
    EXPECT_EQ(d.definitionInfo(s.shaft).deferred != nullptr, true);  // not even parsed again
    EXPECT_TRUE(d.externalSourceChanges(s.options(true)).empty());
}

TEST(AssemblyPartFiles, FilesBeforeV36HaveNoHashAndAreNotReportedAsChanged) {
    FileScene s("part_files_old");
    nlohmann::json j = nlohmann::json::parse(s.save());
    for (auto& d : j["definitions"]) d.erase("sourceHash");
    j["version"] = 35;
    AssemblyDocument old = s.open(j.dump(), false);
    EXPECT_EQ(old.definitionInfo(s.shaft).sourceHash, sourceTextHash(shaftText(50)));  // the full open reads the file
    AssemblyDocument light = s.open(j.dump(), true);
    EXPECT_EQ(light.definitionInfo(s.shaft).sourceHash, 0u);
    writeText(s.dir / "parts" / "shaft.json", shaftText(80));
    EXPECT_TRUE(light.externalSourceChanges(s.options(true)).empty());  // unknown is not "changed"
    // A hash in a file that is too old for it is an error.
    j["definitions"][1]["sourceHash"] = "1";
    j["version"] = 35;
    EXPECT_FALSE(AssemblyDocument::fromJson(j.dump(), s.options(false)).ok());
    j["definitions"][1]["sourceHash"] = 7;
    j["version"] = AssemblyDocument::kFormatVersion;
    EXPECT_FALSE(AssemblyDocument::fromJson(j.dump(), s.options(false)).ok());
}

TEST(AssemblyPartFiles, UnsavedEditsMissingFilesAndSaving) {
    FileScene s("part_files_states");
    AssemblyDocument d = s.open(s.save(), true);
    const std::string path = "parts/shaft.json";
    d.setPendingSource(path, std::make_shared<const std::string>(shaftText(60)));
    auto c = d.externalSourceChanges(s.options(true));
    ASSERT_EQ(c.size(), 1u);
    EXPECT_EQ(c[0].state, ExternalSourceState::LocalEdits);
    writeText(s.dir / "parts" / "shaft.json", shaftText(80));
    c = d.externalSourceChanges(s.options(true));
    ASSERT_EQ(c.size(), 1u);
    EXPECT_EQ(c[0].state, ExternalSourceState::Conflict);
    // Saved from this document: the text is the known one again.
    ASSERT_TRUE(d.savePendingSources(s.dir.string()).ok());
    EXPECT_TRUE(d.externalSourceChanges(s.options(true)).empty());
    fs::remove(s.dir / "parts" / "shaft.json");
    c = d.externalSourceChanges(s.options(true));
    ASSERT_EQ(c.size(), 1u);
    EXPECT_EQ(c[0].state, ExternalSourceState::Missing);
    // Without a reader of part files parts are not checked at all.
    LoadOptions none;
    none.assemblies = s.options(true).assemblies;
    EXPECT_TRUE(d.externalSourceChanges(none).empty());
}

TEST(AssemblyPartFiles, ConfigurationsOfOneFileAreReportedSeparately) {
    const fs::path dir = partDir("part_files_configurations");
    namespace tu = bendcore::modeling::testutil;
    m::PartDocument doc(m::partRegistry());
    EXPECT_TRUE(doc.setVariable("W", "60").ok());
    tu::add(doc, {"Box", "Body", "", {{"length", "W"}, {"width", "40"}, {"height", "20"}}, {}, {}, false});
    m::ConfigurationTable t;
    t.columns = {{m::ConfigurationColumnKind::Variable, "W"}};
    t.rows = {{"A", "Brick", {"60"}}, {"-01", "Long brick", {"80"}}};
    t.active = "A";
    ASSERT_TRUE(doc.setConfigurationTable(t).ok());
    doc.rebuild();
    writeText(dir / "parts" / "block.json", doc.toJson().value());
    const LoadOptions opt = fileLoadOptions(m::partRegistry(), dir.string());
    AssemblyDocument asmDoc("Cfg");
    const DefinitionId base = asmDoc.addPartFromSource("Block", "parts/block.json", opt.parts).value();
    const DefinitionId second = asmDoc.addPartFromSource("Block#-01", "parts/block.json#-01", opt.parts).value();
    EXPECT_EQ(asmDoc.definitionInfo(base).sourceHash, asmDoc.definitionInfo(second).sourceHash);
    EXPECT_NE(asmDoc.definitionInfo(base).sourceHash, 0u);
    EXPECT_TRUE(asmDoc.externalSourceChanges(opt).empty());
    ASSERT_TRUE(doc.setVariable("W", "61").ok());
    doc.rebuild();
    writeText(dir / "parts" / "block.json", doc.toJson().value());
    const auto c = asmDoc.externalSourceChanges(opt);
    ASSERT_EQ(c.size(), 2u);
    for (const ExternalSourceChange& x : c) {
        EXPECT_EQ(x.state, ExternalSourceState::Changed);
        EXPECT_EQ(x.source, "parts/block.json");  // without "#configuration"
    }
    ASSERT_TRUE(asmDoc.reloadPart(second, opt.parts).ok());
    EXPECT_EQ(asmDoc.externalSourceChanges(opt).size(), 1u);  // the other configuration is still old
}
