// C4: exploded views of level 2 (rotation steps, radial explode, nested occurrences, explode by mates,
// explode lines, animation), display states, configuration columns of level 2 (fixation, position,
// colour, pattern counts; CSV and XLSX) and the poses of nested flexible components stored in
// executions of embedded subassemblies. References are analytic formulas of the geometry.

#include "assembly_document_helpers.hpp"

#include <bendcore/assembly_v2/history.hpp>

#include <map>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;
using bendcore::kernel::ErrorCode;

namespace {

constexpr double kDeg = kPi / 180.0;

Vec3 centerOf(const std::vector<PlacedOccurrence>& placed, const OccurrencePath& path) {
    for (const PlacedOccurrence& p : placed)
        if (p.path == path) {
            const auto b = bounds(p.shape);
            return Vec3((b[0] + b[3]) / 2, (b[1] + b[4]) / 2, (b[2] + b[5]) / 2);
        }
    ADD_FAILURE() << "no placed part";
    return Vec3::Zero();
}

Vec3 rotZ(double angle, const Vec3& v) { return Eigen::AngleAxisd(angle, Vec3::UnitZ()) * v; }

// Plate 100 x 100 x 10 (centre 50, 50, 5) and a block 20 x 20 x 20 at (40, 40, 10): centre (50, 50, 20).
struct Block {
    AssemblyDocument doc{"Explode"};
    DefinitionId plateDef = 0, blockDef = 0;
    OccurrenceId plate = 0, block = 0;

    Block() {
        plateDef = doc.addPart("Plate", {box(0, 0, 0, 100, 100, 10), nullptr}).value();
        blockDef = doc.addPart("Block", {box(0, 0, 0, 20, 20, 20), nullptr}).value();
        plate = doc.addOccurrence(plateDef, Transform::identity(), "Plate").value();
        EXPECT_TRUE(doc.setFixed(plate, true).ok());
        block = doc.addOccurrence(blockDef, Transform::fromTranslation(Vec3(40, 40, 10)), "Block").value();
    }
};

}  // namespace

// Rotation about a line with the travel along it (a screw): the placement at progress 0, 0.5 and 1.
TEST(AssemblyExplode, RotateStepMatchesTheAnalyticMotion) {
    Block m;
    ExplodedView view;
    view.name = "Screw";
    ExplodeStep step;
    step.occurrences = {m.block};
    step.kind = ExplodeKind::Rotate;
    step.pivot = Vec3(0, 0, 0);
    step.axis = Vec3(0, 0, 3);  // normalised
    step.angle = 90 * kDeg;
    step.distance = 20.0;
    view.steps.push_back(step);
    ASSERT_TRUE(m.doc.checkExplodedView(view).ok());
    for (double progress : {0.0, 0.5, 1.0}) {
        const double f = progress;
        auto top = explodedPlacements(m.doc, view, progress);
        ASSERT_TRUE(top.ok());
        const Transform& t = top.value().at(m.block);
        expectVecNear(t.position, rotZ(90 * kDeg * f, Vec3(40, 40, 10)) + Vec3(0, 0, 20 * f), 1e-12);
        EXPECT_NEAR(t.rotation.angularDistance(Quat(Eigen::AngleAxisd(90 * kDeg * f, Vec3::UnitZ()))), 0.0, 1e-12);
        expectVecNear(top.value().at(m.plate).position, Vec3::Zero(), 0);
        // The shape in the world: the centre of the rotated box.
        auto placed = m.doc.placedParts(&top.value());
        ASSERT_TRUE(placed.ok());
        expectVecNear(centerOf(placed.value(), {m.block}), rotZ(90 * kDeg * f, Vec3(50, 50, 20)) + Vec3(0, 0, 20 * f), 1e-6);
    }
    EXPECT_EQ(m.doc.setExplodedView(0, view).error().code, ErrorCode::InvalidInput);  // no such view yet
    m.doc.addExplodedView(view);
    ExplodedView bad = view;
    bad.steps[0].axis = Vec3::Zero();
    EXPECT_EQ(m.doc.setExplodedView(0, bad).error().code, ErrorCode::InvalidInput);
    bad = view;
    bad.steps[0].angle = std::nan("");
    EXPECT_FALSE(explodedPlacements(m.doc, bad, 1).ok());
    bad = view;
    bad.animation.duration = 0.0;
    EXPECT_EQ(m.doc.checkExplodedView(bad).error().code, ErrorCode::InvalidInput);
}

// Radial explode from an axis: every occurrence goes along its perpendicular to the axis.
TEST(AssemblyExplode, RadialStepMovesEachOccurrenceAwayFromTheAxis) {
    AssemblyDocument doc("Radial");
    const DefinitionId cube = doc.addPart("Cube", {box(0, 0, 0, 10, 10, 10), nullptr}).value();
    // Centres of the cubes: (35, 0, 5)*, (0, 45, 5), (-25, -25, 40): the axis is Z through (5, 0, 0).
    const OccurrenceId a = doc.addOccurrence(cube, Transform::fromTranslation(Vec3(30, -5, 0))).value();
    const OccurrenceId b = doc.addOccurrence(cube, Transform::fromTranslation(Vec3(-5, 40, 0))).value();
    const OccurrenceId c = doc.addOccurrence(cube, Transform::fromTranslation(Vec3(-30, -30, 35))).value();
    const OccurrenceId onAxis = doc.addOccurrence(cube, Transform::fromTranslation(Vec3(0, -5, 0))).value();
    ExplodedView view;
    ExplodeStep step;
    step.kind = ExplodeKind::Radial;
    step.pivot = Vec3(5, 0, 0);
    step.axis = Vec3::UnitZ();
    step.distance = 30.0;
    step.occurrences = {a, b, c};
    view.steps.push_back(step);
    const std::map<OccurrenceId, Vec3> centre = {{a, Vec3(35, 0, 5)}, {b, Vec3(0, 45, 5)}, {c, Vec3(-25, -25, 40)}};
    for (double progress : {0.0, 0.5, 1.0}) {
        auto top = explodedPlacements(doc, view, progress);
        ASSERT_TRUE(top.ok()) << top.error().message;
        auto placed = doc.placedParts(&top.value());
        ASSERT_TRUE(placed.ok());
        for (const auto& [id, c0] : centre) {
            Vec3 radial = c0 - Vec3(5, 0, 0);
            radial.z() = 0.0;
            const Vec3 expected = c0 + radial.normalized() * (30.0 * progress);
            expectVecNear(centerOf(placed.value(), {id}), expected, 1e-6);
            // The height does not change: the motion is perpendicular to the axis.
            EXPECT_NEAR(centerOf(placed.value(), {id}).z(), c0.z(), 1e-6);
        }
        expectVecNear(top.value().at(onAxis).position, Vec3(0, -5, 0), 0);
    }
    // The occurrence on the axis cannot be exploded radially.
    view.steps[0].occurrences = {onAxis};
    EXPECT_EQ(explodedPlacements(doc, view, 1.0).error().code, ErrorCode::InvalidInput);
}

