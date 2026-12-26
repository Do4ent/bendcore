// Links of dependent components (pattern instances) in the solver (docs/assembly/SOLVER.md, 2.10):
// the analytic Jacobian against central differences, residual zero on a consistent configuration,
// solution of an instance mate by moving the seed, and the rank analysis that sees the link.

#include "test_helpers.hpp"

#include <bendcore/assembly_v2/assembly.hpp>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;

namespace {

using Vec6 = Eigen::Matrix<double, 6, 1>;

// Jacobian block by central differences of the residual in the variable (dt, ω) of one pose.
Eigen::Matrix<double, kLinkEquations, 6> numeric(const Link& link, const std::array<Transform, 3>& poses, int which) {
    Eigen::Matrix<double, kLinkEquations, 6> J;
    const double h = 1e-6;
    for (int k = 0; k < 6; ++k) {
        Vec6 dx = Vec6::Zero();
        dx(k) = h;
        auto plus = poses, minus = poses;
        plus[which] = applyIncrement(poses[which], dx);
        minus[which] = applyIncrement(poses[which], -dx);
        const auto rp = evaluateLink(link, plus[0], plus[1], plus[2]).residual;
        const auto rm = evaluateLink(link, minus[0], minus[1], minus[2]).residual;
        J.col(k) = (rp - rm) / (2.0 * h);
    }
    return J;
}

TEST(LinkJacobian, MatchesCentralDifferencesWithAndWithoutReference) {
    std::mt19937 rng(7);
    for (int trial = 0; trial < 40; ++trial) {
        Link link;
        link.relative = randomPose(rng, 60);
        const bool withRef = trial % 2 == 0;
        if (withRef) link.reference = 2;
        const std::array<Transform, 3> poses = {randomPose(rng, 80), randomPose(rng, 80), randomPose(rng, 80)};
        const LinkEvaluation ev = evaluateLink(link, poses[0], poses[1], poses[2]);
        EXPECT_LT((ev.jacobianDependent - numeric(link, poses, 0)).cwiseAbs().maxCoeff(), 1e-6) << trial;
        EXPECT_LT((ev.jacobianSeed - numeric(link, poses, 1)).cwiseAbs().maxCoeff(), 1e-6) << trial;
        if (withRef) EXPECT_LT((ev.jacobianReference - numeric(link, poses, 2)).cwiseAbs().maxCoeff(), 1e-5) << trial;
        else EXPECT_EQ(ev.jacobianReference.cwiseAbs().maxCoeff(), 0.0);
    }
}

TEST(LinkJacobian, ResidualVanishesAtTheTargetPose) {
    std::mt19937 rng(11);
    for (int trial = 0; trial < 20; ++trial) {
        Link link;
        link.relative = randomPose(rng, 60);
        if (trial % 2) link.reference = 2;
        const Transform seed = randomPose(rng, 80), ref = randomPose(rng, 80);
        const Transform target = linkTarget(link, seed, ref);
        EXPECT_LT(evaluateLink(link, target, seed, ref).residual.cwiseAbs().maxCoeff(), 1e-12);
        // Independent formula: P_d = P_r L P_r⁻¹ P_s on 4x4 matrices.
        Eigen::Matrix4d Pr = Eigen::Matrix4d::Identity(), L = Eigen::Matrix4d::Identity(), Ps = Eigen::Matrix4d::Identity();
        const auto fill = [](const Transform& t, Eigen::Matrix4d& m) {
            m.topLeftCorner<3, 3>() = t.rotationMatrix();
            m.topRightCorner<3, 1>() = t.position;
        };
        fill(link.relative, L);
        fill(seed, Ps);
        if (link.reference) fill(ref, Pr);
        const Eigen::Matrix4d expected = Pr * L * Pr.inverse() * Ps;
        EXPECT_LT((expected.topRightCorner<3, 1>() - target.position).norm(), 1e-9);
        EXPECT_LT((expected.topLeftCorner<3, 3>() - target.rotationMatrix()).cwiseAbs().maxCoeff(), 1e-12);
    }
}

// Ground (fixed), seed S at x = 0, instance D = L·S with L = shift by 30 along X. A point-plane
// mate pins D to the plane x = 70, so the seed has to move to x = 40.
TEST(LinkSolve, InstanceMateMovesTheSeed) {
    Assembly a;
    const ComponentId ground = a.addComponent("ground", Transform::identity(), true);
    const ComponentId seed = a.addComponent("seed", Transform::identity());
    const ComponentId inst = a.addComponent("inst", Transform::fromTranslation({30, 0, 0}));
    Link l;
    l.dependent = inst;
    l.seed = seed;
    l.relative = Transform::fromTranslation({30, 0, 0});
    ASSERT_TRUE(a.addLink(l).ok());
    ASSERT_TRUE(a.addMate(Mate::coincident({inst, Entity::makePoint({0, 0, 0})}, {ground, Entity::makePlane({70, 0, 0}, {1, 0, 0})})).ok());
    const SolveResult r = solve(a);
    ASSERT_TRUE(r.success());
    EXPECT_NEAR(r.poses[seed].position.x(), 40.0, 1e-9);
    EXPECT_NEAR(r.poses[inst].position.x(), 70.0, 1e-9);
    // 12 variables, 6 link rows of rank, 1 mate row: 5 degrees of freedom.
    EXPECT_EQ(r.totalDof, 5);
    ASSERT_EQ(r.subsystems.size(), 1u);
    EXPECT_EQ(r.subsystems[0].links.size(), 1u);
    EXPECT_EQ(r.subsystems[0].mateDiagnostics.at(0).independent, 1);
}

// An instance fixed in space by a rigid mate with the ground fixes the seed through the link: no
// degrees of freedom (the seed alone, without the link, would be free).
TEST(LinkSolve, RankAnalysisSeesTheSeedThroughTheInstance) {
    Assembly a;
    const ComponentId ground = a.addComponent("ground", Transform::identity(), true);
    const ComponentId seed = a.addComponent("seed", Transform::fromTranslation({1, 2, 3}));
    const Transform shift = Transform::fromAxisAngle(Vec3::UnitZ(), deg(90), {10, 0, 0});  // rotation + shift
    const ComponentId inst = a.addComponent("inst", shift * Transform::fromTranslation({1, 2, 3}));
    Link l;
    l.dependent = inst;
    l.seed = seed;
    l.relative = shift;
    ASSERT_TRUE(a.addLink(l).ok());
    Transform want = Transform::fromAxisAngle(Vec3::UnitZ(), deg(90), {100, 50, 0});
    ASSERT_TRUE(a.addMate(Mate::rigid(ground, inst, want)).ok());
    const SolveResult r = solve(a);
    ASSERT_TRUE(r.success());
    EXPECT_EQ(r.totalDof, 0);
    // Independent: D = L·S, so S = L⁻¹·D with D = want.
    const Transform expectedSeed = shift.inverse() * want;
    EXPECT_LT((r.poses[seed].position - expectedSeed.position).norm(), 1e-8);
    EXPECT_LT(r.poses[seed].rotation.angularDistance(expectedSeed.rotation), 1e-9);
}

TEST(LinkSolve, ReferenceIsSolvedThroughTheLink) {
    // The instance is pinned at the seed rotated by 120° about Z; the reference starts tilted by
    // 15° about X, so Q = R_r Rz(120°) R_rᵀ differs from Rz(120°) and the solver must bring the
    // reference axis (its Z) back to the world Z.
    Assembly a;
    const ComponentId ground = a.addComponent("ground", Transform::identity(), true);
    const ComponentId seed = a.addComponent("seed", Transform::fromTranslation({50, 0, 0}), true);
    const ComponentId ref = a.addComponent("ref", Transform::fromAxisAngle(Vec3::UnitX(), deg(15)));
    const Transform rz = Transform::fromAxisAngle(Vec3::UnitZ(), deg(120));
    const Transform pin = Transform::fromAxisAngle(Vec3::UnitZ(), deg(120), Vec3(50 * std::cos(deg(120)), 50 * std::sin(deg(120)), 0));
    const ComponentId inst = a.addComponent("inst", pin);
    Link l;
    l.dependent = inst;
    l.seed = seed;
    l.reference = ref;
    l.relative = rz;
    ASSERT_TRUE(a.addLink(l).ok());
    ASSERT_TRUE(a.addMate(Mate::rigid(ground, inst, pin)).ok());
    const SolveResult r = solve(a);
    ASSERT_TRUE(r.success());
    EXPECT_LT((r.poses[ref].rotationMatrix().col(2) - Vec3::UnitZ()).norm(), 1e-7);
    EXPECT_LT(r.poses[inst].rotation.angularDistance(pin.rotation), 1e-9);
    EXPECT_LT((r.poses[inst].position - pin.position).norm(), 1e-8);
}

TEST(LinkValidation, RejectsBadLinks) {
    Assembly a;
    const ComponentId f = a.addComponent("f", Transform::identity(), true);
    const ComponentId s = a.addComponent("s", Transform::identity());
    const ComponentId d = a.addComponent("d", Transform::identity());
    Link l;
    l.dependent = d;
    l.seed = d;
    EXPECT_FALSE(a.addLink(l).ok());       // dependent equals seed
    l.seed = 99;
    EXPECT_FALSE(a.addLink(l).ok());       // unknown component
    l.seed = s;
    l.dependent = f;
    EXPECT_FALSE(a.addLink(l).ok());       // fixed dependent
    l.dependent = d;
    ASSERT_TRUE(a.addLink(l).ok());
    EXPECT_FALSE(a.addLink(l).ok());       // already dependent
}

}  // namespace
