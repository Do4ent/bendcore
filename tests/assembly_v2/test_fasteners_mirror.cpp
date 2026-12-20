// Mirror component of a standard fastener: the mode is chosen automatically (a rotated copy of the
// same definition, the thread stays right-handed), docs/assembly/ASSEMBLY_DOCUMENT.md, section 5.5.

#include "assembly_document_helpers.hpp"

#include <bendcore/assembly_v2/fasteners.hpp>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;
using bendcore::kernel::ErrorCode;
namespace fs = bendcore::assembly_v2::fasteners;

namespace {

TEST(MirrorComponent, FastenerIsMirroredAsARotatedCopyAutomatically) {
    AssemblyDocument doc{"M"};
    fs::FastenerSpec fsp;
    fsp.standard = fs::FastenerStandard::Iso4014;
    fsp.size = 10;
    fsp.length = 30;
    auto bolt = fs::makeFastener(fsp);
    ASSERT_TRUE(bolt.ok()) << bolt.error().message;
    const DefinitionId bd = doc.addPart("Bolt", fs::toPartData(bolt.value())).value();
    const Transform pose = Transform::fromAxisAngle(Vec3::UnitX(), 0.4, {50, 10, 20});
    const OccurrenceId occ = doc.addOccurrence(bd, pose).value();
    MirrorComponentSpec spec;
    spec.occurrence = occ;
    spec.planeNormal = Vec3::UnitX();
    spec.planePoint = Vec3::Zero();
    auto r = doc.mirrorComponent(spec);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_TRUE(r.value().fastener);
    EXPECT_EQ(r.value().mode, MirrorMode::RotatedCopy);
    EXPECT_FALSE(r.value().newDefinition);
    EXPECT_EQ(r.value().definition, bd);
    const Transform m = occAt(doc, r.value().occurrence).placement;
    // Independent: the bolt axis (local Z) and the position are reflected.
    const Vec3 axis = pose.rotationMatrix().col(2);
    expectVecNear(m.rotationMatrix().col(2), Vec3(-axis.x(), axis.y(), axis.z()), 1e-12);
    expectVecNear(m.position, Vec3(-50, 10, 20), 1e-12);
    // A new fastener part is refused (the thread stays right-handed).
    spec.mode = MirrorMode::NewPart;
    auto bad = doc.mirrorComponent(spec);
    ASSERT_FALSE(bad.ok());
    EXPECT_EQ(bad.error().code, ErrorCode::Unsupported);
}

}  // namespace