// A nested occurrence rotates with its parts; the others of the parent stay.
TEST(AssemblyExplode, NestedRotationAndSimultaneousSteps) {
    AssemblyDocument doc("Nested");
    const DefinitionId cube = doc.addPart("Cube", {box(0, 0, 0, 10, 10, 10), nullptr}).value();
    const DefinitionId sub = doc.addSubassembly("Sub").value();
    const OccurrenceId in1 = doc.addOccurrence(cube, Transform::fromTranslation(Vec3(0, 0, 0)), "In1", sub).value();
    const OccurrenceId in2 = doc.addOccurrence(cube, Transform::fromTranslation(Vec3(20, 0, 0)), "In2", sub).value();
    const OccurrenceId node = doc.addOccurrence(sub, Transform::fromTranslation(Vec3(100, 0, 0)), "Node").value();
    ExplodedView view;
    view.sequential = false;  // both steps run together over progress 0..1
    ExplodeStep rotate;
    rotate.kind = ExplodeKind::Rotate;
    rotate.pivot = Vec3(100, 0, 0);
    rotate.axis = Vec3::UnitZ();
    rotate.angle = 180 * kDeg;
    rotate.nested = {{node, in2}};
    rotate.frame = ExplodeFrame::World;  // the pivot is given in the world
    ExplodeStep lift;
    lift.occurrences = {node};
    lift.direction = Vec3::UnitZ();
    lift.distance = 40.0;
    view.steps = {rotate, lift};
    EXPECT_DOUBLE_EQ(view.fullProgress(), 1.0);
    ASSERT_TRUE(doc.checkExplodedView(view).ok());
    for (double progress : {0.0, 0.5, 1.0, 3.0}) {
        const double f = std::min(progress, 1.0);
        auto top = explodedPlacements(doc, view, progress);
        auto nested = explodedNestedMotions(doc, view, progress);
        ASSERT_TRUE(top.ok() && nested.ok());
        auto placed = doc.placedParts(&top.value(), &nested.value());
        ASSERT_TRUE(placed.ok());
        // In1 only rises; In2: the rotation about (100, 0) of the assembled centre (125, 5), then the rise.
        expectVecNear(centerOf(placed.value(), {node, in1}), Vec3(105, 5, 5 + 40 * f), 1e-6);
        const Vec3 c2 = Vec3(100, 0, 0) + rotZ(180 * kDeg * f, Vec3(25, 5, 5));
        expectVecNear(centerOf(placed.value(), {node, in2}), c2 + Vec3(0, 0, 40 * f), 1e-6);
    }
    // A path that does not exist is refused.
    view.steps[0].nested = {{node, in2 + 1000}};
    EXPECT_EQ(doc.checkExplodedView(view).error().code, ErrorCode::InvalidInput);
    EXPECT_FALSE(explodedNestedMotions(doc, view, 1.0).ok());
}

// Explode lines: the straight path, the arc of a rotation and the radial path.
TEST(AssemblyExplode, ExplodeLinesFollowTheTrajectories) {
    Block m;
    ExplodedView view;
    ExplodeStep rotate;
    rotate.occurrences = {m.block};
    rotate.kind = ExplodeKind::Rotate;
    rotate.axis = Vec3::UnitZ();
    rotate.angle = 90 * kDeg;
    view.steps.push_back(rotate);
    ExplodeStep lift;
    lift.occurrences = {m.block};
    lift.direction = Vec3::UnitZ();
    lift.distance = 25.0;
    view.steps.push_back(lift);

    auto none = explodeLines(m.doc, view, 0.0);
    ASSERT_TRUE(none.ok());
    EXPECT_TRUE(none.value().empty());  // nothing has moved
    auto lines = explodeLines(m.doc, view, 2.0);
    ASSERT_TRUE(lines.ok()) << lines.error().message;
    ASSERT_EQ(lines.value().size(), 1u);
    const ExplodeLine& line = lines.value()[0];
    EXPECT_EQ(line.path, OccurrencePath{m.block});
    EXPECT_EQ(line.pathName, "Block");
    // The first point is the centre of the assembled block; the arc keeps the distance to the axis.
    expectVecNear(line.points.front(), Vec3(50, 50, 20), 1e-6);
    const double radius = std::sqrt(50.0 * 50.0 + 50.0 * 50.0);
    for (std::size_t k = 0; k + 2 < line.points.size(); ++k) {
        EXPECT_NEAR(std::hypot(line.points[k].x(), line.points[k].y()), radius, 1e-9);
        EXPECT_NEAR(line.points[k].z(), 20.0, 1e-9);
    }
    expectVecNear(line.points.back(), rotZ(90 * kDeg, Vec3(50, 50, 20)) + Vec3(0, 0, 25), 1e-9);
    // 32 segments per full turn: a quarter turn is 8 segments, then one straight segment.
    EXPECT_EQ(line.points.size(), 1u + 8u + 1u);
    // Half-way: the quarter turn has run, the lift goes on.
    auto half = explodeLines(m.doc, view, 1.5);
    ASSERT_TRUE(half.ok());
    expectVecNear(half.value()[0].points.back(), rotZ(90 * kDeg, Vec3(50, 50, 20)) + Vec3(0, 0, 12.5), 1e-9);

    // A straight line is extended at both ends.
    ExplodedView lin;
    ExplodeStep s;
    s.occurrences = {m.block};
    s.direction = Vec3(1, 0, 0);
    s.distance = 30.0;
    lin.steps.push_back(s);
    ExplodeLineOptions options;
    options.extension = 5.0;
    auto ext = explodeLines(m.doc, lin, 1.0, options);
    ASSERT_TRUE(ext.ok());
    ASSERT_EQ(ext.value()[0].points.size(), 2u);
    expectVecNear(ext.value()[0].points[0], Vec3(45, 50, 20), 1e-9);
    expectVecNear(ext.value()[0].points[1], Vec3(85, 50, 20), 1e-9);
    EXPECT_STREQ(kExplodeLineType, "dashDotThin");
    ExplodeLineOptions bad;
    bad.arcSegments = 1;
    EXPECT_FALSE(explodeLines(m.doc, lin, 1.0, bad).ok());
    // A view with the lines switched off gives none.
    lin.showLines = false;
    auto off = explodeLines(m.doc, lin, 1.0);
    ASSERT_TRUE(off.ok());
    EXPECT_TRUE(off.value().empty());
}

