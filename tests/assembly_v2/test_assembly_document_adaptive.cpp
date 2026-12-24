// Adaptive parts and the dependency graph (B1b, docs/assembly/IN_CONTEXT.md, sections 9 and 10).
// References are analytic: a rod of radius r between two lugs whose faces are d apart gets the length d and the volume
// pi r^2 d; when a lug moves by D the length is d + D. A cycle between two parts is found with its chain.

#include "assembly_document_helpers.hpp"

#include <bendcore/assembly_v2/history.hpp>
#include <bendcore/modeling/part_features.hpp>
#include <bendcore/modeling/part_sketch.hpp>

#include <nlohmann/json.hpp>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;
using bendcore::kernel::ErrorCode;
using nlohmann::json;
namespace m = bendcore::modeling;

namespace {

constexpr double kRadius = 4.0;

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

// A rod of radius kRadius along Z whose length is the variable "L".
m::PartDocument rodDocument(double length, bool adaptive, std::optional<double> min = {}, std::optional<double> max = {}) {
    m::PartDocument doc(m::partRegistry());
    EXPECT_TRUE(doc.setVariable("L", std::to_string(length)).ok());
    m::FeatureSpec sk;
    sk.type = "Sketch";
    sk.id = "Profile";
    sk.options = {{"plane", "XY"}};
    m::SketchBuilder sb;
    sb.fixedCircle("0", "0", std::to_string(kRadius));
    sk.sketch = sb.build();
    EXPECT_TRUE(doc.addFeature(sk).ok());
    m::FeatureSpec ex;
    ex.type = "Extrude";
    ex.id = "Body";
    ex.parameters = {{"distance", "L"}};
    ex.links = {{"sketch", "Profile"}};
    EXPECT_TRUE(doc.addFeature(ex).ok());
    if (adaptive) EXPECT_TRUE(doc.setAdaptiveParameter("L", true, min, max).ok());
    EXPECT_TRUE(doc.rebuild().failed.empty());
    return doc;
}

PartData dataOf(m::PartDocument& doc) {
    auto data = partDataFromDocument(static_cast<const m::PartDocument&>(doc));
    EXPECT_TRUE(data.ok());
    data.value().document = std::make_shared<const std::string>(doc.toJson().value());
    return std::move(data).value();
}

struct Rig {
    AssemblyDocument doc{"Rod"};
    OccurrenceId lug1 = 0, lug2 = 0, rod = 0;
    DefinitionId rodDef = 0;
};

// Lug 1 (z 0..10) and lug 2 (its underside at z = 10 + gap) are fixed; the rod stands on lug 1 and is mated to both faces.
Rig rig(double gap, double rodLength, bool adaptive, std::optional<double> min = {}, std::optional<double> max = {}) {
    Rig r;
    m::PartDocument lugDoc = blockDocument(40, 40, 10);
    const DefinitionId lugDef = r.doc.addPart("Lug", dataOf(lugDoc)).value();
    r.lug1 = r.doc.addOccurrence(lugDef, Transform::identity(), "Lug 1").value();
    r.lug2 = r.doc.addOccurrence(lugDef, Transform::fromTranslation(Vec3(0, 0, 10 + gap)), "Lug 2").value();
    EXPECT_TRUE(r.doc.setFixed(r.lug1, true).ok());
    EXPECT_TRUE(r.doc.setFixed(r.lug2, true).ok());
    m::PartDocument rodDoc = rodDocument(rodLength, adaptive, min, max);
    r.rodDef = r.doc.addPart("Rod", dataOf(rodDoc)).value();
    r.rod = r.doc.addOccurrence(r.rodDef, Transform::fromTranslation(Vec3(0, 0, 10)), "Rod").value();
    const TopoDS_Shape& lugShape = r.doc.definition(lugDef).shape;
    const TopoDS_Shape& rodShape = r.doc.definition(r.rodDef).shape;
    EXPECT_TRUE(r.doc.addMate(MateSpec::coincident(faceRef(r.rod, horizontalFace(rodShape, 0.0, -1.0)),
                                                   faceRef(r.lug1, horizontalFace(lugShape, 10.0, 1.0)), Alignment::AntiAligned))
                    .ok());
    EXPECT_TRUE(r.doc.addMate(MateSpec::coincident(faceRef(r.rod, horizontalFace(rodShape, rodLength, 1.0)),
                                                   faceRef(r.lug2, horizontalFace(lugShape, 0.0, -1.0)), Alignment::AntiAligned))
                    .ok());
    return r;
}

double rodVolume(const Rig& r) { return volumeOf(r.doc.definition(r.rodDef).shape); }

}  // namespace

