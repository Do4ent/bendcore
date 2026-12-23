// External references of the part (B1a, docs/modeling/PART_DOCUMENT.md, "Внешние ссылки"): the face that an extrude
// goes up to, the plane that a datum is offset from and the edges that a sketch projects come from another component;
// the assembly supplies their geometry. The references are frozen, locked, broken, recorded for undo and saved from
// format version 28. References are analytic: a block 20 x 10 up to a face at z = L has the volume 200 L; a circle
// of radius R projected and extruded by h has the volume pi R^2 h.

#include "modeling_document_test_util.hpp"

#include <nlohmann/json.hpp>

#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <gp_Circ.hxx>
#include <gp_Pln.hxx>

using namespace bendcore::modeling;
using namespace bendcore::modeling::testutil;
using nlohmann::json;

namespace {

TopoDS_Shape planeFaceAt(double z) {
    return BRepBuilderAPI_MakeFace(gp_Pln(gp_Pnt(0, 0, z), gp::DZ()), -50.0, 50.0, -50.0, 50.0).Face();
}

TopoDS_Shape circleEdge(double cx, double cy, double z, double r) {
    return BRepBuilderAPI_MakeEdge(gp_Circ(gp_Ax2(gp_Pnt(cx, cy, z), gp::DZ()), r)).Edge();
}

ExternalReferenceSpec faceSpec(double z) {
    ExternalReferenceSpec spec;
    spec.name = "Plate top";
    spec.kind = ExternalGeometryKind::Face;
    spec.sourcePath = {4};
    spec.hostPath = {7};
    spec.sourceName = "Plate";
    spec.shape = planeFaceAt(z);
    spec.stamp = "z=" + num(z);
    return spec;
}

// Block 20 x 10 from the XY plane up to the external face.
PartDocument blockUpTo(double z, std::string* refId = nullptr) {
    PartDocument doc(partRegistry());
    auto ref = doc.addExternalReference(faceSpec(z));
    EXPECT_TRUE(ref.ok()) << (ref.ok() ? "" : ref.error().message);
    if (refId) *refId = ref.value();
    FeatureSpec sk;
    sk.type = "Sketch";
    sk.id = "Profile";
    sk.options = {{"plane", "XY"}};
    sk.sketch = centredRectangle("20", "10");
    add(doc, sk);
    FeatureSpec ex;
    ex.type = "Extrude";
    ex.id = "Body";
    ex.options = {{"extent", "upToFace"}, {"limitExternal", ref.value()}};
    ex.links = {{"sketch", "Profile"}};
    add(doc, ex);
    auto report = doc.rebuild();
    EXPECT_TRUE(report.failed.empty());
    return doc;
}

}  // namespace

TEST(PartExternalReferences, UpToExternalFaceFollowsTheSourceAnalytically) {
    std::string id;
    PartDocument doc = blockUpTo(30.0, &id);
    EXPECT_NEAR(volume(doc.finalShape().shape()), 200.0 * 30.0, 1e-6);
    // The source component moved by 12 mm: the geometry in the coordinates of the part moves with it.
    auto applied = doc.updateExternalReference(id, planeFaceAt(42.0), "z=42");
    ASSERT_TRUE(applied.ok());
    EXPECT_TRUE(applied.value());
    EXPECT_TRUE(doc.rebuild().failed.empty());
    EXPECT_NEAR(volume(doc.finalShape().shape()), 200.0 * (30.0 + 12.0), 1e-6);
}

