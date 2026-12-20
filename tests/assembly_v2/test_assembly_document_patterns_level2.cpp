// Component operations of level 2 (docs/assembly/ASSEMBLY_DOCUMENT.md, section 5.1-5.5): chain and
// curve arrays against the analytic arc length 2πR/n, sketch-point and table arrays against the
// given positions, skipped instances, splitting a pattern into components (world poses kept to
// 1e-9), instances as dependent solver variables, and the mirror component (volume, det = -1).
// The references are independent formulas, not the output of the code under test.

#include "assembly_document_helpers.hpp"
#include "../modeling/modeling_document_test_util.hpp"

#include <bendcore/assembly_v2/history.hpp>
#include <bendcore/modeling/part_features.hpp>

#include <BRepAdaptor_Curve.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Vertex.hxx>
#include <BRep_Tool.hxx>

#include <cmath>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;
using bendcore::kernel::ErrorCode;
namespace m = bendcore::modeling;

namespace {

Mat3 rz(double a) { return Eigen::AngleAxisd(a, Vec3::UnitZ()).toRotationMatrix(); }

struct Rig {
    AssemblyDocument doc{"Rig"};
    DefinitionId part = 0;
    OccurrenceId seed = 0;
    explicit Rig(const Vec3& at = Vec3::Zero(), TopoDS_Shape shape = box(-2, -2, -2, 4, 4, 4)) {
        part = doc.addPart("Link", {shape, nullptr}).value();
        seed = doc.addOccurrence(part, Transform::fromTranslation(at)).value();
    }
    const Occurrence& inst(PatternId p, const std::string& key) const { return occAt(doc, doc.patternInstance(p, key).value()); }
};

std::vector<Vec3> vertices(const TopoDS_Shape& s) {
    std::vector<Vec3> out;
    for (TopExp_Explorer ex(s, TopAbs_VERTEX); ex.More(); ex.Next()) {
        const gp_Pnt p = BRep_Tool::Pnt(TopoDS::Vertex(ex.Current()));
        const Vec3 v(p.X(), p.Y(), p.Z());
        if (std::none_of(out.begin(), out.end(), [&](const Vec3& o) { return (o - v).norm() < 1e-7; })) out.push_back(v);
    }
    return out;
}

bool sameSet(const std::vector<Vec3>& a, const std::vector<Vec3>& b, double tol) {
    if (a.size() != b.size()) return false;
    for (const Vec3& v : a)
        if (std::none_of(b.begin(), b.end(), [&](const Vec3& o) { return (o - v).norm() < tol; })) return false;
    return true;
}

// ---------------------------------------------------------------- chain

TEST(ChainPattern, StepAlongTheCircleIsTwoPiROverN) {
    const double R = 50.0;
    const int n = 12;
    Rig rig({R, 0, 0});
    ChainPatternSpec spec;
    spec.seed = rig.seed;
    spec.curve.segments = {CurveSegment::arc({0, 0, 0}, Vec3::UnitZ(), {R, 0, 0}, 2.0 * kPi)};
    spec.pitch = 2.0 * kPi * R / n;
    auto id = rig.doc.addChainPattern(spec);
    ASSERT_TRUE(id.ok()) << id.error().message;
    ASSERT_EQ(rig.doc.patterns().front().instances.size(), static_cast<std::size_t>(n - 1));
    Vec3 previous = rig.doc.findOccurrence(rig.seed)->placement.position;
    for (int k = 1; k < n; ++k) {
        const Occurrence& o = rig.inst(id.value(), std::to_string(k));
        const double angle = std::atan2(o.placement.position.y(), o.placement.position.x());
        const double before = std::atan2(previous.y(), previous.x());
        double delta = angle - before;
        if (delta < 0) delta += 2.0 * kPi;
        // Step along the curve = R·Δφ must equal the analytic 2πR/n.
        EXPECT_NEAR(R * delta, 2.0 * kPi * R / n, 1e-9) << k;
        EXPECT_NEAR(o.placement.position.norm(), R, 1e-9);
        // Oriented along the tangent: the link is rotated by kΔφ about Z.
        const Mat3 expected = rz(2.0 * kPi * k / n);
        EXPECT_LT((o.placement.rotationMatrix() - expected).cwiseAbs().maxCoeff(), 1e-9) << k;
        previous = o.placement.position;
    }
}

TEST(ChainPattern, PitchNotDividingTheCurveIsRejectedAndAlternateRotatesOddLinks) {
    Rig rig({50, 0, 0});
    ChainPatternSpec spec;
    spec.seed = rig.seed;
    spec.curve.segments = {CurveSegment::arc({0, 0, 0}, Vec3::UnitZ(), {50, 0, 0}, 2.0 * kPi)};
    spec.pitch = 30.0;  // 2π·50 = 314.159... is not a multiple of 30
    auto bad = rig.doc.addChainPattern(spec);
    ASSERT_FALSE(bad.ok());
    EXPECT_NE(bad.error().message.find("not a multiple of the pitch"), std::string::npos);
    spec.pitch = 0;
    spec.count = 8;
    spec.alternateAngle = kPi;  // odd links turned over about their tangent
    auto id = rig.doc.addChainPattern(spec);
    ASSERT_TRUE(id.ok()) << id.error().message;
    const Mat3 odd = rig.inst(id.value(), "1").placement.rotationMatrix();
    // The seed sits at angle 0 where the tangent is +Y: odd links turn over about the tangent, i.e.
    // Rz(45°) · Ry(180°) in the world.
    const Mat3 expected = rz(kPi / 4) * Eigen::AngleAxisd(kPi, Vec3::UnitY()).toRotationMatrix();
    EXPECT_LT((odd - expected).cwiseAbs().maxCoeff(), 1e-9);
    EXPECT_LT((rig.inst(id.value(), "2").placement.rotationMatrix() - rz(kPi / 2)).cwiseAbs().maxCoeff(), 1e-9);
}

TEST(ChainPattern, ClosedCurveFromAnEdgeOfAPart) {
    // A cylinder's bottom circular edge, ring of links around it; the same analytic spacing.
    const double R = 30.0;
    AssemblyDocument doc{"Edge"};
    const TopoDS_Shape drum = cylinder(0, 0, 0, R, 10);
    const DefinitionId dd = doc.addPart("Drum", {drum, nullptr}).value();
    const OccurrenceId drumOcc = doc.addOccurrence(dd, Transform::fromTranslation({100, 0, 0})).value();
    ASSERT_TRUE(doc.setFixed(drumOcc, true).ok());
    const DefinitionId ld = doc.addPart("Link", {box(-1, -1, -1, 2, 2, 2), nullptr}).value();
    const OccurrenceId seed = doc.addOccurrence(ld, Transform::fromTranslation({100 + R, 0, 0})).value();
    // Find a circular edge at z = 0.
    std::optional<std::uint32_t> edgeIndex;
    const auto& edges = doc.definition(dd).topology->edges();
    for (std::uint32_t i = 0; i < edges.size(); ++i) {
        BRepAdaptor_Curve c(edges[i].edge);
        if (c.GetType() == GeomAbs_Circle && std::abs(c.Value(c.FirstParameter()).Z()) < 1e-9) edgeIndex = i;
    }
    ASSERT_TRUE(edgeIndex.has_value());
    ChainPatternSpec spec;
    spec.seed = seed;
    spec.count = 10;
    spec.curve.edge = GeometryRef{{drumOcc}, ElementRef::edge(*edgeIndex), EntityUse::Auto};
    auto id = doc.addChainPattern(spec);
    ASSERT_TRUE(id.ok()) << id.error().message;
    for (int k = 1; k < 10; ++k) {
        const Vec3 p = occAt(doc, doc.patternInstance(id.value(), std::to_string(k)).value()).placement.position - Vec3(100, 0, 0);
        double angle = std::atan2(p.y(), p.x());
        if (angle < -1e-9) angle += 2.0 * kPi;
        EXPECT_NEAR(R * angle, k * 2.0 * kPi * R / 10, 1e-7) << k;
    }
    // The edge follows the part: moving the drum moves the ring (pattern recomputed by solve).
    ASSERT_TRUE(doc.setFixed(drumOcc, false).ok());
    ASSERT_TRUE(doc.setPlacement(drumOcc, Transform::fromTranslation({120, 5, 0})).ok());
    ASSERT_TRUE(doc.setPlacement(seed, Transform::fromTranslation({120 + R, 5, 0})).ok());
    ASSERT_TRUE(doc.updatePatterns().ok());
    const Vec3 q = occAt(doc, doc.patternInstance(id.value(), "5").value()).placement.position;
    EXPECT_NEAR((q - Vec3(120, 5, 0)).norm(), R, 1e-7);
}

// ---------------------------------------------------------------- curve

TEST(CurvePattern, LineAndArcFrames) {
    Rig rig;
    CurvePatternSpec spec;
    spec.seed = rig.seed;
    // Line (0,0,0)->(10,0,0), then a quarter arc about (10,10,0) to (20,10,0) with tangent +Y.
    spec.curve.segments = {CurveSegment::line({0, 0, 0}, {10, 0, 0}),
                           CurveSegment::arc({10, 10, 0}, Vec3::UnitZ(), {10, 0, 0}, kPi / 2)};
    spec.count = 3;
    spec.step = 0;  // even: s = 0, L/2, L with L = 10 + 10·π/2
    auto id = rig.doc.addCurvePattern(spec);
    ASSERT_TRUE(id.ok()) << id.error().message;
    const double L = 10.0 + 10.0 * kPi / 2.0;
    // s = L/2 lies on the arc: the arc angle is φ = (L/2 - 10)/10 about (10, 10).
    const double phi = (L / 2.0 - 10.0) / 10.0;
    const Occurrence& mid = rig.inst(id.value(), "1");
    EXPECT_NEAR(mid.placement.position.x(), 10.0 + 10.0 * std::sin(phi), 1e-9);
    EXPECT_NEAR(mid.placement.position.y(), 10.0 - 10.0 * std::cos(phi), 1e-9);
    EXPECT_LT((mid.placement.rotationMatrix() - rz(phi)).cwiseAbs().maxCoeff(), 1e-9);
    const Occurrence& end = rig.inst(id.value(), "2");
    EXPECT_NEAR(end.placement.position.x(), 20.0, 1e-9);
    EXPECT_NEAR(end.placement.position.y(), 10.0, 1e-9);
    // The tangent turned by 90° about Z along the quarter arc.
    EXPECT_LT((end.placement.rotationMatrix() - rz(kPi / 2)).cwiseAbs().maxCoeff(), 1e-9);
    // A step that does not fit is refused.
    spec.count = 6;
    spec.step = 10.0;
    spec.offset = 0.0;
    auto bad = rig.doc.addCurvePattern(spec);
    ASSERT_FALSE(bad.ok());
    EXPECT_NE(bad.error().message.find("too short"), std::string::npos);
}

TEST(CurvePattern, TranslationOnlyWithoutOrientation) {
    Rig rig({0, 0, 0});
    CurvePatternSpec spec;
    spec.seed = rig.seed;
    spec.curve.segments = {CurveSegment::arc({0, 20, 0}, Vec3::UnitZ(), {0, 0, 0}, kPi)};
    spec.count = 3;
    spec.orient = false;
    auto id = rig.doc.addCurvePattern(spec);
    ASSERT_TRUE(id.ok()) << id.error().message;
    // Half circle R = 20 about (0, 20): points at angles -90°, 0°, 90° from the center.
    expectVecNear(rig.inst(id.value(), "1").placement.position, Vec3(20, 20, 0), 1e-9);
    expectVecNear(rig.inst(id.value(), "2").placement.position, Vec3(0, 40, 0), 1e-9);
    EXPECT_LT(rig.inst(id.value(), "2").placement.rotation.angularDistance(Quat::Identity()), 1e-12);
}

// ---------------------------------------------------------------- points and table

TEST(PointsPattern, InstancesAtThePointsAndTheSeedPointIsSkipped) {
    Rig rig({5, 5, 0});
    PointsPatternSpec spec;
    spec.seed = rig.seed;
    spec.points = {{{5, 5, 0}, std::nullopt}, {{20, 5, 0}, std::nullopt}, {{20, 30, 7}, std::nullopt}};
    auto id = rig.doc.addPointsPattern(spec);
    ASSERT_TRUE(id.ok()) << id.error().message;
    ASSERT_EQ(rig.doc.patterns().front().instances.size(), 2u);  // the first point is the seed itself
    expectVecNear(rig.inst(id.value(), "p1").placement.position, Vec3(20, 5, 0), 1e-12);
    expectVecNear(rig.inst(id.value(), "p2").placement.position, Vec3(20, 30, 7), 1e-12);
}

TEST(PointsPattern, VertexOfAPartAndReferenceFrame) {
    AssemblyDocument doc{"Verts"};
    const DefinitionId bd = doc.addPart("Block", {box(0, 0, 0, 40, 20, 10), nullptr}).value();
    // The reference is rotated by 90° about Z and shifted: points are given in its frame.
    Transform refPose = Transform::fromAxisAngle(Vec3::UnitZ(), kPi / 2, {100, 0, 0});
    const OccurrenceId ref = doc.addOccurrence(bd, refPose).value();
    ASSERT_TRUE(doc.setFixed(ref, true).ok());
    const DefinitionId pd = doc.addPart("Pin", {cylinder(0, 0, 0, 2, 6), nullptr}).value();
    const OccurrenceId seed = doc.addOccurrence(pd, Transform::fromTranslation({100, 0, 10})).value();  // at the ref origin (z = 10)
    // Vertex (40, 20, 10) of the block, in the world: Rz(90°)·(40,20,10) + (100,0,0) = (80, 40, 10).
    std::optional<std::uint32_t> vi;
    const auto& verts = doc.definition(bd).topology->vertices();
    for (std::uint32_t i = 0; i < verts.size(); ++i)
        if ((Vec3(verts[i].point[0], verts[i].point[1], verts[i].point[2]) - Vec3(40, 20, 10)).norm() < 1e-9) vi = i;
    ASSERT_TRUE(vi.has_value());
    PointsPatternSpec spec;
    spec.seed = seed;
    spec.reference = ref;
    PatternPoint a;
    a.position = Vec3(10, 0, 0);  // in the reference frame (seed anchor at z = 10 there) -> world (100, 10, 0)
    PatternPoint b;
    b.vertex = GeometryRef{{ref}, ElementRef::vertex(*vi), EntityUse::Auto};
    spec.points = {a, b};
    auto id = doc.addPointsPattern(spec);
    ASSERT_TRUE(id.ok()) << id.error().message;
    expectVecNear(occAt(doc, doc.patternInstance(id.value(), "p0").value()).placement.position, Vec3(100, 10, 0), 1e-9);
    expectVecNear(occAt(doc, doc.patternInstance(id.value(), "p1").value()).placement.position, Vec3(80, 40, 10), 1e-9);
}

TEST(TablePattern, PlacementsEqualTheTableRows) {
    Rig rig({0, 0, 0});
    TablePatternSpec spec;
    spec.seed = rig.seed;
    spec.rows = {{"a", {10, 0, 0}, {0, 0, 0}}, {"b", {0, 25, 5}, {0, 0, 90}}, {"", {-7, 3, 2}, {30, 45, 60}}};
    auto id = rig.doc.addTablePattern(spec);
    ASSERT_TRUE(id.ok()) << id.error().message;
    ASSERT_EQ(rig.doc.patterns().front().instances.size(), 3u);
    expectVecNear(rig.inst(id.value(), "a").placement.position, Vec3(10, 0, 0), 1e-12);
    expectVecNear(rig.inst(id.value(), "b").placement.position, Vec3(0, 25, 5), 1e-12);
    EXPECT_LT((rig.inst(id.value(), "b").placement.rotationMatrix() - rz(kPi / 2)).cwiseAbs().maxCoeff(), 1e-12);
    // Euler XYZ: R = Rz(60°)·Ry(45°)·Rx(30°), written out independently with the elementary matrices.
    const double cx = std::cos(kPi / 6), sx = std::sin(kPi / 6), cy = std::cos(kPi / 4), sy = std::sin(kPi / 4),
                 cz = std::cos(kPi / 3), sz = std::sin(kPi / 3);
    Mat3 Rx, Ry, Rzz;
    Rx << 1, 0, 0, 0, cx, -sx, 0, sx, cx;
    Ry << cy, 0, sy, 0, 1, 0, -sy, 0, cy;
    Rzz << cz, -sz, 0, sz, cz, 0, 0, 0, 1;
    EXPECT_LT((rig.inst(id.value(), "r2").placement.rotationMatrix() - Rzz * Ry * Rx).cwiseAbs().maxCoeff(), 1e-12);
    expectVecNear(rig.inst(id.value(), "r2").placement.position, Vec3(-7, 3, 2), 1e-12);
    // Repeated keys are refused.
    spec.rows[1].key = "a";
    EXPECT_FALSE(rig.doc.addTablePattern(spec).ok());
}

// ---------------------------------------------------------------- skip and split

TEST(PatternSkip, SkippedInstancesAreNotCreatedAndComeBack) {
    Rig rig;
    LinearPatternSpec spec;
    spec.seed = rig.seed;
    spec.spacing = 10;
    spec.count = 5;
    auto id = rig.doc.addLinearPattern(spec);
    ASSERT_TRUE(id.ok());
    ASSERT_EQ(rig.doc.patterns().front().memberKeys.size(), 4u);
    ASSERT_TRUE(rig.doc.setPatternSkip(id.value(), {"1,0", "3,0"}).ok());
    const ComponentPattern& p = rig.doc.patterns().front();
    EXPECT_EQ(p.instances.size(), 2u);
    EXPECT_EQ(p.memberKeys.size(), 4u);  // the list of members keeps the skipped keys
    EXPECT_FALSE(rig.doc.patternInstance(id.value(), "1,0"));
    expectVecNear(rig.inst(id.value(), "2,0").placement.position, Vec3(20, 0, 0), 1e-12);
    EXPECT_FALSE(rig.doc.setPatternSkip(id.value(), {"9,9"}).ok());
    ASSERT_TRUE(rig.doc.setPatternSkip(id.value(), {}).ok());
    EXPECT_EQ(rig.doc.patterns().front().instances.size(), 4u);
    // Skip works for the new kinds too (a table with a skipped row).
    TablePatternSpec t;
    t.seed = rig.seed;
    t.rows = {{"x", {1, 0, 0}, {}}, {"y", {2, 0, 0}, {}}};
    t.skip = {"x"};
    auto tid = rig.doc.addTablePattern(t);
    ASSERT_TRUE(tid.ok());
    EXPECT_EQ(rig.doc.patterns().back().instances.size(), 1u);
}

TEST(PatternSplit, WorldPlacementsAreKeptAndMatesSurvive) {
    Rig rig;
    CircularPatternSpec spec;
    spec.seed = rig.seed;
    spec.axisPoint = {0, 0, 0};
    spec.axisDirection = Vec3::UnitZ();
    spec.angleStep = kPi / 3;
    spec.count = 6;
    ASSERT_TRUE(rig.doc.setPlacement(rig.seed, Transform::fromTranslation({40, 0, 0})).ok());
    auto id = rig.doc.addCircularPattern(spec);
    ASSERT_TRUE(id.ok());
    std::vector<Transform> before;
    std::vector<OccurrenceId> ids;
    for (const OccurrenceId o : rig.doc.patterns().front().instances) {
        before.push_back(occAt(rig.doc, o).placement);
        ids.push_back(o);
    }
    // A fixed cover is mated to one instance.
    const DefinitionId cd = rig.doc.addPart("Cover", {box(-3, -3, 4, 6, 6, 3), nullptr}).value();
    const OccurrenceId cover = rig.doc.addOccurrence(cd, Transform::fromTranslation({0, 0, 0})).value();
    GeometryRef instFace = faceRef(ids[1], horizontalFace(box(-2, -2, -2, 4, 4, 4), 2, 1));
    GeometryRef coverFace = faceRef(cover, horizontalFace(box(-3, -3, 4, 6, 6, 3), 4, -1));
    ASSERT_TRUE(rig.doc.addMate(MateSpec::coincident(coverFace, instFace, Alignment::AntiAligned)).ok());
    ASSERT_TRUE(rig.doc.solve().ok());
    for (std::size_t i = 0; i < ids.size(); ++i) before[i] = occAt(rig.doc, ids[i]).placement;

    auto split = rig.doc.explodePattern(id.value());
    ASSERT_TRUE(split.ok()) << split.error().message;
    EXPECT_EQ(split.value(), ids);
    EXPECT_TRUE(rig.doc.patterns().empty());
    for (std::size_t i = 0; i < ids.size(); ++i) {
        const Occurrence& o = occAt(rig.doc, ids[i]);
        EXPECT_FALSE(o.pattern.has_value());
        EXPECT_LT((o.placement.position - before[i].position).norm(), 1e-9);
        EXPECT_LT(o.placement.rotation.angularDistance(before[i].rotation), 1e-9);
    }
    EXPECT_FALSE(rig.doc.mates().front().broken());
    EXPECT_FALSE(rig.doc.mates().front().spec.b.instance.has_value());
    // The split components are solved as ordinary variables: nothing moves.
    auto r = rig.doc.solve();
    ASSERT_TRUE(r.ok());
    EXPECT_TRUE(r.value().success);
    for (std::size_t i = 0; i < ids.size(); ++i)
        EXPECT_LT((occAt(rig.doc, ids[i]).placement.position - before[i].position).norm(), 1e-8);
    // After the split the instance is free: it can be moved independently.
    ASSERT_TRUE(rig.doc.setPlacement(ids[3], Transform::fromTranslation({0, 0, 50})).ok());
}

// ---------------------------------------------------------------- instances as solver variables

// Seed S (free), linear pattern shift 40 along X, rigid mate of the INSTANCE with a fixed plate:
// the seed is determined through the link, in a single pass, and the rank analysis sees it.
TEST(InstanceVariables, InstanceMateConstrainsTheSeedWithoutRepeatedPasses) {
    AssemblyDocument doc{"Dep"};
    const DefinitionId pd = doc.addPart("Plate", {box(0, 0, 0, 200, 50, 10), nullptr}).value();
    const DefinitionId sd = doc.addPart("Post", {cylinder(0, 0, 0, 4, 20), nullptr}).value();
    const OccurrenceId plate = doc.addOccurrence(pd, Transform::identity()).value();
    ASSERT_TRUE(doc.setFixed(plate, true).ok());
    const OccurrenceId post = doc.addOccurrence(sd, Transform::fromTranslation({20, 25, 10})).value();
    LinearPatternSpec spec;
    spec.seed = post;
    spec.direction = Vec3::UnitX();
    spec.spacing = 40;
    spec.count = 2;
    const PatternId pid = doc.addLinearPattern(spec).value();
    const OccurrenceId inst = doc.patternInstance(pid, "1,0").value();
    // The instance is pinned (rigid, relative pose kept at addMate: the placed instance pose).
    ASSERT_TRUE(doc.addMate(MateSpec::rigid(plate, inst)).ok());
    // Move the plate: the pinned instance follows it and drags the seed through the link.
    ASSERT_TRUE(doc.setFixed(plate, false).ok());
    ASSERT_TRUE(doc.setFixed(plate, true).ok());
    ASSERT_TRUE(doc.setPlacement(plate, Transform::fromTranslation({0, 0, 7})).ok());
    auto s = doc.solve();
    ASSERT_TRUE(s.ok()) << s.error().message;
    EXPECT_TRUE(s.value().success);
    EXPECT_EQ(s.value().passes, 1);
    EXPECT_TRUE(s.value().patternsConverged);
    expectVecNear(occAt(doc, post).placement.position, Vec3(20, 25, 17), 1e-8);
    expectVecNear(occAt(doc, inst).placement.position, Vec3(60, 25, 17), 1e-8);
    // The seed has no degrees of freedom: it is constrained only through its instance.
    EXPECT_EQ(s.value().totalDof, 0);
}

TEST(InstanceVariables, DraggingAnInstanceMovesTheSeed) {
    Rig rig;
    LinearPatternSpec spec;
    spec.seed = rig.seed;
    spec.direction = Vec3::UnitX();
    spec.spacing = 30;
    spec.count = 2;
    const PatternId pid = rig.doc.addLinearPattern(spec).value();
    const OccurrenceId inst = rig.doc.patternInstance(pid, "1,0").value();
    auto r = rig.doc.drag(inst, Vec3::Zero(), Vec3(30, 0, 25));
    ASSERT_TRUE(r.ok()) << r.error().message;
    expectVecNear(occAt(rig.doc, inst).placement.position, Vec3(30, 0, 25), 1e-3);
    // The seed went along: the instance stays 30 mm from it.
    expectVecNear(occAt(rig.doc, inst).placement.position - occAt(rig.doc, rig.seed).placement.position, Vec3(30, 0, 0), 1e-8);
}

// ---------------------------------------------------------------- mirror

// L-shaped bracket with an off-centre hole: no mirror symmetry about any coordinate plane.
TopoDS_Shape bracket() {
    TopoDS_Shape s = fuse(box(0, 0, 0, 40, 20, 10), box(0, 0, 10, 10, 20, 15));
    return cut(s, cylinder(25, 6, -1, 3, 12));
}

TEST(MirrorComponent, AsymmetricPartBecomesANewMirroredPart) {
    AssemblyDocument doc{"M"};
    const TopoDS_Shape shape = bracket();
    const DefinitionId bd = doc.addPart("Bracket", {shape, nullptr}).value();
    const OccurrenceId occ = doc.addOccurrence(bd, Transform::fromTranslation({10, 0, 0})).value();
    MirrorComponentSpec spec;
    spec.occurrence = occ;
    spec.planePoint = Vec3::Zero();
    spec.planeNormal = Vec3::UnitX();
    auto r = doc.mirrorComponent(spec);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value().mode, MirrorMode::NewPart);
    EXPECT_TRUE(r.value().autoSelected);
    EXPECT_TRUE(r.value().newDefinition);
    EXPECT_EQ(r.value().orientation, -1);
    ASSERT_TRUE(doc.definition(r.value().definition).mirror.has_value());
    EXPECT_EQ(doc.definition(r.value().definition).mirror->source, bd);
    auto placed = doc.placedParts();
    ASSERT_TRUE(placed.ok());
    ASSERT_EQ(placed.value().size(), 2u);
    const PlacedOccurrence& orig = placed.value()[0];
    const PlacedOccurrence& mirr = placed.value()[1];
    // Same volume.
    EXPECT_NEAR(volumeOf(mirr.shape), volumeOf(orig.shape), 1e-6 * volumeOf(orig.shape));
    // The world shape is the reflection of the original about the plane x = 0: the vertex set.
    std::vector<Vec3> reflected;
    for (const Vec3& v : vertices(orig.shape)) reflected.push_back(Vec3(-v.x(), v.y(), v.z()));
    EXPECT_TRUE(sameSet(vertices(mirr.shape), reflected, 1e-7));
    // Opposite orientation: the corner triple (10,0,0) + (40,0,0), (0,20,0), (0,0,10) has
    // det = +8000 before and -8000 after (the reflected vertices of the same triple).
    const Vec3 c(10, 0, 0), ex(40, 0, 0), ey(0, 20, 0), ez(0, 0, 10);
    Eigen::Matrix3d before, after;
    before << ex, ey, ez;
    const auto refl = [](const Vec3& v) { return Vec3(-v.x(), v.y(), v.z()); };
    const std::vector<Vec3> mv = vertices(mirr.shape);
    const auto has = [&](const Vec3& v) {
        return std::any_of(mv.begin(), mv.end(), [&](const Vec3& o) { return (o - v).norm() < 1e-7; });
    };
    ASSERT_TRUE(has(refl(c)) && has(refl(c + ex)) && has(refl(c + ey)) && has(refl(c + ez)));
    after << (refl(c + ex) - refl(c)), (refl(c + ey) - refl(c)), (refl(c + ez) - refl(c));
    EXPECT_NEAR(before.determinant(), 8000.0, 1e-9);
    EXPECT_NEAR(after.determinant(), -8000.0, 1e-9);
    // The same part mirrored again about another plane reuses the mirrored definition.
    MirrorComponentSpec again = spec;
    again.planePoint = Vec3(0, 100, 0);
    again.planeNormal = Vec3::UnitY();
    auto r2 = doc.mirrorComponent(again);
    ASSERT_TRUE(r2.ok());
    EXPECT_FALSE(r2.value().newDefinition);
    EXPECT_EQ(r2.value().definition, r.value().definition);
}

