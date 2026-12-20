// Sketch blocks (B1): make a block of entities, insert, explode, renumbering after removals.
// References: the curves of the block instance equal the curves it was made from (positions and
// radii at 1e-9), a rotated instance equals the analytic rotation, an exploded instance equals the
// instance curve by curve. docs/modeling/SKETCH.md, "Блоки эскиза".

#include <bendcore/modeling/sketch_blocks.hpp>
#include <bendcore/modeling/sketch_system.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>

using namespace bendcore::modeling;
namespace sketch2d = bendcore::sketch2d;

namespace {

constexpr double kPi = std::numbers::pi;

std::vector<double> numbers(const SketchData& d) {
    std::vector<double> v;
    for (const std::string* s : sketchExpressions(d)) v.push_back(std::stod(*s));
    return v;
}

struct Solved {
    SketchSystem sys;
    sketch2d::Report report;
    std::vector<SketchCurve> curves;
};

Solved solve(const SketchData& d) {
    auto in = sketchSystemInput(d, numbers(d));
    EXPECT_TRUE(in) << (in ? "" : in.error().message);
    auto built = buildSketchSystem(in.value());
    EXPECT_TRUE(built) << (built ? "" : built.error().message);
    Solved s{std::move(built).value(), {}, {}};
    s.report = solveSketchSystem(s.sys);
    auto c = sketchSystemCurves(s.sys, 1e-9);
    EXPECT_TRUE(c) << (c ? "" : c.error().message);
    s.curves = c.value();
    return s;
}

const SketchCurve* find(const Solved& s, SketchEntityId id) {
    for (const auto& c : s.curves) {
        if (c.id == id) return &c;
    }
    return nullptr;
}

// Triangle (entities 1-3, points 0-2), circle (entity 4, centre point 3) and a fixed frame
// (entities 5-8, points 4-7) as the rest of the sketch.
SketchData sample() {
    SketchBuilder b;
    const int a = b.point("10", "10"), c = b.point("22", "10"), d = b.point("16", "22");
    b.line(a, c);
    b.line(c, d);
    b.line(d, a);
    const int o = b.point("30", "14");
    b.circle(o, "3");
    b.fixedPolygon({{"0", "0"}, {"60", "0"}, {"60", "40"}, {"0", "40"}});
    b.constrain(SketchConstraintType::Horizontal, a, c);
    b.constrain(SketchConstraintType::Distance, a, c, "12");
    b.constrain(SketchConstraintType::DistanceX, 4, a, "10");
    return b.build();
}

}  // namespace

TEST(SketchBlocks, MakeBlockKeepsTheGeometryAndDropsInnerConstraints) {
    // The tie of the triangle to the frame (DistanceX from point 4) goes across the border: error.
    SketchData d = sample();
    Solved s = solve(d);
    ASSERT_TRUE(s.report.converged);
    auto bad = makeSketchBlock(d, s.sys, {1, 2, 3}, "tri");
    ASSERT_FALSE(bad);
    EXPECT_NE(bad.error().message.find("constraint 3"), std::string::npos) << bad.error().message;
    d.constraints.pop_back();
    s = solve(d);
    auto made = makeSketchBlock(d, s.sys, {1, 2, 3, 4}, "part");
    ASSERT_TRUE(made) << made.error().message;
    const BlockEditResult& m = made.value();
    EXPECT_EQ(m.droppedConstraints, 2);  // Horizontal and Distance inside the block
    ASSERT_EQ(m.data.blocks.size(), 1u);
    EXPECT_EQ(m.data.blocks[0].name, "part");
    EXPECT_EQ(m.data.blocks[0].points.size(), 4u);
    EXPECT_EQ(m.data.blocks[0].geometry.size(), 4u);
    // The frame remained: entities 1..4 are the frame now, the instance is the last one.
    EXPECT_EQ(m.data.geometry.size(), 5u);
    EXPECT_EQ(m.entity, 5u);
    EXPECT_EQ(m.data.geometry[4].type, SketchGeometryType::BlockInstance);
    EXPECT_EQ(m.data.constraints.size(), 0u);

    Solved after = solve(m.data);
    ASSERT_TRUE(after.report.converged);
    const int base = 5 * kSketchGroupBase;
    // Instance curves equal the original ones: the triangle's lines and the circle.
    for (int k = 0; k < 3; ++k) {
        const auto* orig = find(s, static_cast<SketchEntityId>(k + 1));
        const auto* inst = find(after, static_cast<SketchEntityId>(base + k + 1));
        ASSERT_TRUE(orig && inst) << k;
        const auto& lo = std::get<LineSegment2d>(orig->geometry);
        const auto& li = std::get<LineSegment2d>(inst->geometry);
        EXPECT_NEAR(lo.start.x, li.start.x, 1e-9);
        EXPECT_NEAR(lo.start.y, li.start.y, 1e-9);
        EXPECT_NEAR(lo.end.x, li.end.x, 1e-9);
        EXPECT_NEAR(lo.end.y, li.end.y, 1e-9);
    }
    const auto& ci = std::get<Circle2d>(find(after, static_cast<SketchEntityId>(base + 4))->geometry);
    EXPECT_NEAR(ci.center.x, 30, 1e-9);
    EXPECT_NEAR(ci.center.y, 14, 1e-9);
    EXPECT_NEAR(ci.radius, 3, 1e-9);
    EXPECT_EQ(after.report.dof, 2) << "origin of the instance only: the angle and the scale are numbers";
}

