// Automatic mates, mate references and mate folders (A1b). References are independent analytic
// facts about the parts: the axes of a bushing bore and a shaft built from known dimensions must
// coincide after the reference mate (1e-9), the degrees of freedom must equal those of the same
// mates added by hand, and the circular edge of a bore of diameter 10 must give a concentric mate
// with the bore axis.

#include "assembly_document_helpers.hpp"

#include <BRepAdaptor_Curve.hxx>

#include <algorithm>
#include <string>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;
using bendcore::kernel::ErrorCode;

namespace {

PartMateReference ref(const std::string& name, ElementKind kind, std::uint32_t index, EntityUse use = EntityUse::Auto) {
    PartMateReference r;
    r.name = name;
    r.kind = kind;
    r.index = index;
    r.use = use;
    return r;
}

// Circular edge of radius r whose centre lies on z = level (axis Z).
std::uint32_t circleEdge(const TopoDS_Shape& shape, double r, double level) {
    auto index = bendcore::kernel::TopologyIndex::build(bendcore::kernel::Shape(shape));
    EXPECT_TRUE(index.ok());
    for (std::uint32_t i = 0; i < index.value().edges().size(); ++i) {
        BRepAdaptor_Curve c(index.value().edges()[i].edge);
        if (c.GetType() != GeomAbs_Circle) continue;
        const gp_Circ circ = c.Circle();
        if (std::abs(circ.Radius() - r) < 1e-9 && std::abs(circ.Location().Z() - level) < 1e-9 &&
            std::abs(circ.Location().X()) < 1e-9 && std::abs(circ.Location().Y()) < 1e-9)
            return i;
    }
    ADD_FAILURE() << "no circle edge r=" << r << " z=" << level;
    return 0;
}

double lineDistance(const Entity& a, const Entity& b) {
    return std::max(a.direction.cross(b.direction).norm(), (b.point - a.point).cross(a.direction).norm());
}

struct ShaftInBushing {
    AssemblyDocument doc{"Shaft"};
    TopoDS_Shape bushShape = bushing(15, 5, 30);
    TopoDS_Shape shaftShape = cylinder(0, 0, 0, 5, 60);
    OccurrenceId bush = 0, shaft = 0;
    std::uint32_t boreFace = 0, shaftFace = 0;

    explicit ShaftInBushing(bool withReferences = true, Transform shaftPose = Transform::fromAxisAngle({1, 0.3, 0}, 0.4, {37, -12, 55})) {
        boreFace = cylinderFace(bushShape, 5);
        shaftFace = cylinderFace(shaftShape, 5);
        PartData bp{bushShape, nullptr};
        PartData sp{shaftShape, nullptr};
        if (withReferences) {
            bp.mateReferences = {ref("ось", ElementKind::Face, boreFace)};
            sp.mateReferences = {ref("Ось", ElementKind::Face, shaftFace)};
        }
        const DefinitionId bd = doc.addPart("Bushing", bp).value();
        const DefinitionId sd = doc.addPart("Shaft", sp).value();
        bush = doc.addOccurrence(bd, Transform::fromAxisAngle({0, 1, 0}, 0.2, {100, 20, 0})).value();
        EXPECT_TRUE(doc.setFixed(bush, true).ok());
        shaft = doc.addOccurrence(sd, shaftPose).value();
    }
};

}  // namespace

TEST(MateAssistReferences, ShaftAxisReferenceMatchesBoreAxis) {
    ShaftInBushing s;
    auto report = s.doc.mateByReferences(s.shaft);
    ASSERT_TRUE(report.ok()) << report.error().message;
    ASSERT_EQ(report.value().mates.size(), 1u);
    EXPECT_TRUE(report.value().skipped.empty());
    const Entity bore = s.doc.worldEntity(faceRef(s.bush, s.boreFace)).value();
    const Entity shaft = s.doc.worldEntity(faceRef(s.shaft, s.shaftFace)).value();
    EXPECT_LT(lineDistance(bore, shaft), 1e-9);
    EXPECT_EQ(s.doc.findMate(report.value().mates[0])->spec.name, "Ось");
    // Degrees of freedom of the hand-made concentric mate: rotation about and sliding along the axis.
    ShaftInBushing manual(false);
    ASSERT_TRUE(manual.doc.addMate(MateSpec::concentric(faceRef(manual.shaft, manual.shaftFace), faceRef(manual.bush, manual.boreFace))).ok());
    auto solved = manual.doc.solve();
    ASSERT_TRUE(solved.ok());
    EXPECT_EQ(report.value().totalDof, solved.value().totalDof);
    EXPECT_EQ(report.value().totalDof, 2);
}

