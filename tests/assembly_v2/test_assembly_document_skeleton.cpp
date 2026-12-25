// Skeleton, published geometry, copy of geometry and layout sketch (B2, docs/assembly/SKELETON.md). References
// are analytic: the parts built from a skeleton W x D x H have the volumes W*D*H (the box) and pi*R^2*L (the pin);
// the slider of a slider-crank stands at r cos(t) + sqrt(l^2 - r^2 sin^2(t)).

#include "assembly_document_helpers.hpp"

#include <bendcore/assembly_v2/bom.hpp>
#include <bendcore/modeling/part_features.hpp>
#include <bendcore/modeling/part_sketch.hpp>

#include <nlohmann/json.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;
using bendcore::kernel::ErrorCode;
using nlohmann::json;
namespace m = bendcore::modeling;

namespace {


void ok(const bendcore::kernel::Result<std::string>& r) { ASSERT_TRUE(r.ok()) << r.error().message; }

// Skeleton: the outline W x D (sketch "Outline" on XY), the top plane at H, a bore circle of radius R and the Z axis.
m::PartDocument skeletonDocument() {
    m::PartDocument doc(m::partRegistry());
    EXPECT_TRUE(doc.setVariable("W", "40").ok());
    EXPECT_TRUE(doc.setVariable("D", "20").ok());
    EXPECT_TRUE(doc.setVariable("H", "15").ok());
    EXPECT_TRUE(doc.setVariable("R", "3").ok());
    m::FeatureSpec outline;
    outline.type = "Sketch";
    outline.id = "Outline";
    outline.options = {{"plane", "XY"}};
    m::SketchBuilder sb;
    sb.fixedPolygon({{"0", "0"}, {"W", "0"}, {"W", "D"}, {"0", "D"}});
    outline.sketch = sb.build();
    ok(doc.addFeature(outline));
    m::FeatureSpec bore;
    bore.type = "Sketch";
    bore.id = "Bore";
    bore.options = {{"plane", "XY"}};
    m::SketchBuilder cb;
    cb.fixedCircle("W/2", "D/2", "R");
    bore.sketch = cb.build();
    ok(doc.addFeature(bore));
    m::FeatureSpec top;
    top.type = "DatumPlane";
    top.id = "Top";
    top.options = {{"method", "offset"}, {"base", "XY"}};
    top.parameters = {{"offset", "H"}};
    ok(doc.addFeature(top));
    m::FeatureSpec axis;
    axis.type = "DatumAxis";
    axis.id = "Spine";
    axis.options = {{"method", "Z"}};
    ok(doc.addFeature(axis));
    const auto report = doc.rebuild();
    EXPECT_TRUE(report.failed.empty());
    return doc;
}

struct Skeleton {
    AssemblyDocument doc{"Skeleton"};
    SkeletonResult id;
    std::string outline, bore, top, spine;
};

Skeleton skeletonScene() {
    Skeleton s;
    m::PartDocument d = skeletonDocument();
    auto a = d.publishFeature("Outline", "Outline");
    auto b = d.publishFeature("Bore", "Bore");
    auto c = d.publishFeature("Top", "Top");
    auto e = d.publishFeature("Spine", "Spine");
    EXPECT_TRUE(a.ok() && b.ok() && c.ok() && e.ok());
    s.outline = a.value();
    s.bore = b.value();
    s.top = c.value();
    s.spine = e.value();
    auto added = s.doc.addSkeleton("Frame", d);
    EXPECT_TRUE(added.ok()) << (added.ok() ? "" : added.error().message);
    s.id = added.value();
    return s;
}

NewPartFromSkeleton boxSpec(const Skeleton& s, const std::string& name) {
    NewPartFromSkeleton spec;
    spec.name = name;
    spec.skeleton = {s.id.occurrence};
    spec.sketchPublication = s.outline;
    spec.upToPublication = s.top;
    return spec;
}

double partVolume(const AssemblyDocument& doc, DefinitionId id) { return volumeOf(doc.definition(id).shape); }

void setSkeleton(Skeleton& s, const std::vector<std::pair<std::string, std::string>>& values) {
    auto part = s.doc.partDocumentOf(s.id.definition);
    ASSERT_TRUE(part.ok()) << part.error().message;
    for (const auto& [n, v] : values) ASSERT_TRUE(part.value().setVariable(n, v).ok());
    auto committed = s.doc.commitPartInContext(s.id.definition, part.value());
    ASSERT_TRUE(committed.ok()) << committed.error().message;
}

}  // namespace

TEST(AssemblySkeleton, SkeletonIsReferenceGeometryOnly) {
    Skeleton s = skeletonScene();
    const Definition& d = s.doc.definition(s.id.definition);
    EXPECT_TRUE(d.skeleton);
    EXPECT_EQ(d.publications.size(), 4u);
    EXPECT_TRUE(occAt(s.doc, s.id.occurrence).fixed);
    ASSERT_TRUE(d.elementMap);
    EXPECT_TRUE(d.elementMap->find(m::ElementKind::Face, "Top:plane").has_value());
    EXPECT_TRUE(d.elementMap->find(m::ElementKind::Edge, "Spine:axis").has_value());
    // Not in the placed parts (mass, interference) and not in the bill of materials; listed on request.
    EXPECT_TRUE(s.doc.placedParts().value().empty());
    EXPECT_EQ(s.doc.placedParts(nullptr, nullptr, true).value().size(), 1u);
    // STEP export: a skeleton is not a component of the product.
    const auto step = s.doc.toXcaf();
    ASSERT_TRUE(step.ok()) << step.error().message;
    ASSERT_EQ(step.value().definitions.size(), 1u);
    EXPECT_TRUE(step.value().definitions[0].components.empty());
    auto bom = structuredBom(s.doc);
    ASSERT_TRUE(bom.ok()) << bom.error().message;
    EXPECT_TRUE(bom.value().rows.empty());
    // A part with a body is not a skeleton.
    m::PartDocument solid = skeletonDocument();
    m::FeatureSpec ex;
    ex.type = "Extrude";
    ex.id = "Body";
    ex.links = {{"sketch", "Outline"}};
    ok(solid.addFeature(ex));
    solid.rebuild();
    EXPECT_FALSE(solid.isSkeleton());
    auto refused = s.doc.addSkeleton("Solid", solid);
    ASSERT_FALSE(refused.ok());
    EXPECT_EQ(refused.error().code, ErrorCode::InvalidInput);
}

TEST(AssemblySkeleton, ChangingASkeletonSizeChangesEveryDependentPart) {
    Skeleton s = skeletonScene();
    auto box = s.doc.createPartFromSkeleton(boxSpec(s, "Box"));
    ASSERT_TRUE(box.ok()) << box.error().message;
    NewPartFromSkeleton pinSpec;
    pinSpec.name = "Pin";
    pinSpec.skeleton = {s.id.occurrence};
    pinSpec.sketchPublication = s.bore;
    pinSpec.distance = 10;
    auto pin = s.doc.createPartFromSkeleton(pinSpec);
    ASSERT_TRUE(pin.ok()) << pin.error().message;
    NewPartFromSkeleton loose = boxSpec(s, "Snapshot");
    loose.linked = false;
    auto snapshot = s.doc.createPartFromSkeleton(loose);
    ASSERT_TRUE(snapshot.ok()) << snapshot.error().message;

    EXPECT_NEAR(partVolume(s.doc, box.value().definition), 40.0 * 20.0 * 15.0, 1e-6);
    EXPECT_NEAR(partVolume(s.doc, pin.value().definition), kPi * 9.0 * 10.0, 1e-6);
    EXPECT_NEAR(partVolume(s.doc, snapshot.value().definition), 40.0 * 20.0 * 15.0, 1e-6);
    for (const auto& link : s.doc.externalLinks())
        EXPECT_EQ(link.state, link.definition == snapshot.value().definition ? m::ExternalLinkState::Broken
                                                                              : m::ExternalLinkState::Current);

    setSkeleton(s, {{"W", "60"}, {"D", "25"}, {"H", "18"}, {"R", "4"}});
    auto rebuilt = s.doc.rebuildInContext();
    ASSERT_TRUE(rebuilt.ok()) << rebuilt.error().message;
    EXPECT_NEAR(partVolume(s.doc, box.value().definition), 60.0 * 25.0 * 18.0, 1e-6);
    EXPECT_NEAR(partVolume(s.doc, pin.value().definition), kPi * 16.0 * 10.0, 1e-6);
    // The copy without a link keeps the old geometry.
    EXPECT_NEAR(partVolume(s.doc, snapshot.value().definition), 40.0 * 20.0 * 15.0, 1e-6);
    for (const auto& link : s.doc.externalLinks())
        EXPECT_NE(link.state, m::ExternalLinkState::Stale);
}