TEST(SketchBlocks, InsertedInstanceIsRotatedAndScaledAnalytically) {
    SketchData d = sample();
    d.constraints.clear();
    Solved s = solve(d);
    auto made = makeSketchBlock(d, s.sys, {1, 2, 3}, "tri", Point2{10, 10});
    ASSERT_TRUE(made) << made.error().message;
    auto ins = insertSketchBlock(made.value().data, 0, {100, 50}, 90.0, 2.0);
    ASSERT_TRUE(ins) << ins.error().message;
    Solved r = solve(ins.value().data);
    ASSERT_TRUE(r.report.converged);
    const int base = static_cast<int>(ins.value().entity) * kSketchGroupBase;
    // Block-local points of the triangle: (0,0), (12,0), (6,12); rotated by 90° and scaled by 2.
    const auto& l1 = std::get<LineSegment2d>(find(r, static_cast<SketchEntityId>(base + 1))->geometry);
    EXPECT_NEAR(l1.start.x, 100, 1e-9);
    EXPECT_NEAR(l1.start.y, 50, 1e-9);
    EXPECT_NEAR(l1.end.x, 100, 1e-9);        // (12, 0) -> (0, 12) -> x2 -> (0, 24)
    EXPECT_NEAR(l1.end.y, 50 + 24, 1e-9);
    const auto& l2 = std::get<LineSegment2d>(find(r, static_cast<SketchEntityId>(base + 2))->geometry);
    EXPECT_NEAR(l2.end.x, 100 - 2 * 12, 1e-9);  // (6, 12) -> (-12, 6) -> x2
    EXPECT_NEAR(l2.end.y, 50 + 2 * 6, 1e-9);
    EXPECT_FALSE(insertSketchBlock(made.value().data, 5, {0, 0}));
    EXPECT_FALSE(insertSketchBlock(made.value().data, 0, {0, 0}, 0, 0.0));
}

TEST(SketchBlocks, ExplodeGivesTheInstanceCurvesAndRemapsConstraints) {
    SketchData d = sample();
    d.constraints.clear();
    Solved s = solve(d);
    auto made = makeSketchBlock(d, s.sys, {1, 2, 3, 4}, "part");
    ASSERT_TRUE(made);
    SketchData data = made.value().data;
    const SketchEntityId inst = made.value().entity;
    data.geometry[inst - 1].angle = "30";
    // Fix the instance: its corner (block point 0) 5 to the right of frame point 0, 8 above.
    const int corner = static_cast<int>(inst) * kSketchGroupBase;
    data.constraints.push_back({SketchConstraintType::DistanceX, 0, corner, -1, "25", false});
    data.constraints.push_back({SketchConstraintType::DistanceY, 0, corner, -1, "8", false});
    // Reference distance from frame point 2 to the second point of the instance: remapped by the
    // explosion, measured value unchanged.
    data.constraints.push_back({SketchConstraintType::Distance, 2, corner + 1, -1, "0", true});
    Solved before = solve(data);
    ASSERT_TRUE(before.report.converged);
    EXPECT_TRUE(before.report.conflicting.empty());
    auto ex = explodeSketchBlock(data, before.sys, inst);
    ASSERT_TRUE(ex) << ex.error().message;
    const BlockEditResult& e = ex.value();
    EXPECT_EQ(e.created.size(), 4u);
    EXPECT_EQ(e.data.geometry.size(), 8u);   // 4 frame + 4 exploded
    for (const auto& g : e.data.geometry) EXPECT_NE(g.type, SketchGeometryType::BlockInstance);
    Solved afterSolve = solve(e.data);
    ASSERT_TRUE(afterSolve.report.converged);
    EXPECT_TRUE(afterSolve.report.conflicting.empty());
    // The exploded entities are free: 3 lines (6) + circle (3) - 2 (the corner dimensions) + 2 (the origin
    // point of the removed instance stays as a free point) = 9.
    EXPECT_EQ(afterSolve.report.dof, 9);
    const double measuredBefore = before.sys.bs.sketch().constraint_value(before.sys.tags[2]);
    EXPECT_GT(measuredBefore, 10.0);
    EXPECT_NEAR(afterSolve.sys.bs.sketch().constraint_value(afterSolve.sys.tags[2]), measuredBefore, 1e-9);
    EXPECT_EQ(e.data.constraints[2].b, e.points[1]) << "the group point became the exploded point";
    for (int k = 0; k < 3; ++k) {
        const auto& li = std::get<LineSegment2d>(find(before, static_cast<SketchEntityId>(static_cast<int>(inst) * kSketchGroupBase + k + 1))->geometry);
        const auto& lo = std::get<LineSegment2d>(find(afterSolve, e.created[static_cast<std::size_t>(k)])->geometry);
        EXPECT_NEAR(li.start.x, lo.start.x, 1e-9);
        EXPECT_NEAR(li.start.y, lo.start.y, 1e-9);
        EXPECT_NEAR(li.end.x, lo.end.x, 1e-9);
        EXPECT_NEAR(li.end.y, lo.end.y, 1e-9);
    }
    // The constraints now reference ordinary numbers: no group ids remain.
    for (const auto& c : e.data.constraints) {
        EXPECT_LT(c.a, kSketchGroupBase);
        EXPECT_LT(c.b, kSketchGroupBase);
    }
    EXPECT_FALSE(explodeSketchBlock(e.data, afterSolve.sys, 1));  // a line is not an instance
}