TEST(MateAssistReferences, PlaneAndAxisReferencesGiveTwoMates) {
    ShaftInBushing s(false);
    // A collar face of the bushing and the shaft head: two references, concentric and coincident.
    PartData bp{s.bushShape, nullptr};
    bp.mateReferences = {ref("axis", ElementKind::Face, s.boreFace),
                         ref("seat", ElementKind::Face, horizontalFace(s.bushShape, 30, 1))};
    AssemblyDocument doc("TwoRefs");
    const TopoDS_Shape head = bolt(5, 60, 9, 8);
    PartData hp{head, nullptr};
    hp.mateReferences = {ref("AXIS", ElementKind::Face, cylinderFace(head, 5)),
                         ref("seat", ElementKind::Face, horizontalFace(head, 0, -1))};
    const OccurrenceId b = doc.addOccurrence(doc.addPart("Bushing", bp).value(), Transform::identity()).value();
    ASSERT_TRUE(doc.setFixed(b, true).ok());
    const OccurrenceId h = doc.addOccurrence(doc.addPart("Bolt", hp).value(), Transform::fromAxisAngle({1, 0, 0}, 0.3, {20, 5, 80})).value();
    auto report = doc.mateByReferences(h);
    ASSERT_TRUE(report.ok()) << report.error().message;
    ASSERT_EQ(report.value().mates.size(), 2u);
    // Bolt head sits on the collar plane z = 30 with the axes together: one rotation left.
    EXPECT_EQ(report.value().totalDof, 1);
    const Entity bolt = doc.worldEntity(faceRef(h, cylinderFace(head, 5))).value();
    EXPECT_LT(lineDistance(doc.worldEntity(faceRef(b, s.boreFace)).value(), bolt), 1e-9);
    const Entity seatBolt = doc.worldEntity(faceRef(h, horizontalFace(head, 0, -1))).value();
    const Entity seatBush = doc.worldEntity(faceRef(b, horizontalFace(s.bushShape, 30, 1))).value();
    EXPECT_NEAR(std::abs(seatBolt.direction.dot(seatBush.direction)), 1.0, 1e-9);
    EXPECT_NEAR((seatBolt.point - seatBush.point).dot(seatBush.direction), 0.0, 1e-9);
}

TEST(MateAssistReferences, OccupiedReferenceAndMissingNamesAreSkipped) {
    ShaftInBushing s;
    ASSERT_TRUE(s.doc.mateByReferences(s.shaft).ok());
    // A second shaft finds the only bore already mated.
    PartData sp{s.shaftShape, nullptr};
    sp.mateReferences = {ref("ось", ElementKind::Face, s.shaftFace), ref("лыска", ElementKind::Face, horizontalFace(s.shaftShape, 0, -1))};
    const OccurrenceId second = s.doc.addOccurrence(s.doc.addPart("Shaft2", sp).value(), Transform::fromTranslation({0, 0, 200})).value();
    auto report = s.doc.mateByReferences(second);
    ASSERT_TRUE(report.ok());
    EXPECT_TRUE(report.value().mates.empty());
    ASSERT_EQ(report.value().skipped.size(), 2u);
    EXPECT_EQ(report.value().skipped[0].first, "ось");
    EXPECT_EQ(report.value().skipped[1].first, "лыска");
    // A fixed component is not moved.
    ASSERT_TRUE(s.doc.setFixed(second, true).ok());
    auto fixedReport = s.doc.mateByReferences(second);
    ASSERT_TRUE(fixedReport.ok());
    EXPECT_EQ(fixedReport.value().skipped.size(), 2u);
}

