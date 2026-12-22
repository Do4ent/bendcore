// A part in the context of the assembly (B1a, docs/assembly/IN_CONTEXT.md): a new part on a face of another
// component, external references to the geometry of other components, freezing, breaking, rebuild on demand.
// References are analytic: a block 20 x 10 from the face z = 10 up to the face z = 40 has the volume
// 20 * 10 * 30; moving the source by D changes the length to 30 + D and the volume to 200 (30 + D).

#include "assembly_document_helpers.hpp"

#include <bendcore/assembly_v2/history.hpp>
#include <bendcore/modeling/part_features.hpp>
#include <bendcore/modeling/part_sketch.hpp>

#include <nlohmann/json.hpp>

#include <BRepAdaptor_Curve.hxx>
#include <GeomAbs_CurveType.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;
using bendcore::kernel::ErrorCode;
using nlohmann::json;
namespace m = bendcore::modeling;

namespace {

// Plate 40 x 40 x 10 centred on the Z axis (z from 0 to 10), built as a part document so that its elements have names.
m::PartDocument blockDocument(double w, double h, double depth) {
    m::PartDocument doc(m::partRegistry());
    m::FeatureSpec sk;
    sk.type = "Sketch";
    sk.id = "Profile";
    sk.options = {{"plane", "XY"}};
    m::SketchBuilder sb;
    const std::string u = std::to_string(w / 2), v = std::to_string(h / 2);
    sb.fixedPolygon({{"-" + u, "-" + v}, {u, "-" + v}, {u, v}, {"-" + u, v}});
    sk.sketch = sb.build();
    EXPECT_TRUE(doc.addFeature(sk).ok());
    m::FeatureSpec ex;
    ex.type = "Extrude";
    ex.id = "Body";
    ex.parameters = {{"distance", std::to_string(depth)}};
    ex.links = {{"sketch", "Profile"}};
    EXPECT_TRUE(doc.addFeature(ex).ok());
    EXPECT_TRUE(doc.rebuild().failed.empty());
    return doc;
}

PartData dataOf(m::PartDocument& doc) {
    auto data = partDataFromDocument(static_cast<const m::PartDocument&>(doc));
    EXPECT_TRUE(data.ok());
    data.value().document = std::make_shared<const std::string>(doc.toJson().value());
    return std::move(data).value();
}

struct Scene {
    AssemblyDocument doc{"Context"};
    OccurrenceId plate = 0, ceiling = 0;
    DefinitionId plateDef = 0, ceilingDef = 0;
    std::uint32_t plateTop = 0, ceilingBottom = 0;
};

// Plate (z 0..10, fixed) and a ceiling slab 60 x 60 x 5 whose bottom face lies at z = 40.
Scene scene() {
    Scene s;
    m::PartDocument plate = blockDocument(40, 40, 10);
    s.plateDef = s.doc.addPart("Plate", dataOf(plate)).value();
    s.plateTop = horizontalFace(s.doc.definition(s.plateDef).shape, 10.0, 1.0);
    s.plate = s.doc.addOccurrence(s.plateDef, Transform::identity(), "Plate").value();
    EXPECT_TRUE(s.doc.setFixed(s.plate, true).ok());
    m::PartDocument slab = blockDocument(60, 60, 5);
    s.ceilingDef = s.doc.addPart("Ceiling", dataOf(slab)).value();
    s.ceilingBottom = horizontalFace(s.doc.definition(s.ceilingDef).shape, 0.0, -1.0);
    s.ceiling = s.doc.addOccurrence(s.ceilingDef, Transform::fromTranslation(Vec3(0, 0, 40)), "Ceiling").value();
    EXPECT_TRUE(s.doc.setFixed(s.ceiling, true).ok());
    return s;
}

TopoDS_Shape worldShape(const AssemblyDocument& doc, OccurrenceId occ) {
    const Occurrence& o = occAt(doc, occ);
    return doc.definition(o.definition).shape.Moved(toLocation(o.placement));
}

NewPartInContext upToCeiling(const Scene& s) {
    NewPartInContext spec;
    spec.name = "Post";
    spec.face = faceRef(s.plate, s.plateTop);
    spec.width = 20;
    spec.height = 10;
    spec.upTo = faceRef(s.ceiling, s.ceilingBottom);
    return spec;
}

void moveCeiling(Scene& s, double z) { ASSERT_TRUE(s.doc.setPlacement(s.ceiling, Transform::fromTranslation(Vec3(0, 0, z))).ok()); }

}  // namespace