TEST(AssemblySkeleton, ComponentsMateToSkeletonElements) {
    Skeleton s = skeletonScene();
    auto box = s.doc.createPartFromSkeleton(boxSpec(s, "Box"));
    ASSERT_TRUE(box.ok()) << box.error().message;
    // A free washer mated to the top plane of the skeleton.
    m::PartDocument washer(m::partRegistry());
    m::FeatureSpec sk;
    sk.type = "Sketch";
    sk.id = "S";
    sk.options = {{"plane", "XY"}};
    m::SketchBuilder sb;
    sb.fixedCircle("0", "0", "5");
    sk.sketch = sb.build();
    ok(washer.addFeature(sk));
    m::FeatureSpec ex;
    ex.type = "Extrude";
    ex.id = "Body";
    ex.links = {{"sketch", "S"}};
    ex.parameters = {{"distance", "2"}};
    ok(washer.addFeature(ex));
    washer.rebuild();
    auto data = partDataFromDocument(static_cast<const m::PartDocument&>(washer));
    ASSERT_TRUE(data.ok());
    const auto wd = s.doc.addPart("Washer", std::move(data).value());
    ASSERT_TRUE(wd.ok());
    const auto w = s.doc.addOccurrence(wd.value(), Transform::fromTranslation(Vec3(5, 5, 40)));
    ASSERT_TRUE(w.ok());
    const std::uint32_t bottom = horizontalFace(s.doc.definition(wd.value()).shape, 0.0, -1.0);
    GeometryRef plane;
    plane.path = {s.id.occurrence};
    plane.element = ElementRef::named(m::ElementKind::Face, "Top:plane");
    auto mate = s.doc.addMate(MateSpec::coincident(faceRef(w.value(), bottom), plane, Alignment::AntiAligned));
    ASSERT_TRUE(mate.ok()) << mate.error().message;
    ASSERT_TRUE(s.doc.solve().ok());
    EXPECT_NEAR(occAt(s.doc, w.value()).placement.position.z(), 15.0, 1e-6);
    setSkeleton(s, {{"H", "22"}});
    ASSERT_TRUE(s.doc.solve().ok());
    EXPECT_NEAR(occAt(s.doc, w.value()).placement.position.z(), 22.0, 1e-6);
}

TEST(AssemblySkeleton, PublishedGeometryIsTheOnlyReferenceAndSurvivesRenameAndRebuild) {
    Skeleton s = skeletonScene();
    auto source = s.doc.createPartFromSkeleton(boxSpec(s, "Base"));
    ASSERT_TRUE(source.ok()) << source.error().message;
    const DefinitionId sourceDef = source.value().definition;
    const OccurrencePath sourcePath{source.value().occurrence};
    const std::uint32_t top = horizontalFace(s.doc.definition(sourceDef).shape, 15.0, 1.0);
    const std::uint32_t bottom = horizontalFace(s.doc.definition(sourceDef).shape, 0.0, -1.0);

    NewPartInContext post;
    post.name = "Post";
    post.face = faceRef(source.value().occurrence, top);
    post.width = 4;
    post.height = 4;
    post.distance = 5;
    auto before = s.doc.createPartInContext(post);
    ASSERT_TRUE(before.ok()) << before.error().message;  // nothing published: any face
    ASSERT_TRUE(s.doc.removeOccurrence(before.value().occurrence).ok());

    auto publication = s.doc.publishElement(sourceDef, "Seat", ElementRef::face(top));
    ASSERT_TRUE(publication.ok()) << publication.error().message;
    auto refused = s.doc.createPartInContext([&] {
        NewPartInContext p = post;
        p.face = faceRef(source.value().occurrence, bottom);
        return p;
    }());
    ASSERT_FALSE(refused.ok());
    EXPECT_NE(refused.error().message.find("only published elements"), std::string::npos) << refused.error().message;
    EXPECT_NE(refused.error().message.find("Seat"), std::string::npos);
    auto post2 = s.doc.createPartInContext(post);
    ASSERT_TRUE(post2.ok()) << post2.error().message;
    const DefinitionId postDef = post2.value().definition;
    EXPECT_EQ(s.doc.definition(postDef).externalLinks[0].publication, publication.value());

    // Renaming the publication keeps the link; rebuilding the source (new height) is followed.
    ASSERT_TRUE(s.doc.renamePublication(sourceDef, publication.value(), "Upper seat").ok());
    setSkeleton(s, {{"H", "24"}});
    ASSERT_TRUE(s.doc.rebuildInContext().ok());
    // The first post was removed: its links have no host any more; the base and the second post are current.
    for (const auto& link : s.doc.externalLinks())
        if (link.definition == postDef || link.definition == sourceDef)
            EXPECT_EQ(link.state, m::ExternalLinkState::Current) << link.message;
    auto part = s.doc.partDocumentOf(postDef);
    ASSERT_TRUE(part.ok());
    const auto refs = part.value().externalReferences();
    ASSERT_EQ(refs.size(), 1u);
    EXPECT_NEAR(bounds(refs[0].saved.shape)[2], 24.0 - 15.0, 1e-5);  // the post stands at z = 15, the seat moved to 24
    EXPECT_EQ(refs[0].saved.publication, publication.value());

    // Removing the publication loses the link; the last geometry stays.
    ASSERT_TRUE(s.doc.removePublication(sourceDef, publication.value()).ok());
    setSkeleton(s, {{"H", "30"}});
    ASSERT_TRUE(s.doc.rebuildInContext().ok());
    bool lost = false;
    for (const auto& link : s.doc.externalLinks())
        if (link.definition == postDef) lost = link.state == m::ExternalLinkState::Lost;
    EXPECT_TRUE(lost);
}

TEST(AssemblySkeleton, CopyGeometryIntoAPartWithAndWithoutALink) {
    Skeleton s = skeletonScene();
    auto box = s.doc.createPartFromSkeleton(boxSpec(s, "Box"));
    ASSERT_TRUE(box.ok());
    auto part = s.doc.partDocumentOf(box.value().definition);
    ASSERT_TRUE(part.ok());
    const OccurrencePath host{box.value().occurrence};
    auto copied = s.doc.copyGeometry(part.value(), host, {s.id.occurrence}, {s.spine, s.top}, true);
    ASSERT_TRUE(copied.ok()) << copied.error().message;
    ASSERT_EQ(copied.value().items.size(), 2u);
    const auto axis = part.value().feature(copied.value().items[0].features[0]);
    ASSERT_TRUE(axis.ok() && axis.value().datum && axis.value().datum->axis);
    EXPECT_NEAR(std::abs(axis.value().datum->axis->Direction().Z()), 1.0, 1e-12);
    const auto plane = part.value().feature(copied.value().items[1].features[0]);
    ASSERT_TRUE(plane.ok() && plane.value().datum && plane.value().datum->plane);
    EXPECT_NEAR(plane.value().datum->plane->Location().Z(), 15.0, 1e-9);
    ASSERT_TRUE(s.doc.commitPartInContext(box.value().definition, part.value()).ok());
    auto again = s.doc.partDocumentOf(box.value().definition);
    ASSERT_TRUE(again.ok()) << again.error().message;
    EXPECT_TRUE(again.value().usesPublishedGeometry());
    const auto text = again.value().toJson();
    ASSERT_TRUE(text.ok());
    EXPECT_GE(json::parse(text.value()).at("version").get<int>(), 30);

    auto missing = s.doc.copyGeometry(again.value(), host, {s.id.occurrence}, {"Pub099"}, true);
    ASSERT_FALSE(missing.ok());
    EXPECT_EQ(again.value().externalReferences().size(), 5u);
}