TEST(AssemblyAdaptive, RodBetweenTwoLugsTakesTheLengthOfTheGap) {
    Rig r = rig(50.0, 30.0, true, 1.0, 500.0);
    ASSERT_EQ(r.doc.definition(r.rodDef).adaptive.size(), 1u);
    EXPECT_EQ(r.doc.definition(r.rodDef).adaptive[0].variable, "L");
    EXPECT_EQ(r.doc.definition(r.rodDef).adaptive[0].value, std::optional<double>(30.0));
    EXPECT_NEAR(rodVolume(r), kPi * kRadius * kRadius * 30.0, 1e-6);
    // With the length of 30 the two mates contradict each other.
    auto before = r.doc.solve();
    ASSERT_TRUE(before.ok());
    EXPECT_GT(before.value().residualNorm, 1.0);

    auto report = r.doc.solveAdaptive();
    ASSERT_TRUE(report.ok()) << report.error().message;
    ASSERT_EQ(report.value().parameters.size(), 1u);
    EXPECT_TRUE(report.value().converged);
    EXPECT_LT(report.value().residualNorm, 1e-7);
    EXPECT_NEAR(report.value().parameters[0].value, 50.0, 1e-6);
    EXPECT_TRUE(report.value().parameters[0].changed);
    // Volume pi r^2 d and the rod spans the gap from z = 10 to z = 60.
    EXPECT_NEAR(rodVolume(r), kPi * kRadius * kRadius * 50.0, 1e-4);
    const auto b = bounds(r.doc.definition(r.rodDef).shape.Moved(toLocation(occAt(r.doc, r.rod).placement)));
    EXPECT_NEAR(b[2], 10.0, 1e-6);
    EXPECT_NEAR(b[5], 60.0, 1e-5);
    // The part document stores the value found and still marks the variable.
    auto part = r.doc.partDocumentOf(r.rodDef);
    ASSERT_TRUE(part.ok());
    EXPECT_NEAR(part.value().variableValue("L").value(), 50.0, 1e-6);
    EXPECT_TRUE(part.value().usesAdaptiveParameters());
    // Solving again changes nothing.
    auto again = r.doc.solveAdaptive();
    ASSERT_TRUE(again.ok());
    EXPECT_FALSE(again.value().anyChanged());
}

TEST(AssemblyAdaptive, LugMovesAndTheRodFollows) {
    Rig r = rig(50.0, 30.0, true, 1.0, 500.0);
    ASSERT_TRUE(r.doc.solveAdaptive().ok());
    ASSERT_TRUE(r.doc.setPlacement(r.lug2, Transform::fromTranslation(Vec3(0, 0, 10 + 50.0 + 7.0))).ok());
    auto rebuilt = r.doc.rebuildInContext();
    ASSERT_TRUE(rebuilt.ok()) << rebuilt.error().message;
    ASSERT_EQ(rebuilt.value().adaptive.size(), 1u);
    EXPECT_NEAR(rebuilt.value().adaptive[0].value, 57.0, 1e-6);
    EXPECT_NEAR(rodVolume(r), kPi * kRadius * kRadius * 57.0, 1e-4);
    // Closer than before: 50 - 12 = 38.
    ASSERT_TRUE(r.doc.setPlacement(r.lug2, Transform::fromTranslation(Vec3(0, 0, 10 + 38.0))).ok());
    ASSERT_TRUE(r.doc.rebuildInContext().ok());
    EXPECT_NEAR(rodVolume(r), kPi * kRadius * kRadius * 38.0, 1e-4);
    // Settled: nothing to rebuild.
    auto settled = r.doc.rebuildInContext();
    ASSERT_TRUE(settled.ok());
    EXPECT_TRUE(settled.value().rebuilt.empty());
}

TEST(AssemblyAdaptive, BoundsKeepTheValueAndTheSolveDoesNotConverge) {
    Rig r = rig(50.0, 30.0, true, 1.0, 40.0);
    auto report = r.doc.solveAdaptive();
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_FALSE(report.value().converged);
    EXPECT_NEAR(report.value().parameters[0].value, 40.0, 1e-9);
    EXPECT_TRUE(report.value().parameters[0].atBound);
    EXPECT_GT(report.value().residualNorm, 1.0);
}