TEST(MirrorComponent, SymmetricPartIsARotatedCopyOfTheSameDefinition) {
    AssemblyDocument doc{"M"};
    const TopoDS_Shape shape = box(-20, -10, -5, 40, 20, 10);
    const DefinitionId bd = doc.addPart("Block", {shape, nullptr}).value();
    const Transform pose = Transform::fromAxisAngle(Vec3(1, 2, 3), 0.7, {30, 5, 8});
    const OccurrenceId occ = doc.addOccurrence(bd, pose).value();
    MirrorComponentSpec spec;
    spec.occurrence = occ;
    spec.planePoint = Vec3(10, 0, 0);
    spec.planeNormal = Vec3(1, 1, 0);
    auto r = doc.mirrorComponent(spec);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value().mode, MirrorMode::RotatedCopy);
    EXPECT_FALSE(r.value().newDefinition);
    EXPECT_EQ(r.value().definition, bd);
    EXPECT_EQ(doc.definitions().size(), 2u);  // root + the block
    const Mat3 Rn = occAt(doc, r.value().occurrence).placement.rotationMatrix();
    EXPECT_NEAR(Rn.determinant(), 1.0, 1e-12);  // a proper rotation of the same part
    auto placed = doc.placedParts();
    ASSERT_TRUE(placed.ok());
    ASSERT_EQ(placed.value().size(), 2u);
    // The copy occupies the reflection of the original about the plane (n = (1,1,0)/√2 through (10,0,0)).
    const Vec3 n = spec.planeNormal.normalized();
    std::vector<Vec3> reflected;
    for (const Vec3& v : vertices(placed.value()[0].shape)) reflected.push_back(v - 2.0 * n * n.dot(v - spec.planePoint));
    EXPECT_TRUE(sameSet(vertices(placed.value()[1].shape), reflected, 1e-7));
    EXPECT_NEAR(volumeOf(placed.value()[1].shape), volumeOf(placed.value()[0].shape), 1e-6);
}