TEST(AssemblySkeleton, SaveAndLoadKeepsSkeletonAndLinks) {
    Skeleton s = skeletonScene();
    auto box = s.doc.createPartFromSkeleton(boxSpec(s, "Box"));
    ASSERT_TRUE(box.ok());
    const auto text = s.doc.toJson();
    ASSERT_TRUE(text.ok()) << text.error().message;
    EXPECT_GE(json::parse(text.value()).at("version").get<int>(), 22);
    auto loaded = AssemblyDocument::fromJson(text.value(), {});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    Skeleton t;
    t.doc = std::move(loaded.value().document);
    t.id = s.id;
    EXPECT_TRUE(t.doc.definition(s.id.definition).skeleton);
    setSkeleton(t, {{"W", "50"}});
    ASSERT_TRUE(t.doc.rebuildInContext().ok());
    EXPECT_NEAR(partVolume(t.doc, box.value().definition), 50.0 * 20.0 * 15.0, 1e-6);
}

// ---------------------------------------------------------------- layout

namespace {

// A slider-crank: crank r, rod l, a slider on the X axis. Block parts: a 4 mm wide bar with the pins as block
// points and a construction line between them (used by the constraints).
m::SketchBlockDef bar(const std::string& name, double length) {
    m::SketchBlockDef b;
    b.name = name;
    const std::string l = std::to_string(length), a = std::to_string(length + 2);
    b.points = {{"0", "0", false}, {l, "0", false}, {"-2", "-2", false}, {a, "-2", false}, {a, "2", false}, {"-2", "2", false}};
    auto line = [](int s, int e, bool construction) {
        m::SketchGeometryDef g;
        g.type = m::SketchGeometryType::Line;
        g.start = s;
        g.end = e;
        g.construction = construction;
        return g;
    };
    b.geometry = {line(0, 1, true), line(2, 3, false), line(3, 4, false), line(4, 5, false), line(5, 2, false)};
    return b;
}

struct Crank {
    m::SketchData data;
    int driver = -1;
    m::SketchEntityId crank = 0, rod = 0, slider = 0;
};

Crank sliderCrank(double r = 20, double l = 50) {
    Crank c;
    m::SketchBuilder sb;
    const int o = sb.point("0", "0", true), far = sb.point("100", "0", true);
    const auto ground = sb.line(o, far, true);
    const int crankBlock = sb.block(bar("Crank", r)), rodBlock = sb.block(bar("Rod", l)), sliderBlock = sb.block(bar("Slider", 6));
    const int o1 = sb.point("0", "0", true), o2 = sb.point(std::to_string(r), "0"), o3 = sb.point(std::to_string(r + l), "0");
    c.crank = sb.blockInstance(crankBlock, o1, "30");
    c.rod = sb.blockInstance(rodBlock, o2);
    c.slider = sb.blockInstance(sliderBlock, o3);
    auto point = [](m::SketchEntityId inst, int j) { return static_cast<int>(inst) * m::kSketchGroupBase + j; };
    auto lineOf = [](m::SketchEntityId inst) { return static_cast<int>(inst) * m::kSketchGroupBase + 1; };
    sb.constrain(m::SketchConstraintType::Coincident, point(c.crank, 1), point(c.rod, 0));
    sb.constrain(m::SketchConstraintType::Coincident, point(c.rod, 1), point(c.slider, 0));
    sb.constrain(m::SketchConstraintType::PointOnLine, point(c.slider, 0), static_cast<int>(ground));
    sb.constrain(m::SketchConstraintType::Horizontal, point(c.slider, 0), point(c.slider, 1));
    c.driver = sb.constrain(m::SketchConstraintType::Angle, static_cast<int>(ground), lineOf(c.crank), "30") - 1;
    c.data = sb.build();
    return c;
}

double sliderX(double r, double l, double degrees) {
    const double t = degrees * kPi / 180.0;
    return r * std::cos(t) + std::sqrt(l * l - r * r * std::sin(t) * std::sin(t));
}

const LayoutPose& poseOf(const LayoutSolution& s, m::SketchEntityId instance) {
    for (const LayoutPose& p : s.poses)
        if (p.instance == instance) return p;
    static const LayoutPose none;
    ADD_FAILURE() << "no pose";
    return none;
}

}  // namespace

TEST(AssemblyLayout, SliderCrankKinematics) {
    Crank c = sliderCrank();
    c.data.constraints[c.driver].driven = false;
    AssemblyDocument doc{"Layout"};
    auto s = doc.setLayout(c.data);
    ASSERT_TRUE(s.ok()) << s.error().message;
    EXPECT_TRUE(s.value().converged);
    EXPECT_EQ(s.value().dof, 0);
    EXPECT_NEAR(poseOf(s.value(), c.slider).x, sliderX(20, 50, 30), 1e-7);
    auto free = c.data;
    free.constraints[c.driver].driven = true;
    EXPECT_EQ(solveLayoutSketch(free).value().dof, 1);

    for (double angle : {90.0, 135.0, 200.0}) {
        auto driven = doc.driveLayout(c.driver, angle);
        ASSERT_TRUE(driven.ok()) << driven.error().message;
        EXPECT_NEAR(poseOf(driven.value(), c.slider).x, sliderX(20, 50, angle), 1e-7);
        EXPECT_NEAR(poseOf(driven.value(), c.slider).y, 0.0, 1e-7);
    }
    auto sweep = doc.sweepLayout(c.driver, 0, 360, 36);
    ASSERT_TRUE(sweep.ok());
    EXPECT_TRUE(sweep.value().complete);
    ASSERT_EQ(sweep.value().steps.size(), 37u);
    for (const auto& step : sweep.value().steps)
        EXPECT_NEAR(poseOf(step.solution, c.slider).x, sliderX(20, 50, step.value), 1e-7);
}

TEST(AssemblyLayout, LockingMechanismAndErrors) {
    // A rod shorter than the crank locks where r sin(t) = l: t = asin(15/20) = 48.59 degrees.
    Crank c = sliderCrank(20, 15);
    c.data.constraints[c.driver].value = "30";
    auto sweep = sweepLayoutSketch(c.data, c.driver, 0, 90, 90);
    ASSERT_TRUE(sweep.ok()) << sweep.error().message;
    EXPECT_FALSE(sweep.value().complete);
    ASSERT_TRUE(sweep.value().failedAt.has_value());
    EXPECT_NEAR(*sweep.value().failedAt, 49.0, 1.0);
    EXPECT_FALSE(sweepLayoutSketch(c.data, 0, 0, 1, 1).ok());  // coincidence is not a dimension
    auto unsupported = c.data;
    unsupported.constraints.push_back({m::SketchConstraintType::Radius, 1, -1, -1, "3", false});
    auto r = solveLayoutSketch(unsupported);
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::InvalidInput);
    EXPECT_FALSE(solveLayoutSketch(m::SketchData{}).ok());
}

