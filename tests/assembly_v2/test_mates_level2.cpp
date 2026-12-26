// Сопряжения уровня 2 (A1a): предельное расстояние и угол, симметрия, ширина, ориентированный
// угол, блокировка поворота. Якобианы — против центральных разностей; эталоны решения —
// аналитические (граница предела, отражение точки, середина паза, ручной подсчёт степеней свободы).

#include "test_helpers.hpp"

#include <functional>
#include <string>
#include <vector>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;

namespace {

Feature F(ComponentId c, const Entity& e) { return {c, e}; }

const SubsystemReport* reportFor(const SolveResult& r, ComponentId c) {
    for (const auto& s : r.subsystems)
        if (std::find(s.components.begin(), s.components.end(), c) != s.components.end()) return &s;
    return nullptr;
}

// ---------------------------------------------------------------------------------------------
// Якобианы

struct Case {
    std::string name;
    std::function<Mate(std::mt19937&)> make;
    LimitState limit = LimitState::Inactive;  // для предельных: фиксируемое состояние
};

std::vector<Case> cases() {
    auto pt = [](std::mt19937& g) { return Entity::makePoint(randomVec(g, 50)); };
    auto ax = [](std::mt19937& g) { return Entity::makeAxis(randomVec(g, 50), randomUnit(g)); };
    auto pl = [](std::mt19937& g) { return Entity::makePlane(randomVec(g, 50), randomUnit(g)); };
    auto cy = [](std::mt19937& g, double r) { return Entity::makeCylinder(randomVec(g, 50), randomUnit(g), r); };
    // Пара параллельных плоскостей на одном компоненте.
    auto pair = [](std::mt19937& g, Entity& first, Entity& second) {
        const Vec3 n = randomUnit(g);
        first = Entity::makePlane(randomVec(g, 50), n);
        const Vec3 n2 = (g() % 2) ? n : Vec3(-n);
        second = Entity::makePlane(first.point + n * 17.0 + randomUnit(g).cross(n) * 5.0, n2);
    };
    std::vector<Case> out = {
        {"limit point-point min", [=](auto& g) { return Mate::limitDistance(F(0, pt(g)), F(1, pt(g)), 8.0, 30.0); },
         LimitState::AtMin},
        {"limit point-point max", [=](auto& g) { return Mate::limitDistance(F(0, pt(g)), F(1, pt(g)), 8.0, 30.0); },
         LimitState::AtMax},
        {"limit point-plane min", [=](auto& g) { return Mate::limitDistance(F(0, pt(g)), F(1, pl(g)), -4.0, 9.0); },
         LimitState::AtMin},
        {"limit plane-point max", [=](auto& g) { return Mate::limitDistance(F(0, pl(g)), F(1, pt(g)), -4.0, 9.0); },
         LimitState::AtMax},
        {"limit plane-plane min",
         [=](auto& g) { return Mate::limitDistance(F(0, pl(g)), F(1, pl(g)), 2.0, 11.0, Alignment::Aligned); },
         LimitState::AtMin},
        {"limit plane-plane max anti",
         [=](auto& g) { return Mate::limitDistance(F(0, pl(g)), F(1, pl(g)), 2.0, 11.0, Alignment::AntiAligned); },
         LimitState::AtMax},
        {"limit angle min", [=](auto& g) { return Mate::limitAngle(F(0, ax(g)), F(1, pl(g)), 0.4, 1.9); },
         LimitState::AtMin},
        {"limit angle max", [=](auto& g) { return Mate::limitAngle(F(0, cy(g, 3)), F(1, ax(g)), 0.4, 1.9); },
         LimitState::AtMax},
        {"limit inactive", [=](auto& g) { return Mate::limitDistance(F(0, pt(g)), F(1, pl(g)), -4.0, 9.0); },
         LimitState::Inactive},
        {"symmetric points", [=](auto& g) { return Mate::symmetric(F(0, pt(g)), F(1, pt(g)), F(2, pl(g))); }},
        {"symmetric point-sphere", [=](auto& g) {
             return Mate::symmetric(F(0, pt(g)), F(1, Entity::makeSphere(randomVec(g, 50), 2)), F(2, pl(g)));
         }},
        {"symmetric axes aligned",
         [=](auto& g) { return Mate::symmetric(F(0, ax(g)), F(1, ax(g)), F(2, pl(g)), Alignment::Aligned); }},
        {"symmetric cylinders anti",
         [=](auto& g) { return Mate::symmetric(F(0, cy(g, 4)), F(1, cy(g, 4)), F(2, pl(g)), Alignment::AntiAligned); }},
        {"symmetric planes", [=](auto& g) { return Mate::symmetric(F(0, pl(g)), F(1, pl(g)), F(2, pl(g)), Alignment::Aligned); }},
        {"symmetric planes anti",
         [=](auto& g) { return Mate::symmetric(F(0, pl(g)), F(1, pl(g)), F(2, pl(g)), Alignment::AntiAligned); }},
        {"width center", [=](auto& g) {
             Entity a1, a2, b1, b2;
             pair(g, a1, a2);
             pair(g, b1, b2);
             return Mate::width(F(0, a1), F(0, a2), F(1, b1), F(1, b2), 0.5, Alignment::Aligned);
         }},
        {"width fraction anti", [=](auto& g) {
             Entity a1, a2, b1, b2;
             pair(g, a1, a2);
             pair(g, b1, b2);
             return Mate::width(F(0, a1), F(0, a2), F(1, b1), F(1, b2), 0.3, Alignment::AntiAligned);
         }},
        {"oriented angle aligned",
         [=](auto& g) { return Mate::orientedAngle(F(0, ax(g)), F(1, ax(g)), F(2, ax(g)), 1.1, Alignment::Aligned); }},
        {"oriented angle flipped",
         [=](auto& g) { return Mate::orientedAngle(F(0, pl(g)), F(1, cy(g, 2)), F(2, pl(g)), 0.8, Alignment::AntiAligned); }},
        {"concentric locked", [=](auto& g) {
             Mate m = Mate::lockedConcentric(F(0, ax(g)), F(1, cy(g, 4)));
             m.lockPhase = 0.9;
             return m;
         }},
        {"concentric locked anti", [=](auto& g) {
             Mate m = Mate::lockedConcentric(F(0, cy(g, 4)), F(1, ax(g)), Alignment::AntiAligned);
             m.lockPhase = -2.2;
             return m;
         }},
    };
    return out;
}

TEST(AssemblyV2MatesLevel2, JacobianMatchesCentralDifferences) {
    std::mt19937 rng(20261219);
    const double h = 1e-6;
    for (const Case& c : cases()) {
        for (int trial = 0; trial < 20; ++trial) {
            auto prepared = prepareMate(c.make(rng));
            ASSERT_TRUE(prepared.ok()) << c.name << ": " << prepared.error().message;
            const Transform poses[3] = {randomPose(rng, 100), randomPose(rng, 100), randomPose(rng, 100)};
            Mate m = resolveAlignment(prepared.value(), poses[0], poses[1], poses[2]);
            m.limit = c.limit;  // состояние фиксируется: оно не должно переключаться внутри шага
            const int rows = equationCount(m.form);
            const bool third = usesThirdFeature(m.form);
            MateEvaluation ev;
            detail::evaluateResolved(m, poses[0], poses[1], poses[2], ev);
            ASSERT_EQ(ev.residual.size(), rows) << c.name;
            ASSERT_EQ(ev.jacobianC.rows(), third ? rows : 0) << c.name;
            for (int side = 0; side < (third ? 3 : 2); ++side) {
                const auto& analytic = side == 0 ? ev.jacobianA : (side == 1 ? ev.jacobianB : ev.jacobianC);
                for (int j = 0; j < 6; ++j) {
                    Eigen::Matrix<double, 6, 1> dx = Eigen::Matrix<double, 6, 1>::Zero();
                    dx(j) = h;
                    Transform p[3] = {poses[0], poses[1], poses[2]};
                    Transform q[3] = {poses[0], poses[1], poses[2]};
                    p[side] = applyIncrement(poses[side], dx);
                    q[side] = applyIncrement(poses[side], -dx);
                    MateEvaluation plus, minus;
                    detail::evaluateResolved(m, p[0], p[1], p[2], plus);
                    detail::evaluateResolved(m, q[0], q[1], q[2], minus);
                    const Eigen::VectorXd fd = (plus.residual - minus.residual) / (2.0 * h);
                    const double scale = 1.0 + analytic.col(j).cwiseAbs().maxCoeff();
                    const double err = (fd - analytic.col(j)).cwiseAbs().maxCoeff();
                    EXPECT_LT(err, 1e-6 * scale) << c.name << " side " << side << " var " << j;
                }
            }
        }
    }
}

TEST(AssemblyV2MatesLevel2, InactiveLimitContributesNothing) {
    std::mt19937 rng(5);
    const Mate m = prepareMate(Mate::limitDistance(F(0, Entity::makePoint({1, 2, 3})),
                                                   F(1, Entity::makePlane({0, 0, 0}, Vec3::UnitZ())), 0.0, 10.0))
                       .value();
    // Точка на высоте 4 — внутри [0, 10]: уравнений нет.
    auto ev = evaluateMate(m, Transform::fromTranslation({0, 0, 1}), Transform::identity());
    ASSERT_TRUE(ev.ok());
    EXPECT_EQ(ev.value().residual(0), 0.0);
    EXPECT_EQ(ev.value().jacobianA.norm(), 0.0);
    EXPECT_NEAR(limitMeasure(m, Transform::fromTranslation({0, 0, 1}), Transform::identity()), 4.0, 1e-12);
    // Ниже нижней границы (высота −2): активна нижняя, невязка = x − min = −2.
    auto low = evaluateMate(m, Transform::fromTranslation({0, 0, -5}), Transform::identity());
    EXPECT_NEAR(low.value().residual(0), -2.0, 1e-12);
    // Выше верхней границы (высота 13): x − max = 3.
    auto high = evaluateMate(m, Transform::fromTranslation({0, 0, 10}), Transform::identity());
    EXPECT_NEAR(high.value().residual(0), 3.0, 1e-12);
}

TEST(AssemblyV2MatesLevel2, ResidualsAgainstHandFormulas) {
    // Симметрия точек относительно плоскости z = 0: отражение (3, 4, 5) — (3, 4, −5).
    const Feature plane = F(2, Entity::makePlane(Vec3::Zero(), Vec3::UnitZ()));
    auto sym = prepareMate(Mate::symmetric(F(0, Entity::makePoint({3, 4, 5})), F(1, Entity::makePoint({3, 4, -5})), plane));
    ASSERT_TRUE(sym.ok());
    EXPECT_LT(evaluateMate(sym.value(), Transform::identity(), Transform::identity()).value().residual.norm(), 1e-15);
    // Вторая точка (3, 4, −4): pa − R(pb) = (3,4,5) − (3,4,4) = (0, 0, 1).
    auto off = prepareMate(Mate::symmetric(F(0, Entity::makePoint({3, 4, 5})), F(1, Entity::makePoint({3, 4, -4})), plane));
    const Eigen::VectorXd r = evaluateMate(off.value(), Transform::identity(), Transform::identity()).value().residual;
    EXPECT_NEAR(r(0), 0.0, 1e-15);
    EXPECT_NEAR(r(1), 0.0, 1e-15);
    EXPECT_NEAR(r(2), 1.0, 1e-15);
    // Плоскость симметрии, сдвинутая на компоненте c: z = 2 → отражение (3,4,5) — (3,4,−1).
    auto shifted = prepareMate(Mate::symmetric(F(0, Entity::makePoint({3, 4, 5})), F(1, Entity::makePoint({3, 4, 0})), plane));
    EXPECT_NEAR(evaluateMate(shifted.value(), Transform::identity(), Transform::identity(), Transform::fromTranslation({0, 0, 2}))
                    .value().residual(2),
                1.0, 1e-15);  // R(pb) = (3,4,4) → 5 − 4

    // Ширина: паз x = −10 и x = 10 на a, шип x = −3 и x = 3 на b, шип смещён на +4: середина 4.
    const Feature a1 = F(0, Entity::makePlane({-10, 0, 0}, Vec3::UnitX()));
    const Feature a2 = F(0, Entity::makePlane({10, 0, 0}, -Vec3::UnitX()));
    const Feature b1 = F(1, Entity::makePlane({-3, 0, 0}, Vec3::UnitX()));
    const Feature b2 = F(1, Entity::makePlane({3, 0, 0}, -Vec3::UnitX()));
    auto center = prepareMate(Mate::width(a1, a2, b1, b2, 0.5, Alignment::Aligned));
    ASSERT_TRUE(center.ok());
    const Transform tab = Transform::fromTranslation({4, 7, -2});
    const Eigen::VectorXd rw = evaluateMate(center.value(), Transform::identity(), tab).value().residual;
    EXPECT_NEAR(rw(3), 4.0, 1e-12);  // n·(mid_b − centre_a) = 4 − 0
    // Доля 0.25: целевая середина x = −10 + 0.25·20 = −5 → невязка 4 − (−5) = 9.
    auto quarter = prepareMate(Mate::width(a1, a2, b1, b2, 0.25, Alignment::Aligned));
    EXPECT_NEAR(evaluateMate(quarter.value(), Transform::identity(), tab).value().residual(3), 9.0, 1e-12);

    // Ориентированный угол 60 градусов вокруг z: a = x, b = (cos 60, sin 60, 0).
    const Feature ref = F(2, Entity::makeAxis(Vec3::Zero(), Vec3::UnitZ()));
    const Vec3 b60(std::cos(deg(60)), std::sin(deg(60)), 0);
    auto pos = prepareMate(Mate::orientedAngle(F(0, Entity::makeAxis(Vec3::Zero(), Vec3::UnitX())),
                                               F(1, Entity::makeAxis(Vec3::Zero(), b60)), ref, deg(60)));
    EXPECT_NEAR(evaluateMate(pos.value(), Transform::identity(), Transform::identity()).value().residual(0), 0.0, 1e-12);
    // Переворот: требуется −60, имеется +60 — невязка 120 градусов.
    auto flipped = prepareMate(Mate::orientedAngle(F(0, Entity::makeAxis(Vec3::Zero(), Vec3::UnitX())),
                                                   F(1, Entity::makeAxis(Vec3::Zero(), b60)), ref, deg(60),
                                                   Alignment::AntiAligned));
    EXPECT_NEAR(evaluateMate(flipped.value(), Transform::identity(), Transform::identity()).value().residual(0), deg(120),
                1e-12);
}

TEST(AssemblyV2MatesLevel2, InvalidLevel2MatesAreRejected) {
    const Feature pt = F(0, Entity::makePoint(Vec3::Zero()));
    const Feature pt1 = F(1, Entity::makePoint(Vec3::Ones()));
    const Feature pl = F(2, Entity::makePlane(Vec3::Zero(), Vec3::UnitZ()));
    const Feature ax = F(1, Entity::makeAxis(Vec3::Zero(), Vec3::UnitX()));
    EXPECT_FALSE(prepareMate(Mate::limitDistance(pt, pt1, 10.0, 5.0)).ok());   // max < min
    EXPECT_FALSE(prepareMate(Mate::limitDistance(pt, pt1, -1.0, 5.0)).ok());   // отрицательное расстояние точек
    EXPECT_FALSE(prepareMate(Mate::limitDistance(pt, ax, 1.0, 5.0)).ok());     // пара точка-ось
    EXPECT_FALSE(prepareMate(Mate::limitAngle(ax, ax, 0.5, 4.0)).ok());        // max > pi
    EXPECT_FALSE(prepareMate(Mate::limitAngle(pt, ax, 0.5, 1.0)).ok());        // точка без направления
    EXPECT_FALSE(prepareMate(Mate::symmetric(pt, pt1, F(2, Entity::makeAxis(Vec3::Zero(), Vec3::UnitX())))).ok());
    EXPECT_FALSE(prepareMate(Mate::symmetric(pt, ax, pl)).ok());               // точка и ось
    Mate noPlane = Mate::symmetric(pt, pt1, pl);
    noPlane.c.reset();
    EXPECT_FALSE(prepareMate(noPlane).ok());
    // Ширина: грани пары на разных компонентах, непараллельны, доля вне (0, 1).
    const Feature a1 = F(0, Entity::makePlane({-10, 0, 0}, Vec3::UnitX()));
    const Feature a2 = F(0, Entity::makePlane({10, 0, 0}, -Vec3::UnitX()));
    const Feature b1 = F(1, Entity::makePlane({-3, 0, 0}, Vec3::UnitX()));
    const Feature b2 = F(1, Entity::makePlane({3, 0, 0}, -Vec3::UnitX()));
    EXPECT_TRUE(prepareMate(Mate::width(a1, a2, b1, b2)).ok());
    EXPECT_FALSE(prepareMate(Mate::width(a1, F(1, a2.entity), b1, b2)).ok());
    EXPECT_FALSE(prepareMate(Mate::width(a1, F(0, Entity::makePlane({10, 0, 0}, Vec3::UnitY())), b1, b2)).ok());
    EXPECT_FALSE(prepareMate(Mate::width(a1, a2, b1, b2, 1.0)).ok());
    EXPECT_FALSE(prepareMate(Mate::width(a1, F(0, a1.entity), b1, b2)).ok());  // нулевая ширина
    // Опорное направление — точка; блокировка поворота у сфер.
    EXPECT_FALSE(prepareMate(Mate::orientedAngle(ax, F(1, Entity::makeAxis(Vec3::Zero(), Vec3::UnitY())), pt, 0.5)).ok());
    EXPECT_FALSE(prepareMate(Mate::lockedConcentric(F(0, Entity::makeSphere(Vec3::Zero(), 1)),
                                                    F(1, Entity::makeSphere(Vec3::Zero(), 2))))
                     .ok());
}

// ---------------------------------------------------------------------------------------------
// Предельное расстояние: перетаскивание за границу

// Ползун в направляющей вдоль x: соосность с блокировкой поворота оставляет одну степень
// свободы; предел расстояния от точки ползуна до стенки x = 0.
struct LimitedSlider {
    Assembly a;
    ComponentId base = 0, slider = 0;
    MateId limit = 0;