TEST(AssemblyAdaptive, NonAdaptivePartIsNotTouchedAndTheSolveIsTheUsualOne) {
    Rig r = rig(30.0, 30.0, false);
    auto report = r.doc.solveAdaptive();
    ASSERT_TRUE(report.ok());
    EXPECT_TRUE(report.value().parameters.empty());
    EXPECT_TRUE(report.value().converged);
    EXPECT_LT(report.value().residualNorm, 1e-9);
    EXPECT_NEAR(rodVolume(r), kPi * kRadius * kRadius * 30.0, 1e-6);
}

TEST(AssemblyAdaptive, TwoAdaptiveRodsInSeriesShareTheGap) {
    // Rod 1 stands on lug 1, rod 2 on rod 1, the underside of lug 2 is 60 above the top of lug 1: L1 + L2 = 60. One
    // equation for two unknowns: the Hessian is singular and the damped step finds a solution of it.
    AssemblyDocument doc("Series");
    // The lugs are short cylinders of the rod radius and the rods are mated concentric to lug 1, so that no lever arm can trade a tilt for a gap.
    m::PartDocument lugDoc = rodDocument(10.0, false);
    ASSERT_TRUE(lugDoc.setVariable("L", "10").ok());
    const DefinitionId lugDef = doc.addPart("Lug", dataOf(lugDoc)).value();
    const OccurrenceId lug1 = doc.addOccurrence(lugDef, Transform::identity(), "Lug 1").value();
    const OccurrenceId lug2 = doc.addOccurrence(lugDef, Transform::fromTranslation(Vec3(0, 0, 70)), "Lug 2").value();
    ASSERT_TRUE(doc.setFixed(lug1, true).ok());
    ASSERT_TRUE(doc.setFixed(lug2, true).ok());
    m::PartDocument first = rodDocument(20.0, true, 1.0, 500.0), second = rodDocument(25.0, true, 1.0, 500.0);
    const DefinitionId def1 = doc.addPart("Rod 1", dataOf(first)).value();
    const DefinitionId def2 = doc.addPart("Rod 2", dataOf(second)).value();
    const OccurrenceId rod1 = doc.addOccurrence(def1, Transform::fromTranslation(Vec3(0, 0, 10)), "Rod 1").value();
    const OccurrenceId rod2 = doc.addOccurrence(def2, Transform::fromTranslation(Vec3(0, 0, 30)), "Rod 2").value();
    const TopoDS_Shape& lug = doc.definition(lugDef).shape;
    const TopoDS_Shape& s1 = doc.definition(def1).shape;
    const TopoDS_Shape& s2 = doc.definition(def2).shape;
    ASSERT_TRUE(doc.addMate(MateSpec::coincident(faceRef(rod1, horizontalFace(s1, 0.0, -1.0)), faceRef(lug1, horizontalFace(lug, 10.0, 1.0)), Alignment::AntiAligned)).ok());
    ASSERT_TRUE(doc.addMate(MateSpec::coincident(faceRef(rod2, horizontalFace(s2, 0.0, -1.0)), faceRef(rod1, horizontalFace(s1, 20.0, 1.0)), Alignment::AntiAligned)).ok());
    ASSERT_TRUE(doc.addMate(MateSpec::coincident(faceRef(rod2, horizontalFace(s2, 25.0, 1.0)), faceRef(lug2, horizontalFace(lug, 0.0, -1.0)), Alignment::AntiAligned)).ok());
    const std::uint32_t side = cylinderFace(doc.definition(lugDef).shape, kRadius);
    ASSERT_TRUE(doc.addMate(MateSpec::concentric(faceRef(rod1, cylinderFace(s1, kRadius)), faceRef(lug1, side))).ok());
    ASSERT_TRUE(doc.addMate(MateSpec::concentric(faceRef(rod2, cylinderFace(s2, kRadius)), faceRef(lug1, side))).ok());
    auto report = doc.solveAdaptive();
    ASSERT_TRUE(report.ok()) << report.error().message;
    ASSERT_EQ(report.value().parameters.size(), 2u);
    EXPECT_TRUE(report.value().converged) << report.value().residualNorm;
    EXPECT_NEAR(report.value().parameters[0].value + report.value().parameters[1].value, 60.0, 1e-5);
    EXPECT_NEAR(volumeOf(doc.definition(def1).shape) + volumeOf(doc.definition(def2).shape), kPi * kRadius * kRadius * 60.0, 1e-3);
    // Two adaptive parts that are mated to each other are solved together: that is no cycle.
    EXPECT_TRUE(doc.dependencyGraph().acyclic());
}