TEST(AssemblyLayout, BlocksBecomePartsThatFollowTheLayout) {
    Crank c = sliderCrank();
    AssemblyDocument doc{"Layout"};
    ASSERT_TRUE(doc.setLayout(c.data).ok());
    auto parts = doc.updateLayoutParts(4.0, {{c.rod, 1}});
    ASSERT_TRUE(parts.ok()) << parts.error().message;
    ASSERT_EQ(parts.value().created.size(), 3u);
    ASSERT_EQ(parts.value().added.size(), 3u);
    ASSERT_TRUE(doc.layout().has_value());
    auto bindingOf = [&](m::SketchEntityId i) {
        for (const LayoutBinding& b : doc.layout()->bindings)
            if (b.instance == i) return b;
        return LayoutBinding{};
    };
    const auto rod = occAt(doc, bindingOf(c.rod).occurrence);
    EXPECT_NEAR(volumeOf(doc.definition(rod.definition).shape), 54.0 * 4.0 * 4.0, 1e-6);
    EXPECT_NEAR(rod.placement.position.z(), 4.0, 1e-9);
    // The mechanism moves the components.
    ASSERT_TRUE(doc.driveLayout(c.driver, 120).ok());
    EXPECT_NEAR(occAt(doc, bindingOf(c.slider).occurrence).placement.position.x(), sliderX(20, 50, 120), 1e-7);
    // A longer rod rebuilds the rod part only.
    auto data = doc.layout()->data;
    data.blocks[1] = bar("Rod", 60);
    ASSERT_TRUE(doc.setLayout(data).ok());
    auto updated = doc.updateLayoutParts();
    ASSERT_TRUE(updated.ok()) << updated.error().message;
    EXPECT_EQ(updated.value().rebuilt.size(), 1u);
    EXPECT_TRUE(updated.value().created.empty());
    EXPECT_NEAR(volumeOf(doc.definition(rod.definition).shape), 64.0 * 4.0 * 4.0, 1e-6);
    EXPECT_NEAR(occAt(doc, bindingOf(c.slider).occurrence).placement.position.x(), sliderX(20, 60, 120), 1e-6);

    const auto text = doc.toJson();
    ASSERT_TRUE(text.ok()) << text.error().message;
    auto loaded = AssemblyDocument::fromJson(text.value(), {});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    ASSERT_TRUE(loaded.value().document.layout().has_value());
    EXPECT_EQ(loaded.value().document.layout()->bindings.size(), 3u);
    auto again = loaded.value().document.updateLayoutParts();
    ASSERT_TRUE(again.ok()) << again.error().message;
    EXPECT_TRUE(again.value().created.empty() && again.value().added.empty() && again.value().moved.empty());
}

// ---------------------------------------------------------------- F3: size of the skeleton, strict publications

namespace {

double surfaceOf(const TopoDS_Shape& s) {
    GProp_GProps p;
    BRepGProp::SurfaceProperties(s, p);
    return p.Mass();
}

// A free washer (a 5 mm disc, 2 mm thick) seated on the plane "Top:plane" of the skeleton, 5 mm off its origin.
OccurrenceId washerOnTop(Skeleton& s) {
    m::PartDocument washer(m::partRegistry());
    m::FeatureSpec sk;
    sk.type = "Sketch";
    sk.id = "S";
    sk.options = {{"plane", "XY"}};
    m::SketchBuilder sb;
    sb.fixedCircle("0", "0", "5");
    sk.sketch = sb.build();
    ok(washer.addFeature(sk));
    m::FeatureSpec ex;
    ex.type = "Extrude";
    ex.id = "Body";
    ex.links = {{"sketch", "S"}};
    ex.parameters = {{"distance", "2"}};
    ok(washer.addFeature(ex));
    washer.rebuild();
    auto data = partDataFromDocument(static_cast<const m::PartDocument&>(washer));
    EXPECT_TRUE(data.ok());
    const auto wd = s.doc.addPart("Washer", std::move(data).value());
    EXPECT_TRUE(wd.ok());
    const auto w = s.doc.addOccurrence(wd.value(), Transform::fromTranslation(Vec3(5, 5, 40)));
    EXPECT_TRUE(w.ok());
    const std::uint32_t bottom = horizontalFace(s.doc.definition(wd.value()).shape, 0.0, -1.0);
    GeometryRef plane;
    plane.path = {s.id.occurrence};
    plane.element = ElementRef::named(m::ElementKind::Face, "Top:plane");
    EXPECT_TRUE(s.doc.addMate(MateSpec::coincident(faceRef(w.value(), bottom), plane, Alignment::AntiAligned)).ok());
    EXPECT_TRUE(s.doc.solve().ok());
    return w.value();
}

Vec3 vertexOf(const AssemblyDocument& doc, DefinitionId def, const std::string& name) {
    const Definition& d = doc.definition(def);
    const auto index = d.elementMap->find(m::ElementKind::Vertex, name);
    EXPECT_TRUE(index.has_value()) << name;
    const auto& p = d.topology->vertices().at(index.value_or(0)).point;
    return Vec3(p[0], p[1], p[2]);
}

}  // namespace

// Reference: the face of a plane is size x size, the edge of an axis is size long; both are symmetric about the
// origin, so a component mated to the plane does not move (the position is solved to 1e-9), names do not change.
TEST(AssemblySkeletonSize, PlanesAndAxesGrowAboutTheOriginAndMatesStay) {
    Skeleton s = skeletonScene();
    const DefinitionId def = s.id.definition;
    EXPECT_FALSE(s.doc.definition(def).skeletonSize.has_value());
    EXPECT_NEAR(surfaceOf(s.doc.definition(def).shape), 100.0 * 100.0, 1e-6);
    const OccurrenceId washer = washerOnTop(s);
    const Vec3 seated = occAt(s.doc, washer).placement.position;
    const Vec3 end = vertexOf(s.doc, def, "Spine:axis:V2");
    const std::uint32_t revision = s.doc.definition(def).revision;

    ASSERT_TRUE(s.doc.setSkeletonSize(def, 500.0).ok());
    const Definition& d = s.doc.definition(def);
    ASSERT_TRUE(d.skeletonSize.has_value());
    EXPECT_DOUBLE_EQ(*d.skeletonSize, 500.0);
    EXPECT_NEAR(surfaceOf(d.shape), 500.0 * 500.0, 1e-6);
    EXPECT_GT(d.revision, revision);
    EXPECT_TRUE(d.elementMap->find(m::ElementKind::Face, "Top:plane").has_value());
    EXPECT_TRUE(d.elementMap->find(m::ElementKind::Edge, "Top:plane:E1").has_value());
    EXPECT_TRUE(d.elementMap->find(m::ElementKind::Edge, "Spine:axis").has_value());
    // The axis edge is 500 long: its end vertices moved from z = +-50 to +-250 (a mate to a vertex would follow).
    EXPECT_NEAR(std::abs(vertexOf(s.doc, def, "Spine:axis:V2").z() - vertexOf(s.doc, def, "Spine:axis:V1").z()), 500.0, 1e-9);
    EXPECT_NEAR(std::abs(end.z()), 50.0, 1e-9);
    EXPECT_NEAR(std::abs(vertexOf(s.doc, def, "Spine:axis:V2").z()), 250.0, 1e-9);
    ASSERT_TRUE(s.doc.solve().ok());
    EXPECT_LE((occAt(s.doc, washer).placement.position - seated).norm(), 1e-9);
    EXPECT_EQ(s.doc.mates().size(), 1u);

    // Not finite and not positive sizes, and a part that is not a skeleton, are refused.
    EXPECT_EQ(s.doc.setSkeletonSize(def, 0.0).error().code, ErrorCode::InvalidInput);
    EXPECT_EQ(s.doc.setSkeletonSize(def, -5.0).error().code, ErrorCode::InvalidInput);
    EXPECT_EQ(s.doc.setSkeletonSize(def, std::nan("")).error().code, ErrorCode::InvalidInput);
    EXPECT_EQ(s.doc.setSkeletonSize(s.doc.definition(s.doc.findOccurrence(washer)->definition).id, 200.0).error().code, ErrorCode::InvalidInput);
    EXPECT_DOUBLE_EQ(*s.doc.definition(def).skeletonSize, 500.0);

    // Editing the skeleton in the context keeps the size: the one place that applies it is replacePartGeometry.
    setSkeleton(s, {{"W", "50"}});
    EXPECT_NEAR(surfaceOf(s.doc.definition(def).shape), 500.0 * 500.0, 1e-6);
    EXPECT_DOUBLE_EQ(*s.doc.definition(def).skeletonSize, 500.0);
}

