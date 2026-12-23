// Assembly features (B3, docs/assembly/ASSEMBLY_FEATURES.md). References are analytic: a cut of a
// box removes exactly the volume of the intersection of the box with the plate, a hole pi r^2 h, a
// fillet of an edge of length L (1 - pi/4) r^2 L, a chamfer d^2 L / 2.

#include "series_helpers.hpp"

#include <bendcore/assembly_v2/analysis.hpp>
#include <bendcore/assembly_v2/bom.hpp>
#include <bendcore/assembly_v2/history.hpp>
#include <bendcore/assembly_v2/interference.hpp>
#include <bendcore/kernel/shape.hpp>
#include <bendcore/kernel/step_io.hpp>

#include <nlohmann/json.hpp>

#include <BRepAdaptor_Curve.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;
using bendcore::kernel::ErrorCode;
using nlohmann::json;

namespace {

constexpr double kPlate = 100.0 * 100.0 * 20.0;

struct Scene {
    AssemblyDocument doc{"Features"};
    DefinitionId plate = 0;
    OccurrenceId left = 0, right = 0;
};

// Two instances of a plate 100 x 100 x 20 (z 0..20), the second far away along X.
Scene scene() {
    Scene s;
    s.plate = addPlate(s.doc, "Plate", 100, 100, 20);
    s.left = place(s.doc, s.plate, 0, 0, 0);
    s.right = place(s.doc, s.plate, 300, 0, 0);
    return s;
}

AssemblyFeature cutAt(OccurrenceId target, const Vec3& origin, double w, double h, double depth) {
    AssemblyFeature f;
    f.kind = AssemblyFeatureKind::Cut;
    f.targets = {{target}};
    f.placement.origin = origin;
    f.width = w;
    f.height = h;
    f.depth = depth;
    return f;
}

std::uint32_t verticalEdge(const AssemblyDocument& doc, DefinitionId def, double x, double y) {
    const Definition& d = doc.definition(def);
    for (std::uint32_t i = 0; i < d.topology->edges().size(); ++i) {
        BRepAdaptor_Curve c(d.topology->edges()[i].edge);
        const gp_Pnt a = c.Value(c.FirstParameter()), b = c.Value(c.LastParameter());
        if (std::abs(a.X() - x) < 1e-6 && std::abs(b.X() - x) < 1e-6 && std::abs(a.Y() - y) < 1e-6 &&
            std::abs(b.Y() - y) < 1e-6)
            return i;
    }
    ADD_FAILURE() << "no vertical edge at " << x << ", " << y;
    return 0;
}

}  // namespace

TEST(AssemblyFeatures, CutRemovesTheIntersectionVolumeInTheAssemblyOnly) {
    Scene s = scene();
    // 20 x 10 centred on the edge x = 50 of the left plate, depth 5: 10 x 10 x 5 lies in the plate.
    auto id = s.doc.addAssemblyFeature(cutAt(s.left, Vec3(50, 0, 20), 20, 10, 5));
    ASSERT_TRUE(id.ok()) << id.error().message;
    EXPECT_EQ(id.value(), "AsmFeature001");
    EXPECT_NEAR(placedVolume(s.doc, s.left), kPlate - 500.0, 1e-6);
    EXPECT_NEAR(placedVolume(s.doc, s.right), kPlate, 1e-6);
    // The part and its document are not changed.
    EXPECT_NEAR(volume(s.doc.definition(s.plate).shape), kPlate, 1e-6);
    EXPECT_EQ(s.doc.partDocumentOf(s.plate).value().featureIds().size(), 2u);

    const Bom flat = flatBom(s.doc).value();
    EXPECT_NEAR(flat.totalVolume, 2 * kPlate - 500.0, 1e-5);
    ASSERT_TRUE(flat.totalMass.has_value());
    EXPECT_NEAR(*flat.totalMass, (2 * kPlate - 500.0) * 7850e-9, 1e-9);
    ASSERT_EQ(flat.rows.size(), 1u);
    EXPECT_EQ(flat.rows[0].quantity, 2);
    EXPECT_NEAR(flat.rows[0].unitVolume, kPlate - 250.0, 1e-5);
    EXPECT_NEAR(structuredBom(s.doc).value().totalVolume, 2 * kPlate - 500.0, 1e-5);
    const AssemblyMassReport mass = computeAssemblyMass(s.doc).value();
    EXPECT_NEAR(mass.volume, 2 * kPlate - 500.0, 1e-5);

    ASSERT_TRUE(s.doc.setAssemblyFeatureSuppressed(id.value(), true).ok());
    EXPECT_NEAR(placedVolume(s.doc, s.left), kPlate, 1e-6);
    ASSERT_TRUE(s.doc.setAssemblyFeatureSuppressed(id.value(), false).ok());
    ASSERT_TRUE(s.doc.removeAssemblyFeature(id.value()).ok());
    EXPECT_NEAR(placedVolume(s.doc, s.left), kPlate, 1e-6);
}