TEST(AssemblyAdaptive, ExternalReferenceCycleIsRefusedWithTheChain) {
    // Block A and block B: B takes a face of A, then A may not take a face of B.
    AssemblyDocument doc("Cycle");
    m::PartDocument a = blockDocument(20, 20, 10), b = blockDocument(20, 20, 10);
    const DefinitionId aDef = doc.addPart("PartA", dataOf(a)).value();
    const DefinitionId bDef = doc.addPart("PartB", dataOf(b)).value();
    const OccurrenceId occA = doc.addOccurrence(aDef, Transform::identity(), "CompA").value();
    const OccurrenceId occB = doc.addOccurrence(bDef, Transform::fromTranslation(Vec3(0, 0, 30)), "CompB").value();
    ASSERT_TRUE(doc.setFixed(occA, true).ok());
    ASSERT_TRUE(doc.setFixed(occB, true).ok());
    const std::uint32_t faceA = horizontalFace(doc.definition(aDef).shape, 10.0, 1.0);
    const std::uint32_t faceB = horizontalFace(doc.definition(bDef).shape, 10.0, 1.0);

    // Both specs are made while there are no links, so neither is refused when it is made; the second commit is.
    auto specBA = doc.externalReferenceSpec({occB}, {occA}, m::ExternalGeometryKind::Face, {ElementRef::face(faceA)});
    ASSERT_TRUE(specBA.ok()) << specBA.error().message;
    auto specAB = doc.externalReferenceSpec({occA}, {occB}, m::ExternalGeometryKind::Face, {ElementRef::face(faceB)});
    ASSERT_TRUE(specAB.ok()) << specAB.error().message;
    {
        auto partB = doc.partDocumentOf(bDef);
        ASSERT_TRUE(partB.ok());
        ASSERT_TRUE(partB.value().addExternalReference(std::move(specBA).value()).ok());
        ASSERT_TRUE(doc.commitPartInContext(bDef, partB.value()).ok());
    }
    EXPECT_TRUE(doc.dependencyGraph().acyclic());
    // A new reference of A to B closes the cycle: refused when it is made ...
    auto refused = doc.externalReferenceSpec({occA}, {occB}, m::ExternalGeometryKind::Face, {ElementRef::face(faceB)});
    ASSERT_FALSE(refused.ok());
    EXPECT_NE(refused.error().message.find("dependency cycle: 'PartA' -> 'PartB' -> 'PartA'"), std::string::npos) << refused.error().message;
    EXPECT_NE(refused.error().message.find("CompA"), std::string::npos);
    EXPECT_NE(refused.error().message.find("CompB"), std::string::npos);
    // ... and when a document that carries it is written back.
    auto partA = doc.partDocumentOf(aDef);
    ASSERT_TRUE(partA.ok());
    ASSERT_TRUE(partA.value().addExternalReference(std::move(specAB).value()).ok());
    const std::string aText = partA.value().toJson().value();
    auto committed = doc.commitPartInContext(aDef, partA.value());
    ASSERT_FALSE(committed.ok());
    EXPECT_EQ(committed.error().code, ErrorCode::InvalidInput);
    EXPECT_NE(committed.error().message.find("dependency cycle"), std::string::npos);
    EXPECT_EQ(doc.definition(aDef).externalLinks.size(), 0u);

    // A file that already contains the cycle loads, shows it, and refuses to rebuild.
    json file = json::parse(doc.toJson().value());
    for (json& d : file.at("definitions"))
        if (d.at("name") == "PartA") d["partDocument"] = aText;
    auto loaded = AssemblyDocument::fromJson(file.dump(), LoadOptions{});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    AssemblyDocument& cyc = loaded.value().document;
    const DependencyGraph graph = cyc.dependencyGraph();
    ASSERT_FALSE(graph.acyclic());
    EXPECT_EQ(graph.cycle.size(), 2u);
    EXPECT_NE(graph.cycleMessage.find("PartA"), std::string::npos);
    EXPECT_NE(graph.cycleMessage.find("PartB"), std::string::npos);
    EXPECT_NE(graph.cycleMessage.find("ExtRef001"), std::string::npos);
    EXPECT_TRUE(graph.order.empty());
    auto rebuilt = cyc.rebuildInContext();
    ASSERT_FALSE(rebuilt.ok());
    EXPECT_EQ(rebuilt.error().code, ErrorCode::OperationFailed);
    EXPECT_NE(rebuilt.error().message.find("dependency cycle"), std::string::npos);
    // Breaking one link removes the cycle.
    auto fixA = cyc.partDocumentOf(aDef);
    ASSERT_TRUE(fixA.ok());
    ASSERT_TRUE(fixA.value().breakExternalReference("ExtRef001").ok());
    ASSERT_TRUE(cyc.commitPartInContext(aDef, fixA.value()).ok());
    EXPECT_TRUE(cyc.dependencyGraph().acyclic());
    EXPECT_TRUE(cyc.rebuildInContext().ok());
}