TEST(AssemblySkeletonSize, PartDocumentTakesTheHalfSize) {
    m::PartDocument doc = skeletonDocument();
    auto small = doc.referenceGeometry(5.0);
    ASSERT_TRUE(small.ok());
    EXPECT_NEAR(surfaceOf(small.value().shape()), 10.0 * 10.0, 1e-9);
    EXPECT_FALSE(doc.referenceGeometry(0.0).ok());
    EXPECT_FALSE(doc.referenceGeometry(-1.0).ok());
    EXPECT_FALSE(doc.referenceGeometry(std::numeric_limits<double>::infinity()).ok());
    EXPECT_NEAR(surfaceOf(doc.referenceGeometry().value().shape()), 100.0 * 100.0, 1e-9);
}

// Reference: three bars, the box of them is x -50..100, y 0..60, z 0..30; the corner farthest from the origin of the
// skeleton is (100, 60, 30), at sqrt(14500) = 120.416; twice that with 20 % is 289.0, rounded up to 290 mm. The size is
// not smaller than the diagonal of the box, sqrt(150^2 + 60^2 + 30^2) = 164.3.
TEST(AssemblySkeletonSize, FitsTheBoxOfTheParts) {
    Skeleton s = skeletonScene();
    const DefinitionId def = s.id.definition;
    EXPECT_EQ(s.doc.fitSkeletonSize(def).error().code, ErrorCode::InvalidInput);  // nothing to fit to
    const DefinitionId a = s.doc.addPart("A", {box(0, 0, 0, 100, 10, 10), nullptr}).value();
    const DefinitionId b = s.doc.addPart("B", {box(0, 0, 0, 10, 60, 10), nullptr}).value();
    const DefinitionId c = s.doc.addPart("C", {box(-50, 0, 0, 10, 10, 10), nullptr}).value();
    ASSERT_TRUE(s.doc.addOccurrence(a, Transform::identity()).ok());
    ASSERT_TRUE(s.doc.addOccurrence(b, Transform::fromTranslation(Vec3(0, 0, 20))).ok());
    const auto cOcc = s.doc.addOccurrence(c, Transform::identity());
    ASSERT_TRUE(cOcc.ok());
    auto fitted = s.doc.fitSkeletonSize(def);
    ASSERT_TRUE(fitted.ok()) << fitted.error().message;
    EXPECT_DOUBLE_EQ(fitted.value(), 290.0);
    EXPECT_GE(fitted.value(), std::sqrt(150.0 * 150.0 + 60.0 * 60.0 + 30.0 * 30.0));
    EXPECT_NEAR(surfaceOf(s.doc.definition(def).shape), 290.0 * 290.0, 1e-6);
    // A suppressed part is not counted.
    ASSERT_TRUE(s.doc.setOccurrenceSuppressed(cOcc.value(), true).ok());
    ASSERT_TRUE(s.doc.setOccurrenceSuppressed(s.doc.topLevel()[2].id, true).ok());  // B: the farthest corner is then (100, 10, 10)
    auto smaller = s.doc.fitSkeletonSize(def, 0.0);
    ASSERT_TRUE(smaller.ok()) << smaller.error().message;
    EXPECT_DOUBLE_EQ(smaller.value(), 210.0);  // 2 * sqrt(10000 + 100 + 100) = 201.99 -> 210
    EXPECT_EQ(s.doc.fitSkeletonSize(def, -0.1).error().code, ErrorCode::InvalidInput);
}

// A skeleton saved and loaded does not become Changed, with and without a source file; the size travels in the file.
TEST(AssemblySkeletonSize, SurvivesSaveLoadAndReload) {
    namespace fs = std::filesystem;
    const fs::path dir = fs::path(::testing::TempDir()) / "f3_skeleton_size";
    fs::create_directories(dir);
    {
        std::ofstream out(dir / "frame.json", std::ios::binary);
        out << skeletonDocument().toJson().value();
    }
    const LoadOptions options = fileLoadOptions(m::partRegistry(), dir.string());
    // A skeleton without a source (embedded geometry).
    Skeleton loose;
    const DefinitionId looseDef = loose.doc.addSkeleton("Loose", skeletonDocument()).value().definition;
    ASSERT_TRUE(loose.doc.setSkeletonSize(looseDef, 160.0).ok());
    AssemblyDocument& doc = loose.doc;
    const std::string embedded = doc.toJson().value();
    EXPECT_EQ(json::parse(embedded).at("version").get<int>(), AssemblyDocument::kFormatVersion);
    auto reloaded = AssemblyDocument::fromJson(embedded, options);
    ASSERT_TRUE(reloaded.ok()) << reloaded.error().message;
    for (const SourceDiagnostic& d : reloaded.value().report.sources) EXPECT_NE(d.status, SourceStatus::Changed) << d.message;
    ASSERT_TRUE(reloaded.value().document.definition(looseDef).skeletonSize.has_value());
    EXPECT_NEAR(surfaceOf(reloaded.value().document.definition(looseDef).shape), 160.0 * 160.0, 1e-6);

    // With a source: the size is applied to the shape the file gives before the fingerprint is compared.
    AssemblyDocument fromFile;
    const DefinitionId def = fromFile.addPartFromSource("Frame", "frame.json", options.parts).value();
    ASSERT_TRUE(fromFile.addOccurrence(def, Transform::identity(), "Frame").ok());
    ASSERT_TRUE(fromFile.setSkeletonSize(def, 400.0).ok());
    const std::string text = fromFile.toJson().value();
    const json parsed = json::parse(text);
    bool written = false;
    for (const auto& d : parsed.at("definitions"))
        if (d.contains("skeletonSize")) {
            written = true;
            EXPECT_DOUBLE_EQ(d.at("skeletonSize").get<double>(), 400.0);
        }
    EXPECT_TRUE(written);
    auto again = AssemblyDocument::fromJson(text, options);
    ASSERT_TRUE(again.ok()) << again.error().message;
    ASSERT_FALSE(again.value().report.sources.empty());
    for (const SourceDiagnostic& d : again.value().report.sources) EXPECT_EQ(d.status, SourceStatus::Loaded) << d.message;
    EXPECT_NEAR(surfaceOf(again.value().document.definition(def).shape), 400.0 * 400.0, 1e-6);
    // reloadPart renews the geometry from the file and keeps the size.
    ASSERT_TRUE(again.value().document.reloadPart(def, options.parts).ok());
    EXPECT_NEAR(surfaceOf(again.value().document.definition(def).shape), 400.0 * 400.0, 1e-6);

    // A file written before v38 (no key) gets 100; the key in a file of v37 is refused; a value that is not a
    // positive number is refused.
    AssemblyDocument plain;
    const DefinitionId plainDef = plain.addPartFromSource("Frame", "frame.json", options.parts).value();
    ASSERT_TRUE(plain.addOccurrence(plainDef, Transform::identity(), "Frame").ok());
    json old = json::parse(plain.toJson().value());
    for (const auto& d : old.at("definitions")) EXPECT_FALSE(d.contains("skeletonSize"));
    old["version"] = 37;
    auto v37 = AssemblyDocument::fromJson(old.dump(), options);
    ASSERT_TRUE(v37.ok()) << v37.error().message;
    EXPECT_NEAR(surfaceOf(v37.value().document.definition(plainDef).shape), 100.0 * 100.0, 1e-6);
    for (const SourceDiagnostic& d : v37.value().report.sources) EXPECT_NE(d.status, SourceStatus::Changed) << d.message;
    json bad = parsed;
    bad["version"] = 37;
    EXPECT_FALSE(AssemblyDocument::fromJson(bad.dump(), options).ok());
    for (const double v : {0.0, -3.0}) {
        bad = parsed;
        for (auto& d : bad["definitions"])
            if (d.contains("skeletonSize")) d["skeletonSize"] = v;
        EXPECT_FALSE(AssemblyDocument::fromJson(bad.dump(), options).ok()) << v;
    }
    bad = parsed;
    bad["version"] = AssemblyDocument::kFormatVersion + 1;
    EXPECT_FALSE(AssemblyDocument::fromJson(bad.dump(), options).ok());
    EXPECT_GE(AssemblyDocument::kFormatVersion, 38);
}