    LimitedSlider(double min, double max, double startX) {
        base = a.addComponent("base", Transform::identity(), true);
        slider = a.addComponent("slider", Transform::fromTranslation({startX, 0, 0}));
        const Feature rail = F(base, Entity::makeAxis(Vec3::Zero(), Vec3::UnitX()));
        const Feature bore = F(slider, Entity::makeCylinder(Vec3::Zero(), Vec3::UnitX(), 5));
        addOk(a, Mate::lockedConcentric(bore, rail, Alignment::Aligned));
        const Feature tip = F(slider, Entity::makePoint(Vec3::Zero()));
        const Feature wall = F(base, Entity::makePlane(Vec3::Zero(), Vec3::UnitX()));
        limit = addOk(a, Mate::limitDistance(tip, wall, min, max));
    }
};

TEST(AssemblyV2MatesLevel2, DragBeyondUpperLimitStopsAtBoundary) {
    LimitedSlider s(10.0, 50.0, 20.0);
    auto r = drag(s.a, {s.slider, Vec3::Zero(), Vec3(200, 0, 0), 1e-3});
    ASSERT_TRUE(r.ok());
    ASSERT_TRUE(r.value().success());
    EXPECT_NEAR(r.value().poses[s.slider].position.x(), 50.0, 1e-8);
    EXPECT_NEAR(r.value().poses[s.slider].position.y(), 0.0, 1e-8);
    const SubsystemReport* rep = reportFor(r.value(), s.slider);
    ASSERT_NE(rep, nullptr);
    ASSERT_EQ(rep->limits.size(), 1u);
    EXPECT_EQ(rep->limits[0].state, LimitState::AtMax);
    EXPECT_NEAR(rep->limits[0].measure, 50.0, 1e-8);
    EXPECT_EQ(rep->dof, 0);  // на границе предел снимает последнюю степень свободы
}

TEST(AssemblyV2MatesLevel2, DragBeyondLowerLimitStopsAtBoundary) {
    LimitedSlider s(10.0, 50.0, 20.0);
    auto r = drag(s.a, {s.slider, Vec3::Zero(), Vec3(-300, 0, 0), 1e-3});
    ASSERT_TRUE(r.ok());
    EXPECT_NEAR(r.value().poses[s.slider].position.x(), 10.0, 1e-8);
    EXPECT_EQ(reportFor(r.value(), s.slider)->limits[0].state, LimitState::AtMin);
}

TEST(AssemblyV2MatesLevel2, DragInsideTheRangeFollowsTheTargetAndLimitStaysInactive) {
    LimitedSlider s(10.0, 50.0, 20.0);
    auto r = drag(s.a, {s.slider, Vec3::Zero(), Vec3(37.5, 0, 0), 1e-3});
    ASSERT_TRUE(r.ok());
    EXPECT_NEAR(r.value().poses[s.slider].position.x(), 37.5, 1e-6);
    const SubsystemReport* rep = reportFor(r.value(), s.slider);
    EXPECT_EQ(rep->limits[0].state, LimitState::Inactive);
    EXPECT_EQ(rep->dof, 1);  // неактивный предел степеней свободы не снимает
    EXPECT_TRUE(rep->redundantMates.empty());
}

TEST(AssemblyV2MatesLevel2, ReleasingTheLimitWhenTheTargetReturnsInside) {
    // Ползун за верхней границей (предел активен с начала), цель — внутри интервала: предел
    // освобождается и ползун доходит до цели.
    LimitedSlider s(10.0, 50.0, 80.0);
    auto r = drag(s.a, {s.slider, Vec3::Zero(), Vec3(30, 0, 0), 1e-3});
    ASSERT_TRUE(r.ok());
    EXPECT_NEAR(r.value().poses[s.slider].position.x(), 30.0, 1e-6);
    EXPECT_EQ(reportFor(r.value(), s.slider)->limits[0].state, LimitState::Inactive);
}

TEST(AssemblyV2MatesLevel2, SolveClampsViolatedLimitToNearestBoundary) {
    // Исходное положение за верхней границей: решение возвращает ползун на границу.
    LimitedSlider s(10.0, 50.0, 80.0);
    const SolveResult r = solve(s.a);
    EXPECT_TRUE(r.success());
    EXPECT_NEAR(r.poses[s.slider].position.x(), 50.0, 1e-8);
    LimitedSlider low(10.0, 50.0, -7.0);
    EXPECT_NEAR(solve(low.a).poses[low.slider].position.x(), 10.0, 1e-8);
    // Внутри интервала положение не меняется.
    LimitedSlider inside(10.0, 50.0, 33.0);
    EXPECT_NEAR(solve(inside.a).poses[inside.slider].position.x(), 33.0, 1e-12);
}

TEST(AssemblyV2MatesLevel2, AngleLimitDragStopsAtBoundaryAngle) {
    // Шарнир вокруг z, рычаг вдоль локальной x; предельный угол между рычагом и осью x стойки.
    Assembly a;
    const ComponentId base = a.addComponent("base", Transform::identity(), true);
    const ComponentId arm = a.addComponent("arm", Transform::fromAxisAngle(Vec3::UnitZ(), deg(40)));
    addOk(a, Mate::concentric(F(arm, Entity::makeAxis(Vec3::Zero(), Vec3::UnitZ())),
                              F(base, Entity::makeAxis(Vec3::Zero(), Vec3::UnitZ()))));
    addOk(a, Mate::coincident(F(arm, Entity::makePlane(Vec3::Zero(), Vec3::UnitZ())),
                              F(base, Entity::makePlane(Vec3::Zero(), Vec3::UnitZ())), Alignment::Aligned));
    addOk(a, Mate::limitAngle(F(arm, Entity::makeAxis(Vec3::Zero(), Vec3::UnitX())),
                              F(base, Entity::makeAxis(Vec3::Zero(), Vec3::UnitX())), deg(20), deg(70)));
    const Vec3 tip(100, 0, 0);
    // Цель на угле 120 градусов: рычаг останавливается на 70.
    auto r = drag(a, {arm, tip, Vec3(100 * std::cos(deg(120)), 100 * std::sin(deg(120)), 0), 1e-3});
    ASSERT_TRUE(r.ok());
    auto yaw = [](const Transform& t) {
        const Vec3 x = t.applyToDirection(Vec3::UnitX());
        return std::atan2(x.y(), x.x());
    };
    EXPECT_NEAR(std::abs(yaw(r.value().poses[arm])), deg(70), 1e-8);
    const SubsystemReport* rep = reportFor(r.value(), arm);
    EXPECT_EQ(rep->limits[0].state, LimitState::AtMax);
    EXPECT_NEAR(rep->limits[0].measure, deg(70), 1e-8);
    // Цель на угле 5 градусов: рычаг останавливается на 20.
    auto low = drag(a, {arm, tip, Vec3(100 * std::cos(deg(5)), 100 * std::sin(deg(5)), 0), 1e-3});
    ASSERT_TRUE(low.ok());
    EXPECT_NEAR(std::abs(yaw(low.value().poses[arm])), deg(20), 1e-8);
    EXPECT_EQ(reportFor(low.value(), arm)->limits[0].state, LimitState::AtMin);
    // Цель внутри [20, 70]: следует за целью.
    auto mid = drag(a, {arm, tip, Vec3(100 * std::cos(deg(45)), 100 * std::sin(deg(45)), 0), 1e-3});
    EXPECT_NEAR(yaw(mid.value().poses[arm]), deg(45), 1e-5);
}

// ---------------------------------------------------------------------------------------------
// Симметрия

TEST(AssemblyV2MatesLevel2, SymmetricPointLandsAtTheReflection) {
    Assembly a;
    const ComponentId ground = a.addComponent("ground", Transform::identity(), true);
    const ComponentId mirror = a.addComponent("mirror", Transform::identity(), true);
    const ComponentId b = a.addComponent("b", Transform::fromTranslation({1, 1, 1}));
    // Плоскость симметрии: x + y = 0 (нормаль (1,1,0)/sqrt2, проходит через начало).
    const Vec3 n = Vec3(1, 1, 0).normalized();
    addOk(a, Mate::symmetric(F(ground, Entity::makePoint({7, 2, 3})), F(b, Entity::makePoint(Vec3::Zero())),
                             F(mirror, Entity::makePlane(Vec3::Zero(), n))));
    const SolveResult r = solve(a);
    ASSERT_TRUE(r.success());
    // Отражение (7, 2, 3): p − 2 n (n·p), n·p = 9/sqrt2 → (7, 2) − 9·(1, 1) = (−2, −7), z = 3.
    const Vec3 reflected(-2, -7, 3);
    EXPECT_LT((r.poses[b].position - reflected).norm(), 1e-9);
    EXPECT_EQ(reportFor(r, b)->dof, 3);  // симметрия точек снимает 3 поступательные степени
}

TEST(AssemblyV2MatesLevel2, SymmetricAxesAreMirrorImages) {
    Assembly a;
    const ComponentId ground = a.addComponent("ground", Transform::identity(), true);
    const ComponentId b = a.addComponent("b", Transform::fromTranslation({0, 3, -2}));
    // Плоскость z = 0. Ось a — через (0, 0, 5) вдоль (1, 0, 1)/sqrt2; зеркальная — через (0, 0, −5)
    // вдоль (1, 0, −1)/sqrt2; тело b несёт ось вдоль локальной x.
    const Vec3 da = Vec3(1, 0, 1).normalized();
    addOk(a, Mate::symmetric(F(ground, Entity::makeAxis({0, 0, 5}, da)), F(b, Entity::makeAxis(Vec3::Zero(), Vec3::UnitX())),
                             F(ground, Entity::makePlane(Vec3::Zero(), Vec3::UnitZ())), Alignment::Aligned));
    const SolveResult r = solve(a);
    ASSERT_TRUE(r.success());
    const Vec3 axis = r.poses[b].applyToDirection(Vec3::UnitX());
    EXPECT_LT((axis - Vec3(1, 0, -1).normalized()).norm(), 1e-8);
    // Точка тела (0,0,0) лежит на зеркальной прямой: расстояние до неё равно нулю.
    const Vec3 origin = r.poses[b].position - Vec3(0, 0, -5);
    EXPECT_LT((origin - Vec3(1, 0, -1).normalized() * origin.dot(Vec3(1, 0, -1).normalized())).norm(), 1e-8);
    EXPECT_EQ(reportFor(r, b)->dof, 2);  // 6 − 4: остаются сдвиг вдоль прямой и вращение вокруг неё
}

TEST(AssemblyV2MatesLevel2, SymmetricPlanesReflectOffsetAndNormal) {
    Assembly a;
    const ComponentId ground = a.addComponent("ground", Transform::identity(), true);
    const ComponentId b = a.addComponent("b", Transform::fromAxisAngle(Vec3::UnitX(), 2.8, {0, 0, 3}));
    // Плоскость симметрии z = 0; плоскость a: z = 8 с нормалью +z → зеркальная z = −8, нормаль −z.
    addOk(a, Mate::symmetric(F(ground, Entity::makePlane({0, 0, 8}, Vec3::UnitZ())),
                             F(b, Entity::makePlane(Vec3::Zero(), Vec3::UnitZ())),
                             F(ground, Entity::makePlane(Vec3::Zero(), Vec3::UnitZ())), Alignment::Aligned));
    const SolveResult r = solve(a);
    ASSERT_TRUE(r.success());
    // Aligned: da = H·db → db = H·da = −z; плоскость b проходит через z = −8.
    EXPECT_NEAR(r.poses[b].applyToDirection(Vec3::UnitZ()).z(), -1.0, 1e-8);
    EXPECT_NEAR(r.poses[b].position.z(), -8.0, 1e-8);
}

// ---------------------------------------------------------------------------------------------
// Ширина

TEST(AssemblyV2MatesLevel2, WidthCentersTheTabInTheSlot) {
    Assembly a;
    const ComponentId block = a.addComponent("block", Transform::identity(), true);
    const ComponentId tab = a.addComponent("tab", Transform::fromTranslation({3, 5, 1}));
    // Паз: плоскости x = −10 (нормаль +x) и x = 10 (нормаль −x), ширина 20; шип 6 мм.
    const Feature s1 = F(block, Entity::makePlane({-10, 0, 0}, Vec3::UnitX()));
    const Feature s2 = F(block, Entity::makePlane({10, 0, 0}, -Vec3::UnitX()));
    const Feature t1 = F(tab, Entity::makePlane({-3, 0, 0}, Vec3::UnitX()));
    const Feature t2 = F(tab, Entity::makePlane({3, 0, 0}, -Vec3::UnitX()));
    addOk(a, Mate::width(s1, s2, t1, t2, 0.5, Alignment::Aligned));
    const SolveResult r = solve(a);
    ASSERT_TRUE(r.success());
    EXPECT_NEAR(r.poses[tab].position.x(), 0.0, 1e-8);   // середина паза
    EXPECT_NEAR(r.poses[tab].position.y(), 5.0, 1e-8);   // вдоль паза свободно
    EXPECT_EQ(reportFor(r, tab)->dof, 3);                // 6 − (2 поворота + 1 сдвиг)
}

TEST(AssemblyV2MatesLevel2, WidthFractionPlacesTheTabAtTheRequestedShare) {
    Assembly a;
    const ComponentId block = a.addComponent("block", Transform::identity(), true);
    const ComponentId tab = a.addComponent("tab", Transform::identity());
    const Feature s1 = F(block, Entity::makePlane({-10, 0, 0}, Vec3::UnitX()));
    const Feature s2 = F(block, Entity::makePlane({10, 0, 0}, -Vec3::UnitX()));
    const Feature t1 = F(tab, Entity::makePlane({-3, 0, 0}, Vec3::UnitX()));
    const Feature t2 = F(tab, Entity::makePlane({3, 0, 0}, -Vec3::UnitX()));
    addOk(a, Mate::width(s1, s2, t1, t2, 0.25, Alignment::Aligned));
    const SolveResult r = solve(a);
    ASSERT_TRUE(r.success());
    EXPECT_NEAR(r.poses[tab].position.x(), -5.0, 1e-8);  // −10 + 0.25·20
}

TEST(AssemblyV2MatesLevel2, WidthWorksOnARotatedSlot) {
    Assembly a;
    const Transform pose = Transform::fromAxisAngle(Vec3(1, 2, 3).normalized(), 0.8, {5, -4, 9});
    const ComponentId block = a.addComponent("block", pose, true);
    const ComponentId tab = a.addComponent("tab", Transform::fromTranslation({40, 3, 7}));
    const Feature s1 = F(block, Entity::makePlane({0, -6, 0}, Vec3::UnitY()));
    const Feature s2 = F(block, Entity::makePlane({0, 6, 0}, -Vec3::UnitY()));
    const Feature t1 = F(tab, Entity::makePlane({0, -2, 0}, Vec3::UnitY()));
    const Feature t2 = F(tab, Entity::makePlane({0, 2, 0}, -Vec3::UnitY()));
    addOk(a, Mate::width(s1, s2, t1, t2, 0.5, Alignment::Aligned));
    const SolveResult r = solve(a);
    ASSERT_TRUE(r.success());
    // Середина шипа лежит на средней плоскости паза: расстояние от неё по оси y паза равно нулю.
    const Vec3 midTab = r.poses[tab].applyToPoint(Vec3::Zero());
    const Vec3 inBlock = pose.inverse().applyToPoint(midTab);
    EXPECT_NEAR(inBlock.y(), 0.0, 1e-8);
}

// ---------------------------------------------------------------------------------------------
// Ориентированный угол

struct HingeWithReference {
    Assembly a;
    ComponentId base = 0, arm = 0;
    Feature armDir, baseDir, ref;