TEST(AssemblyInContext, NewPartOnAFaceIsFixedInPlace) {
    Scene s = scene();
    NewPartInContext spec;
    spec.name = "Block";
    spec.face = faceRef(s.plate, s.plateTop);
    spec.width = 20;
    spec.height = 10;
    spec.distance = 5;
    auto r = s.doc.createPartInContext(spec);
    ASSERT_TRUE(r.ok()) << r.error().message;
    const Occurrence& o = occAt(s.doc, r.value().occurrence);
    EXPECT_TRUE(o.fixed);
    // The face centre is (0, 0, 10), the outward normal +Z.
    expectVecNear(o.placement.position, Vec3(0, 0, 10), 1e-9);
    expectVecNear(o.placement.rotation * Vec3::UnitZ(), Vec3::UnitZ(), 1e-12);
    const Definition& d = s.doc.definition(r.value().definition);
    EXPECT_NEAR(volumeOf(d.shape), 20.0 * 10.0 * 5.0, 1e-6);
    const auto b = bounds(worldShape(s.doc, r.value().occurrence));
    EXPECT_NEAR(b[2], 10.0, 1e-6);
    EXPECT_NEAR(b[5], 15.0, 1e-6);
    EXPECT_NEAR(std::max(b[3] - b[0], b[4] - b[1]), 20.0, 1e-6);
    EXPECT_NEAR(std::min(b[3] - b[0], b[4] - b[1]), 10.0, 1e-6);
    // The document of the part records the operations.
    auto part = s.doc.partDocumentOf(r.value().definition);
    ASSERT_TRUE(part.ok()) << part.error().message;
    EXPECT_EQ(part.value().featureIds(), (std::vector<std::string>{"FacePlane", "Sketch1", "Extrude1"}));
    ASSERT_EQ(part.value().externalReferences().size(), 1u);
    EXPECT_EQ(part.value().externalReferences()[0].saved.sourcePath, std::vector<std::uint32_t>{s.plate});
    const auto links = s.doc.externalLinks();
    ASSERT_EQ(links.size(), 1u);
    EXPECT_EQ(links[0].state, m::ExternalLinkState::Current);
    EXPECT_EQ(links[0].definition, r.value().definition);
}

TEST(AssemblyInContext, NewPartRefusesWhatIsNotAFlatFaceAndLeavesTheDocument) {
    Scene s = scene();
    AssemblyDocument cyl("C");
    auto def = cyl.addPart("Pin", {cylinder(0, 0, 0, 5, 20), nullptr}).value();
    auto occ = cyl.addOccurrence(def, Transform::identity(), "Pin").value();
    NewPartInContext spec;
    spec.name = "Bad";
    spec.face = faceRef(occ, cylinderFace(cyl.definition(def).shape, 5.0));
    auto r = cyl.createPartInContext(spec);
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::InvalidInput);
    EXPECT_EQ(cyl.definitions().size(), 2u);
    EXPECT_EQ(cyl.topLevel().size(), 1u);
    spec.face = faceRef(s.plate, s.plateTop);
    spec.width = 0;
    EXPECT_FALSE(s.doc.createPartInContext(spec).ok());
    EXPECT_EQ(s.doc.topLevel().size(), 2u);
}