// Animation: the progress by the time with easing, assembly is the explode backwards.
TEST(AssemblyExplode, AnimationFramesFollowTheEasing) {
    ExplodedView view;
    for (int k = 0; k < 3; ++k) view.steps.push_back({});
    view.animation.duration = 4.0;
    view.animation.easing = ExplodeEasing::EaseInOut;
    EXPECT_NEAR(explodeProgressAt(view, 0.0, false), 0.0, 1e-15);
    EXPECT_NEAR(explodeProgressAt(view, 2.0, false), 1.5, 1e-15);
    EXPECT_NEAR(explodeProgressAt(view, 1.0, false), 3.0 * (3 * 0.0625 - 2 * 0.015625), 1e-15);
    EXPECT_NEAR(explodeProgressAt(view, 4.0, false), 3.0, 1e-15);
    EXPECT_NEAR(explodeProgressAt(view, 99.0, false), 3.0, 1e-15);
    EXPECT_NEAR(explodeProgressAt(view, 0.0, true), 3.0, 1e-15);
    EXPECT_NEAR(explodeProgressAt(view, 4.0, true), 0.0, 1e-15);
    view.animation.easing = ExplodeEasing::Linear;
    EXPECT_NEAR(explodeProgressAt(view, 1.0, false), 0.75, 1e-15);
    const auto frames = explodeAnimationFrames(view, 10, false);
    ASSERT_EQ(frames.size(), 41u);
    EXPECT_NEAR(frames.front(), 0.0, 1e-15);
    EXPECT_NEAR(frames.back(), 3.0, 1e-15);
    for (std::size_t k = 1; k < frames.size(); ++k) EXPECT_GT(frames[k], frames[k - 1]);
    const auto back = explodeAnimationFrames(view, 10, true);
    for (std::size_t k = 0; k < frames.size(); ++k) EXPECT_NEAR(back[k], frames[frames.size() - 1 - k], 1e-12);
    view.sequential = false;
    EXPECT_NEAR(explodeProgressAt(view, 4.0, false), 1.0, 1e-15);
}

// Explode by the mates: the pin seated in the bushing leaves along the axis of the mates by the gap.
TEST(AssemblyExplode, AutomaticExplodeByMatesAndRadial) {
    AssemblyDocument doc("Pin");
    const TopoDS_Shape bush = bushing(20, 10, 30);
    const TopoDS_Shape pin = cylinder(0, 0, 0, 10, 50);
    const DefinitionId bushDef = doc.addPart("Bushing", {bush, nullptr}).value();
    const DefinitionId pinDef = doc.addPart("Pin", {pin, nullptr}).value();
    const OccurrenceId bushOcc = doc.addOccurrence(bushDef, Transform::identity(), "Bushing").value();
    ASSERT_TRUE(doc.setFixed(bushOcc, true).ok());
    const OccurrenceId pinOcc =
        doc.addOccurrence(pinDef, Transform::fromAxisAngle(Vec3(1, 1, 0), 0.4, Vec3(30, -15, 40)), "Pin").value();
    ASSERT_TRUE(doc.addMate(MateSpec::concentric(faceRef(pinOcc, cylinderFace(pin, 10)), faceRef(bushOcc, cylinderFace(bush, 10)))).ok());
    ASSERT_TRUE(doc.addMate(MateSpec::coincident(faceRef(pinOcc, horizontalFace(pin, 0, -1)),
                                                 faceRef(bushOcc, horizontalFace(bush, 30, 1)), Alignment::AntiAligned)).ok());
    ASSERT_TRUE(doc.solve().ok());
    // Seated: the pin 0..50 above z = 30, centre z = 55, the bushing centre z = 15: the gap is 40.
    expectVecNear(occAt(doc, pinOcc).placement.applyToPoint(Vec3::Zero()), Vec3(0, 0, 30), 1e-8);

    AutoExplodeOptions options;
    options.gap = 12.0;
    auto view = autoExplodedView(doc, options);
    ASSERT_TRUE(view.ok()) << view.error().message;
    ASSERT_EQ(view.value().steps.size(), 1u);
    const ExplodeStep& step = view.value().steps[0];
    EXPECT_EQ(step.occurrences, std::vector<OccurrenceId>{pinOcc});
    EXPECT_EQ(step.kind, ExplodeKind::Linear);
    expectVecNear(step.direction, Vec3::UnitZ(), 1e-9);
    // Half-sizes along Z: (50 + 30) / 2 + gap - (55 - 15) = gap.
    EXPECT_NEAR(step.distance, 12.0, 1e-6);
    ASSERT_TRUE(doc.checkExplodedView(view.value()).ok());
    auto full = explodedPlacements(doc, view.value(), view.value().fullProgress());
    ASSERT_TRUE(full.ok());
    expectVecNear(full.value().at(pinOcc).position, occAt(doc, pinOcc).placement.position + Vec3(0, 0, 12), 1e-8);
    expectVecNear(full.value().at(bushOcc).position, Vec3::Zero(), 0);

    // Radial: the pin (centre on the axis Z) stays, the others would go away from it.
    AutoExplodeOptions radial;
    radial.mode = AutoExplodeOptions::Mode::Radial;
    EXPECT_EQ(autoExplodedView(doc, radial).error().code, ErrorCode::InvalidInput);  // every centre is on the axis
    radial.pivot = Vec3(100, 0, 0);
    radial.radialDistance = 20.0;
    auto rv = autoExplodedView(doc, radial);
    ASSERT_TRUE(rv.ok());
    EXPECT_EQ(rv.value().steps[0].kind, ExplodeKind::Radial);
    EXPECT_EQ(rv.value().steps[0].occurrences.size(), 2u);

    // Nothing to explode in an empty assembly.
    AssemblyDocument empty("Empty");
    EXPECT_EQ(autoExplodedView(empty).error().code, ErrorCode::InvalidInput);
}

// The file keeps the new view fields and the display states; an old file loads.
TEST(AssemblyExplode, FileFormatV20KeepsViewsAndDisplayStates) {
    EXPECT_GE(AssemblyDocument::kFormatVersion, 20);
    Block m;
    ExplodedView view;
    view.name = "Rot";
    view.sequential = false;
    view.showLines = false;
    view.animation.duration = 2.5;
    view.animation.easing = ExplodeEasing::Linear;
    ExplodeStep step;
    step.occurrences = {m.block};
    step.kind = ExplodeKind::Rotate;
    step.pivot = Vec3(1, 2, 3);
    step.axis = Vec3(0, 1, 0);
    step.angle = 0.75;
    step.distance = 4.0;
    view.steps.push_back(step);
    m.doc.addExplodedView(view);
    DisplayState state;
    state.name = "Gray";
    DisplayEntry all;
    all.opacity = 0.4;
    all.style = DisplayStyle::Wireframe;
    state.entries.push_back(all);
    DisplayEntry one;
    one.path = {m.block};
    one.color = bendcore::kernel::AssemblyColor{1.0, 0.5, 0.0, 1.0};
    one.visible = false;
    state.entries.push_back(one);
    ASSERT_TRUE(m.doc.addDisplayState(state).ok());
    ASSERT_TRUE(m.doc.activateDisplayState("Gray").ok());

    const std::string text = m.doc.toJson().value();
    const std::string current = "\"version\": " + std::to_string(AssemblyDocument::kFormatVersion);
    EXPECT_GE(AssemblyDocument::kFormatVersion, 20);
    EXPECT_NE(text.find(current), std::string::npos);
    auto loaded = AssemblyDocument::fromJson(text, {});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    const AssemblyDocument& d = loaded.value().document;
    ASSERT_EQ(d.explodedViews().size(), 1u);
    const ExplodedView& v = d.explodedViews()[0];
    EXPECT_FALSE(v.sequential);
    EXPECT_FALSE(v.showLines);
    EXPECT_EQ(v.animation, view.animation);
    EXPECT_EQ(v.steps[0].kind, ExplodeKind::Rotate);
    EXPECT_NEAR(v.steps[0].angle, 0.75, 0);
    expectVecNear(v.steps[0].pivot, Vec3(1, 2, 3), 0);
    expectVecNear(v.steps[0].axis, Vec3(0, 1, 0), 0);
    ASSERT_EQ(d.displayStates().size(), 1u);
    EXPECT_EQ(d.activeDisplayState(), "Gray");
    EXPECT_EQ(d.displayStates()[0].entries.size(), 2u);
    EXPECT_EQ(d.toJson().value(), text);

    // The same file with an older version number loads without the new fields, but not with them.
    std::string old = text;
    old.replace(old.find(current), current.size(), "\"version\": 17");
    EXPECT_FALSE(AssemblyDocument::fromJson(old, {}).ok());
    AssemblyDocument plain("Plain");
    plain.addPart("P", {box(0, 0, 0, 1, 1, 1), nullptr});
    std::string oldPlain = plain.toJson().value();
    oldPlain.replace(oldPlain.find(current), current.size(), "\"version\": 17");
    auto migrated = AssemblyDocument::fromJson(oldPlain, {});
    ASSERT_TRUE(migrated.ok()) << migrated.error().message;
    EXPECT_TRUE(migrated.value().report.migrated);
    EXPECT_TRUE(migrated.value().document.displayStates().empty());
    // A newer file is refused.
    std::string newer = text;
    newer.replace(newer.find(current), current.size(), "\"version\": " + std::to_string(AssemblyDocument::kFormatVersion + 1));
    EXPECT_EQ(AssemblyDocument::fromJson(newer, {}).error().code, ErrorCode::Unsupported);
}