TEST(MateAssistReferences, NearestFreeReferenceWins) {
    AssemblyDocument doc("Two bores");
    const TopoDS_Shape bushShape = bushing(15, 5, 30);
    const TopoDS_Shape shaftShape = cylinder(0, 0, 0, 5, 60);
    PartData bp{bushShape, nullptr};
    bp.mateReferences = {ref("ось", ElementKind::Face, cylinderFace(bushShape, 5))};
    PartData sp{shaftShape, nullptr};
    sp.mateReferences = {ref("ось", ElementKind::Face, cylinderFace(shaftShape, 5))};
    const DefinitionId bd = doc.addPart("Bushing", bp).value();
    const OccurrenceId b1 = doc.addOccurrence(bd, Transform::fromTranslation({0, 0, 0})).value();
    const OccurrenceId b2 = doc.addOccurrence(bd, Transform::fromTranslation({500, 0, 0})).value();
    ASSERT_TRUE(doc.setFixed(b1, true).ok());
    ASSERT_TRUE(doc.setFixed(b2, true).ok());
    const OccurrenceId s = doc.addOccurrence(doc.addPart("Shaft", sp).value(), Transform::fromTranslation({480, 3, 10})).value();
    auto report = doc.mateByReferences(s);
    ASSERT_TRUE(report.ok()) << report.error().message;
    ASSERT_EQ(report.value().mates.size(), 1u);
    EXPECT_NEAR(occAt(doc, s).placement.position.x(), 500.0, 1e-6);
    EXPECT_NEAR(occAt(doc, s).placement.position.y(), 0.0, 1e-6);
}

TEST(MateAssistReferences, ReferencesSurviveSaveAndLoadAndFormatVersion) {
    ShaftInBushing s;
    EXPECT_GE(AssemblyDocument::kFormatVersion, 13);
    auto json = s.doc.toJson();
    ASSERT_TRUE(json.ok());
    auto loaded = AssemblyDocument::fromJson(json.value(), {});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    const Definition* shaftDef = nullptr;
    for (const Definition& d : loaded.value().document.definitions())
        if (d.name == "Shaft") shaftDef = &d;
    ASSERT_NE(shaftDef, nullptr);
    ASSERT_EQ(shaftDef->mateReferences.size(), 1u);
    EXPECT_EQ(shaftDef->mateReferences[0].name, "Ось");
    EXPECT_EQ(shaftDef->mateReferences[0].index, s.shaftFace);
    // The reloaded document mates by the saved references.
    OccurrenceId shaft = 0;
    for (const Occurrence& o : loaded.value().document.topLevel())
        if (o.name.rfind("Shaft", 0) == 0) shaft = o.id;
    ASSERT_NE(shaft, 0u);
    auto report = loaded.value().document.mateByReferences(shaft);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().mates.size(), 1u);
}

TEST(MateAssistReferences, ReferenceGeometryByName) {
    ShaftInBushing s;
    auto g = s.doc.referenceGeometry({s.shaft}, "ОСЬ");
    ASSERT_TRUE(g.ok()) << g.error().message;
    EXPECT_EQ(g.value().element.index, std::optional<std::uint32_t>(s.shaftFace));
    EXPECT_FALSE(s.doc.referenceGeometry({s.shaft}, "нет такой").ok());
}

// ---------------------------------------------------------------------------- recognition