TEST(AssemblyInContext, UpToTheFaceOfAnotherComponentFollowsItAfterRebuild) {
    Scene s = scene();
    auto r = s.doc.createPartInContext(upToCeiling(s));
    ASSERT_TRUE(r.ok()) << r.error().message;
    const DefinitionId def = r.value().definition;
    const double L0 = 40.0 - 10.0;
    EXPECT_NEAR(volumeOf(s.doc.definition(def).shape), 200.0 * L0, 1e-6);

    // The ceiling moves up by 12: the link is stale until the part is rebuilt.
    const double delta = 12.0;
    moveCeiling(s, 40.0 + delta);
    auto links = s.doc.externalLinks();
    ASSERT_EQ(links.size(), 2u);
    int stale = 0;
    for (const auto& l : links) stale += l.state == m::ExternalLinkState::Stale ? 1 : 0;
    EXPECT_EQ(stale, 1);
    EXPECT_NEAR(volumeOf(s.doc.definition(def).shape), 200.0 * L0, 1e-6);

    auto rebuilt = s.doc.rebuildInContext();
    ASSERT_TRUE(rebuilt.ok()) << rebuilt.error().message;
    EXPECT_EQ(rebuilt.value().rebuilt, std::vector<DefinitionId>{def});
    EXPECT_NEAR(volumeOf(s.doc.definition(def).shape), 200.0 * (L0 + delta), 1e-6);
    EXPECT_NEAR(bounds(worldShape(s.doc, r.value().occurrence))[5], 40.0 + delta, 1e-6);
    for (const auto& l : s.doc.externalLinks()) EXPECT_EQ(l.state, m::ExternalLinkState::Current);

    // Down by 20 from the original place: the length is 10.
    moveCeiling(s, 20.0);
    ASSERT_TRUE(s.doc.rebuildInContext().ok());
    EXPECT_NEAR(volumeOf(s.doc.definition(def).shape), 200.0 * 10.0, 1e-6);
    // Nothing to rebuild now.
    auto again = s.doc.rebuildInContext();
    ASSERT_TRUE(again.ok());
    EXPECT_TRUE(again.value().rebuilt.empty());
}

TEST(AssemblyInContext, FrozenLinkDoesNotFollowAndBrokenLinkKeepsTheLastGeometry) {
    Scene s = scene();
    auto r = s.doc.createPartInContext(upToCeiling(s));
    ASSERT_TRUE(r.ok());
    const DefinitionId def = r.value().definition;
    const double before = volumeOf(s.doc.definition(def).shape);

    // Freeze the up-to link.
    {
        auto part = s.doc.partDocumentOf(def);
        ASSERT_TRUE(part.ok());
        ASSERT_TRUE(part.value().freezeExternalReference(r.value().upToReference, true).ok());
        ASSERT_TRUE(s.doc.commitPartInContext(def, part.value()).ok());
    }
    moveCeiling(s, 55.0);
    for (const auto& l : s.doc.externalLinks())
        if (l.link.reference == r.value().upToReference) EXPECT_EQ(l.state, m::ExternalLinkState::Frozen);
    auto rebuilt = s.doc.rebuildInContext();
    ASSERT_TRUE(rebuilt.ok());
    EXPECT_NEAR(volumeOf(s.doc.definition(def).shape), before, 1e-9);

    // Unfreeze: the part follows the ceiling at 55 (length 45).
    {
        auto part = s.doc.partDocumentOf(def);
        ASSERT_TRUE(part.ok());
        ASSERT_TRUE(part.value().freezeExternalReference(r.value().upToReference, false).ok());
        ASSERT_TRUE(s.doc.commitPartInContext(def, part.value()).ok());
    }
    ASSERT_TRUE(s.doc.rebuildInContext().ok());
    EXPECT_NEAR(volumeOf(s.doc.definition(def).shape), 200.0 * 45.0, 1e-6);

    // Break: the geometry stays as it was, the ceiling moves away.
    const double kept = volumeOf(s.doc.definition(def).shape);
    {
        auto part = s.doc.partDocumentOf(def);
        ASSERT_TRUE(part.ok());
        ASSERT_TRUE(part.value().breakExternalReference(r.value().upToReference).ok());
        ASSERT_TRUE(s.doc.commitPartInContext(def, part.value()).ok());
    }
    moveCeiling(s, 90.0);
    ASSERT_TRUE(s.doc.rebuildInContext().ok());
    EXPECT_NEAR(volumeOf(s.doc.definition(def).shape), kept, 1e-9);
    bool found = false;
    for (const auto& l : s.doc.externalLinks())
        if (l.link.reference == r.value().upToReference) {
            found = true;
            EXPECT_EQ(l.state, m::ExternalLinkState::Broken);
            EXPECT_TRUE(l.link.sourcePath.empty());
        }
    EXPECT_TRUE(found);
}