// Display states: the entry deeper along the path wins; the states do not depend on the configurations.
TEST(AssemblyExplode, DisplayStatesAreIndependentOfConfigurations) {
    AssemblyDocument doc("States");
    const DefinitionId cube = doc.addPart("Cube", {box(0, 0, 0, 10, 10, 10), nullptr}).value();
    const DefinitionId sub = doc.addSubassembly("Sub").value();
    const OccurrenceId in1 = doc.addOccurrence(cube, Transform::identity(), "In1", sub).value();
    const OccurrenceId in2 = doc.addOccurrence(cube, Transform::fromTranslation(Vec3(20, 0, 0)), "In2", sub).value();
    const OccurrenceId node = doc.addOccurrence(sub, Transform::fromTranslation(Vec3(100, 0, 0)), "Node").value();
    const OccurrenceId lone = doc.addOccurrence(cube, Transform::fromTranslation(Vec3(0, 50, 0)), "Lone").value();

    DisplayState glass;
    glass.name = "Glass";
    DisplayEntry base;  // the whole assembly
    base.opacity = 0.5;
    base.style = DisplayStyle::ShadedWithEdges;
    DisplayEntry group;
    group.path = {node};
    group.color = bendcore::kernel::AssemblyColor{0.1, 0.2, 0.3, 1.0};
    group.opacity = 0.25;
    DisplayEntry leaf;
    leaf.path = {node, in2};
    leaf.visible = false;
    leaf.opacity = 1.0;
    glass.entries = {leaf, base, group};  // the order of the entries does not matter
    ASSERT_TRUE(doc.addDisplayState(glass).ok());
    EXPECT_EQ(doc.addDisplayState(glass).error().code, ErrorCode::InvalidInput);  // the name is taken
    DisplayState unnamed;
    EXPECT_EQ(doc.addDisplayState(unnamed).error().code, ErrorCode::InvalidInput);
    DisplayState badOpacity;
    badOpacity.name = "Bad";
    DisplayEntry e;
    e.opacity = 1.5;
    badOpacity.entries = {e};
    EXPECT_EQ(doc.addDisplayState(badOpacity).error().code, ErrorCode::InvalidInput);
    DisplayState unknown;
    unknown.name = "Unknown";
    DisplayEntry ghost;
    ghost.path = {9999};
    ghost.visible = false;
    unknown.entries = {ghost};
    EXPECT_EQ(doc.addDisplayState(unknown).error().code, ErrorCode::InvalidInput);
    EXPECT_EQ(doc.activateDisplayState("Nothing").error().code, ErrorCode::InvalidInput);

    // Without a state everything is shown as it is.
    auto plain = doc.resolveDisplay();
    ASSERT_TRUE(plain.ok());
    ASSERT_EQ(plain.value().size(), 3u);
    for (const ResolvedDisplay& r : plain.value()) {
        EXPECT_TRUE(r.visible);
        EXPECT_DOUBLE_EQ(r.opacity, 1.0);
        EXPECT_FALSE(r.color.has_value());
        EXPECT_EQ(r.style, DisplayStyle::Shaded);
    }
    auto shown = doc.resolveDisplay("Glass");
    ASSERT_TRUE(shown.ok());
    std::map<OccurrencePath, ResolvedDisplay> by;
    for (const ResolvedDisplay& r : shown.value()) by[r.path] = r;
    EXPECT_TRUE(by.at({node, in1}).visible);
    EXPECT_DOUBLE_EQ(by.at({node, in1}).opacity, 0.25);  // the group overrides the whole
    EXPECT_NEAR(by.at({node, in1}).color->g, 0.2, 0);
    EXPECT_EQ(by.at({node, in1}).style, DisplayStyle::ShadedWithEdges);  // inherited from the whole
    EXPECT_FALSE(by.at({node, in2}).visible);                           // the leaf overrides the group
    EXPECT_DOUBLE_EQ(by.at({node, in2}).opacity, 1.0);
    EXPECT_NEAR(by.at({node, in2}).color->b, 0.3, 0);                   // not overridden: from the group
    EXPECT_DOUBLE_EQ(by.at({lone}).opacity, 0.5);
    EXPECT_FALSE(by.at({lone}).color.has_value());

    // The configurations do not touch the states: an execution suppressing In1 only drops its part.
    ASSERT_TRUE(doc.activateDisplayState("Glass").ok());
    AssemblyConfigurationTable table;
    table.columns.push_back({AssemblyColumnKind::Suppression, lone});
    table.rows.push_back({"-01", "No lone", {"1"}});
    ASSERT_TRUE(doc.setConfigurationTable(table).ok());
    const auto statesBefore = doc.displayStates();
    ASSERT_TRUE(doc.activateConfiguration("-01").ok());
    EXPECT_EQ(doc.activeDisplayState(), "Glass");
    EXPECT_EQ(doc.displayStates()[0].entries, statesBefore[0].entries);
    EXPECT_EQ(doc.resolveDisplay().value().size(), 2u);
    ASSERT_TRUE(doc.activateConfiguration("").ok());
    EXPECT_EQ(doc.resolveDisplay().value().size(), 3u);

    // A change of the state by name; the renamed active state stays active.
    DisplayState second = doc.displayStates()[0];
    second.name = "Glass 2";
    second.entries.pop_back();
    ASSERT_TRUE(doc.setDisplayState("Glass", second).ok());
    EXPECT_EQ(doc.activeDisplayState(), "Glass 2");
    EXPECT_EQ(doc.setDisplayState("Glass", second).error().code, ErrorCode::InvalidInput);

    // The entries of a removed occurrence are dropped.
    ASSERT_TRUE(doc.removeOccurrence(lone).ok());
    EXPECT_EQ(doc.displayStates()[0].entries.size(), 2u);
    ASSERT_TRUE(doc.removeDisplayState("Glass 2").ok());
    EXPECT_TRUE(doc.activeDisplayState().empty());
    EXPECT_EQ(doc.removeDisplayState("Glass 2").error().code, ErrorCode::InvalidInput);
}