TEST(AssemblyFeatures, CutOnAFaceFollowsTheComponentAndHoleKindsAreAnalytic) {
    Scene s = scene();
    AssemblyFeature f = cutAt(s.left, Vec3::Zero(), 30, 30, 4);
    f.profile = CutProfile::Circle;
    f.placement.face = faceRef(s.left, horizontalFace(s.doc.definition(s.plate).shape, 20.0, 1.0));
    ASSERT_TRUE(s.doc.addAssemblyFeature(f).ok());
    const double disc = kPi * 15 * 15 * 4;
    EXPECT_NEAR(placedVolume(s.doc, s.left), kPlate - disc, 1e-5);
    // The component moves: the cut moves with its face.
    ASSERT_TRUE(s.doc.setFixed(s.left, false).ok());
    ASSERT_TRUE(s.doc.setPlacement(s.left, Transform::fromTranslation(Vec3(7, -3, 11))).ok());
    EXPECT_NEAR(placedVolume(s.doc, s.left), kPlate - disc, 1e-5);

    AssemblyFeature hole;
    hole.kind = AssemblyFeatureKind::Hole;
    hole.targets = {{s.right}};
    hole.placement.origin = Vec3(300, 0, 20);
    hole.diameter = 10;
    hole.holeType = AssemblyHoleType::Counterbore;
    hole.headDiameter = 18;
    hole.headDepth = 6;
    auto id = s.doc.addAssemblyFeature(hole);
    ASSERT_TRUE(id.ok()) << id.error().message;
    EXPECT_NEAR(placedVolume(s.doc, s.right), kPlate - kPi * 25 * 20 - kPi * (81 - 25) * 6, 1e-4);
    // Countersink 90 degrees, diameter 20 over a hole of 10: cone of height 5 minus the cylinder.
    hole.holeType = AssemblyHoleType::Countersink;
    hole.headDiameter = 20;
    hole.headAngle = 90;
    ASSERT_TRUE(s.doc.editAssemblyFeature(id.value(), hole).ok());
    const double cone = kPi * 5.0 / 3.0 * (100 + 50 + 25);
    EXPECT_NEAR(placedVolume(s.doc, s.right), kPlate - kPi * 25 * 20 - (cone - kPi * 25 * 5), 1e-4);
}

TEST(AssemblyFeatures, FilletAndChamferOnChosenEdges) {
    Scene s = scene();
    AssemblyFeature fillet;
    fillet.kind = AssemblyFeatureKind::Fillet;
    fillet.radius = 4;
    fillet.edges = {{{s.left}, ElementRef::edge(verticalEdge(s.doc, s.plate, 50, 50)), EntityUse::Auto}};
    auto a = s.doc.addAssemblyFeature(fillet);
    ASSERT_TRUE(a.ok()) << a.error().message;
    const double rounded = (1.0 - kPi / 4.0) * 16 * 20;
    EXPECT_NEAR(placedVolume(s.doc, s.left), kPlate - rounded, 1e-5);
    AssemblyFeature chamfer;
    chamfer.kind = AssemblyFeatureKind::Chamfer;
    chamfer.distance = 3;
    chamfer.edges = {{{s.left}, ElementRef::edge(verticalEdge(s.doc, s.plate, -50, -50)), EntityUse::Auto}};
    auto b = s.doc.addAssemblyFeature(chamfer);
    ASSERT_TRUE(b.ok()) << b.error().message;
    EXPECT_NEAR(placedVolume(s.doc, s.left), kPlate - rounded - 9.0 / 2.0 * 20, 1e-5);
    EXPECT_NEAR(placedVolume(s.doc, s.right), kPlate, 1e-6);
}

TEST(AssemblyFeatures, BadInputIsRejectedAndChangesNothing) {
    Scene s = scene();
    EXPECT_EQ(s.doc.addAssemblyFeature(cutAt(s.left, Vec3(50, 0, 20), 0, 10, 5)).error().code, ErrorCode::InvalidInput);
    // A cut that misses every selected component.
    EXPECT_EQ(s.doc.addAssemblyFeature(cutAt(s.left, Vec3(200, 200, 20), 5, 5, 5)).error().code, ErrorCode::InvalidInput);
    // A fillet larger than the plate.
    AssemblyFeature fillet;
    fillet.kind = AssemblyFeatureKind::Fillet;
    fillet.radius = 500;
    fillet.edges = {{{s.left}, ElementRef::edge(verticalEdge(s.doc, s.plate, 50, 50)), EntityUse::Auto}};
    EXPECT_FALSE(s.doc.addAssemblyFeature(fillet).ok());
    EXPECT_TRUE(s.doc.assemblyFeatures().empty());
}