TEST(AssemblyInContext, ChainOfPartsSettlesInOneRebuild) {
    Scene s = scene();
    auto post = s.doc.createPartInContext(upToCeiling(s));
    ASSERT_TRUE(post.ok());
    // A cap on the top face of the post (local z = 30).
    const Definition& pd = s.doc.definition(post.value().definition);
    NewPartInContext cap;
    cap.name = "Cap";
    cap.face = faceRef(post.value().occurrence, horizontalFace(pd.shape, 30.0, 1.0));
    cap.width = 10;
    cap.height = 10;
    cap.distance = 4;
    auto capped = s.doc.createPartInContext(cap);
    ASSERT_TRUE(capped.ok()) << capped.error().message;
    EXPECT_NEAR(bounds(worldShape(s.doc, capped.value().occurrence))[2], 40.0, 1e-6);
    moveCeiling(s, 49.0);
    auto rebuilt = s.doc.rebuildInContext();
    ASSERT_TRUE(rebuilt.ok()) << rebuilt.error().message;
    EXPECT_EQ(rebuilt.value().rebuilt.size(), 2u);
    // The post is 9 mm longer, its cap rides on its new top face.
    EXPECT_NEAR(volumeOf(s.doc.definition(post.value().definition).shape), 200.0 * 39.0, 1e-6);
    const auto b = bounds(worldShape(s.doc, capped.value().occurrence));
    EXPECT_NEAR(b[2], 49.0, 1e-6);
    EXPECT_NEAR(b[5], 53.0, 1e-6);
}

TEST(AssemblyInContext, EditAPartFromAFileInContextWritesItsDocument) {
    Scene s = scene();
    // A cover from a part document: a block 20 x 10 x 5 on the plate.
    m::PartDocument cover = blockDocument(20, 10, 5);
    const std::string coverText = cover.toJson().value();
    std::map<std::string, std::string> files{{"cover.json", coverText}};
    PartResolver resolver = [&](const std::string& source) -> bendcore::kernel::Result<PartData> {
        auto doc = m::PartDocument::fromJson(files.at(source), m::partRegistry());
        if (!doc) return doc.error();
        auto data = partDataFromDocument(doc.value());
        if (data) data.value().document = std::make_shared<const std::string>(files.at(source));
        return data;
    };
    auto def = s.doc.addPartFromSource("Cover", "cover.json", resolver);
    ASSERT_TRUE(def.ok()) << def.error().message;
    auto occ = s.doc.addOccurrence(def.value(), Transform::fromTranslation(Vec3(0, 0, 10)), "Cover");
    ASSERT_TRUE(occ.ok());

    // Edit in context: the extrusion goes up to the ceiling.
    auto part = s.doc.partDocumentOf(def.value());
    ASSERT_TRUE(part.ok());
    auto spec = s.doc.externalReferenceSpec({occ.value()}, {s.ceiling}, m::ExternalGeometryKind::Face,
                                            {ElementRef::face(s.ceilingBottom)});
    ASSERT_TRUE(spec.ok()) << spec.error().message;
    auto ref = part.value().addExternalReference(std::move(spec).value());
    ASSERT_TRUE(ref.ok());
    ASSERT_TRUE(part.value().setOption("Body", "extent", "upToFace").ok());
    ASSERT_TRUE(part.value().setOption("Body", "limitExternal", ref.value()).ok());
    AssemblyHistory history(std::move(s.doc));
    auto committed = history.commitPartInContext(def.value(), part.value());
    ASSERT_TRUE(committed.ok()) << committed.error().message;
    EXPECT_NEAR(volumeOf(history.document().definition(def.value()).shape), 20.0 * 10.0 * 30.0, 1e-6);
    // The operations are in the document of the part, written to the file text that waits for saving.
    ASSERT_TRUE(history.document().pendingSources().count("cover.json"));
    auto saved = m::PartDocument::fromJson(*history.document().pendingSources().at("cover.json"), m::partRegistry());
    ASSERT_TRUE(saved.ok());
    EXPECT_EQ(saved.value().externalReferences().size(), 1u);
    EXPECT_TRUE(saved.value().usesExternalReferences());
    // One step of undo brings the block of 5 mm back.
    EXPECT_EQ(history.undoLabel(), "Edit part in context");
    ASSERT_TRUE(history.undo().ok());
    EXPECT_NEAR(volumeOf(history.document().definition(def.value()).shape), 20.0 * 10.0 * 5.0, 1e-6);
    ASSERT_TRUE(history.redo().ok());
    EXPECT_NEAR(volumeOf(history.document().definition(def.value()).shape), 20.0 * 10.0 * 30.0, 1e-6);
}