TEST(AssemblyAdaptive, ChainOfLinksIsBuiltInTheOrderOfDependencies) {
    // C takes a face of B, B takes a face of A: the order has A first, then B, then C.
    AssemblyDocument doc("Chain");
    DefinitionId defs[3];
    OccurrenceId occs[3];
    for (int i = 0; i < 3; ++i) {
        m::PartDocument p = blockDocument(20, 20, 10);
        defs[i] = doc.addPart(std::string("P") + char('A' + i), dataOf(p)).value();
        occs[i] = doc.addOccurrence(defs[i], Transform::fromTranslation(Vec3(0, 0, 30.0 * i)), std::string("C") + char('A' + i)).value();
        ASSERT_TRUE(doc.setFixed(occs[i], true).ok());
    }
    for (int i : {1, 2}) {
        const std::uint32_t face = horizontalFace(doc.definition(defs[i - 1]).shape, 10.0, 1.0);
        auto spec = doc.externalReferenceSpec({occs[i]}, {occs[i - 1]}, m::ExternalGeometryKind::Face, {ElementRef::face(face)});
        ASSERT_TRUE(spec.ok()) << spec.error().message;
        auto part = doc.partDocumentOf(defs[i]);
        ASSERT_TRUE(part.ok());
        ASSERT_TRUE(part.value().addExternalReference(std::move(spec).value()).ok());
        ASSERT_TRUE(doc.commitPartInContext(defs[i], part.value()).ok());
    }
    const DependencyGraph graph = doc.dependencyGraph();
    ASSERT_TRUE(graph.acyclic());
    EXPECT_EQ(graph.edges.size(), 2u);
    const auto pos = [&](DefinitionId id) { return std::find(graph.order.begin(), graph.order.end(), id) - graph.order.begin(); };
    EXPECT_LT(pos(defs[0]), pos(defs[1]));
    EXPECT_LT(pos(defs[1]), pos(defs[2]));
}

TEST(AssemblyAdaptive, AdaptivePartMayNotBeTheSourceOfAReferenceOfItsNeighbour) {
    Rig r = rig(50.0, 30.0, true, 1.0, 500.0);
    // Lug 2 is a neighbour of the rod by the mates: the rod adapts to it, so lug 2 may not take geometry from the rod.
    const std::uint32_t rodTop = horizontalFace(r.doc.definition(r.rodDef).shape, 30.0, 1.0);
    auto spec = r.doc.externalReferenceSpec({r.lug2}, {r.rod}, m::ExternalGeometryKind::Face, {ElementRef::face(rodTop)});
    ASSERT_FALSE(spec.ok());
    EXPECT_EQ(spec.error().code, ErrorCode::InvalidInput);
    EXPECT_NE(spec.error().message.find("adapts its parameter 'L'"), std::string::npos) << spec.error().message;
    EXPECT_NE(spec.error().message.find("Rod"), std::string::npos);
    EXPECT_NE(spec.error().message.find("Lug"), std::string::npos);
    // A non-adaptive rod has no such dependency.
    Rig plain = rig(30.0, 30.0, false);
    const std::uint32_t top = horizontalFace(plain.doc.definition(plain.rodDef).shape, 30.0, 1.0);
    EXPECT_TRUE(plain.doc.externalReferenceSpec({plain.lug2}, {plain.rod}, m::ExternalGeometryKind::Face, {ElementRef::face(top)}).ok());
}