// Columns of level 2: fixation, position, colour and the number of the pattern instances.
TEST(AssemblyExplode, ConfigurationColumnsOfLevelTwo) {
    AssemblyDocument doc("Table");
    const DefinitionId plateDef = doc.addPart("Plate", {box(0, 0, 0, 100, 100, 10), nullptr}).value();
    const DefinitionId cube = doc.addPart("Cube", {box(0, 0, 0, 5, 5, 5), nullptr}).value();
    const OccurrenceId plate = doc.addOccurrence(plateDef, Transform::identity(), "Plate").value();
    ASSERT_TRUE(doc.setFixed(plate, true).ok());
    const OccurrenceId seed = doc.addOccurrence(cube, Transform::fromTranslation(Vec3(5, 5, 10)), "Seed").value();
    const OccurrenceId extra = doc.addOccurrence(cube, Transform::fromTranslation(Vec3(60, 60, 10)), "Extra").value();
    LinearPatternSpec pattern;
    pattern.seed = seed;
    pattern.direction = Vec3::UnitX();
    pattern.spacing = 15;
    pattern.count = 3;
    const PatternId pid = doc.addLinearPattern(pattern).value();
    ASSERT_EQ(doc.patterns().front().instances.size(), 2u);

    AssemblyConfigurationTable table;
    table.columns = {{AssemblyColumnKind::Fixed, plate},
                     {AssemblyColumnKind::Placement, extra},
                     {AssemblyColumnKind::Color, extra},
                     {AssemblyColumnKind::PatternCount, pid}};
    table.rows.push_back({"-01", "Moved", {"0", "10 20 30 0 0 90", "#FF8000", "5"}});
    table.rows.push_back({"-02", "Plain", {"", "", "none", "2"}});
    ASSERT_TRUE(doc.setConfigurationTable(table).ok());

    // The base values were read from the document.
    const AssemblyConfigurationTable shown = doc.configurationTable();
    const std::vector<std::string> base = doc.configurationBase();
    ASSERT_EQ(base.size(), 4u);
    EXPECT_EQ(base[0], "1");
    EXPECT_EQ(base[1], "60 60 10 0 0 0");
    EXPECT_EQ(base[2], "none");
    EXPECT_EQ(base[3], "3");
    EXPECT_EQ(shown.rows.size(), 2u);

    ASSERT_TRUE(doc.activateConfiguration("-01").ok());
    EXPECT_FALSE(occAt(doc, plate).fixed);
    expectVecNear(occAt(doc, extra).placement.position, Vec3(10, 20, 30), 1e-12);
    EXPECT_NEAR(occAt(doc, extra).placement.rotation.angularDistance(Quat(Eigen::AngleAxisd(kPi / 2, Vec3::UnitZ()))), 0.0, 1e-12);
    ASSERT_TRUE(occAt(doc, extra).color.has_value());
    EXPECT_NEAR(occAt(doc, extra).color->r, 1.0, 1e-12);
    EXPECT_NEAR(occAt(doc, extra).color->g, 128.0 / 255.0, 1e-12);
    EXPECT_NEAR(occAt(doc, extra).color->b, 0.0, 1e-12);
    EXPECT_EQ(doc.patterns().front().instances.size(), 4u);  // 5 with the seed
    EXPECT_EQ(std::get<LinearPatternSpec>(doc.patterns().front().spec).count, 5);
    // The instances stand at the analytic places: the seed plus k * 15 along X.
    for (std::size_t k = 0; k < 4; ++k)
        expectVecNear(occAt(doc, doc.patterns().front().instances[k]).placement.position, Vec3(5 + 15.0 * (k + 1), 5, 10), 1e-12);

    ASSERT_TRUE(doc.activateConfiguration("-02").ok());
    EXPECT_TRUE(occAt(doc, plate).fixed);  // an empty cell is the base value
    expectVecNear(occAt(doc, extra).placement.position, Vec3(60, 60, 10), 1e-12);
    EXPECT_FALSE(occAt(doc, extra).color.has_value());
    EXPECT_EQ(doc.patterns().front().instances.size(), 1u);
    ASSERT_TRUE(doc.activateConfiguration("").ok());
    EXPECT_EQ(doc.patterns().front().instances.size(), 2u);
    EXPECT_TRUE(occAt(doc, plate).fixed);

    // CSV with the level-2 headers and back.
    const std::string csv = configurationTableToCsv(doc, doc.configurationTable());
    EXPECT_NE(csv.find("fixed:Plate"), std::string::npos);
    EXPECT_NE(csv.find("placement:Extra"), std::string::npos);
    EXPECT_NE(csv.find("color:Extra"), std::string::npos);
    EXPECT_NE(csv.find("count:#" + std::to_string(pid)), std::string::npos);
    auto fromCsv = configurationTableFromCsv(doc, csv);
    ASSERT_TRUE(fromCsv.ok()) << fromCsv.error().message;
    EXPECT_EQ(fromCsv.value().columns, doc.configurationTable().columns);
    EXPECT_EQ(fromCsv.value().rows, doc.configurationTable().rows);
    // The Russian headers.
    std::string ru = csv;
    for (const auto& [from, to] : {std::pair<const char*, const char*>{"fixed:", "фиксация:"}, {"placement:", "положение:"}, {"color:", "цвет:"}, {"count:", "число:"}})
        ru.replace(ru.find(from), std::string(from).size(), to);
    auto fromRu = configurationTableFromCsv(doc, ru);
    ASSERT_TRUE(fromRu.ok()) << fromRu.error().message;
    EXPECT_EQ(fromRu.value().rows, doc.configurationTable().rows);

    // XLSX: the same table; an XLSX written here is read back by the assembly reader.
    auto xlsx = configurationTableToXlsx(doc, doc.configurationTable());
    ASSERT_TRUE(xlsx.ok()) << xlsx.error().message;
    EXPECT_EQ(xlsx.value().substr(0, 2), "PK");
    auto fromXlsx = configurationTableFromXlsx(doc, xlsx.value());
    ASSERT_TRUE(fromXlsx.ok()) << fromXlsx.error().message;
    EXPECT_EQ(fromXlsx.value().columns, doc.configurationTable().columns);
    EXPECT_EQ(fromXlsx.value().rows, doc.configurationTable().rows);
    EXPECT_FALSE(configurationTableFromXlsx(doc, "not a zip").ok());

    // Values are checked.
    AssemblyConfigurationTable bad = doc.configurationTable();
    bad.rows[0].cells[1] = "1 2 3";
    EXPECT_EQ(doc.setConfigurationTable(bad).error().code, ErrorCode::InvalidInput);
    bad = doc.configurationTable();
    bad.rows[0].cells[2] = "red";
    EXPECT_EQ(doc.setConfigurationTable(bad).error().code, ErrorCode::InvalidInput);
    bad = doc.configurationTable();
    bad.rows[0].cells[3] = "0";
    EXPECT_EQ(doc.setConfigurationTable(bad).error().code, ErrorCode::InvalidInput);
    bad = doc.configurationTable();
    bad.rows[0].cells[0] = "maybe";
    EXPECT_EQ(doc.setConfigurationTable(bad).error().code, ErrorCode::InvalidInput);
    // The fixation of a nested occurrence is refused.
    AssemblyDocument other("Other");
    const DefinitionId c2 = other.addPart("Cube", {box(0, 0, 0, 5, 5, 5), nullptr}).value();
    const DefinitionId sub = other.addSubassembly("Sub").value();
    const OccurrenceId inner = other.addOccurrence(c2, Transform::identity(), "Inner", sub).value();
    other.addOccurrence(sub, Transform::identity(), "Node");
    AssemblyConfigurationTable nested;
    nested.columns.push_back({AssemblyColumnKind::Fixed, inner});
    nested.rows.push_back({"-01", "x", {"1"}});
    EXPECT_FALSE(other.setConfigurationTable(nested).ok());

    // The file keeps the columns; a column of level 2 needs format v20.
    const std::string text = doc.toJson().value();
    auto loaded = AssemblyDocument::fromJson(text, {});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    EXPECT_EQ(loaded.value().document.configurationTable().columns, doc.configurationTable().columns);
    EXPECT_EQ(loaded.value().document.toJson().value(), text);
    const std::string current = "\"version\": " + std::to_string(AssemblyDocument::kFormatVersion);
    std::string old = text;
    old.replace(old.find(current), current.size(), "\"version\": 17");
    EXPECT_FALSE(AssemblyDocument::fromJson(old, {}).ok());

    // The position of a placement column wins over the position the configuration had when it was left.
    ASSERT_TRUE(doc.activateConfiguration("-01").ok());
    ASSERT_TRUE(doc.setPlacement(extra, Transform::fromTranslation(Vec3(1, 2, 3))).ok());
    ASSERT_TRUE(doc.activateConfiguration("").ok());
    expectVecNear(occAt(doc, extra).placement.position, Vec3(60, 60, 10), 1e-12);
    ASSERT_TRUE(doc.activateConfiguration("-01").ok());
    expectVecNear(occAt(doc, extra).placement.position, Vec3(1, 2, 3), 1e-12);  // the edit made in the row is kept
}