TEST(PartExternalReferences, StateStaleLostFrozenBroken) {
    std::string id;
    PartDocument doc = blockUpTo(30.0, &id);
    EXPECT_EQ(doc.externalReferences().at(0).state, ExternalLinkState::Current);
    ASSERT_TRUE(doc.setExternalReferenceLive(id, "z=45").ok());
    EXPECT_EQ(doc.externalReferences().at(0).state, ExternalLinkState::Stale);
    ASSERT_TRUE(doc.setExternalReferenceLive(id, "z=45", "the face is gone").ok());
    EXPECT_EQ(doc.externalReferences().at(0).state, ExternalLinkState::Lost);
    ASSERT_TRUE(doc.setExternalReferenceLive(id, "z=30").ok());
    EXPECT_EQ(doc.externalReferences().at(0).state, ExternalLinkState::Current);
    EXPECT_EQ(doc.externalReferences().at(0).usedBy, std::vector<std::string>{"Body"});

    // Frozen: the source moves, the part does not.
    ASSERT_TRUE(doc.freezeExternalReference(id, true).ok());
    auto frozen = doc.updateExternalReference(id, planeFaceAt(50.0), "z=50");
    ASSERT_TRUE(frozen.ok());
    EXPECT_FALSE(frozen.value());
    EXPECT_TRUE(doc.rebuild().failed.empty());
    EXPECT_NEAR(volume(doc.finalShape().shape()), 200.0 * 30.0, 1e-6);
    EXPECT_EQ(doc.externalReferences().at(0).state, ExternalLinkState::Frozen);
    ASSERT_TRUE(doc.freezeExternalReference(id, false).ok());
    ASSERT_TRUE(doc.updateExternalReference(id, planeFaceAt(50.0), "z=50").value());
    EXPECT_TRUE(doc.rebuild().failed.empty());
    EXPECT_NEAR(volume(doc.finalShape().shape()), 200.0 * 50.0, 1e-6);

    // Broken: the last geometry stays, the source is no more.
    const double before = volume(doc.finalShape().shape());
    ASSERT_TRUE(doc.breakExternalReference(id).ok());
    auto info = doc.externalReferences().at(0);
    EXPECT_EQ(info.state, ExternalLinkState::Broken);
    EXPECT_TRUE(info.saved.sourcePath.empty());
    EXPECT_FALSE(doc.updateExternalReference(id, planeFaceAt(80.0), "z=80").value());
    EXPECT_FALSE(doc.freezeExternalReference(id, true).ok());
    EXPECT_TRUE(doc.rebuild().failed.empty());
    EXPECT_NEAR(volume(doc.finalShape().shape()), before, 1e-9);
}

TEST(PartExternalReferences, LockHoldsTheLastGeometryLikeAFreezeAndCannotBeUndoneWithoutUnlocking) {
    std::string id;
    PartDocument doc = blockUpTo(30.0, &id);
    ASSERT_TRUE(doc.lockExternalReference(id, true).ok());
    EXPECT_FALSE(doc.freezeExternalReference(id, true).ok());
    EXPECT_FALSE(doc.freezeExternalReference(id, false).ok());
    EXPECT_FALSE(doc.breakExternalReference(id).ok());
    EXPECT_FALSE(doc.removeExternalReference(id).ok());
    EXPECT_FALSE(doc.renameExternalReference(id, "other").ok());
    // The source moves: a locked link keeps the geometry it has and is shown as held (frozen).
    auto held = doc.updateExternalReference(id, planeFaceAt(31.0), "z=31");
    ASSERT_TRUE(held.ok());
    EXPECT_FALSE(held.value());
    EXPECT_TRUE(doc.rebuild().failed.empty());
    EXPECT_NEAR(volume(doc.finalShape().shape()), 200.0 * 30.0, 1e-6);
    EXPECT_EQ(doc.externalReferences().at(0).state, ExternalLinkState::Frozen);
    EXPECT_TRUE(doc.externalReferences().at(0).saved.locked);
    // Unlocking returns the link to normal: it updates again and can be renamed.
    ASSERT_TRUE(doc.lockExternalReference(id, false).ok());
    EXPECT_TRUE(doc.updateExternalReference(id, planeFaceAt(31.0), "z=31").value());
    EXPECT_TRUE(doc.rebuild().failed.empty());
    EXPECT_NEAR(volume(doc.finalShape().shape()), 200.0 * 31.0, 1e-6);
    EXPECT_TRUE(doc.renameExternalReference(id, "Cover").ok());
    EXPECT_EQ(doc.externalReferences().at(0).saved.name, "Cover");
}