TEST(AssemblyAdaptive, LockedLinkHoldsItsGeometryAndIsNotADependency) {
    AssemblyDocument doc("Locked");
    m::PartDocument a = blockDocument(20, 20, 10), b = blockDocument(20, 20, 10);
    const DefinitionId aDef = doc.addPart("PartA", dataOf(a)).value();
    const DefinitionId bDef = doc.addPart("PartB", dataOf(b)).value();
    const OccurrenceId occA = doc.addOccurrence(aDef, Transform::identity(), "CompA").value();
    const OccurrenceId occB = doc.addOccurrence(bDef, Transform::fromTranslation(Vec3(0, 0, 30)), "CompB").value();
    const std::uint32_t faceA = horizontalFace(doc.definition(aDef).shape, 10.0, 1.0);
    auto spec = doc.externalReferenceSpec({occB}, {occA}, m::ExternalGeometryKind::Face, {ElementRef::face(faceA)});
    ASSERT_TRUE(spec.ok());
    auto part = doc.partDocumentOf(bDef);
    ASSERT_TRUE(part.ok());
    const std::string id = part.value().addExternalReference(std::move(spec).value()).value();
    ASSERT_TRUE(doc.commitPartInContext(bDef, part.value()).ok());
    EXPECT_EQ(doc.dependencyGraph().edges.size(), 1u);
    ASSERT_TRUE(doc.setPlacement(occA, Transform::fromTranslation(Vec3(0, 0, 5))).ok());
    EXPECT_EQ(doc.externalLinks().at(0).state, m::ExternalLinkState::Stale);

    auto locking = doc.partDocumentOf(bDef);
    ASSERT_TRUE(locking.ok());
    ASSERT_TRUE(locking.value().lockExternalReference(id, true).ok());
    ASSERT_TRUE(doc.commitPartInContext(bDef, locking.value()).ok());
    // Held like a frozen link: no stale state, no rebuild, no dependency edge.
    EXPECT_EQ(doc.externalLinks().at(0).state, m::ExternalLinkState::Frozen);
    EXPECT_TRUE(doc.dependencyGraph().edges.empty());
    auto rebuilt = doc.rebuildInContext();
    ASSERT_TRUE(rebuilt.ok());
    EXPECT_TRUE(rebuilt.value().rebuilt.empty());
    // It cannot be unfrozen or broken while locked.
    auto again = doc.partDocumentOf(bDef);
    ASSERT_TRUE(again.ok());
    EXPECT_FALSE(again.value().freezeExternalReference(id, false).ok());
    EXPECT_FALSE(again.value().breakExternalReference(id).ok());
    ASSERT_TRUE(again.value().lockExternalReference(id, false).ok());
    ASSERT_TRUE(doc.commitPartInContext(bDef, again.value()).ok());
    EXPECT_EQ(doc.externalLinks().at(0).state, m::ExternalLinkState::Stale);
}

