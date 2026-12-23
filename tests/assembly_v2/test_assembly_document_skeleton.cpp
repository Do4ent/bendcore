// Skeleton, published geometry, copy of geometry and layout sketch (B2, docs/assembly/SKELETON.md). References
// are analytic: the parts built from a skeleton W x D x H have the volumes W*D*H (the box) and pi*R^2*L (the pin);
// the slider of a slider-crank stands at r cos(t) + sqrt(l^2 - r^2 sin^2(t)).

#include "assembly_document_helpers.hpp"

#include <bendcore/assembly_v2/bom.hpp>
#include <bendcore/modeling/part_features.hpp>
#include <bendcore/modeling/part_sketch.hpp>

#include <nlohmann/json.hpp>

#include <cmath>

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
    EXPECT_EQ(json::parse(text.value()).at("version").get<int>(), 30);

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