TEST(AssemblyInContext, EdgeReferenceIsGivenInTheCoordinatesOfTheHost) {
    AssemblyDocument d("Edges");
    m::PartDocument disc(m::partRegistry());
    {
        m::FeatureSpec sk;
        sk.type = "Sketch";
        sk.id = "Profile";
        sk.options = {{"plane", "XY"}};
        m::SketchBuilder sb;
        sb.fixedCircle("0", "0", "5");
        sk.sketch = sb.build();
        ASSERT_TRUE(disc.addFeature(sk).ok());
        m::FeatureSpec ex;
        ex.type = "Extrude";
        ex.id = "Body";
        ex.parameters = {{"distance", "3"}};
        ex.links = {{"sketch", "Profile"}};
        ASSERT_TRUE(disc.addFeature(ex).ok());
        ASSERT_TRUE(disc.rebuild().failed.empty());
    }
    auto discDef = d.addPart("Disc", dataOf(disc)).value();
    auto holder = d.addPart("Host", dataOf(disc)).value();
    auto discOcc = d.addOccurrence(discDef, Transform::fromTranslation(Vec3(30, 0, 0)), "Disc").value();
    auto hostOcc = d.addOccurrence(holder, Transform::fromTranslation(Vec3(10, 0, 0)), "Host").value();
    // The circular edge of the top face (z = 3).
    std::optional<std::uint32_t> edge;
    auto index = bendcore::kernel::TopologyIndex::build(bendcore::kernel::Shape(d.definition(discDef).shape)).value();
    for (std::uint32_t i = 0; i < index.edges().size(); ++i) {
        BRepAdaptor_Curve c(index.edges()[i].edge);
        if (c.GetType() == GeomAbs_Circle && std::abs(c.Circle().Location().Z() - 3.0) < 1e-9) edge = i;
    }
    ASSERT_TRUE(edge.has_value());
    auto spec = d.externalReferenceSpec({hostOcc}, {discOcc}, m::ExternalGeometryKind::Edges, {ElementRef::edge(*edge)});
    ASSERT_TRUE(spec.ok()) << spec.error().message;
    int count = 0;
    for (TopExp_Explorer ex(spec.value().shape, TopAbs_EDGE); ex.More(); ex.Next(), ++count) {
        BRepAdaptor_Curve c(TopoDS::Edge(ex.Current()));
        ASSERT_EQ(c.GetType(), GeomAbs_Circle);
        // The disc is 20 mm further along X than the host.
        EXPECT_NEAR(c.Circle().Location().X(), 20.0, 1e-9);
        EXPECT_NEAR(c.Circle().Location().Z(), 3.0, 1e-9);
        EXPECT_NEAR(c.Circle().Radius(), 5.0, 1e-9);
    }
    EXPECT_EQ(count, 1);
    EXPECT_EQ(spec.value().sourcePath, std::vector<std::uint32_t>{discOcc});
    // A face reference with an edge element is refused.
    EXPECT_FALSE(d.externalReferenceSpec({hostOcc}, {discOcc}, m::ExternalGeometryKind::Face, {ElementRef::edge(*edge)}).ok());
}