TEST(MateAssistSuggest, HoleEdgeOfDiameter10GivesConcentricWithBoreAxis) {
    ShaftInBushing s(false);
    const std::uint32_t edge = circleEdge(s.bushShape, 5, 0);
    GeometryRef holeEdge{{s.bush}, ElementRef::edge(edge), EntityUse::Auto};
    auto sug = s.doc.suggestMates(faceRef(s.shaft, s.shaftFace), holeEdge);
    ASSERT_TRUE(sug.ok()) << sug.error().message;
    EXPECT_EQ(sug.value().kind, "concentric");
    EXPECT_EQ(sug.value().classB, ElementClass::CircleEdge);
    EXPECT_NEAR(sug.value().radiusB, 5.0, 1e-12);
    ASSERT_EQ(sug.value().mates.size(), 1u);
    EXPECT_EQ(sug.value().mates[0].type, MateType::Concentric);
    // The axis of the edge entity is the axis of the bore.
    const Entity edgeAxis = s.doc.worldEntity(holeEdge).value();
    const Entity boreAxis = s.doc.worldEntity(faceRef(s.bush, s.boreFace)).value();
    EXPECT_LT(lineDistance(edgeAxis, boreAxis), 1e-9);
    // Applying the suggestion puts the shaft on the axis of the hole.
    auto ids = s.doc.applyMates(s.shaft, sug.value().mates);
    ASSERT_TRUE(ids.ok()) << ids.error().message;
    EXPECT_LT(lineDistance(s.doc.worldEntity(faceRef(s.shaft, s.shaftFace)).value(), boreAxis), 1e-9);
}

TEST(MateAssistSuggest, EdgeOnEdgeGivesConcentricAndCoincidentCentres) {
    ShaftInBushing s(false);
    const TopoDS_Shape headShape = bolt(5, 20, 9, 8);
    const OccurrenceId h = s.doc.addOccurrence(s.doc.addPart("Bolt", PartData{headShape, nullptr}).value(),
                                               Transform::fromAxisAngle({0, 1, 1}, 0.7, {5, 5, 90})).value();
    GeometryRef moving{{h}, ElementRef::edge(circleEdge(headShape, 5, 0)), EntityUse::Auto};
    GeometryRef target{{s.bush}, ElementRef::edge(circleEdge(s.bushShape, 5, 30)), EntityUse::Auto};
    auto sug = s.doc.suggestMates(moving, target);
    ASSERT_TRUE(sug.ok()) << sug.error().message;
    EXPECT_EQ(sug.value().kind, "concentric+coincident");
    ASSERT_EQ(sug.value().mates.size(), 2u);
    auto preview = s.doc.previewMates(h, sug.value().mates);
    ASSERT_TRUE(preview.ok()) << preview.error().message;
    EXPECT_TRUE(preview.value().success);
    // The preview leaves the document as it was.
    EXPECT_NEAR(occAt(s.doc, h).placement.position.z(), 90.0, 1e-12);
    // Axes and centres coincide: only the rotation about the axis is free.
    EXPECT_EQ(preview.value().totalDof, 1);
    ASSERT_TRUE(s.doc.applyMates(h, sug.value().mates).ok());
    const Entity ea = s.doc.worldEntity(moving).value();
    const Entity eb = s.doc.worldEntity(target).value();
    EXPECT_LT(lineDistance(ea, eb), 1e-9);
    EXPECT_LT((ea.point - eb.point).norm(), 1e-9);
}

TEST(MateAssistSuggest, PlanesAndPlaneCylinder) {
    ShaftInBushing s(false);
    const TopoDS_Shape plate = box(-50, -50, -10, 100, 100, 10);
    const OccurrenceId p = s.doc.addOccurrence(s.doc.addPart("Plate", PartData{plate, nullptr}).value(), Transform::identity()).value();
    ASSERT_TRUE(s.doc.setFixed(p, true).ok());
    auto planes = s.doc.suggestMates(faceRef(s.shaft, horizontalFace(s.shaftShape, 0, -1)), faceRef(p, horizontalFace(plate, 0, 1)));
    ASSERT_TRUE(planes.ok());
    EXPECT_EQ(planes.value().kind, "coincident");
    ASSERT_TRUE(s.doc.applyMates(s.shaft, planes.value().mates).ok());
    const Entity bottom = s.doc.worldEntity(faceRef(s.shaft, horizontalFace(s.shaftShape, 0, -1))).value();
    EXPECT_NEAR(bottom.point.z(), 0.0, 1e-9);
    EXPECT_NEAR(std::abs(bottom.direction.z()), 1.0, 1e-9);
    auto tangent = s.doc.suggestMates(faceRef(s.shaft, s.shaftFace), faceRef(p, horizontalFace(plate, 0, 1)));
    ASSERT_TRUE(tangent.ok());
    EXPECT_EQ(tangent.value().kind, "tangent");
    // A free-form target has no automatic mate.
    EXPECT_EQ(s.doc.suggestMates(faceRef(s.shaft, s.shaftFace), GeometryRef{{s.bush}, ElementRef::face(9999), EntityUse::Auto}).error().code,
              ErrorCode::InvalidInput);
}

