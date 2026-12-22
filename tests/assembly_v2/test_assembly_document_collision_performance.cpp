// Time of a drag step with collision detection on reference assemblies of 100 and 1000 occurrences
// (docs/qa/PERFORMANCE.md, section 10): a grid of cols x rows blocks 10x10x10 with a pitch of 12 (a gap of
// 2 mm between neighbours), all movable. The mover is the last block of the bottom row. References are by
// construction: a free step reaches its target, a move towards the neighbour stops at the gap, a pushing
// move moves the neighbours by the move minus the gaps.
// Run: ctest -R assembly_document_collision_performance (excluded from the regular run by name).

#include "assembly_document_helpers.hpp"

#include <bendcore/assembly_v2/collision.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <vector>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;

namespace {

constexpr double kPitch = 12.0, kSize = 10.0;

template <typename Fn>
double milliseconds(Fn&& fn) {
    const auto t0 = std::chrono::steady_clock::now();
    fn();
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

double median(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

void runCase(int cols, int rows) {
    AssemblyDocument doc("Collision" + std::to_string(cols * rows));
    const DefinitionId def = doc.addPart("Block", {box(0, 0, 0, kSize, kSize, kSize), nullptr}).value();
    std::vector<OccurrenceId> ids;
    for (int n = 0; n < cols * rows; ++n) {
        const Vec3 p(kPitch * (n % cols), kPitch * (n / cols), 0);
        ids.push_back(doc.addOccurrence(def, Transform::fromTranslation(p), "B" + std::to_string(n)).value());
    }
    const std::size_t occurrences = doc.topLevel().size();
    ASSERT_EQ(occurrences, static_cast<std::size_t>(cols * rows));
    const OccurrenceId mover = ids[cols - 1];  // bottom row, last column
    const double startX = kPitch * (cols - 1);

    CollisionScene scene;
    const double tBuild = milliseconds([&] {
        auto s = CollisionScene::build(doc);
        ASSERT_TRUE(s.ok()) << s.error().message;
        scene = std::move(s.value());
    });
    std::vector<CollisionContact> baseline;
    const double tBaseline = milliseconds([&] {
        auto r = scene.findContacts();
        ASSERT_TRUE(r.ok());
        baseline = std::move(r.value());
    });
    EXPECT_TRUE(baseline.empty());  // gaps of 2 mm

    // Free steps: 0.5 mm outwards, 20 steps (stop mode, one substep each).
    CollisionMoveOptions o;
    o.mode = CollisionMode::Stop;
    std::vector<double> free;
    for (int k = 1; k <= 20; ++k) {
        free.push_back(milliseconds([&] {
            auto r = moveWithCollision(doc, scene, {mover}, Vec3::Zero(), Vec3(startX + 0.5 * k, 0, 0), o);
            ASSERT_TRUE(r.ok()) << r.error().message;
            EXPECT_FALSE(r.value().blocked);
        }));
    }
    EXPECT_NEAR(occAt(doc, mover).placement.position.x(), startX + 10.0, 1e-9);

    // Stop at the neighbour: back past the start towards the previous block (gap 2 from the start position).
    double tStop = 0.0;
    {
        AssemblyDocument d2 = doc;
        ASSERT_TRUE(d2.setPlacement(mover, Transform::fromTranslation(Vec3(startX, 0, 0))).ok());
        auto s2 = CollisionScene::build(d2);
        ASSERT_TRUE(s2.ok());
        tStop = milliseconds([&] {
            auto r = moveWithCollision(d2, s2.value(), {mover}, Vec3::Zero(), Vec3(startX - 6.0, 0, 0), o);
            ASSERT_TRUE(r.ok()) << r.error().message;
            EXPECT_TRUE(r.value().blocked);
        });
        EXPECT_NEAR(occAt(d2, mover).placement.position.x(), startX - 2.0, 2e-5);
    }

    // Pushing: the move of 5 mm towards the neighbours moves the first by 3 and the second by 1.
    double tPush = 0.0;
    {
        AssemblyDocument d3 = doc;
        ASSERT_TRUE(d3.setPlacement(mover, Transform::fromTranslation(Vec3(startX, 0, 0))).ok());
        auto s3 = CollisionScene::build(d3);
        ASSERT_TRUE(s3.ok());
        CollisionMoveOptions po;
        po.mode = CollisionMode::Off;
        po.physical = true;
        tPush = milliseconds([&] {
            auto r = moveWithCollision(d3, s3.value(), {mover}, Vec3::Zero(), Vec3(startX - 5.0, 0, 0), po);
            ASSERT_TRUE(r.ok()) << r.error().message;
            EXPECT_FALSE(r.value().blocked);
            EXPECT_EQ(r.value().pushed.size(), 2u);
        });
        EXPECT_NEAR(occAt(d3, ids[cols - 2]).placement.position.x(), kPitch * (cols - 2) - 3.0, 2e-5);
        EXPECT_NEAR(occAt(d3, ids[cols - 3]).placement.position.x(), kPitch * (cols - 3) - 1.0, 2e-5);
        EXPECT_NEAR(occAt(d3, ids[cols - 4]).placement.position.x(), kPitch * (cols - 4), 1e-9);
    }

    std::printf("collision %4zu occurrences: scene %8.1f ms, all pairs %8.1f ms, free step %7.2f ms (median of 20), stop %8.1f ms, push %8.1f ms\n",
                occurrences, tBuild, tBaseline, median(free), tStop, tPush);
    EXPECT_LT(median(free), 2000.0);
    EXPECT_LT(tStop, 20000.0);
    EXPECT_LT(tPush, 20000.0);
}

}  // namespace

TEST(AssemblyCollisionPerformance, Occurrences100) { runCase(10, 10); }
TEST(AssemblyCollisionPerformance, Occurrences1000) { runCase(40, 25); }