TEST(AssemblyAdaptive, UnsavedPartDocumentSurvivesSaveAndLoad) {
    // A part with a file, edited in the context: its document waits for saving and travels inside the assembly file.
    AssemblyDocument doc("Pending");
    m::PartDocument plate = blockDocument(40, 40, 10);
    const DefinitionId plateDef = doc.addPart("Plate", dataOf(plate)).value();
    const OccurrenceId plateOcc = doc.addOccurrence(plateDef, Transform::identity(), "Plate").value();
    ASSERT_TRUE(doc.setFixed(plateOcc, true).ok());
    m::PartDocument rod = rodDocument(30.0, true, 1.0, 500.0);
    std::map<std::string, std::string> files{{"rod.json", rod.toJson().value()}};
    PartResolver resolver = [&](const std::string& source) -> bendcore::kernel::Result<PartData> {
        auto parsed = m::PartDocument::fromJson(files.at(source), m::partRegistry());
        if (!parsed) return parsed.error();
        auto data = partDataFromDocument(parsed.value());
        if (data) data.value().document = std::make_shared<const std::string>(files.at(source));
        return data;
    };
    const DefinitionId rodDef = doc.addPartFromSource("Rod", "rod.json", resolver).value();
    doc.addOccurrence(rodDef, Transform::fromTranslation(Vec3(0, 0, 10)), "Rod").value();
    // Edit: the length 45 (the file still has 30).
    auto part = doc.partDocumentOf(rodDef);
    ASSERT_TRUE(part.ok());
    ASSERT_TRUE(part.value().setVariable("L", "45").ok());
    ASSERT_TRUE(doc.commitPartInContext(rodDef, part.value()).ok());
    EXPECT_NEAR(volumeOf(doc.definition(rodDef).shape), kPi * kRadius * kRadius * 45.0, 1e-4);
    ASSERT_TRUE(doc.pendingSources().count("rod.json"));

    auto text = doc.toJson();
    ASSERT_TRUE(text.ok());
    const json j = json::parse(text.value());
    EXPECT_EQ(j.at("version").get<int>(), AssemblyDocument::kFormatVersion);
    EXPECT_GE(AssemblyDocument::kFormatVersion, 18);
    int pending = 0;
    for (const json& d : j.at("definitions"))
        if (d.contains("pendingPartDocument")) ++pending;
    EXPECT_EQ(pending, 1);
    // Loaded with the old file of the part on disk (30): the unsaved document wins and stays pending.
    LoadOptions options;
    options.parts = resolver;
    auto loaded = AssemblyDocument::fromJson(text.value(), options);
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    AssemblyDocument& back = loaded.value().document;
    DefinitionId backRod = 0;
    for (const Definition& d : back.definitions())
        if (d.name == "Rod") backRod = d.id;
    ASSERT_NE(backRod, 0u);
    EXPECT_NEAR(volumeOf(back.definition(backRod).shape), kPi * kRadius * kRadius * 45.0, 1e-4);
    ASSERT_TRUE(back.pendingSources().count("rod.json"));
    auto stored = m::PartDocument::fromJson(*back.pendingSources().at("rod.json"), m::partRegistry());
    ASSERT_TRUE(stored.ok());
    EXPECT_NEAR(stored.value().variableValue("L").value(), 45.0, 1e-9);
    // The adaptive mark is in the summary of the definition and the text is stable.
    ASSERT_EQ(back.definition(backRod).adaptive.size(), 1u);
    EXPECT_EQ(back.definition(backRod).adaptive[0].value, std::optional<double>(45.0));
    EXPECT_EQ(json::parse(back.toJson().value()).at("definitions").size(), j.at("definitions").size());
    // A version below 21 does not know the key.
    json old = j;
    old["version"] = 20;
    EXPECT_FALSE(AssemblyDocument::fromJson(old.dump(), options).ok());
}

TEST(AssemblyAdaptive, EightRodsTakeTheLengthsOfTheirGaps) {
    // Rod i stands between a pair of lugs whose faces are d_i = 20 + 5 i apart: L_i = d_i, V_i = pi 4^2 d_i.
    AssemblyDocument doc("Eight");
    m::PartDocument lugDoc = blockDocument(40, 40, 10);
    const DefinitionId lugDef = doc.addPart("Lug", dataOf(lugDoc)).value();
    std::vector<DefinitionId> rods;
    for (int i = 0; i < 8; ++i) {
        const double gap = 20.0 + 5.0 * i, x = 100.0 * i;
        const std::string n = std::to_string(i);
        const OccurrenceId a = doc.addOccurrence(lugDef, Transform::fromTranslation(Vec3(x, 0, 0)), "LugA" + n).value();
        const OccurrenceId b = doc.addOccurrence(lugDef, Transform::fromTranslation(Vec3(x, 0, 10 + gap)), "LugB" + n).value();
        ASSERT_TRUE(doc.setFixed(a, true).ok());
        ASSERT_TRUE(doc.setFixed(b, true).ok());
        m::PartDocument rodDoc = rodDocument(33.0, true, 1.0, 500.0);
        const DefinitionId def = doc.addPart("Rod" + n, dataOf(rodDoc)).value();
        rods.push_back(def);
        const OccurrenceId rod = doc.addOccurrence(def, Transform::fromTranslation(Vec3(x, 0, 10)), "Rod" + n).value();
        const TopoDS_Shape& lug = doc.definition(lugDef).shape;
        const TopoDS_Shape& s = doc.definition(def).shape;
        ASSERT_TRUE(doc.addMate(MateSpec::coincident(faceRef(rod, horizontalFace(s, 0.0, -1.0)), faceRef(a, horizontalFace(lug, 10.0, 1.0)), Alignment::AntiAligned)).ok());
        ASSERT_TRUE(doc.addMate(MateSpec::coincident(faceRef(rod, horizontalFace(s, 33.0, 1.0)), faceRef(b, horizontalFace(lug, 0.0, -1.0)), Alignment::AntiAligned)).ok());
    }
    auto report = doc.solveAdaptive();
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_TRUE(report.value().converged) << report.value().residualNorm;
    ASSERT_EQ(report.value().parameters.size(), 8u);
    for (int i = 0; i < 8; ++i) {
        const double d = 20.0 + 5.0 * i;
        EXPECT_NEAR(report.value().parameters[i].value, d, 1e-6);
        EXPECT_NEAR(volumeOf(doc.definition(rods[i]).shape), kPi * kRadius * kRadius * d, 1e-4);
    }
}