TEST(SketchBlocks, MakeBlockDiagnosesUnsupportedInput) {
    SketchData d = sample();
    d.constraints.clear();
    Solved s = solve(d);
    EXPECT_FALSE(makeSketchBlock(d, s.sys, {}, "x"));
    EXPECT_FALSE(makeSketchBlock(d, s.sys, {1}, ""));
    EXPECT_FALSE(makeSketchBlock(d, s.sys, {99}, "x"));
    auto fixedFrame = makeSketchBlock(d, s.sys, {5}, "x");
    ASSERT_FALSE(fixedFrame);
    EXPECT_NE(fixedFrame.error().message.find("fixed"), std::string::npos) << fixedFrame.error().message;
    // Two of the three triangle sides: their common point is shared with the third side.
    auto shared = makeSketchBlock(d, s.sys, {1, 2}, "x");
    ASSERT_FALSE(shared);
    EXPECT_NE(shared.error().message.find("shared"), std::string::npos) << shared.error().message;
}

TEST(SketchBlocks, EraseRenumbersEveryReference) {
    SketchBuilder b;
    const int p0 = b.point("0", "0"), p1 = b.point("10", "0"), p2 = b.point("10", "10"), p3 = b.point("0", "10");
    const auto l1 = b.line(p0, p1), l2 = b.line(p1, p2), l3 = b.line(p2, p3), l4 = b.line(p3, p0);
    (void)l1;
    b.constrain(SketchConstraintType::Distance, p0, p1, "10");              // 1
    const int master = b.constrain(SketchConstraintType::Distance, p1, p2, "10");  // 2
    b.constrain(SketchConstraintType::EqualLength, static_cast<int>(l3), static_cast<int>(l4));  // 3
    b.constrain(SketchConstraintType::OffsetDistance, static_cast<int>(l3), static_cast<int>(l4), "0", master);  // 4
    SketchData d = b.build();
    d.regions = {static_cast<SketchEntityId>(l2), static_cast<SketchEntityId>(l4)};
    SketchRenumbering map;
    // Remove constraint 1 only: the OffsetDistance master (2) becomes 1.
    auto r = eraseFromSketch(d, {}, {}, {0}, &map);
    ASSERT_TRUE(r) << r.error().message;
    EXPECT_EQ(r.value().constraints.size(), 3u);
    EXPECT_EQ(r.value().constraints[2].c, 1);
    EXPECT_EQ(map.constraint[2], 1);
    // Removing the master itself is an error that names the constraint.
    auto bad = eraseFromSketch(d, {}, {}, {1});
    ASSERT_FALSE(bad);
    EXPECT_NE(bad.error().message.find("constraint 4"), std::string::npos) << bad.error().message;
    // Removing line 1 renumbers lines and regions; its points stay; constraints on it must go too.
    auto gone = eraseFromSketch(d, {}, {0}, {});
    ASSERT_TRUE(gone);
    EXPECT_EQ(gone.value().geometry.size(), 3u);
    EXPECT_EQ(gone.value().constraints[2].a, 2);   // line 3 -> 2
    EXPECT_EQ(gone.value().constraints[2].b, 3);   // line 4 -> 3
    EXPECT_EQ(gone.value().regions, (std::vector<SketchEntityId>{1, 3}));
    // A removed point used by a line is an error.
    EXPECT_FALSE(eraseFromSketch(d, {0}, {}, {}));
}