TEST(PartExternalReferences, UsedReferenceCannotBeRemovedAndBadGeometryIsRefused) {
    std::string id;
    PartDocument doc = blockUpTo(30.0, &id);
    auto st = doc.removeExternalReference(id);
    ASSERT_FALSE(st.ok());
    EXPECT_EQ(st.error().code, ErrorCode::InvalidInput);
    ExternalReferenceSpec bad = faceSpec(1.0);
    bad.shape = circleEdge(0, 0, 0, 5);
    EXPECT_FALSE(doc.addExternalReference(bad).ok());
    bad.kind = ExternalGeometryKind::Edges;
    bad.shape = planeFaceAt(1.0);
    EXPECT_FALSE(doc.addExternalReference(bad).ok());
    EXPECT_FALSE(doc.updateExternalReference(id, circleEdge(0, 0, 0, 5), "x").ok());
    EXPECT_FALSE(doc.updateExternalReference("ExtRef099", planeFaceAt(1.0), "x").ok());
}

TEST(PartExternalReferences, DatumPlaneOffsetFromAnExternalFace) {
    PartDocument doc(partRegistry());
    auto id = doc.addExternalReference(faceSpec(30.0));
    ASSERT_TRUE(id.ok());
    FeatureSpec plane;
    plane.type = "DatumPlane";
    plane.id = "Cover";
    plane.options = {{"method", "external"}, {"external", id.value()}};
    plane.parameters = {{"offset", "5"}};
    add(doc, plane);
    ASSERT_TRUE(doc.rebuild().failed.empty());
    auto f = doc.feature("Cover");
    ASSERT_TRUE(f.ok());
    ASSERT_TRUE(f.value().datum && f.value().datum->plane);
    const gp_Pln pln = *f.value().datum->plane;
    // The face normal is +Z: the plane lies 5 mm above the face, at z = 35.
    EXPECT_NEAR(pln.Location().Z(), 35.0, 1e-9);
    EXPECT_NEAR(std::abs(pln.Axis().Direction().Z()), 1.0, 1e-12);
    // A sketch on the plane and an extrusion of 10 mm: the block is between z = 35 and 45.
    FeatureSpec sk;
    sk.type = "Sketch";
    sk.id = "OnCover";
    sk.options = {{"plane", "datum"}};
    sk.links = {{"plane", "Cover"}};
    sk.sketch = centredRectangle("20", "10");
    add(doc, sk);
    FeatureSpec ex;
    ex.type = "Extrude";
    ex.id = "Body";
    ex.parameters = {{"distance", "10"}};
    ex.links = {{"sketch", "OnCover"}};
    add(doc, ex);
    ASSERT_TRUE(doc.rebuild().failed.empty());
    EXPECT_NEAR(volume(doc.finalShape().shape()), 2000.0, 1e-6);
    // The source moved down by 8: the sketch plane follows.
    ASSERT_TRUE(doc.updateExternalReference(id.value(), planeFaceAt(22.0), "z=22").value());
    ASSERT_TRUE(doc.rebuild().failed.empty());
    EXPECT_NEAR(doc.feature("Cover").value().datum->plane->Location().Z(), 27.0, 1e-9);
}

TEST(PartExternalReferences, ProjectedExternalEdgeFollowsTheSource) {
    PartDocument doc(partRegistry());
    ExternalReferenceSpec spec;
    spec.name = "Hole edge";
    spec.kind = ExternalGeometryKind::Edges;
    spec.sourcePath = {2};
    spec.shape = circleEdge(3.0, 4.0, 7.0, 5.0);
    spec.stamp = "r=5";
    auto id = doc.addExternalReference(spec);
    ASSERT_TRUE(id.ok());
    FeatureSpec sk;
    sk.type = "Sketch";
    sk.id = "Profile";
    sk.options = {{"plane", "XY"}};
    add(doc, sk);
    ASSERT_TRUE(doc.rebuild().failed.empty());
    auto created = doc.projectExternalEdges("Profile", id.value(), false);
    ASSERT_TRUE(created.ok()) << created.error().message;
    EXPECT_EQ(created.value().size(), 1u);
    FeatureSpec ex;
    ex.type = "Extrude";
    ex.id = "Body";
    ex.parameters = {{"distance", "4"}};
    ex.links = {{"sketch", "Profile"}};
    add(doc, ex);
    ASSERT_TRUE(doc.rebuild().failed.empty());
    EXPECT_NEAR(volume(doc.finalShape().shape()), kPi * 25.0 * 4.0, 1e-6);
    ASSERT_TRUE(doc.updateExternalReference(id.value(), circleEdge(3.0, 4.0, 7.0, 8.0), "r=8").value());
    ASSERT_TRUE(doc.rebuild().failed.empty());
    EXPECT_NEAR(volume(doc.finalShape().shape()), kPi * 64.0 * 4.0, 1e-6);
    auto info = doc.externalReferences().at(0);
    EXPECT_EQ(info.usedBy, std::vector<std::string>{"Profile"});
    EXPECT_EQ(info.edgeCount, 1u);
}

