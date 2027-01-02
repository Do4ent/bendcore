// The assembly drawing is built from the machined bodies (stage B3, docs/assembly/ASSEMBLY_FEATURES.md):
// a plate 40 x 30 x 10 with a through cut 8 x 6 made in the assembly only loses 8 * 6 * 10 mm^3 in the
// model snapshot, and the hidden-line geometry gets the edges of the cut.

#include <bendcore/drawing_v2/drawing_document.hpp>

#include "../assembly_v2/series_helpers.hpp"

#include <gtest/gtest.h>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;
namespace drawing = bendcore::drawing_v2::document;

TEST(DrawingAssemblyFeatures, SnapshotUsesTheMachinedBodies) {
    auto doc = std::make_shared<AssemblyDocument>("Cut");
    const DefinitionId plate = addPlate(*doc, "Plate", 40, 30, 10);
    const OccurrenceId occ = place(*doc, plate, 0, 0, 0);

    auto before = drawing::snapshotAssembly(doc);
    ASSERT_TRUE(before.ok()) << before.error().message;
    EXPECT_NEAR(volume(before.value().shape.occt()), 40.0 * 30 * 10, 1e-6);

    AssemblyFeature cut;
    cut.kind = AssemblyFeatureKind::Cut;
    cut.targets = {{occ}};
    cut.placement.origin = Vec3(0, 0, 10);
    cut.placement.normal = Vec3(0, 0, 1);
    cut.placement.xAxis = Vec3(1, 0, 0);
    cut.width = 8;
    cut.height = 6;
    auto added = doc->addAssemblyFeature(cut);
    ASSERT_TRUE(added.ok()) << added.error().message;

    auto after = drawing::snapshotAssembly(doc);
    ASSERT_TRUE(after.ok()) << after.error().message;
    EXPECT_NEAR(volume(after.value().shape.occt()), 40.0 * 30 * 10 - 8.0 * 6 * 10, 1e-6);
    EXPECT_NE(after.value().contentHash, before.value().contentHash);
}