TEST(MateAssistSuggest, ConflictingMatesLeaveDocumentUnchanged) {
    ShaftInBushing s(false);
    const Transform before = occAt(s.doc, s.shaft).placement;
    const std::size_t mates = s.doc.mates().size();
    // Two concentric mates with axes that cannot both hold (the bushing bore and a far parallel axis).
    PartData other{s.bushShape, nullptr};
    const OccurrenceId far = s.doc.addOccurrence(s.doc.addPart("Bushing2", other).value(), Transform::fromTranslation({0, 0, 400})).value();
    ASSERT_TRUE(s.doc.setFixed(far, true).ok());
    std::vector<MateSpec> specs{MateSpec::concentric(faceRef(s.shaft, s.shaftFace), faceRef(s.bush, s.boreFace)),
                                MateSpec::concentric(faceRef(s.shaft, s.shaftFace), faceRef(far, s.boreFace))};
    EXPECT_FALSE(s.doc.applyMates(s.shaft, specs).ok());
    EXPECT_EQ(s.doc.mates().size(), mates);
    expectVecNear(occAt(s.doc, s.shaft).placement.position, before.position, 1e-12);
}

TEST(MateAssistSuggest, RetargetAndMatesOfOccurrence) {
    ShaftInBushing s(false);
    const PartData second{s.bushShape, nullptr};
    const OccurrenceId b2 = s.doc.addOccurrence(s.doc.addPart("Bushing2", second).value(), Transform::fromTranslation({0, 200, 0})).value();
    ASSERT_TRUE(s.doc.setFixed(b2, true).ok());
    auto id = s.doc.addMate(MateSpec::concentric(faceRef(s.shaft, s.shaftFace), faceRef(s.bush, s.boreFace)));
    ASSERT_TRUE(id.ok());
    EXPECT_EQ(s.doc.matesOfOccurrence(s.shaft), std::vector<MateId>{id.value()});
    EXPECT_EQ(s.doc.matesOfOccurrence(b2), std::vector<MateId>{});
    ASSERT_TRUE(s.doc.retargetMate(id.value(), 1, faceRef(b2, s.boreFace)).ok());
    EXPECT_EQ(s.doc.matesOfOccurrence(b2), std::vector<MateId>{id.value()});
    EXPECT_EQ(s.doc.matesOfOccurrence(s.bush), std::vector<MateId>{});
    ASSERT_TRUE(s.doc.solve().ok());
    EXPECT_LT(lineDistance(s.doc.worldEntity(faceRef(s.shaft, s.shaftFace)).value(), s.doc.worldEntity(faceRef(b2, s.boreFace)).value()), 1e-9);
    // Errors keep the mate as it was.
    EXPECT_FALSE(s.doc.retargetMate(id.value(), 5, faceRef(b2, s.boreFace)).ok());
    EXPECT_FALSE(s.doc.retargetMate(id.value(), 1, faceRef(b2, 12345)).ok());
    EXPECT_EQ(s.doc.findMate(id.value())->spec.b.path[0], b2);
}

// ---------------------------------------------------------------------------- folders