namespace {

// The source "Base" (a box built from the skeleton) with a post made on its top face before anything is published:
// a direct link. Other: a second source with no publications and a post on it.
struct LinkScene {
    Skeleton s = skeletonScene();
    DefinitionId base = 0, post = 0, other = 0, otherPost = 0;
    OccurrenceId baseOcc = 0, otherOcc = 0;
    std::string seat;
};

LinkScene linkScene() {
    LinkScene l;
    auto source = l.s.doc.createPartFromSkeleton(boxSpec(l.s, "Base"));
    EXPECT_TRUE(source.ok());
    l.base = source.value().definition;
    l.baseOcc = source.value().occurrence;
    const std::uint32_t top = horizontalFace(l.s.doc.definition(l.base).shape, 15.0, 1.0);
    NewPartInContext post;
    post.name = "Post";
    post.face = faceRef(l.baseOcc, top);
    post.width = 4;
    post.height = 4;
    post.distance = 5;
    auto made = l.s.doc.createPartInContext(post);
    EXPECT_TRUE(made.ok()) << (made.ok() ? "" : made.error().message);
    l.post = made.value().definition;
    auto other = l.s.doc.createPartFromSkeleton(boxSpec(l.s, "Other"));
    EXPECT_TRUE(other.ok());
    l.other = other.value().definition;
    l.otherOcc = other.value().occurrence;
    NewPartInContext second = post;
    second.name = "Pad";
    second.face = faceRef(l.otherOcc, horizontalFace(l.s.doc.definition(l.other).shape, 15.0, 1.0));
    auto pad = l.s.doc.createPartInContext(second);
    EXPECT_TRUE(pad.ok()) << (pad.ok() ? "" : pad.error().message);
    l.otherPost = pad.value().definition;
    return l;
}

}  // namespace

// Reference: the source publishes the face its post stands on after the post was made: 1 violation "direct" with the
// publication that covers the face; after the rebind there are none, the volume of the post is the same (4 x 4 x 5)
// and the part uses published geometry. The other source publishes nothing: 1 violation "noPublications".
TEST(AssemblyStrictPublications, DirectLinksAreFoundAndRebound) {
    LinkScene l = linkScene();
    // Nothing is published yet: both links are direct links to sources that publish nothing.
    auto before = l.s.doc.publicationViolations();
    ASSERT_EQ(before.size(), 2u);
    for (const PublicationViolation& v : before) EXPECT_EQ(v.category, "noPublications");

    const std::uint32_t top = horizontalFace(l.s.doc.definition(l.base).shape, 15.0, 1.0);
    auto seat = l.s.doc.publishElement(l.base, "Seat", ElementRef::face(top));
    ASSERT_TRUE(seat.ok()) << seat.error().message;
    const auto violations = l.s.doc.publicationViolations();
    ASSERT_EQ(violations.size(), 2u);
    const PublicationViolation* direct = nullptr;
    const PublicationViolation* none = nullptr;
    for (const PublicationViolation& v : violations) (v.category == "direct" ? direct : none) = &v;
    ASSERT_NE(direct, nullptr);
    ASSERT_NE(none, nullptr);
    EXPECT_EQ(direct->definition, l.post);
    EXPECT_EQ(direct->suggested, seat.value());
    EXPECT_EQ(direct->suggestedName, "Seat");
    EXPECT_EQ(direct->sourceName, "Base");
    EXPECT_EQ(none->definition, l.otherPost);
    EXPECT_TRUE(none->suggested.empty());

    const double volume = partVolume(l.s.doc, l.post);
    EXPECT_NEAR(volume, 4.0 * 4.0 * 5.0, 1e-9);
    // Nothing to rebind to: the other source publishes nothing.
    EXPECT_EQ(l.s.doc.rebindLink(l.otherPost, none->reference).error().code, ErrorCode::InvalidInput);
    // A publication of another element is refused.
    const std::uint32_t bottom = horizontalFace(l.s.doc.definition(l.base).shape, 0.0, -1.0);
    auto floor = l.s.doc.publishElement(l.base, "Floor", ElementRef::face(bottom));
    ASSERT_TRUE(floor.ok());
    auto wrong = l.s.doc.rebindLink(l.post, direct->reference, floor.value());
    ASSERT_FALSE(wrong.ok());
    EXPECT_NE(wrong.error().message.find("another element"), std::string::npos) << wrong.error().message;
    EXPECT_EQ(l.s.doc.rebindLink(l.post, "ExtRef099").error().code, ErrorCode::InvalidInput);
    EXPECT_EQ(l.s.doc.rebindLink(l.post, direct->reference, "NoSuchPublication").error().code, ErrorCode::InvalidInput);
    EXPECT_EQ(l.s.doc.publicationViolations().size(), 2u);

    const std::uint32_t revision = l.s.doc.definition(l.post).revision;
    ASSERT_TRUE(l.s.doc.rebindLink(l.post, direct->reference).ok());
    EXPECT_EQ(l.s.doc.publicationViolations().size(), 1u);
    EXPECT_EQ(l.s.doc.definition(l.post).externalLinks[0].publication, seat.value());
    EXPECT_EQ(l.s.doc.definition(l.post).revision, revision);
    EXPECT_NEAR(partVolume(l.s.doc, l.post), volume, 1e-9);
    auto part = l.s.doc.partDocumentOf(l.post);
    ASSERT_TRUE(part.ok());
    EXPECT_TRUE(part.value().usesPublishedGeometry());
    // The link still follows the source after the rebind.
    setSkeleton(l.s, {{"H", "24"}});
    ASSERT_TRUE(l.s.doc.rebuildInContext().ok());
    for (const auto& link : l.s.doc.externalLinks())
        if (link.definition == l.post) EXPECT_EQ(link.state, m::ExternalLinkState::Current) << link.message;
    // The second rebind of a linked reference changes nothing.
    EXPECT_TRUE(l.s.doc.rebindLink(l.post, direct->reference).ok());

    // A link whose source is gone is not a violation.
    ASSERT_TRUE(l.s.doc.removeOccurrence(l.otherOcc).ok());
    EXPECT_TRUE(l.s.doc.publicationViolations().empty());
}