    explicit HingeWithReference(double startYaw) {
        base = a.addComponent("base", Transform::identity(), true);
        arm = a.addComponent("arm", Transform::fromAxisAngle(Vec3::UnitZ(), startYaw));
        addOk(a, Mate::concentric(F(arm, Entity::makeAxis(Vec3::Zero(), Vec3::UnitZ())),
                                  F(base, Entity::makeAxis(Vec3::Zero(), Vec3::UnitZ())), Alignment::Aligned));
        addOk(a, Mate::coincident(F(arm, Entity::makePlane(Vec3::Zero(), Vec3::UnitZ())),
                                  F(base, Entity::makePlane(Vec3::Zero(), Vec3::UnitZ())), Alignment::Aligned));
        armDir = F(arm, Entity::makeAxis(Vec3::Zero(), Vec3::UnitX()));
        baseDir = F(base, Entity::makeAxis(Vec3::Zero(), Vec3::UnitX()));
        ref = F(base, Entity::makeAxis(Vec3::Zero(), Vec3::UnitZ()));
    }
};

TEST(AssemblyV2MatesLevel2, OrientedAngleSelectsTheSideAndFlipReverses) {
    for (double sign : {1.0, -1.0}) {
        HingeWithReference h(deg(10));
        // Угол от оси x стойки к рычагу вокруг +z: Aligned — +60, AntiAligned (переворот) — −60.
        addOk(h.a, Mate::orientedAngle(h.baseDir, h.armDir, h.ref, deg(60),
                                       sign > 0 ? Alignment::Aligned : Alignment::AntiAligned));
        const SolveResult r = solve(h.a);
        ASSERT_TRUE(r.success());
        const Vec3 x = r.poses[h.arm].applyToDirection(Vec3::UnitX());
        EXPECT_NEAR(std::atan2(x.y(), x.x()), sign * deg(60), 1e-8);
        EXPECT_EQ(reportFor(r, h.arm)->dof, 0);  // шарнир (1) минус ориентированный угол (1)
    }
}

TEST(AssemblyV2MatesLevel2, OrientedAngleClosestKeepsTheSideOfTheStart) {
    HingeWithReference neg(-deg(25));
    addOk(neg.a, Mate::orientedAngle(neg.baseDir, neg.armDir, neg.ref, deg(60), Alignment::Closest));
    const Vec3 x = solve(neg.a).poses[neg.arm].applyToDirection(Vec3::UnitX());
    EXPECT_NEAR(std::atan2(x.y(), x.x()), -deg(60), 1e-8);
    HingeWithReference pos(deg(25));
    addOk(pos.a, Mate::orientedAngle(pos.baseDir, pos.armDir, pos.ref, deg(60), Alignment::Closest));
    const Vec3 y = solve(pos.a).poses[pos.arm].applyToDirection(Vec3::UnitX());
    EXPECT_NEAR(std::atan2(y.y(), y.x()), deg(60), 1e-8);
}

// ---------------------------------------------------------------------------------------------
// Блокировка поворота у соосности

TEST(AssemblyV2MatesLevel2, LockedConcentricKeepsTheRelativeRotationOfAssemblyTime) {
    Assembly a;
    const ComponentId base = a.addComponent("base", Transform::identity(), true);
    const double phase0 = deg(35);
    const ComponentId pin = a.addComponent("pin", Transform::fromAxisAngle(Vec3::UnitX(), phase0, {4, 1, -2}));
    const MateId id = addOk(a, Mate::lockedConcentric(F(pin, Entity::makeCylinder(Vec3::Zero(), Vec3::UnitX(), 3)),
                                                      F(base, Entity::makeAxis(Vec3::Zero(), Vec3::UnitX())),
                                                      Alignment::Aligned));
    ASSERT_TRUE(a.findMate(id)->lockPhase.has_value());
    // Фаза при добавлении: угол оси u штифта относительно u стойки — не нулевой, равный повороту.
    EXPECT_NEAR(std::abs(*a.findMate(id)->lockPhase), phase0, 1e-12);
    // Возмущаем поворот вокруг оси и сдвиг в сторону: решение возвращает штифт на ось с тем же поворотом.
    a.setPose(pin, Transform::fromAxisAngle(Vec3::UnitX(), deg(80), {9, 2, 1}));
    const SolveResult r = solve(a);
    ASSERT_TRUE(r.success());
    EXPECT_NEAR(r.poses[pin].position.y(), 0.0, 1e-8);
    EXPECT_NEAR(r.poses[pin].position.z(), 0.0, 1e-8);
    const Vec3 y = r.poses[pin].applyToDirection(Vec3::UnitY());
    EXPECT_NEAR(std::atan2(y.z(), y.y()), phase0, 1e-8);
    EXPECT_EQ(reportFor(r, pin)->dof, 1);  // остаётся только сдвиг вдоль оси
}

// ---------------------------------------------------------------------------------------------
// Степени свободы эталонных механизмов (ручной подсчёт)

TEST(AssemblyV2MatesLevel2, ReferenceMechanismsHaveHandCountedDof) {
    // Шарнир: 6 − 4 (соосность) − 1 (торец) = 1.
    {
        Assembly a;
        const ComponentId base = a.addComponent("base", Transform::identity(), true);
        const ComponentId arm = a.addComponent("arm", Transform::fromTranslation({0, 0, 0.5}));
        addOk(a, Mate::concentric(F(arm, Entity::makeAxis(Vec3::Zero(), Vec3::UnitZ())),
                                  F(base, Entity::makeAxis(Vec3::Zero(), Vec3::UnitZ())), Alignment::Aligned));
        addOk(a, Mate::coincident(F(arm, Entity::makePlane(Vec3::Zero(), Vec3::UnitZ())),
                                  F(base, Entity::makePlane(Vec3::Zero(), Vec3::UnitZ())), Alignment::Aligned));
        EXPECT_EQ(solve(a).totalDof, 1);
    }
    // Ползун: соосность с блокировкой поворота: 6 − 5 = 1.
    {
        LimitedSlider s(-1000.0, 1000.0, 20.0);
        // Предел вне рабочего диапазона неактивен, DOF определяется направляющей.
        EXPECT_EQ(solve(s.a).totalDof, 1);
    }
    // Сферический шарнир: центры сфер совпадают: 6 − 3 = 3.
    {
        Assembly a;
        const ComponentId base = a.addComponent("base", Transform::identity(), true);
        const ComponentId ball = a.addComponent("ball", Transform::fromTranslation({0.3, 0.2, -0.1}));
        addOk(a, Mate::concentric(F(ball, Entity::makeSphere(Vec3::Zero(), 10)),
                                  F(base, Entity::makeSphere({1, 2, 3}, 12))));
        const SolveResult r = solve(a);
        EXPECT_EQ(r.totalDof, 3);
        EXPECT_LT((r.poses[ball].position - Vec3(1, 2, 3)).norm(), 1e-9);
    }
}

TEST(AssemblyV2MatesLevel2, RankAnalysisSeesTheNewMates) {
    // Свободное тело: 6. Симметрия точек даёт −3; ширина −3; блокировка поворота у соосности −5;
    // ориентированный угол на шарнире −1.
    {
        Assembly a;
        const ComponentId g = a.addComponent("g", Transform::identity(), true);
        const ComponentId b = a.addComponent("b", Transform::fromTranslation({1, 1, 1}));
        addOk(a, Mate::symmetric(F(g, Entity::makePoint({1, 2, 3})), F(b, Entity::makePoint(Vec3::Zero())),
                                 F(g, Entity::makePlane(Vec3::Zero(), Vec3::UnitX()))));
        EXPECT_EQ(solve(a).totalDof, 3);
    }
    {
        Assembly a;
        const ComponentId block = a.addComponent("block", Transform::identity(), true);
        const ComponentId tab = a.addComponent("tab", Transform::identity());
        addOk(a, Mate::width(F(block, Entity::makePlane({-10, 0, 0}, Vec3::UnitX())),
                             F(block, Entity::makePlane({10, 0, 0}, -Vec3::UnitX())),
                             F(tab, Entity::makePlane({-3, 0, 0}, Vec3::UnitX())),
                             F(tab, Entity::makePlane({3, 0, 0}, -Vec3::UnitX())), 0.5, Alignment::Aligned));
        EXPECT_EQ(solve(a).totalDof, 3);
    }
    {
        Assembly a;
        const ComponentId base = a.addComponent("base", Transform::identity(), true);
        const ComponentId pin = a.addComponent("pin", Transform::identity());
        addOk(a, Mate::lockedConcentric(F(pin, Entity::makeAxis(Vec3::Zero(), Vec3::UnitZ())),
                                        F(base, Entity::makeAxis(Vec3::Zero(), Vec3::UnitZ())), Alignment::Aligned));
        EXPECT_EQ(solve(a).totalDof, 1);
    }
    {
        HingeWithReference h(deg(10));
        EXPECT_EQ(solve(h.a).totalDof, 1);
        addOk(h.a, Mate::orientedAngle(h.baseDir, h.armDir, h.ref, deg(30)));
        EXPECT_EQ(solve(h.a).totalDof, 0);
    }
}

TEST(AssemblyV2MatesLevel2, SymmetricMateWithPlaneOnAMovingComponentDragsAllThree) {
    // Плоскость симметрии на свободном компоненте: подсистема объединяет a, b и c.
    Assembly a;
    const ComponentId g = a.addComponent("g", Transform::identity(), true);
    const ComponentId b = a.addComponent("b", Transform::fromTranslation({0, 0, -4}));
    const ComponentId m = a.addComponent("m", Transform::fromTranslation({0, 0, 1}));
    addOk(a, Mate::symmetric(F(g, Entity::makePoint({2, 3, 6})), F(b, Entity::makePoint(Vec3::Zero())),
                             F(m, Entity::makePlane(Vec3::Zero(), Vec3::UnitZ()))));
    const auto parts = partitionSubsystems(a);
    ASSERT_EQ(parts.size(), 1u);
    EXPECT_EQ(parts[0].components.size(), 2u);
    const SolveResult r = solve(a);
    ASSERT_TRUE(r.success());
    // Точка a — отражение точки b в плоскости, которую несёт компонент m (после решения).
    const Mate mate = a.mates()[0];
    const Eigen::VectorXd res = evaluateMate(mate, r.poses[g], r.poses[b], r.poses[m]).value().residual;
    EXPECT_LT(res.norm(), 1e-8);
    const Vec3 n = r.poses[m].applyToDirection(Vec3::UnitZ());
    const Vec3 pb = r.poses[b].position;
    const Vec3 reflected = pb - 2.0 * n * n.dot(pb - r.poses[m].position);
    EXPECT_LT((reflected - Vec3(2, 3, 6)).norm(), 1e-8);
}

}  // namespace