TEST(MateFolders, CreateRenameMoveSuppressRemoveAndSave) {
    ShaftInBushing s(false);
    const TopoDS_Shape plate = box(-50, -50, -10, 100, 100, 10);
    const OccurrenceId p = s.doc.addOccurrence(s.doc.addPart("Plate", PartData{plate, nullptr}).value(), Transform::identity()).value();
    ASSERT_TRUE(s.doc.setFixed(p, true).ok());
    const MateId m1 = s.doc.addMate(MateSpec::concentric(faceRef(s.shaft, s.shaftFace), faceRef(s.bush, s.boreFace))).value();
    const MateId m2 = s.doc.addMate(MateSpec::coincident(faceRef(s.shaft, horizontalFace(s.shaftShape, 0, -1)), faceRef(p, horizontalFace(plate, 0, 1)))).value();
    EXPECT_FALSE(s.doc.addMateFolder("  ", {}).ok());
    EXPECT_FALSE(s.doc.addMateFolder("Вал", {m1, 999}).ok());
    auto f = s.doc.addMateFolder(" Вал ", {m1});
    ASSERT_TRUE(f.ok());
    EXPECT_EQ(s.doc.mateFolders()[0].name, "Вал");
    ASSERT_TRUE(s.doc.moveMateToFolder(m2, f.value()).ok());
    EXPECT_EQ(s.doc.mateFolders()[0].mates, (std::vector<MateId>{m1, m2}));
    // A mate is in at most one folder: the second folder takes it over.
    auto g = s.doc.addMateFolder("Опоры", {m2});
    ASSERT_TRUE(g.ok());
    EXPECT_EQ(s.doc.folderOfMate(m2), std::optional<MateFolderId>(g.value()));
    EXPECT_EQ(s.doc.mateFolders()[0].mates, (std::vector<MateId>{m1}));
    ASSERT_TRUE(s.doc.setMateFolderSuppressed(f.value(), true).ok());
    EXPECT_TRUE(s.doc.findMate(m1)->suppressed);
    EXPECT_FALSE(s.doc.findMate(m2)->suppressed);
    ASSERT_TRUE(s.doc.setMateFolderSuppressed(f.value(), false).ok());
    EXPECT_FALSE(s.doc.findMate(m1)->suppressed);
    // Round trip.
    auto json = s.doc.toJson();
    ASSERT_TRUE(json.ok());
    auto loaded = AssemblyDocument::fromJson(json.value(), {});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    ASSERT_EQ(loaded.value().document.mateFolders().size(), 2u);
    EXPECT_EQ(loaded.value().document.mateFolders()[1].name, "Опоры");
    EXPECT_EQ(loaded.value().document.mateFolders()[1].mates, (std::vector<MateId>{m2}));
    // Removing a mate takes it out of its folder; removing the folder keeps the mates.
    ASSERT_TRUE(s.doc.removeMate(m2).ok());
    EXPECT_TRUE(s.doc.mateFolders()[1].mates.empty());
    ASSERT_TRUE(s.doc.removeMateFolder(f.value()).ok());
    EXPECT_NE(s.doc.findMate(m1), nullptr);
    EXPECT_FALSE(s.doc.folderOfMate(m1).has_value());
    EXPECT_FALSE(s.doc.renameMateFolder(f.value(), "x").ok());
    ASSERT_TRUE(s.doc.renameMateFolder(g.value(), "Новое").ok());
    ASSERT_TRUE(s.doc.moveMateToFolder(m1, g.value()).ok());
    ASSERT_TRUE(s.doc.moveMateToFolder(m1, std::nullopt).ok());
    EXPECT_FALSE(s.doc.folderOfMate(m1).has_value());
}

TEST(MateFolders, OlderFileLoadsWithoutFolders) {
    ShaftInBushing s(false);
    std::string json = s.doc.toJson().value();
    const std::string current = "\"version\": " + std::to_string(AssemblyDocument::kFormatVersion);
    const std::size_t at = json.find(current);
    ASSERT_NE(at, std::string::npos) << json.substr(0, 200);
    json.replace(at, current.size(), "\"version\": 10");
    auto loaded = AssemblyDocument::fromJson(json, {});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    EXPECT_TRUE(loaded.value().report.migrated);
    EXPECT_TRUE(loaded.value().document.mateFolders().empty());
}