// The poses of the nested flexible components survive the commit of the embedded subassembly, its
// configurations and the file (the open question of the second wave).
TEST(AssemblyExplode, NestedFlexiblePosesAreKeptInExecutionsOfEmbeddedSubassemblies) {
    AssemblyDocument top("Изделие");
    const DefinitionId plateDef = top.addPart("Плита", {box(0, 0, 0, 100, 50, 10), nullptr}).value();
    const DefinitionId barDef = top.addPart("Планка", {box(0, 0, 0, 20, 10, 5), nullptr}).value();
    const DefinitionId blockDef = top.addPart("Блок", {box(0, 0, 0, 30, 20, 8), nullptr}).value();
    const DefinitionId unit = top.addSubassembly("Блок-узел").value();
    const OccurrenceId bar = top.addOccurrence(barDef, Transform::identity(), "Планка", unit).value();
    top.addOccurrence(blockDef, Transform::fromTranslation(Vec3(30, 0, 0)), "Блок", unit);
    const DefinitionId sub = top.addSubassembly("Узел").value();
    const OccurrenceId plate = top.addOccurrence(plateDef, Transform::identity(), "Плита", sub).value();
    top.addOccurrence(unit, Transform::fromTranslation(Vec3(0, 0, 10)), "Блок-узел 1", sub);
    const OccurrenceId node = top.addOccurrence(sub, Transform::fromTranslation(Vec3(100, 0, 0)), "Узел 1").value();

    auto doc = top.subassemblyDocument(sub).value();
    OccurrenceId u1 = 0;
    for (const Occurrence& o : doc.topLevel())
        if (o.name == "Блок-узел 1") u1 = o.id;
    ASSERT_NE(u1, 0u);
    ASSERT_TRUE(doc.setOccurrenceFlexible(u1, true).ok());
    ASSERT_TRUE(doc.setComponentPlacement({u1, bar}, Transform::fromTranslation(Vec3(5, 0, 0))).ok());
    AssemblyConfigurationTable table;
    table.columns.push_back({AssemblyColumnKind::Suppression, plate});
    table.rows.push_back({"-01", "Без плиты", {"1"}});
    ASSERT_TRUE(doc.setConfigurationTable(table).ok());
    ASSERT_TRUE(doc.activateConfiguration("-01").ok());
    ASSERT_TRUE(doc.setComponentPlacement({u1, bar}, Transform::fromTranslation(Vec3(0, 7, 0))).ok());
    ASSERT_TRUE(doc.activateConfiguration("").ok());
    ASSERT_TRUE(top.commitSubassembly(sub, doc).ok());

    const auto barWorld = [&](const AssemblyDocument& d, OccurrenceId at) {
        auto placed = d.placedParts();
        EXPECT_TRUE(placed.ok());
        const Occurrence* n = d.findOccurrence(at);
        OccurrenceId unitOcc = 0;
        OccurrenceId barOcc = 0;
        for (const Occurrence& o : d.definition(n->definition).occurrences)
            if (o.name == "Блок-узел 1") unitOcc = o.id;
        barOcc = d.definition(d.findOccurrence(unitOcc)->definition).occurrences[0].id;
        for (const PlacedOccurrence& p : placed.value())
            if (p.path == OccurrencePath{at, unitOcc, barOcc}) return p.world.position;
        ADD_FAILURE() << "bar not placed";
        return Vec3(Vec3::Zero());
    };
    // Base: the node (100, 0, 0) * the unit (0, 0, 10) * the pose (5, 0, 0).
    expectVecNear(barWorld(top, node), Vec3(105, 0, 10), 1e-12);
    // The execution restores the pose of its own row (0, 7, 0) and has no plate.
    ASSERT_TRUE(top.setOccurrenceConfiguration(node, "-01", LoadOptions{}).ok());
    expectVecNear(barWorld(top, node), Vec3(100, 7, 10), 1e-12);
    EXPECT_EQ(top.placedParts().value().size(), 2u);
    // The file keeps both poses and the execution is rebuilt at loading.
    const std::string text = top.toJson().value();
    auto back = AssemblyDocument::fromJson(text, {});
    ASSERT_TRUE(back.ok()) << back.error().message;
    expectVecNear(barWorld(back.value().document, node), Vec3(100, 7, 10), 1e-12);
    ASSERT_TRUE(back.value().document.setOccurrenceConfiguration(node, "", LoadOptions{}).ok());
    expectVecNear(barWorld(back.value().document, node), Vec3(105, 0, 10), 1e-12);
    // The pose is a rigid placement of the part: the box keeps its size.
    for (const PlacedOccurrence& p : back.value().document.placedParts().value())
        if (p.pathName.find("Планка") != std::string::npos) {
            const auto b = bounds(p.shape);
            EXPECT_NEAR(b[3] - b[0], 20.0, 1e-9);
            EXPECT_NEAR(b[4] - b[1], 10.0, 1e-9);
        }
}