TEST(PartExternalReferences, UndoRedoOfEveryOperation) {
    std::string id;
    PartDocument doc = blockUpTo(30.0, &id);
    ASSERT_TRUE(doc.freezeExternalReference(id, true).ok());
    EXPECT_EQ(doc.externalReferences().at(0).state, ExternalLinkState::Frozen);
    ASSERT_TRUE(doc.undo().ok());
    EXPECT_EQ(doc.externalReferences().at(0).state, ExternalLinkState::Current);
    ASSERT_TRUE(doc.redo().ok());
    EXPECT_EQ(doc.externalReferences().at(0).state, ExternalLinkState::Frozen);
    ASSERT_TRUE(doc.freezeExternalReference(id, false).ok());
    ASSERT_TRUE(doc.updateExternalReference(id, planeFaceAt(40.0), "z=40").value());
    ASSERT_TRUE(doc.rebuild().failed.empty());
    EXPECT_NEAR(volume(doc.finalShape().shape()), 200.0 * 40.0, 1e-6);
    ASSERT_TRUE(doc.undo().ok());
    EXPECT_NEAR(volume(doc.finalShape().shape()), 200.0 * 30.0, 1e-6);
    ASSERT_TRUE(doc.redo().ok());
    EXPECT_NEAR(volume(doc.finalShape().shape()), 200.0 * 40.0, 1e-6);
    ASSERT_TRUE(doc.breakExternalReference(id).ok());
    ASSERT_TRUE(doc.undo().ok());
    EXPECT_EQ(doc.externalReferences().at(0).state, ExternalLinkState::Current);
}

TEST(PartExternalReferences, SavedFromVersion28AndReadBack) {
    EXPECT_GE(PartDocument::kFormatVersion, 28);
    std::string id;
    PartDocument doc = blockUpTo(30.0, &id);
    ASSERT_TRUE(doc.lockExternalReference(id, true).ok());
    auto text = doc.toJson();
    ASSERT_TRUE(text.ok());
    const json j = json::parse(text.value());
    EXPECT_GE(j.at("version").get<int>(), 28);
    ASSERT_EQ(j.at("externalReferences").size(), 1u);
    EXPECT_EQ(j.at("externalReferences")[0].at("sourcePath"), json::array({4}));
    auto back = PartDocument::fromJson(text.value(), partRegistry());
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_NEAR(volume(back.value().finalShape().shape()), 6000.0, 1e-6);
    auto list = back.value().externalReferences();
    ASSERT_EQ(list.size(), 1u);
    EXPECT_TRUE(list[0].saved.locked);
    EXPECT_EQ(list[0].saved.sourceName, "Plate");
    EXPECT_EQ(list[0].saved.hostPath, std::vector<std::uint32_t>{7});
    EXPECT_EQ(back.value().toJson().value(), text.value());
    // The geometry is stored: the source is not needed to build the part, and a new position still applies.
    ASSERT_TRUE(back.value().lockExternalReference(id, false).ok());
    ASSERT_TRUE(back.value().updateExternalReference(id, planeFaceAt(33.0), "z=33").value());
    ASSERT_TRUE(back.value().rebuild().failed.empty());
    EXPECT_NEAR(volume(back.value().finalShape().shape()), 6600.0, 1e-6);
}