TEST(MirrorComponent, RotatedCopyOfAnAsymmetricPartIsRefused) {
    AssemblyDocument doc{"M"};
    const DefinitionId bd = doc.addPart("Bracket", {bracket(), nullptr}).value();
    const OccurrenceId occ = doc.addOccurrence(bd, Transform::identity()).value();
    MirrorComponentSpec spec;
    spec.occurrence = occ;
    spec.mode = MirrorMode::RotatedCopy;
    auto r = doc.mirrorComponent(spec);
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::InvalidInput);
    EXPECT_NE(r.error().message.find("is not symmetric"), std::string::npos);
    spec.occurrence = 999;
    EXPECT_FALSE(doc.mirrorComponent(spec).ok());
}

TEST(MirrorComponent, NewPartIsLinkedThroughADerivedPartDocument) {
    // A part document with a bracket; the mirrored part is a DerivedPart with the mirror option.
    m::PartDocument part(m::partRegistry());
    bendcore::modeling::testutil::add(part, {"Box", "Body", "", {{"length", "40"}, {"width", "20"}, {"height", "10"}}, {}, {}, false});
    part.rebuild();
    auto json = part.toJson();
    ASSERT_TRUE(json.ok());
    auto data = partDataFromDocument(part);
    ASSERT_TRUE(data.ok()) << data.error().message;
    data.value().document = std::make_shared<const std::string>(json.value());
    AssemblyDocument doc{"M"};
    const DefinitionId bd = doc.addPart("Box", data.value()).value();
    const OccurrenceId occ = doc.addOccurrence(bd, Transform::fromTranslation({5, 0, 0})).value();
    MirrorComponentSpec spec;
    spec.occurrence = occ;
    spec.mode = MirrorMode::NewPart;
    spec.registry = m::partRegistry();
    auto r = doc.mirrorComponent(spec);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_TRUE(r.value().derived);
    EXPECT_EQ(r.value().orientation, -1);
    const Definition& d = doc.definition(r.value().definition);
    ASSERT_TRUE(d.mirror.has_value());
    EXPECT_FALSE(d.mirror->document.empty());
    EXPECT_NE(d.mirror->document.find("DerivedPart"), std::string::npos);
    EXPECT_NEAR(volumeOf(d.shape), 40.0 * 20.0 * 10.0, 1e-6);
    // The file round trip keeps the link and the geometry.
    auto text = doc.toJson();
    ASSERT_TRUE(text.ok());
    auto loaded = AssemblyDocument::fromJson(text.value(), LoadOptions{});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    const Definition& ld = loaded.value().document.definition(r.value().definition);
    ASSERT_TRUE(ld.mirror.has_value());
    EXPECT_EQ(*ld.mirror, *d.mirror);
    EXPECT_NEAR(volumeOf(ld.shape), 8000.0, 1e-6);
}