// ---------------------------------------------------------------- v34: steps in the parent frame

namespace {

// Subassembly at T(100, 0, 0)·Rz90 with a 2 x 2 x 2 cube placed at `local` inside it.
struct Turned {
    AssemblyDocument doc{"Turned"};
    OccurrenceId node = 0, inner = 0;

    explicit Turned(const Vec3& local) {
        const DefinitionId cube = doc.addPart("Cube", {box(0, 0, 0, 2, 2, 2), nullptr}).value();
        const DefinitionId sub = doc.addSubassembly("Node").value();
        inner = doc.addOccurrence(cube, Transform::fromTranslation(local), "Cube", sub).value();
        node = doc.addOccurrence(sub,
                                 Transform::fromTranslation(Vec3(100, 0, 0)) *
                                     Transform::fromAxisAngle(Vec3::UnitZ(), 90 * kDeg, Vec3::Zero()),
                                 "Node")
                   .value();
    }

    // The origin and the axes of the cube in the world at the full progress of the view.
    Transform exploded(const ExplodedView& view) {
        auto top = explodedPlacements(doc, view, view.fullProgress());
        auto nested = explodedNestedMotions(doc, view, view.fullProgress());
        EXPECT_TRUE(top.ok() && nested.ok());
        const auto placed = doc.placedParts(&top.value(), &nested.value()).value();
        for (const PlacedOccurrence& p : placed)
            if (p.path == OccurrencePath{node, inner}) return p.world;
        ADD_FAILURE() << "no cube";
        return Transform::identity();
    }
};

ExplodedView oneStep(const ExplodeStep& step) {
    ExplodedView view;
    view.name = "V";
    view.steps.push_back(step);
    return view;
}

void expectRotation(const Transform& t, const Vec3& x, const Vec3& y, const Vec3& z) {
    expectVecNear(t.rotation * Vec3::UnitX(), x, 1e-9);
    expectVecNear(t.rotation * Vec3::UnitY(), y, 1e-9);
    expectVecNear(t.rotation * Vec3::UnitZ(), z, 1e-9);
}

}  // namespace

TEST(AssemblyExplode, NestedStepsActInTheParentFrame) {
    Turned a(Vec3(10, 0, 0));
    ExplodeStep linear;
    linear.nested = {{a.node, a.inner}};
    linear.direction = Vec3::UnitX();
    linear.distance = 5;
    // Local X of the subassembly is the world Y: the part origin goes from (100, 10, 0) to (100, 15, 0).
    expectVecNear(a.exploded(oneStep(linear)).position, Vec3(100, 15, 0), 1e-9);
    const auto lines = explodeLines(a.doc, oneStep(linear), 1.0);
    ASSERT_TRUE(lines.ok()) << lines.error().message;
    ASSERT_EQ(lines.value().size(), 1u);
    // The cube centre is (1, 1, 1) in the part, (11, 1, 1) locally, (99, 11, 1) in the world.
    expectVecNear(lines.value()[0].points.front(), Vec3(99, 11, 1), 1e-9);
    expectVecNear(lines.value()[0].points.back(), Vec3(99, 16, 1), 1e-9);
    linear.frame = ExplodeFrame::World;
    expectVecNear(a.exploded(oneStep(linear)).position, Vec3(105, 10, 0), 1e-9);

    Turned b(Vec3(0, 10, 0));
    ExplodeStep rotate;
    rotate.nested = {{b.node, b.inner}};
    rotate.kind = ExplodeKind::Rotate;
    rotate.axis = Vec3::UnitX();
    rotate.angle = 90 * kDeg;
    rotate.distance = 0;
    const Transform t = b.exploded(oneStep(rotate));
    expectVecNear(t.position, Vec3(100, 0, 10), 1e-9);
    // [[0,0,1],[1,0,0],[0,1,0]]
    expectRotation(t, Vec3::UnitY(), Vec3::UnitZ(), Vec3::UnitX());
}

// The frame follows an exploded parent, and the steps of both frames of one path compose.
TEST(AssemblyExplode, ParentFrameStepsFollowTheExplodedParent) {
    Turned a(Vec3(10, 0, 0));
    ExplodeStep lift;
    lift.occurrences = {a.node};
    lift.direction = Vec3::UnitZ();
    lift.distance = 7;
    ExplodeStep world;
    world.nested = {{a.node, a.inner}};
    world.frame = ExplodeFrame::World;
    world.direction = Vec3::UnitX();
    world.distance = 3;
    ExplodeStep local = world;
    local.frame = ExplodeFrame::Parent;
    local.distance = 5;
    ExplodedView view = oneStep(lift);
    view.steps.push_back(world);
    view.steps.push_back(local);
    expectVecNear(a.exploded(view).position, Vec3(103, 15, 7), 1e-9);
}

// Moving a component between levels keeps its exploded motion in the world.
TEST(AssemblyExplode, MovedComponentsKeepTheirExplodedMotion) {
    Turned a(Vec3(10, 0, 0));
    ExplodeStep linear;
    linear.nested = {{a.node, a.inner}};
    linear.direction = Vec3::UnitX();
    linear.distance = 5;
    a.doc.addExplodedView(oneStep(linear));
    ASSERT_TRUE(a.doc.moveOccurrenceTo({a.node, a.inner}, {}).ok());
    {
        const ExplodedView& v = a.doc.explodedViews()[0];
        ASSERT_EQ(v.steps.size(), 1u);
        auto top = explodedPlacements(a.doc, v, 1.0);
        ASSERT_TRUE(top.ok()) << top.error().message;
        expectVecNear(top.value().at(a.inner).position, Vec3(100, 15, 0), 1e-9);
    }
    ASSERT_TRUE(a.doc.moveOccurrenceTo({a.inner}, {a.node}).ok()) << "back";
    expectVecNear(a.exploded(a.doc.explodedViews()[0]).position, Vec3(100, 15, 0), 1e-9);
}

// ---------------------------------------------------------------- v34: radial reference point

