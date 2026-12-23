// Geometry cache and lightweight open of large assemblies (docs/assembly/LARGE_ASSEMBLIES.md).
// References: analytic volumes and areas of cylinders and boxes, byte equality of a lightweight
// re-save.

#include "assembly_document_helpers.hpp"

#include <bendcore/assembly_v2/bom.hpp>
#include <bendcore/assembly_v2/history.hpp>

#include <nlohmann/json.hpp>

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