// ---------------------------------------------------------------- history and format

TEST(PatternsLevel2, UndoRedoOfEveryStep) {
    AssemblyDocument d{"H"};
    const DefinitionId bd = d.addPart("Bracket", {bracket(), nullptr}).value();
    const OccurrenceId seed = d.addOccurrence(bd, Transform::fromTranslation({30, 0, 0})).value();
    AssemblyHistory h{std::move(d)};
    ChainPatternSpec chain;
    chain.seed = seed;
    chain.curve.segments = {CurveSegment::arc({0, 0, 0}, Vec3::UnitZ(), {30, 0, 0}, 2.0 * kPi)};
    chain.count = 6;
    auto id = h.addChainPattern(chain);
    ASSERT_TRUE(id.ok()) << id.error().message;
    EXPECT_EQ(h.undoLabel(), "Chain pattern");
    EXPECT_EQ(h.document().topLevel().size(), 6u);
    ASSERT_TRUE(h.setPatternSkip(id.value(), {"2"}).ok());
    EXPECT_EQ(h.document().topLevel().size(), 5u);
    auto split = h.explodePattern(id.value());
    ASSERT_TRUE(split.ok());
    EXPECT_TRUE(h.document().patterns().empty());
    MirrorComponentSpec mirror;
    mirror.occurrence = seed;
    auto mr = h.mirrorComponent(mirror);
    ASSERT_TRUE(mr.ok()) << mr.error().message;
    EXPECT_EQ(h.undoLabel(), "Mirror component");
    const std::size_t withMirror = h.document().topLevel().size();
    ASSERT_TRUE(h.undo().ok());  // mirror
    EXPECT_EQ(h.document().topLevel().size(), withMirror - 1);
    EXPECT_EQ(h.document().definitions().size(), 2u);  // the mirrored definition is gone with the step
    ASSERT_TRUE(h.undo().ok());  // split
    EXPECT_EQ(h.document().patterns().size(), 1u);
    ASSERT_TRUE(h.undo().ok());  // skip
    EXPECT_EQ(h.document().topLevel().size(), 6u);
    ASSERT_TRUE(h.undo().ok());  // pattern
    EXPECT_TRUE(h.document().patterns().empty());
    EXPECT_EQ(h.document().topLevel().size(), 1u);
    ASSERT_TRUE(h.redo().ok());
    EXPECT_EQ(h.document().topLevel().size(), 6u);
}