TEST(AssemblyExplode, RadialStepFromTheCentreOfMass) {
    AssemblyDocument doc("L");
    // L-shaped part: x 0..40 x y 0..10 and x 0..10 x y 10..40, 10 high. Box centre (20, 20), centre of
    // mass (9500/700, 9500/700).
    const TopoDS_Shape shape = fuse(box(0, 0, 0, 40, 10, 10), box(0, 10, 0, 10, 30, 10));
    const DefinitionId def = doc.addPart("L", {shape, nullptr}).value();
    const OccurrenceId part = doc.addOccurrence(def, Transform::identity(), "L").value();
    ExplodeStep step;
    step.kind = ExplodeKind::Radial;
    step.occurrences = {part};
    step.pivot = Vec3(0, 20, 0);
    step.axis = Vec3::UnitZ();
    step.distance = 50;
    auto box0 = explodedPlacements(doc, oneStep(step), 1.0);
    ASSERT_TRUE(box0.ok());
    expectVecNear(box0.value().at(part).position, Vec3(50, 0, 0), 1e-6);
    step.reference = ExplodeReference::MassCenter;
    auto mass = explodedPlacements(doc, oneStep(step), 1.0);
    ASSERT_TRUE(mass.ok()) << mass.error().message;
    const Vec3 v(9500.0 / 700.0, 9500.0 / 700.0 - 20.0, 0.0);
    expectVecNear(mass.value().at(part).position, v.normalized() * 50, 1e-6);
    const auto lines = explodeLines(doc, oneStep(step), 1.0);
    ASSERT_TRUE(lines.ok());
    expectVecNear(lines.value()[0].points.front(), Vec3(9500.0 / 700.0, 9500.0 / 700.0, 5), 1e-6);
    // The automatic radial explode uses the centre of mass.
    AutoExplodeOptions radial;
    radial.mode = AutoExplodeOptions::Mode::Radial;
    radial.pivot = Vec3(0, 20, 0);
    auto view = autoExplodedView(doc, radial);
    ASSERT_TRUE(view.ok()) << view.error().message;
    EXPECT_EQ(view.value().steps[0].reference, ExplodeReference::MassCenter);
}

// ---------------------------------------------------------------- v34: file

TEST(AssemblyExplode, FileKeepsFrameAndReferenceAndOldFilesReadWorld) {
    Turned a(Vec3(10, 0, 0));
    ExplodeStep linear;
    linear.nested = {{a.node, a.inner}};
    linear.direction = Vec3::UnitX();
    linear.distance = 5;
    ExplodeStep radial;
    radial.occurrences = {a.node};
    radial.kind = ExplodeKind::Radial;
    radial.distance = 5;
    radial.reference = ExplodeReference::MassCenter;
    ExplodedView view = oneStep(linear);
    view.steps.push_back(radial);
    a.doc.addExplodedView(view);
    const std::string text = a.doc.toJson().value();
    EXPECT_GE(AssemblyDocument::kFormatVersion, 34);
    auto loaded = AssemblyDocument::fromJson(text, {});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    const ExplodedView& v = loaded.value().document.explodedViews()[0];
    EXPECT_EQ(v.steps[0].frame, ExplodeFrame::Parent);
    EXPECT_EQ(v.steps[1].reference, ExplodeReference::MassCenter);
    EXPECT_EQ(loaded.value().document.toJson().value(), text);

    // A file without the keys (v33 and older): world frame, box centre.
    std::string old = text;
    for (const std::string key : {"\"frame\": \"parent\"", "\"reference\": \"massCenter\""}) {
        const std::size_t at = old.find(key);
        ASSERT_NE(at, std::string::npos) << key << old;
        old.replace(at, key.size(), "\"unused\": 0");
    }
    const std::string current = "\"version\": " + std::to_string(AssemblyDocument::kFormatVersion);
    old.replace(old.find(current), current.size(), "\"version\": 33");
    auto before = AssemblyDocument::fromJson(old, {});
    ASSERT_TRUE(before.ok()) << before.error().message;
    EXPECT_EQ(before.value().document.explodedViews()[0].steps[0].frame, ExplodeFrame::World);
    EXPECT_EQ(before.value().document.explodedViews()[0].steps[1].reference, ExplodeReference::BoxCenter);
}

// ---------------------------------------------------------------- v34: automatic explode without intersections

namespace {

std::array<double, 6> boxOf(const std::vector<PlacedOccurrence>& placed, OccurrenceId id) {
    for (const PlacedOccurrence& p : placed)
        if (p.path == OccurrencePath{id}) return bounds(p.shape);
    ADD_FAILURE() << "no part";
    return {};
}

bool boxesOverlap(const std::array<double, 6>& a, const std::array<double, 6>& b) {
    for (int k = 0; k < 3; ++k)
        if (std::min(a[k + 3], b[k + 3]) - std::max(a[k], b[k]) <= 1e-6) return false;
    return true;
}

// A block mated on a plate and a loose slab above it at z = `level`.
struct Stacked {
    Block m;
    OccurrenceId slab = 0;

    explicit Stacked(double level, double height) {
        const TopoDS_Shape plate = box(0, 0, 0, 100, 100, 10);
        const TopoDS_Shape block = box(0, 0, 0, 20, 20, 20);
        EXPECT_TRUE(m.doc.addMate(MateSpec::coincident(faceRef(m.block, horizontalFace(block, 0, -1)),
                                                       faceRef(m.plate, horizontalFace(plate, 10, 1)), Alignment::AntiAligned))
                        .ok());
        const DefinitionId def = m.doc.addPart("Slab", {box(0, 0, 0, 20, 20, height), nullptr}).value();
        slab = m.doc.addOccurrence(def, Transform::fromTranslation(Vec3(40, 40, level)), "Slab").value();
    }

    void expectClean(const ExplodedView& view) {
        auto top = explodedPlacements(m.doc, view, view.fullProgress());
        ASSERT_TRUE(top.ok());
        const auto placed = m.doc.placedParts(&top.value()).value();
        const auto p = boxOf(placed, m.plate), b = boxOf(placed, m.block), s = boxOf(placed, slab);
        EXPECT_FALSE(boxesOverlap(p, b));
        EXPECT_FALSE(boxesOverlap(p, s));
        EXPECT_FALSE(boxesOverlap(b, s));
    }
};

}  // namespace

TEST(AssemblyExplode, AutoExplodeRemovesIntersectionsInTheExplodedState) {
    // Block 10..30, slab 45..55. With a gap of 20 the block goes to 30..50 and the slab stays.
    Stacked s(45, 10);
    AutoExplodeOptions options;
    options.gap = 20;
    auto plain = autoExplodedView(s.m.doc, options);
    ASSERT_TRUE(plain.ok()) << plain.error().message;
    {
        auto top = explodedPlacements(s.m.doc, plain.value(), plain.value().fullProgress());
        const auto placed = s.m.doc.placedParts(&top.value()).value();
        ASSERT_TRUE(boxesOverlap(boxOf(placed, s.m.block), boxOf(placed, s.slab)));
    }
    options.avoidCollisions = true;
    std::vector<ExplodePathCollision> collisions;
    auto view = autoExplodedView(s.m.doc, options, &collisions);
    ASSERT_TRUE(view.ok()) << view.error().message;
    s.expectClean(view.value());
    for (const ExplodePathCollision& c : collisions) EXPECT_FALSE(c.final);
}

TEST(AssemblyExplode, AutoExplodeReportsAnIntersectionOnTheWay) {
    // The slab 40..42 lies across the way of the block, which ends above it.
    Stacked s(40, 2);
    AutoExplodeOptions options;
    options.gap = 20;
    options.avoidCollisions = true;
    std::vector<ExplodePathCollision> collisions;
    auto view = autoExplodedView(s.m.doc, options, &collisions);
    ASSERT_TRUE(view.ok()) << view.error().message;
    s.expectClean(view.value());
    ASSERT_FALSE(collisions.empty());
    EXPECT_FALSE(collisions[0].final);
    EXPECT_GT(collisions[0].progress, 0.0);
    EXPECT_LT(collisions[0].progress, view.value().fullProgress());
}