TEST(PartExternalReferences, PartWithoutReferencesWritesNothingNew) {
    PartDocument doc(partRegistry());
    FeatureSpec sk;
    sk.type = "Sketch";
    sk.id = "Profile";
    sk.options = {{"plane", "XY"}};
    sk.sketch = centredRectangle("20", "10");
    add(doc, sk);
    FeatureSpec ex;
    ex.type = "Extrude";
    ex.id = "Body";
    ex.parameters = {{"distance", "5"}};
    ex.links = {{"sketch", "Profile"}};
    add(doc, ex);
    ASSERT_TRUE(doc.rebuild().failed.empty());
    EXPECT_FALSE(doc.usesExternalReferences());
    const std::string text = doc.toJson().value();
    EXPECT_EQ(text.find("externalReferences"), std::string::npos);
    EXPECT_EQ(text.find("limitExternal"), std::string::npos);
    EXPECT_EQ(text.find("externalRefs"), std::string::npos);
    auto old = PartDocument::fromJson(text, partRegistry());
    ASSERT_TRUE(old.ok());
    EXPECT_NEAR(volume(old.value().finalShape().shape()), 1000.0, 1e-6);
}

TEST(PartExternalReferences, NewerVersionIsRefused) {
    PartDocument doc(partRegistry());
    json j = json::parse(doc.toJson().value());
    j["version"] = PartDocument::kFormatVersion + 1;
    auto r = PartDocument::fromJson(j.dump(), partRegistry());
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::Unsupported);
}

// ---- adaptive parameters (B1b, format version 29)

TEST(PartAdaptiveParameters, MarkUndoSaveAndRemoveWithTheVariable) {
    PartDocument doc(partRegistry());
    EXPECT_FALSE(doc.usesAdaptiveParameters());
    EXPECT_FALSE(doc.setAdaptiveParameter("L", true).ok());  // no such variable
    ASSERT_TRUE(doc.setVariable("L", "30").ok());
    EXPECT_FALSE(doc.setAdaptiveParameter("L", true, 10.0, 5.0).ok());  // min > max
    ASSERT_TRUE(doc.setAdaptiveParameter("L", true, 5.0, 200.0).ok());
    ASSERT_EQ(doc.adaptiveParameters().size(), 1u);
    EXPECT_EQ(doc.adaptiveParameters()[0].min, std::optional<double>(5.0));
    EXPECT_TRUE(doc.usesAdaptiveParameters());

    // Written from version 29 and read back with the bounds.
    const json j = json::parse(doc.toJson().value());
    EXPECT_EQ(j.at("version").get<int>(), 29);
    EXPECT_GE(PartDocument::kFormatVersion, 29);
    auto back = PartDocument::fromJson(doc.toJson().value(), partRegistry());
    ASSERT_TRUE(back.ok()) << back.error().message;
    ASSERT_EQ(back.value().adaptiveParameters().size(), 1u);
    EXPECT_EQ(back.value().adaptiveParameters()[0], (AdaptiveParameter{"L", 5.0, 200.0}));

    // Undo takes the mark back, redo returns it.
    ASSERT_TRUE(doc.undo().ok());
    EXPECT_FALSE(doc.usesAdaptiveParameters());
    ASSERT_TRUE(doc.redo().ok());
    EXPECT_TRUE(doc.usesAdaptiveParameters());

    // Removing the variable removes the mark; without marks the file is below version 29.
    ASSERT_TRUE(doc.removeVariable("L").ok());
    EXPECT_FALSE(doc.usesAdaptiveParameters());
    EXPECT_LT(json::parse(doc.toJson().value()).at("version").get<int>(), 29);
    ASSERT_TRUE(doc.setVariable("W", "4").ok());
    ASSERT_TRUE(doc.setAdaptiveParameter("W", true).ok());
    ASSERT_TRUE(doc.setAdaptiveParameter("W", false).ok());
    EXPECT_FALSE(doc.usesAdaptiveParameters());
}
