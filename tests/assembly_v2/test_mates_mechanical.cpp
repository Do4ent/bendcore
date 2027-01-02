// Механические сопряжения (A2): кулачок, паз, путь, винт, рейка-шестерня, шарнир, кардан, линейная
// связь. Якобианы — против центральных разностей. Эталоны решения — аналитические законы движения
// по 100 точкам на ход: кривошипно-ползунный механизм, эксцентрик, винт, рейка, кардан.
// Направляющие кулачка и пути здесь — аналитические (цилиндр и окружность), OCCT не нужен.

#include "test_helpers.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;

namespace {

Feature F(ComponentId c, const Entity& e) { return {c, e}; }

// Цилиндрическая поверхность радиуса R вокруг оси z через center (внешняя нормаль наружу).
class CylinderSurface final : public SurfaceGuide {
public:
    CylinderSurface(Vec3 center, double radius) : c_(center), r_(radius) {}
    bool nearest(const Vec3& p, Foot& out) const override {
        Vec3 rad(p.x() - c_.x(), p.y() - c_.y(), 0.0);
        if (rad.norm() < 1e-12) return false;
        rad.normalize();
        out.point = Vec3(c_.x() + r_ * rad.x(), c_.y() + r_ * rad.y(), p.z());
        out.normal = rad;
        return true;
    }

private:
    Vec3 c_;
    double r_;
};

// Окружность радиуса R в плоскости z = c.z вокруг center; опорное направление — ось z.
class CircleCurve final : public CurveGuide {
public:
    CircleCurve(Vec3 center, double radius) : c_(center), r_(radius) {}
    bool nearest(const Vec3& p, Foot& out) const override {
        const double u = std::atan2(p.y() - c_.y(), p.x() - c_.x());
        out.point = c_ + r_ * Vec3(std::cos(u), std::sin(u), 0.0);
        out.d1 = r_ * Vec3(-std::sin(u), std::cos(u), 0.0);
        out.d2 = -r_ * Vec3(std::cos(u), std::sin(u), 0.0);
        out.clamped = false;
        return true;
    }
    Vec3 up() const override { return Vec3::UnitZ(); }

private:
    Vec3 c_;
    double r_;
};

const SubsystemReport* reportFor(const SolveResult& r, ComponentId c) {
    for (const auto& s : r.subsystems)
        if (std::find(s.components.begin(), s.components.end(), c) != s.components.end()) return &s;
    return nullptr;
}

// Положение так, чтобы локальная точка pl компонента оказалась в мировой точке target.
Transform poseWithPointAt(const Quat& q, const Vec3& pl, const Vec3& target) {
    Transform t;
    t.rotation = q;
    t.position = target - q * pl;
    return t;
}

Quat randomQuat(std::mt19937& g) {
    std::uniform_real_distribution<double> ang(-kPi, kPi);
    return Transform::fromAxisAngle(randomUnit(g), ang(g)).rotation;
}

// ---------------------------------------------------------------------------------------------
// Якобианы

struct Case {
    std::string name;
    // Возвращает подготовленное сопряжение и положения a, b (в окрестности, где форма определена).
    std::function<void(std::mt19937&, Mate&, Transform&, Transform&)> make;
    LimitState limit = LimitState::Inactive;
};

std::vector<Case> cases() {
    std::vector<Case> out;
    auto place = [](std::mt19937& g, const Mate& proto, const Transform& pa, const Transform& pb, Mate& m, bool phase) {
        auto prepared = prepareMate(proto);
        ASSERT_TRUE(prepared.ok()) << (prepared.ok() ? "" : prepared.error().message);
        m = prepared.value();
        if (phase) {
            auto ph = initialMechPhase(m, pa, pb);
            ASSERT_TRUE(ph.ok());
            m.phase = ph.value();
        }
        (void)g;
    };
    // Кулачок: цилиндр-кулачок R = 20 со смещённым центром; толкатель — точка, сфера, цилиндр.
    for (int variant = 0; variant < 4; ++variant) {
        const std::string name = std::string("cam ") + (variant == 0 ? "point" : variant == 1 ? "sphere" : variant == 2 ? "cylinder anti" : "point offset");
        out.push_back({name, [=](std::mt19937& g, Mate& m, Transform& pa, Transform& pb) {
            const auto guide = std::make_shared<CylinderSurface>(Vec3(3, -2, 0), 20.0);
            pb = randomPose(g, 30);
            const double angle = 0.7 * variant + 0.3;
            const double rho = variant == 0 ? 0.0 : (variant == 3 ? 2.5 : 4.0);
            const Vec3 target = pb.applyToPoint(Vec3(3 + (20 + (variant == 2 ? -1 : 1) * (rho + 1.5)) * std::cos(angle),
                                                      -2 + (20 + (variant == 2 ? -1 : 1) * (rho + 1.5)) * std::sin(angle), 5.0));
            Entity follower = variant == 0 ? Entity::makePoint(randomVec(g, 5))
                              : variant == 1 ? Entity::makeSphere(randomVec(g, 5), 4.0)
                              : variant == 2 ? Entity::makeCylinder(randomVec(g, 5), randomUnit(g), 4.0)
                                             : Entity::makePoint(randomVec(g, 5));
            pa = poseWithPointAt(randomQuat(g), follower.point, target);
            place(g, Mate::cam(F(0, follower), 1, guide, variant == 3 ? 2.5 : 0.0,
                               variant == 2 ? Alignment::AntiAligned : Alignment::Aligned),
                  pa, pb, m, false);
        }});
    }
    // Паз и путь на окружности R = 25; следящая точка и ось вблизи.
    for (int variant = 0; variant < 5; ++variant) {
        const std::string name = variant == 0 ? "slot point" : variant == 1 ? "slot axis" : variant == 2 ? "path point"
                                  : variant == 3 ? "path oriented" : "path oriented yaw pitch anti";
        out.push_back({name, [=](std::mt19937& g, Mate& m, Transform& pa, Transform& pb) {
            const auto guide = std::make_shared<CircleCurve>(Vec3(2, 1, 0), 25.0);
            pb = randomPose(g, 30);
            const double angle = 0.9 * variant - 0.4;
            const Vec3 target = pb.applyToPoint(Vec3(2 + 26.5 * std::cos(angle), 1 + 26.5 * std::sin(angle), 1.2));
            const bool axis = variant == 1 || variant >= 3;
            Entity follower = axis ? Entity::makeAxis(randomVec(g, 5), randomUnit(g)) : Entity::makePoint(randomVec(g, 5));
            pa = poseWithPointAt(randomQuat(g), follower.point, target);
            Mate proto = variant <= 1 ? Mate::slot(F(0, follower), 1, guide)
                         : Mate::path(F(0, follower), 1, guide, variant >= 3, variant == 4 ? 0.35 : 0.0,
                                      variant == 4 ? -0.25 : 0.0, variant == 4 ? Alignment::AntiAligned : Alignment::Aligned);
            place(g, proto, pa, pb, m, false);
        }});
    }
    // Винт, рейка, шарнир, кардан, линейная связь: фаза снимается в одном положении, якобиан — в другом.
    for (int variant = 0; variant < 4; ++variant) {
        const std::string name = std::string("screw ") + (variant & 1 ? "left" : "right") + (variant & 2 ? " anti" : " aligned");
        out.push_back({name, [=](std::mt19937& g, Mate& m, Transform& pa, Transform& pb) {
            const Entity ea = Entity::makeAxis(randomVec(g, 20), randomUnit(g));
            const Entity eb = Entity::makeAxis(randomVec(g, 20), randomUnit(g));
            const Transform pa0 = randomPose(g, 30), pb0 = randomPose(g, 30);
            pa = perturb(pa0, g, 0.7, 0.2);
            pb = perturb(pb0, g, 0.7, 0.2);
            Mate proto = Mate::screw(F(0, ea), F(1, eb), 1.5, (variant & 1) != 0,
                                     (variant & 2) ? Alignment::AntiAligned : Alignment::Aligned);
            place(g, proto, pa0, pb0, m, true);
        }});
    }
    for (int variant = 0; variant < 3; ++variant) {
        const std::string name = std::string("rack ") + (variant == 0 ? "auto" : variant == 1 ? "aligned" : "anti");
        out.push_back({name, [=](std::mt19937& g, Mate& m, Transform& pa, Transform& pb) {
            const Entity pinion = variant == 0 ? Entity::makeCylinder(randomVec(g, 20), randomUnit(g), 12.0)
                                                : Entity::makeAxis(randomVec(g, 20), randomUnit(g));
            const Entity rack = Entity::makeAxis(randomVec(g, 20), randomUnit(g));
            const Transform pa0 = randomPose(g, 30), pb0 = randomPose(g, 30);
            pa = perturb(pa0, g, 0.7, 0.2);
            pb = perturb(pb0, g, 0.7, 0.2);
            place(g, Mate::rackPinion(F(0, pinion), F(1, rack), variant == 0 ? 0.0 : 9.0,
                                      variant == 0 ? Alignment::Closest : (variant == 1 ? Alignment::Aligned : Alignment::AntiAligned)),
                  pa0, pb0, m, true);
        }});
    }
    for (int variant = 0; variant < 3; ++variant) {
        const std::string name = std::string("hinge ") + (variant == 0 ? "free" : variant == 1 ? "limit min" : "limit max");
        out.push_back({name, [=](std::mt19937& g, Mate& m, Transform& pa, Transform& pb) {
            const Vec3 axis = randomUnit(g);
            const Entity ea = Entity::makeAxis(randomVec(g, 20), axis);
            const Entity eb = Entity::makeCylinder(randomVec(g, 20), randomUnit(g), 3.0);
            const Entity pla = Entity::makePlane(randomVec(g, 20), axis);
            const Entity plb = Entity::makePlane(randomVec(g, 20), randomUnit(g));
            const Transform pa0 = randomPose(g, 30), pb0 = randomPose(g, 30);
            pa = perturb(pa0, g, 0.7, 0.2);
            pb = perturb(pb0, g, 0.7, 0.2);
            Mate proto = variant == 0 ? Mate::hinge(F(0, ea), F(0, pla), F(1, eb), F(1, plb))
                                      : Mate::hingeLimited(F(0, ea), F(0, pla), F(1, eb), F(1, plb), -0.6, 1.1);
            place(g, proto, pa0, pb0, m, true);
        }, variant == 1 ? LimitState::AtMin : (variant == 2 ? LimitState::AtMax : LimitState::Inactive)});
    }
    for (int variant = 0; variant < 3; ++variant) {
        const std::string name = std::string("universal ") + (variant == 0 ? "closest" : variant == 1 ? "phase" : "anti");
        out.push_back({name, [=](std::mt19937& g, Mate& m, Transform& pa, Transform& pb) {
            const Vec3 d1 = randomUnit(g);
            Vec3 d2 = (d1 + 0.5 * randomUnit(g)).normalized();
            if (variant == 2) d2 = -d2;
            const Entity ea = Entity::makeAxis(randomVec(g, 20), d1);
            const Entity eb = Entity::makeAxis(randomVec(g, 20), d2);
            const Transform pa0 = randomPose(g, 30), pb0 = randomPose(g, 30);
            // Оси должны быть непараллельны в мире: поворачиваем второй компонент так, чтобы угол был 20..60 градусов.
            Transform pb1 = pb0;
            const Vec3 da = pa0.applyToDirection(d1);
            const Vec3 target = (da * std::cos(0.7) + da.cross(randomUnit(g)).normalized() * std::sin(0.7)).normalized();
            pb1.rotation = Quat::FromTwoVectors(pb0.applyToDirection(d2) * (variant == 2 ? -1.0 : 1.0), target) * pb0.rotation;
            pa = perturb(pa0, g, 0.7, 0.1);
            pb = perturb(pb1, g, 0.7, 0.1);
            place(g, Mate::universal(F(0, ea), F(1, eb), variant == 1 ? 0.8 : 0.0, variant == 2 ? Alignment::AntiAligned : Alignment::Closest),
                  pa0, pb1, m, true);
        }});
    }
    out.push_back({"linear coupling", [=](std::mt19937& g, Mate& m, Transform& pa, Transform& pb) {
        const Entity ea = Entity::makeAxis(randomVec(g, 20), randomUnit(g));
        const Entity eb = Entity::makePlane(randomVec(g, 20), randomUnit(g));
        const Transform pa0 = randomPose(g, 30), pb0 = randomPose(g, 30);
        pa = perturb(pa0, g, 3.0, 0.3);
        pb = perturb(pb0, g, 3.0, 0.3);
        place(g, Mate::linearCoupling(F(0, ea), F(1, eb), -1.75), pa0, pb0, m, true);
    }});
    return out;
}

TEST(AssemblyV2MatesMechanical, JacobiansMatchCentralDifferences) {
    const double h = 1e-6;
    for (const Case& c : cases()) {
        for (int trial = 0; trial < 6; ++trial) {
            std::mt19937 rng(1000 + trial * 37 + static_cast<unsigned>(c.name.size()));
            Mate m;
            Transform pa, pb;
            c.make(rng, m, pa, pb);
            if (::testing::Test::HasFatalFailure()) return;
            m = resolveAlignment(m, pa, pb);
            if (isLimitForm(m.form)) m.limit = c.limit;
            const int rows = equationCount(m.form);
            MateEvaluation ev;
            detail::evaluateResolved(m, pa, pb, Transform::identity(), ev);
            ASSERT_EQ(ev.residual.size(), rows) << c.name;
            for (int side = 0; side < 2; ++side) {
                const auto& analytic = side == 0 ? ev.jacobianA : ev.jacobianB;
                for (int j = 0; j < 6; ++j) {
                    Eigen::Matrix<double, 6, 1> dx = Eigen::Matrix<double, 6, 1>::Zero();
                    dx(j) = h;
                    Transform p[2] = {pa, pb}, q[2] = {pa, pb};
                    p[side] = applyIncrement(side == 0 ? pa : pb, dx);
                    q[side] = applyIncrement(side == 0 ? pa : pb, -dx);
                    MateEvaluation plus, minus;
                    detail::evaluateResolved(m, p[0], p[1], Transform::identity(), plus);
                    detail::evaluateResolved(m, q[0], q[1], Transform::identity(), minus);
                    const Eigen::VectorXd fd = (plus.residual - minus.residual) / (2.0 * h);
                    const double scale = 1.0 + analytic.col(j).cwiseAbs().maxCoeff();
                    const double err = (fd - analytic.col(j)).cwiseAbs().maxCoeff();
                    EXPECT_LT(err, 2e-6 * scale) << c.name << " trial " << trial << " side " << side << " var " << j;
                }
            }
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Степени свободы (ранг), ручной подсчёт

int dofOf(Assembly& a) {
    const SolveResult r = solve(a);
    return r.totalDof;
}

TEST(AssemblyV2MatesMechanical, DegreesOfFreedomByRank) {
    const Entity zAxis = Entity::makeAxis(Vec3::Zero(), Vec3::UnitZ());
    const Entity zPlane = Entity::makePlane(Vec3::Zero(), Vec3::UnitZ());
    {  // Шарнир: 6 − 5 = 1 (поворот); с активным пределом — 0.
        Assembly a;
        a.addComponent("g", Transform::identity(), true);
        a.addComponent("d", Transform::identity());
        addOk(a, Mate::hinge(F(0, zAxis), F(0, zPlane), F(1, zAxis), F(1, zPlane)));
        EXPECT_EQ(dofOf(a), 1);
    }
    {
        Assembly a;
        a.addComponent("g", Transform::identity(), true);
        a.addComponent("d", Transform::fromAxisAngle(Vec3::UnitZ(), deg(100)));
        addOk(a, Mate::hingeLimited(F(0, zAxis), F(0, zPlane), F(1, zAxis), F(1, zPlane), -deg(30), deg(90)));
        // Положение 100 градусов вне предела при фазе 0 в этом положении: фаза снята здесь, значит угол 0 — внутри.
        EXPECT_EQ(dofOf(a), 1);
        a.setPose(1, Transform::fromAxisAngle(Vec3::UnitZ(), deg(100) + deg(120)));
        const SolveResult r = solve(a);
        EXPECT_EQ(r.totalDof, 0);  // зажат на границе
    }
    {  // Винт при неподвижном винте: 6 − (4 + 1) = 1. Рейка при фиксированной шестерне: 6 − 1 = 5.
        Assembly a;
        a.addComponent("g", Transform::identity(), true);
        a.addComponent("n", Transform::identity());
        addOk(a, Mate::screw(F(0, zAxis), F(1, zAxis), 2.0));
        EXPECT_EQ(dofOf(a), 1);
        Assembly b;
        b.addComponent("g", Transform::identity(), true);
        b.addComponent("r", Transform::fromTranslation({0, -10, 0}));
        addOk(b, Mate::rackPinion(F(0, Entity::makeAxis(Vec3::Zero(), Vec3::UnitZ())),
                                  F(1, Entity::makeAxis(Vec3::Zero(), Vec3::UnitX())), 10.0));
        EXPECT_EQ(dofOf(b), 5);
    }
    {  // Кардан: 6 − 1; линейная связь: 6 − 1.
        Assembly a;
        a.addComponent("g", Transform::identity(), true);
        a.addComponent("s", Transform::fromAxisAngle(Vec3::UnitY(), 0.5));
        addOk(a, Mate::universal(F(0, zAxis), F(1, zAxis)));
        EXPECT_EQ(dofOf(a), 5);
        Assembly b;
        b.addComponent("g", Transform::identity(), true);
        b.addComponent("s", Transform::identity());
        addOk(b, Mate::linearCoupling(F(0, Entity::makeAxis(Vec3::Zero(), Vec3::UnitX())),
                                      F(1, Entity::makeAxis(Vec3::Zero(), Vec3::UnitY())), 2.0));
        EXPECT_EQ(dofOf(b), 5);
    }
    {  // Точка в пазу: 6 − 2 = 4; ось в пазу: 6 − 1 = 5; путь с ориентацией: 6 − 4 = 2; кулачок: 6 − 1 = 5.
        const auto circle = std::make_shared<CircleCurve>(Vec3::Zero(), 30.0);
        auto build = [&](const Mate& m) {
            Assembly a;
            a.addComponent("g", Transform::identity(), true);
            a.addComponent("f", Transform::fromTranslation({30, 0, 0}));
            addOk(a, m);
            return dofOf(a);
        };
        EXPECT_EQ(build(Mate::slot(F(1, Entity::makePoint(Vec3::Zero())), 0, circle)), 4);
        EXPECT_EQ(build(Mate::slot(F(1, Entity::makeAxis(Vec3::Zero(), Vec3::UnitZ())), 0, circle)), 5);
        EXPECT_EQ(build(Mate::path(F(1, Entity::makeAxis(Vec3::Zero(), Vec3::UnitY())), 0, circle, true)), 2);
        EXPECT_EQ(build(Mate::cam(F(1, Entity::makePoint(Vec3::Zero())), 0, std::make_shared<CylinderSurface>(Vec3::Zero(), 30.0))), 5);
    }
}

// ---------------------------------------------------------------------------------------------
// Эталоны движения

TEST(AssemblyV2MatesMechanical, CrankSliderMatchesAnalyticSliderPosition) {
    // Кривошип r = 20, шатун L = 70, ползун вдоль оси x. Привод — поворот кривошипа (положение задано).
    const double r = 20.0, L = 70.0;
    const Entity z0 = Entity::makeAxis(Vec3::Zero(), Vec3::UnitZ());
    const Entity zPlane = Entity::makePlane(Vec3::Zero(), Vec3::UnitZ());
    Assembly a;
    const ComponentId ground = a.addComponent("ground", Transform::identity(), true);
    const ComponentId crank = a.addComponent("crank", Transform::identity(), true);
    const ComponentId rod = a.addComponent("rod", Transform::fromTranslation({r, 0, 0}));
    const ComponentId slider = a.addComponent("slider", Transform::fromTranslation({r + L, 0, 0}));
    addOk(a, Mate::hinge(F(crank, Entity::makeAxis({r, 0, 0}, Vec3::UnitZ())), F(crank, zPlane), F(rod, z0), F(rod, zPlane)));
    addOk(a, Mate::hinge(F(rod, Entity::makeAxis({L, 0, 0}, Vec3::UnitZ())), F(rod, zPlane), F(slider, z0), F(slider, zPlane)));
    addOk(a, Mate::lockedConcentric(F(slider, Entity::makeAxis(Vec3::Zero(), Vec3::UnitX())),
                                    F(ground, Entity::makeAxis(Vec3::Zero(), Vec3::UnitX()))));
    double worst = 0.0;
    for (int k = 0; k <= 100; ++k) {
        const double theta = 2.0 * kPi * k / 100.0;
        a.setPose(crank, Transform::fromAxisAngle(Vec3::UnitZ(), theta));
        const SolveResult res = solve(a);
        ASSERT_TRUE(res.success()) << "step " << k;
        ASSERT_TRUE(a.applyPoses(res).ok());
        const double expected = r * std::cos(theta) + std::sqrt(L * L - r * r * std::sin(theta) * std::sin(theta));
        worst = std::max(worst, std::abs(a.component(slider).pose.position.x() - expected));
        EXPECT_NEAR(a.component(slider).pose.position.y(), 0.0, 1e-7);
    }
    EXPECT_LT(worst, 1e-7);
}

TEST(AssemblyV2MatesMechanical, EccentricCamFollowerMatchesAnalytic) {
    // Круглый эксцентрик радиуса R с эксцентриситетом e вращается вокруг начала координат; толкатель —
    // точка (или ролик радиуса ρ) на оси y. Центр круга (e cos θ, e sin θ): y = e sin θ + √((R+ρ)² − e² cos² θ).
    const double R = 30.0, e = 6.0;
    for (const double rho : {0.0, 5.0}) {
        Assembly a;
        const ComponentId ground = a.addComponent("ground", Transform::identity(), true);
        const ComponentId cam = a.addComponent("cam", Transform::identity(), true);
        const ComponentId follower = a.addComponent("follower", Transform::fromTranslation({0, R + rho + e, 0}));
        const auto guide = std::make_shared<CylinderSurface>(Vec3(e, 0, 0), R);
        addOk(a, Mate::lockedConcentric(F(follower, Entity::makeAxis(Vec3::Zero(), Vec3::UnitY())),
                                        F(ground, Entity::makeAxis(Vec3::Zero(), Vec3::UnitY()))));
        const Entity tip = rho > 0 ? Entity::makeCylinder(Vec3::Zero(), Vec3::UnitZ(), rho) : Entity::makePoint(Vec3::Zero());
        addOk(a, Mate::cam(F(follower, tip), cam, guide, 0.0, Alignment::Aligned));
        double worst = 0.0, worstSecondOrder = 0.0;
        for (int k = 0; k <= 100; ++k) {
            const double theta = 2.0 * kPi * k / 100.0;
            a.setPose(cam, Transform::fromAxisAngle(Vec3::UnitZ(), theta));
            const SolveResult res = solve(a);
            ASSERT_TRUE(res.success()) << "step " << k;
            ASSERT_TRUE(a.applyPoses(res).ok());
            const double Re = R + rho;
            const double expected = e * std::sin(theta) + std::sqrt(Re * Re - e * e * std::cos(theta) * std::cos(theta));
            const double y = a.component(follower).pose.position.y();
            worst = std::max(worst, std::abs(y - expected));
            // Предел плоского толкателя: s = e (1 − cos θ') при θ' = θ + 90 градусов; точный закон отличается на член e²/(2R).
            const double flat = Re - e + e * (1.0 - std::cos(theta + kPi / 2.0));
            worstSecondOrder = std::max(worstSecondOrder, std::abs(y - flat));
        }
        EXPECT_LT(worst, 1e-7) << "rho " << rho;
        EXPECT_LT(worstSecondOrder, e * e / (2.0 * (R + rho)) * 1.05 + 1e-9) << "rho " << rho;
    }
}

TEST(AssemblyV2MatesMechanical, ScrewAdvancesOnePitchPerTurn) {
    const double pitch = 2.5;
    for (const bool left : {false, true}) {
        Assembly a;
        const ComponentId ground = a.addComponent("ground", Transform::identity(), true);
        const ComponentId bolt = a.addComponent("bolt", Transform::identity(), true);
        const ComponentId nut = a.addComponent("nut", Transform::identity());
        const Entity z = Entity::makeAxis(Vec3::Zero(), Vec3::UnitZ());
        addOk(a, Mate::lockedConcentric(F(nut, z), F(ground, z)));  // гайка не вращается, скользит вдоль оси
        addOk(a, Mate::screw(F(bolt, z), F(nut, z), pitch, left));
        double worst = 0.0;
        for (int k = 0; k <= 200; ++k) {  // два оборота по 100 точек
            const double theta = 4.0 * kPi * k / 200.0;
            a.setPose(bolt, Transform::fromAxisAngle(Vec3::UnitZ(), theta));
            const SolveResult res = solve(a);
            ASSERT_TRUE(res.success()) << "step " << k;
            ASSERT_TRUE(a.applyPoses(res).ok());
            // Гайка относительно винта поворачивается на −θ: правая резьба Δz = p·Δφ/2π = −p·θ/2π.
            const double expected = (left ? 1.0 : -1.0) * pitch * theta / (2.0 * kPi);
            worst = std::max(worst, std::abs(a.component(nut).pose.position.z() - expected));
        }
        EXPECT_LT(worst, 1e-8);
        EXPECT_NEAR(std::abs(a.component(nut).pose.position.z()), 2.0 * pitch, 1e-8);  // два оборота — два шага
    }
}

TEST(AssemblyV2MatesMechanical, RackMovesRadiusTimesAngle) {
    const double r = 12.0;
    Assembly a;
    const ComponentId ground = a.addComponent("ground", Transform::identity(), true);
    const ComponentId pinion = a.addComponent("pinion", Transform::identity(), true);
    const ComponentId rack = a.addComponent("rack", Transform::fromTranslation({0, -r, 0}));
    addOk(a, Mate::lockedConcentric(F(rack, Entity::makeAxis(Vec3::Zero(), Vec3::UnitX())),
                                    F(ground, Entity::makeAxis({0, -r, 0}, Vec3::UnitX()))));
    addOk(a, Mate::rackPinion(F(pinion, Entity::makeCylinder(Vec3::Zero(), Vec3::UnitZ(), r)),
                              F(rack, Entity::makeAxis(Vec3::Zero(), Vec3::UnitX()))));
    double worst = 0.0;
    for (int k = 0; k <= 200; ++k) {  // до двух оборотов шестерни
        const double theta = 4.0 * kPi * k / 200.0;
        a.setPose(pinion, Transform::fromAxisAngle(Vec3::UnitZ(), theta));
        const SolveResult res = solve(a);
        ASSERT_TRUE(res.success()) << "step " << k;
        ASSERT_TRUE(a.applyPoses(res).ok());
        worst = std::max(worst, std::abs(a.component(rack).pose.position.x() - r * theta));
    }
    EXPECT_LT(worst, 1e-8);
    // Рейка над шестерней: сторона выбирается по положению (Closest), направление — обратное.
    Assembly b;
    const ComponentId g2 = b.addComponent("ground", Transform::identity(), true);
    const ComponentId p2 = b.addComponent("pinion", Transform::identity(), true);
    const ComponentId r2 = b.addComponent("rack", Transform::fromTranslation({0, r, 0}));
    addOk(b, Mate::lockedConcentric(F(r2, Entity::makeAxis(Vec3::Zero(), Vec3::UnitX())),
                                    F(g2, Entity::makeAxis({0, r, 0}, Vec3::UnitX()))));
    addOk(b, Mate::rackPinion(F(p2, Entity::makeCylinder(Vec3::Zero(), Vec3::UnitZ(), r)),
                              F(r2, Entity::makeAxis(Vec3::Zero(), Vec3::UnitX()))));
    b.setPose(p2, Transform::fromAxisAngle(Vec3::UnitZ(), 1.0));
    const SolveResult res = solve(b);
    ASSERT_TRUE(res.success());
    ASSERT_TRUE(b.applyPoses(res).ok());
    EXPECT_NEAR(b.component(r2).pose.position.x(), -r * 1.0, 1e-8);
}

TEST(AssemblyV2MatesMechanical, UniversalJointFollowsTangentLaw) {
    const double beta = deg(30.0);
    const Vec3 db(std::sin(beta), 0.0, std::cos(beta));
    const Entity z = Entity::makeAxis(Vec3::Zero(), Vec3::UnitZ());
    const Quat q2 = Quat::FromTwoVectors(Vec3::UnitZ(), db);
    Assembly a;
    const ComponentId ground = a.addComponent("ground", Transform::identity(), true);
    const ComponentId in = a.addComponent("input", Transform::identity(), true);
    const ComponentId outShaft = a.addComponent("output", Transform{Vec3::Zero(), q2});
    addOk(a, Mate::concentric(F(outShaft, z), F(ground, Entity::makeAxis(Vec3::Zero(), db))));
    addOk(a, Mate::universal(F(in, z), F(outShaft, z)));
    double worst = 0.0;
    for (int k = 0; k <= 100; ++k) {
        const double theta1 = 2.0 * kPi * k / 100.0;
        a.setPose(in, Transform::fromAxisAngle(Vec3::UnitZ(), theta1));
        const SolveResult res = solve(a);
        ASSERT_TRUE(res.success()) << "step " << k;
        ASSERT_TRUE(a.applyPoses(res).ok());
        // tan θ2 = tan θ1 / cos β с θ2 в той же четверти: θ2 = atan2(sin θ1, cos β·cos θ1).
        const double theta2 = std::atan2(std::sin(theta1), std::cos(beta) * std::cos(theta1));
        const Quat expected = Quat(Eigen::AngleAxisd(theta2, db)) * q2;
        worst = std::max(worst, rotationDistance({Vec3::Zero(), expected}, a.component(outShaft).pose));
    }
    EXPECT_LT(worst, 1e-7);
}

TEST(AssemblyV2MatesMechanical, HingeLimitStopsAtBound) {
    const Entity z = Entity::makeAxis(Vec3::Zero(), Vec3::UnitZ());
    const Entity zPlane = Entity::makePlane(Vec3::Zero(), Vec3::UnitZ());
    Assembly a;
    a.addComponent("door frame", Transform::identity(), true);
    a.addComponent("door", Transform::identity());
    addOk(a, Mate::hingeLimited(F(0, z), F(0, zPlane), F(1, z), F(1, zPlane), -deg(30), deg(90)));
    for (const double target : {120.0, -75.0, 40.0}) {
        a.setPose(1, Transform::fromAxisAngle(Vec3::UnitZ(), deg(target)));
        const SolveResult res = solve(a);
        ASSERT_TRUE(res.success());
        ASSERT_TRUE(a.applyPoses(res).ok());
        const double got = 2.0 * std::atan2(a.component(1).pose.rotation.z(), a.component(1).pose.rotation.w());
        const double expected = std::clamp(deg(target), -deg(30), deg(90));
        EXPECT_NEAR(got, expected, 1e-8) << "target " << target;
    }
}

TEST(AssemblyV2MatesMechanical, PointInSlotAndPathOrientation) {
    // Окружность R = 25 в плоскости xy компонента-паза, повёрнутого и смещённого.
    const double R = 25.0;
    const Transform slotPose = Transform::fromAxisAngle(Vec3(1, 2, 3).normalized(), 0.8, {5, -4, 9});
    const auto circle = std::make_shared<CircleCurve>(Vec3(2, 1, 0), R);
    Assembly a;
    const ComponentId base = a.addComponent("slot part", slotPose, true);
    const ComponentId pin = a.addComponent("pin", Transform::fromTranslation(slotPose.applyToPoint({2 + 30, 1 + 3, 4})));
    addOk(a, Mate::slot(F(pin, Entity::makePoint({0.5, 0.25, 0.0})), base, circle));
    const SolveResult res = solve(a);
    ASSERT_TRUE(res.success());
    ASSERT_TRUE(a.applyPoses(res).ok());
    const Vec3 inSlot = slotPose.inverse().applyToPoint(a.component(pin).pose.applyToPoint({0.5, 0.25, 0.0}));
    EXPECT_NEAR(std::hypot(inSlot.x() - 2.0, inSlot.y() - 1.0), R, 1e-8);
    EXPECT_NEAR(inSlot.z(), 0.0, 1e-8);
    EXPECT_EQ(reportFor(res, pin)->dof, 4);

    // Ориентация по касательной с рысканием 0.3 и тангажем 0.2: d = cosχ cosψ T − cosχ sinψ radial + sinχ z.
    Assembly b;
    const ComponentId base2 = b.addComponent("path part", slotPose, true);
    const ComponentId car = b.addComponent("car", Transform::fromTranslation(slotPose.applyToPoint({2 + 28, 1 + 5, 0})));
    addOk(b, Mate::path(F(car, Entity::makeAxis(Vec3::Zero(), Vec3::UnitX())), base2, circle, true, 0.3, 0.2, Alignment::Aligned));
    const SolveResult rb = solve(b);
    ASSERT_TRUE(rb.success());
    ASSERT_TRUE(b.applyPoses(rb).ok());
    const Vec3 p = slotPose.inverse().applyToPoint(b.component(car).pose.position);
    const double alpha = std::atan2(p.y() - 1.0, p.x() - 2.0);
    EXPECT_NEAR(std::hypot(p.x() - 2.0, p.y() - 1.0), R, 1e-8);
    const Vec3 T(-std::sin(alpha), std::cos(alpha), 0.0), radial(std::cos(alpha), std::sin(alpha), 0.0);
    const Vec3 expected = std::cos(0.2) * std::cos(0.3) * T - std::cos(0.2) * std::sin(0.3) * radial + std::sin(0.2) * Vec3::UnitZ();
    const Vec3 got = slotPose.inverse().applyToDirection(b.component(car).pose.applyToDirection(Vec3::UnitX()));
    EXPECT_LT((got - expected).norm(), 1e-7);
    EXPECT_EQ(reportFor(rb, car)->dof, 2);
}

TEST(AssemblyV2MatesMechanical, LinearCouplingKeepsRatio) {
    Assembly a;
    const ComponentId g = a.addComponent("ground", Transform::identity(), true);
    const ComponentId s1 = a.addComponent("slide a", Transform::identity(), true);
    const ComponentId s2 = a.addComponent("slide b", Transform::fromTranslation({0, 7, 0}));
    addOk(a, Mate::lockedConcentric(F(s2, Entity::makeAxis(Vec3::Zero(), Vec3::UnitY())),
                                    F(g, Entity::makeAxis({0, 7, 0}, Vec3::UnitY()))));
    addOk(a, Mate::linearCoupling(F(s1, Entity::makeAxis(Vec3::Zero(), Vec3::UnitX())),
                                  F(s2, Entity::makeAxis(Vec3::Zero(), Vec3::UnitY())), -2.5));
    for (int k = 0; k <= 100; ++k) {
        const double dx = 40.0 * k / 100.0;
        a.setPose(s1, Transform::fromTranslation({dx, 0, 0}));
        const SolveResult res = solve(a);
        ASSERT_TRUE(res.success());
        ASSERT_TRUE(a.applyPoses(res).ok());
        EXPECT_NEAR(a.component(s2).pose.position.y() - 7.0, -2.5 * dx, 1e-8);
    }
}

TEST(AssemblyV2MatesMechanical, InvalidMechanicalMatesAreRejected) {
    const Feature pt = F(0, Entity::makePoint(Vec3::Zero()));
    const Feature ax = F(1, Entity::makeAxis(Vec3::Zero(), Vec3::UnitZ()));
    const Feature pl = F(1, Entity::makePlane(Vec3::Zero(), Vec3::UnitZ()));
    const auto circle = std::make_shared<CircleCurve>(Vec3::Zero(), 10.0);
    EXPECT_FALSE(prepareMate(Mate::cam(pt, 1, nullptr)).ok());
    EXPECT_FALSE(prepareMate(Mate::slot(pt, 0, circle)).ok());  // тот же компонент
    EXPECT_FALSE(prepareMate(Mate::path(pt, 1, circle, true)).ok());  // ориентация у точки
    EXPECT_FALSE(prepareMate(Mate::screw(ax, ax, 0.0)).ok());
    EXPECT_FALSE(prepareMate(Mate::screw(pt, ax, 1.0)).ok());
    EXPECT_FALSE(prepareMate(Mate::rackPinion(F(0, Entity::makeAxis(Vec3::Zero(), Vec3::UnitZ())), ax)).ok());  // нет радиуса
    EXPECT_FALSE(prepareMate(Mate::hinge(pt, pl, ax, pl)).ok());
    EXPECT_FALSE(prepareMate(Mate::hingeLimited(F(0, Entity::makeAxis(Vec3::Zero(), Vec3::UnitZ())), F(0, pl.entity), ax, pl, -4.0, 1.0)).ok());
    EXPECT_FALSE(prepareMate(Mate::universal(pt, ax)).ok());
    EXPECT_FALSE(prepareMate(Mate::linearCoupling(F(0, Entity::makeAxis(Vec3::Zero(), Vec3::UnitX())), ax, 0.0)).ok());
    Assembly a;
    a.addComponent("a", Transform::identity());
    a.addComponent("b", Transform::identity());
    EXPECT_FALSE(a.addMate(Mate::universal(F(0, Entity::makeAxis(Vec3::Zero(), Vec3::UnitZ())),
                                           F(1, Entity::makeAxis(Vec3::Zero(), Vec3::UnitZ()))))
                     .ok());  // параллельные валы: плоскость валов не определена
}

}  // namespace