TEST(AssemblyStrictPublications, StrictModeRefusesNewLinksToSourcesThatPublishNothing) {
    LinkScene l = linkScene();
    const std::uint32_t top = horizontalFace(l.s.doc.definition(l.base).shape, 15.0, 1.0);
    ASSERT_TRUE(l.s.doc.publishElement(l.base, "Seat", ElementRef::face(top)).ok());
    NewPartInContext spec;
    spec.name = "Cap";
    spec.width = 3;
    spec.height = 3;
    spec.distance = 2;
    spec.face = faceRef(l.otherOcc, horizontalFace(l.s.doc.definition(l.other).shape, 15.0, 1.0));
    EXPECT_FALSE(l.s.doc.strictPublications());
    EXPECT_TRUE(l.s.doc.publicationViolations().size() == 2u);
    l.s.doc.setStrictPublications(true);
    auto refused = l.s.doc.createPartInContext(spec);
    ASSERT_FALSE(refused.ok());
    EXPECT_NE(refused.error().message.find("Other"), std::string::npos) << refused.error().message;
    EXPECT_NE(refused.error().message.find("strict publications"), std::string::npos);
    // The failed attempt left the document as it was; the existing links stay and are reported.
    EXPECT_EQ(l.s.doc.publicationViolations().size(), 2u);
    // A published element of a source that publishes is allowed.
    spec.face = faceRef(l.baseOcc, top);
    EXPECT_TRUE(l.s.doc.createPartInContext(spec).ok());

    // The flag is saved and read; a file of v37 with the key is refused.
    const std::string text = l.s.doc.toJson().value();
    const json parsed = json::parse(text);
    EXPECT_TRUE(parsed.at("strictPublications").get<bool>());
    auto loaded = AssemblyDocument::fromJson(text, {});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    EXPECT_TRUE(loaded.value().document.strictPublications());
    json old = parsed;
    old["version"] = 37;
    EXPECT_FALSE(AssemblyDocument::fromJson(old.dump(), {}).ok());
    old.erase("strictPublications");
    EXPECT_TRUE(AssemblyDocument::fromJson(old.dump(), {}).ok());
    l.s.doc.setStrictPublications(false);
    EXPECT_EQ(json::parse(l.s.doc.toJson().value()).count("strictPublications"), 0u);
}

// ---------------------------------------------------------------- F3: step 0, the part solver on a mechanism

// What the sketch solver of the part document (the one the sketch editor uses) makes of the slider-crank. The
// layout kinematics is a separate solver (layout.cpp); the editor only has to draw and store the data.
TEST(AssemblyLayout, PartSketchSolverOnTheSliderCrank) {
    Crank c = sliderCrank();
    c.data.constraints[c.driver].driven = true;
    m::PartDocument doc(m::partRegistry());
    m::FeatureSpec sk;
    sk.type = "Sketch";
    sk.id = "Layout";
    sk.options = {{"plane", "XY"}};
    sk.sketch = c.data;
    ASSERT_TRUE(doc.addFeature(sk).ok());
    doc.rebuild();
    auto info = doc.feature("Layout");
    ASSERT_TRUE(info.ok());
    const m::FeatureInfo& f = info.value();
    // The part solver does not turn block instances: the joints that need a turn are reported as conflicting (the
    // node is not Ok), but the sketch is accepted and nothing stops the editor. The kinematics of the layout holds.
    EXPECT_NE(f.state, m::FeatureState::Ok);
    ASSERT_EQ(f.messages.size(), 1u);
    EXPECT_NE(f.messages[0].find("conflict"), std::string::npos) << f.messages[0];
    auto kinematics = solveLayoutSketch(c.data);
    ASSERT_TRUE(kinematics.ok());
    EXPECT_TRUE(kinematics.value().converged);
    EXPECT_EQ(kinematics.value().dof, 1);
    EXPECT_NEAR(poseOf(kinematics.value(), c.slider).x, sliderX(20, 50, std::remainder(poseOf(kinematics.value(), c.crank).angle, 360.0)), 1e-7);
}

// ---------------------------------------------------------------- F3: drag of the layout, parts of one block

// Reference (crank r = 20, rod l = 60): the pin of the crank at (0, 20), the crank turned by 90 degrees, puts the slider
// at x = sqrt(3600 - 400) = 56.5685, y = 0. A target out of the circle of the pin, (100, 0), ends at the nearest point
// of the circle, (20, 0), and the slider at 20 + 60 = 80.
TEST(AssemblyLayout, DragMovesTheMechanismAndTheComponentsFollow) {
    Crank c = sliderCrank(20, 60);
    c.data.constraints[c.driver].driven = true;  // the angle of the crank is free: one degree of freedom
    AssemblyDocument doc{"Layout"};
    ASSERT_TRUE(doc.setLayout(c.data).ok());
    auto parts = doc.updateLayoutParts(4.0);
    ASSERT_TRUE(parts.ok()) << parts.error().message;
    const std::string before = doc.toJson().value();

    const Eigen::Vector2d pin(20, 0);
    auto preview = doc.previewLayoutDrag(c.crank, pin, Eigen::Vector2d(0, 20));
    ASSERT_TRUE(preview.ok()) << preview.error().message;
    EXPECT_TRUE(preview.value().converged);
    EXPECT_EQ(preview.value().dof, 1);
    EXPECT_NEAR(poseOf(preview.value(), c.slider).x, std::sqrt(3600.0 - 400.0), 1e-6);
    EXPECT_NEAR(poseOf(preview.value(), c.slider).y, 0.0, 1e-6);
    EXPECT_NEAR(std::remainder(poseOf(preview.value(), c.crank).angle - 90.0, 360.0), 0.0, 1e-6);
    EXPECT_EQ(doc.toJson().value(), before) << "the preview must not change the document";

    auto far = doc.previewLayoutDrag(c.crank, pin, Eigen::Vector2d(100, 0));
    ASSERT_TRUE(far.ok()) << far.error().message;
    {
        const LayoutPose& crank = poseOf(far.value(), c.crank);
        const double a = crank.angle * kPi / 180.0;
        EXPECT_NEAR(crank.x + 20.0 * std::cos(a), 20.0, 1e-6);
        EXPECT_NEAR(crank.y + 20.0 * std::sin(a), 0.0, 1e-6);
        EXPECT_NEAR(poseOf(far.value(), c.slider).x, 80.0, 1e-6);
    }
    // The hard constraints hold: the rod is joined to the crank and the slider stays on the ground line.
    EXPECT_LE(far.value().residual, 1e-9);

    // The drag from the stored state does not jump to the other branch: from 30 degrees to 150 degrees through 90.
    auto committed = doc.commitLayoutDrag(c.crank, pin, Eigen::Vector2d(0, 20));
    ASSERT_TRUE(committed.ok()) << committed.error().message;
    EXPECT_NE(doc.toJson().value(), before);
    const LayoutPose slider = poseOf(doc.solveLayout().value(), c.slider);
    EXPECT_NEAR(slider.x, std::sqrt(3600.0 - 400.0), 1e-6);
    ASSERT_TRUE(doc.layout().has_value());
    for (const LayoutBinding& b : doc.layout()->bindings)
        if (b.instance == c.slider) {
            const Occurrence& o = occAt(doc, b.occurrence);
            EXPECT_NEAR(o.placement.position.x(), std::sqrt(3600.0 - 400.0), 1e-6);
            EXPECT_NEAR(o.placement.position.y(), 0.0, 1e-6);
        }
    // Dragging on from 90 degrees to 150 degrees: the slider at 20 cos(150) + sqrt(3600 - 400 sin^2(150)) .
    auto onward = doc.commitLayoutDrag(c.crank, pin, Eigen::Vector2d(20 * std::cos(150 * kPi / 180), 20 * std::sin(150 * kPi / 180)));
    ASSERT_TRUE(onward.ok()) << onward.error().message;
    EXPECT_NEAR(poseOf(onward.value(), c.slider).x, sliderX(20, 60, 150), 1e-6);

    // Errors: no instance, not finite, no freedom (the angle is a driving dimension).
    EXPECT_EQ(doc.previewLayoutDrag(99, pin, Eigen::Vector2d(0, 20)).error().code, ErrorCode::InvalidInput);
    EXPECT_EQ(doc.previewLayoutDrag(c.crank, pin, Eigen::Vector2d(std::nan(""), 0)).error().code, ErrorCode::InvalidInput);
    Crank locked = sliderCrank(20, 60);
    locked.data.constraints[locked.driver].driven = false;
    AssemblyDocument fixed{"Locked"};
    ASSERT_TRUE(fixed.setLayout(locked.data).ok());
    auto none = fixed.previewLayoutDrag(locked.crank, pin, Eigen::Vector2d(0, 20));
    ASSERT_FALSE(none.ok());
    EXPECT_EQ(none.error().code, ErrorCode::OperationFailed);
    EXPECT_NE(none.error().message.find("no freedom"), std::string::npos);
    AssemblyDocument empty{"Empty"};
    EXPECT_FALSE(empty.previewLayoutDrag(1, pin, pin).ok());
}