TEST(AssemblyFeatures, InterferenceAndStepSeeTheMachinedBodies) {
    AssemblyDocument doc("Overlap");
    const DefinitionId plate = addPlate(doc, "Plate", 40, 40, 10);
    const OccurrenceId a = place(doc, plate, 0, 0, 0);
    const OccurrenceId b = place(doc, plate, 30, 0, 0);  // overlaps x 10..20
    EXPECT_EQ(checkInterference(doc).value().pairs.size(), 1u);
    // A cut in A over the whole overlap.
    AssemblyFeature f = cutAt(a, Vec3(15, 0, 10), 10, 60, 0);
    ASSERT_TRUE(doc.addAssemblyFeature(f).ok());
    const InterferenceReport after = checkInterference(doc).value();
    for (const auto& pair : after.pairs) EXPECT_NEAR(pair.volume, 0.0, 1e-6);
    EXPECT_NEAR(placedVolume(doc, b), 16000, 1e-6);

    const auto step = doc.exportStep();
    ASSERT_TRUE(step.ok()) << step.error().message;
    const AssemblyDocument back = AssemblyDocument::importStep(step.value()).value();
    double total = 0;
    const auto placed = back.placedParts().value();
    for (const PlacedOccurrence& p : placed) total += volume(p.shape);
    EXPECT_NEAR(total, 2 * 16000 - 10 * 40 * 10, 1e-3);
}

TEST(AssemblyFeatures, SavedAndUndoable) {
    Scene s = scene();
    ASSERT_TRUE(s.doc.addAssemblyFeature(cutAt(s.left, Vec3(0, 0, 20), 10, 10, 2)).ok());
    const std::string text = s.doc.toJson().value();
    const json saved = json::parse(text);
    EXPECT_GE(saved.at("version").get<int>(), 24);
    ASSERT_EQ(saved.at("assemblyFeatures").size(), 1u);
    auto loaded = AssemblyDocument::fromJson(text, {});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    EXPECT_NEAR(placedVolume(loaded.value().document, s.left), kPlate - 200, 1e-6);
    EXPECT_EQ(loaded.value().document.toJson().value(), text);

    AssemblyHistory history(s.doc);
    ASSERT_TRUE(history.apply("cut", [&](AssemblyDocument& d) -> Status {
        auto id = d.addAssemblyFeature(cutAt(s.right, Vec3(300, 0, 20), 10, 10, 2));
        if (!id) return id.error();
        return std::monostate{};
    }).ok());
    EXPECT_EQ(history.document().assemblyFeatures().size(), 2u);
    ASSERT_TRUE(history.undo().ok());
    EXPECT_EQ(history.document().assemblyFeatures().size(), 1u);
}

// The anchor of a face placement is the middle of the outer boundary, so a hole made in that very face (by the
// series) neither moves the other features anchored there nor makes the series stale.
TEST(AssemblyFeatures, FaceAnchorDoesNotMoveWithHolesInTheFace) {
    AssemblyDocument doc("Anchor");
    const auto baseDef = addPlate(doc, "Base", 60, 40, 12);
    const auto coverDef = addPlate(doc, "Cover", 60, 40, 6);
    const OccurrenceId base = place(doc, baseDef, 0, 0, 0);
    const OccurrenceId cover = place(doc, coverDef, 0, 0, 12);
    const GeometryRef top = faceRef(cover, horizontalFace(doc.definition(coverDef).shape, 6.0, 1.0));
    AssemblyFeature cut;
    cut.kind = AssemblyFeatureKind::Cut;
    cut.targets = {{cover}};
    cut.placement.face = top;
    cut.width = cut.height = 10.0;
    cut.depth = 3.0;
    ASSERT_TRUE(doc.addAssemblyFeature(cut));
    HoleSeriesSpec spec;
    spec.tappedLast = false;
    spec.start.face = top;
    spec.start.u = 15.0;
    spec.start.v = 10.0;
    spec.parts = {{cover}, {base}};
    const auto id = doc.addHoleSeries(spec);
    ASSERT_TRUE(id) << id.error().message;
    EXPECT_FALSE(doc.holeSeriesStale(id.value()).value());
    // 9 mm holes (GOST 11284, row 2) through 6 + 12 mm; the pocket takes 10 x 10 x 3 more from the cover.
    const double hole = 3.14159265358979323846 * 4.5 * 4.5;
    const auto parts = doc.machinedParts();
    ASSERT_TRUE(parts);
    ASSERT_EQ(parts.value().size(), 1u);
    EXPECT_NEAR(parts.value()[0].volume, 60 * 40 * 6 - 300 - hole * 6, 1e-3);
}