TEST(AssemblyAdaptive, TiltedRodWithPlaneMatesOnlyShortensInsteadOfTilting) {
    // Rod of 80 in a gap of 50 with only the two face mates, started tilted by 0.01 rad: the answer is L = 50, the axis along
    // Z, the free directions (x, y) untouched. The rod is underdetermined across, and the report says so.
    Rig r = rig(50.0, 80.0, true, 1.0, 500.0);
    Transform tilted = Transform::fromTranslation(Vec3(0, 0, 10));
    tilted.rotation = Quat(Eigen::AngleAxisd(0.01, Vec3::UnitX()));
    ASSERT_TRUE(r.doc.setPlacement(r.rod, tilted).ok());
    auto report = r.doc.solveAdaptive();
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_TRUE(report.value().converged) << report.value().residualNorm;
    EXPECT_NEAR(report.value().parameters[0].value, 50.0, 1e-6);
    const Transform pose = occAt(r.doc, r.rod).placement;
    const Vec3 axis = pose.applyToDirection(Vec3::UnitZ());
    EXPECT_LT(std::acos(std::min(1.0, axis.z())), 1e-6);
    EXPECT_NEAR(pose.position.x(), 0.0, 1e-9);
    EXPECT_NEAR(pose.position.y(), 0.0, 1e-9);
    ASSERT_EQ(report.value().warnings.size(), 1u);
    EXPECT_NE(report.value().warnings[0].find("'Rod'"), std::string::npos) << report.value().warnings[0];
    EXPECT_NE(report.value().warnings[0].find("underdetermined"), std::string::npos);
}

TEST(AssemblyAdaptive, ReferenceThroughAMatedAdaptivePartIsACycle) {
    // A and B are adaptive and mated to each other (solved together); C takes a reference to A and is mated to B.
    AssemblyDocument doc("Group");
    m::PartDocument a = rodDocument(20.0, true, 1.0, 500.0), b = rodDocument(20.0, true, 1.0, 500.0), c = blockDocument(40, 40, 10);
    const DefinitionId aDef = doc.addPart("PartA", dataOf(a)).value();
    const DefinitionId bDef = doc.addPart("PartB", dataOf(b)).value();
    const DefinitionId cDef = doc.addPart("PartC", dataOf(c)).value();
    const OccurrenceId occA = doc.addOccurrence(aDef, Transform::identity(), "CompA").value();
    const OccurrenceId occB = doc.addOccurrence(bDef, Transform::fromTranslation(Vec3(0, 0, 20)), "CompB").value();
    const OccurrenceId occC = doc.addOccurrence(cDef, Transform::fromTranslation(Vec3(0, 0, 40)), "CompC").value();
    ASSERT_TRUE(doc.setFixed(occC, true).ok());
    const TopoDS_Shape& sa = doc.definition(aDef).shape;
    const TopoDS_Shape& sb = doc.definition(bDef).shape;
    const TopoDS_Shape& sc = doc.definition(cDef).shape;
    ASSERT_TRUE(doc.addMate(MateSpec::coincident(faceRef(occB, horizontalFace(sb, 0.0, -1.0)), faceRef(occA, horizontalFace(sa, 20.0, 1.0)), Alignment::AntiAligned)).ok());
    ASSERT_TRUE(doc.addMate(MateSpec::coincident(faceRef(occB, horizontalFace(sb, 20.0, 1.0)), faceRef(occC, horizontalFace(sc, 0.0, -1.0)), Alignment::AntiAligned)).ok());
    EXPECT_TRUE(doc.dependencyGraph().acyclic());
    auto spec = doc.externalReferenceSpec({occC}, {occA}, m::ExternalGeometryKind::Face, {ElementRef::face(horizontalFace(sa, 20.0, 1.0))});
    ASSERT_FALSE(spec.ok()) << "the reference closes a cycle through the parts solved together";
    for (const char* name : {"PartA", "PartB", "PartC"})
        EXPECT_NE(spec.error().message.find(name), std::string::npos) << spec.error().message;
    EXPECT_NE(spec.error().message.find("dependency cycle"), std::string::npos);
    EXPECT_NE(spec.error().message.find("solved together"), std::string::npos);
}