TEST(AssemblyLayout, PartsOfOneBlockLeaveTheOthersAlone) {
    Crank c = sliderCrank(20, 60);
    c.data.constraints[c.driver].driven = true;
    AssemblyDocument doc{"Layout"};
    ASSERT_TRUE(doc.setLayout(c.data).ok());
    auto first = doc.updateLayoutParts(std::nullopt, {}, "Crank");
    ASSERT_TRUE(first.ok()) << first.error().message;
    EXPECT_EQ(first.value().created.size(), 1u);
    EXPECT_EQ(first.value().added.size(), 1u);
    ASSERT_EQ(doc.layout()->bindings.size(), 1u);
    EXPECT_EQ(doc.layout()->bindings[0].instance, c.crank);
    EXPECT_EQ(doc.topLevel().size(), 1u);
    auto rod = doc.updateLayoutParts(std::nullopt, {{c.rod, 1}}, "Rod");
    ASSERT_TRUE(rod.ok()) << rod.error().message;
    ASSERT_EQ(doc.layout()->bindings.size(), 2u) << "the binding of the crank must stay";
    EXPECT_EQ(doc.topLevel().size(), 2u);
    OccurrenceId rodOcc = 0, crankOcc = 0;
    for (const LayoutBinding& b : doc.layout()->bindings) (b.instance == c.rod ? rodOcc : crankOcc) = b.occurrence;
    EXPECT_NEAR(occAt(doc, rodOcc).placement.position.z(), 1 * 5.0, 1e-12);  // the stored thickness
    // A level of the crank changes its component only.
    const Transform rodBefore = occAt(doc, rodOcc).placement;
    auto crank = doc.updateLayoutParts(std::nullopt, {{c.crank, 2}}, "Crank");
    ASSERT_TRUE(crank.ok()) << crank.error().message;
    EXPECT_NEAR(occAt(doc, crankOcc).placement.position.z(), 2 * 5.0, 1e-12);
    EXPECT_TRUE(occAt(doc, rodOcc).placement == rodBefore);
    EXPECT_EQ(doc.layout()->bindings.size(), 2u);
    // All blocks: the slider is added, nothing is duplicated, the levels stay.
    auto all = doc.updateLayoutParts();
    ASSERT_TRUE(all.ok()) << all.error().message;
    EXPECT_EQ(all.value().added.size(), 1u);
    EXPECT_EQ(doc.layout()->bindings.size(), 3u);
    EXPECT_EQ(doc.topLevel().size(), 3u);
    EXPECT_NEAR(occAt(doc, crankOcc).placement.position.z(), 10.0, 1e-12);
    // Errors: a block that does not exist; the thickness is common.
    EXPECT_EQ(doc.updateLayoutParts(std::nullopt, {}, "Nothing").error().code, ErrorCode::InvalidInput);
    EXPECT_EQ(doc.updateLayoutParts(7.0, {}, "Rod").error().code, ErrorCode::InvalidInput);
    EXPECT_EQ(doc.topLevel().size(), 3u);
}

// A component of the layout moved into a subassembly (F2) is not driven any more: its binding gets the path, the others
// follow the drag, the world placement of the moved one does not change; moved back it is driven again.
TEST(AssemblyLayout, ComponentMovedIntoASubassemblyIsNotDriven) {
    Crank c = sliderCrank(20, 60);
    c.data.constraints[c.driver].driven = true;
    AssemblyDocument doc{"Layout"};
    ASSERT_TRUE(doc.setLayout(c.data).ok());
    ASSERT_TRUE(doc.updateLayoutParts(4.0).ok());
    OccurrenceId crankOcc = 0, sliderOcc = 0;
    for (const LayoutBinding& b : doc.layout()->bindings) {
        if (b.instance == c.crank) crankOcc = b.occurrence;
        if (b.instance == c.slider) sliderOcc = b.occurrence;
    }
    const DefinitionId group = doc.addSubassembly("Group").value();
    const OccurrenceId groupOcc = doc.addOccurrence(group, Transform::identity(), "Group").value();
    // A fixed component stays at the top level (a rule of F2), so the crank is released first.
    ASSERT_TRUE(doc.setFixed(crankOcc, false).ok());
    const Transform world = occAt(doc, crankOcc).placement;
    auto moved = doc.moveOccurrenceTo({crankOcc}, {groupOcc});
    ASSERT_TRUE(moved.ok()) << moved.error().message;
    const LayoutBinding* crankBinding = nullptr;
    for (const LayoutBinding& b : doc.layout()->bindings)
        if (b.instance == c.crank) crankBinding = &b;
    ASSERT_NE(crankBinding, nullptr);
    EXPECT_EQ(crankBinding->path, (OccurrencePath{groupOcc, crankOcc}));

    // The drag moves the slider and leaves the crank component in the subassembly where it was.
    auto dragged = doc.commitLayoutDrag(c.crank, Eigen::Vector2d(20, 0), Eigen::Vector2d(0, 20));
    ASSERT_TRUE(dragged.ok()) << dragged.error().message;
    EXPECT_NEAR(occAt(doc, sliderOcc).placement.position.x(), std::sqrt(3600.0 - 400.0), 1e-6);
    const auto crankWorld = doc.occurrenceWorld({groupOcc, crankOcc});
    ASSERT_TRUE(crankWorld.has_value());
    EXPECT_LE((crankWorld->position - world.position).norm(), 1e-9);
    EXPECT_LE(crankWorld->rotation.angularDistance(world.rotation), 1e-9);
    // Updating the parts keeps the binding and does not add a second component for the crank.
    const std::size_t top = doc.topLevel().size();
    ASSERT_TRUE(doc.updateLayoutParts().ok());
    EXPECT_EQ(doc.topLevel().size(), top);
    EXPECT_EQ(doc.layout()->bindings.size(), 3u);

    // The path is saved and read; a file of v37 may not have it.
    const std::string text = doc.toJson().value();
    auto loaded = AssemblyDocument::fromJson(text, {});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    bool found = false;
    for (const LayoutBinding& b : loaded.value().document.layout()->bindings)
        if (b.instance == c.crank) found = b.path == (OccurrencePath{groupOcc, crankOcc});
    EXPECT_TRUE(found);
    json old = json::parse(text);
    old["version"] = 37;
    EXPECT_FALSE(AssemblyDocument::fromJson(old.dump(), {}).ok());

    // Moved back to the top level, the component follows the layout again.
    auto back = doc.moveOccurrenceTo({groupOcc, crankOcc}, {});
    ASSERT_TRUE(back.ok()) << back.error().message;
    for (const LayoutBinding& b : doc.layout()->bindings)
        if (b.instance == c.crank) EXPECT_TRUE(b.path.empty());
    ASSERT_TRUE(doc.commitLayoutDrag(c.crank, Eigen::Vector2d(20, 0), Eigen::Vector2d(20, 0)).ok());
    EXPECT_NEAR(occAt(doc, crankOcc).placement.position.x(), poseOf(doc.solveLayout().value(), c.crank).x, 1e-9);
}