TEST(PatternsLevel2, FormatVersionNineRoundTripAndMigration) {
    EXPECT_GE(AssemblyDocument::kFormatVersion, 9);
    AssemblyDocument doc{"F"};
    const DefinitionId bd = doc.addPart("Bracket", {bracket(), nullptr}).value();
    const OccurrenceId seed = doc.addOccurrence(bd, Transform::fromTranslation({30, 0, 0})).value();
    const OccurrenceId s2 = doc.addOccurrence(bd, Transform::fromTranslation({0, 0, 50})).value();
    const OccurrenceId s3 = doc.addOccurrence(bd, Transform::fromTranslation({0, 80, 0})).value();
    const OccurrenceId s4 = doc.addOccurrence(bd, Transform::fromTranslation({0, 0, 90})).value();
    ChainPatternSpec chain;
    chain.seed = seed;
    chain.curve.segments = {CurveSegment::arc({0, 0, 0}, Vec3::UnitZ(), {30, 0, 0}, 2.0 * kPi)};
    chain.count = 6;
    chain.alternateAngle = 0.5;
    chain.skip = {"3"};
    ASSERT_TRUE(doc.addChainPattern(chain).ok());
    CurvePatternSpec curve;
    curve.seed = s2;
    curve.curve.segments = {CurveSegment::line({0, 0, 50}, {100, 0, 50})};
    curve.count = 4;
    ASSERT_TRUE(doc.addCurvePattern(curve).ok());
    PointsPatternSpec points;
    points.seed = s3;
    points.points = {{{10, 80, 0}, std::nullopt}, {{20, 90, 0}, std::nullopt}};
    ASSERT_TRUE(doc.addPointsPattern(points).ok());
    TablePatternSpec table;
    table.seed = s4;
    table.rows = {{"u", {5, 5, 90}, {0, 0, 45}}, {"", {9, 9, 90}, {10, 20, 30}}};
    ASSERT_TRUE(doc.addTablePattern(table).ok());
    MirrorComponentSpec mirror;
    mirror.occurrence = s2;
    ASSERT_TRUE(doc.mirrorComponent(mirror).ok());
    auto text = doc.toJson();
    ASSERT_TRUE(text.ok()) << text.error().message;
    EXPECT_NE(text.value().find("\"version\": " + std::to_string(AssemblyDocument::kFormatVersion)), std::string::npos);
    auto loaded = AssemblyDocument::fromJson(text.value(), LoadOptions{});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    EXPECT_FALSE(loaded.value().report.migrated);
    const AssemblyDocument& d = loaded.value().document;
    ASSERT_EQ(d.patterns().size(), 4u);
    EXPECT_EQ(d.patterns()[0].kind, PatternKind::Chain);
    EXPECT_EQ(d.patterns()[0].instances.size(), 4u);  // 5 members, one skipped
    EXPECT_EQ(d.patterns()[0].memberKeys.size(), 5u);
    EXPECT_EQ(std::get<ChainPatternSpec>(d.patterns()[0].spec).skip, std::vector<std::string>{"3"});
    EXPECT_NEAR(std::get<ChainPatternSpec>(d.patterns()[0].spec).alternateAngle, 0.5, 0);
    EXPECT_EQ(d.patterns()[3].keys, (std::vector<std::string>{"u", "r1"}));
    for (const ComponentPattern& p : d.patterns())
        for (std::size_t i = 0; i < p.instances.size(); ++i)
            EXPECT_LT((occAt(d, p.instances[i]).placement.position - occAt(doc, doc.patterns()[&p - &d.patterns()[0]].instances[i]).placement.position).norm(), 1e-9);
    ASSERT_TRUE(d.definition(d.definitions().size() - 1).mirror.has_value());
    // Saving the loaded document and reading it again keeps patterns, keys, skipped members and the link.
    auto again = d.toJson();
    ASSERT_TRUE(again.ok());
    auto reloaded = AssemblyDocument::fromJson(again.value(), LoadOptions{});
    ASSERT_TRUE(reloaded.ok()) << reloaded.error().message;
    ASSERT_EQ(reloaded.value().document.patterns().size(), 4u);
    for (std::size_t i = 0; i < 4; ++i) {
        EXPECT_EQ(reloaded.value().document.patterns()[i].keys, d.patterns()[i].keys);
        EXPECT_EQ(reloaded.value().document.patterns()[i].memberKeys, d.patterns()[i].memberKeys);
    }
    EXPECT_EQ(reloaded.value().document.definitions().back().mirror, d.definitions().back().mirror);
    // A file of the previous version is read and marked as migrated; one of a newer version is refused.
    std::string old = text.value();
    const std::string tag = "\"version\": " + std::to_string(AssemblyDocument::kFormatVersion);
    old.replace(old.find(tag), tag.size(), "\"version\": 8");
    auto migrated = AssemblyDocument::fromJson(old, LoadOptions{});
    ASSERT_TRUE(migrated.ok()) << migrated.error().message;
    EXPECT_TRUE(migrated.value().report.migrated);
    std::string newer = text.value();
    newer.replace(newer.find(tag), tag.size(), "\"version\": " + std::to_string(AssemblyDocument::kFormatVersion + 1));
    auto rejected = AssemblyDocument::fromJson(newer, LoadOptions{});
    ASSERT_FALSE(rejected.ok());
    EXPECT_EQ(rejected.error().code, ErrorCode::Unsupported);
}

}  // namespace