TEST(AssemblyInContext, FormatVersion17KeepsThePartDocumentAndTheLinks) {
    EXPECT_GE(AssemblyDocument::kFormatVersion, 17);
    Scene s = scene();
    auto r = s.doc.createPartInContext(upToCeiling(s));
    ASSERT_TRUE(r.ok());
    auto text = s.doc.toJson();
    ASSERT_TRUE(text.ok());
    const json j = json::parse(text.value());
    EXPECT_GE(j.at("version").get<int>(), 17);
    int withDocument = 0;
    for (const json& d : j.at("definitions"))
        if (d.contains("partDocument")) ++withDocument;
    EXPECT_EQ(withDocument, 3);  // the plate, the ceiling (no source) and the new part
    auto loaded = AssemblyDocument::fromJson(text.value(), LoadOptions{});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    AssemblyDocument& back = loaded.value().document;
    // The text is stable from the second cycle: the first write normalises the sign of zero in the BRep of a part
    // that was built in memory (docs/assembly/ASSEMBLY_DOCUMENT.md, "canonicalPartShape").
    const std::string second = back.toJson().value();
    auto again = AssemblyDocument::fromJson(second, LoadOptions{});
    ASSERT_TRUE(again.ok());
    EXPECT_EQ(again.value().document.toJson().value(), second);
    EXPECT_EQ(json::parse(second).at("definitions").size(), j.at("definitions").size());
    ASSERT_EQ(back.externalLinks().size(), 2u);
    for (const auto& l : back.externalLinks()) EXPECT_EQ(l.state, m::ExternalLinkState::Current);
    // After loading the part still follows its source.
    ASSERT_TRUE(back.setPlacement(s.ceiling, Transform::fromTranslation(Vec3(0, 0, 47))).ok());
    ASSERT_TRUE(back.rebuildInContext().ok());
    EXPECT_NEAR(volumeOf(back.definition(r.value().definition).shape), 200.0 * 37.0, 1e-6);
    // A document of an older version has no partDocument: a reader of version 14 does not know the key.
    json old = j;
    old["version"] = 14;
    EXPECT_FALSE(AssemblyDocument::fromJson(old.dump(), LoadOptions{}).ok());
}

TEST(AssemblyInContext, HistoryStepsUndoAndRedo) {
    Scene s = scene();
    AssemblyHistory history(std::move(s.doc));
    auto r = history.createPartInContext(upToCeiling(s));
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(history.undoLabel(), "New part in context");
    EXPECT_EQ(history.document().topLevel().size(), 3u);
    ASSERT_TRUE(history.undo().ok());
    EXPECT_EQ(history.document().topLevel().size(), 2u);
    EXPECT_TRUE(history.document().externalLinks().empty());
    ASSERT_TRUE(history.redo().ok());
    EXPECT_EQ(history.document().topLevel().size(), 3u);
    EXPECT_EQ(history.document().externalLinks().size(), 2u);
    ASSERT_TRUE(history.apply("Move ceiling", [&](AssemblyDocument& d) {
        return d.setPlacement(s.ceiling, Transform::fromTranslation(Vec3(0, 0, 44)));
    }).ok());
    auto rebuilt = history.rebuildInContext();
    ASSERT_TRUE(rebuilt.ok());
    EXPECT_EQ(history.undoLabel(), "Rebuild in context");
    EXPECT_NEAR(volumeOf(history.document().definition(r.value().definition).shape), 200.0 * 34.0, 1e-6);
    ASSERT_TRUE(history.undo().ok());
    EXPECT_NEAR(volumeOf(history.document().definition(r.value().definition).shape), 200.0 * 30.0, 1e-6);
}
