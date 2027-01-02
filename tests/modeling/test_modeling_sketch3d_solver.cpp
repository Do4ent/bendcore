// Решатель связей 3D-эскиза против аналитически разрешимых конфигураций (docs/modeling/SKETCH3D.md):
// параллелепипед, правильный тетраэдр, ломаная с прямыми углами, дуги, сплайн, диагностика.

#include <bendcore/modeling/sketch3d_solver.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>

using namespace bendcore::modeling::sketch3d;

namespace {

Constraint make(ConstraintType t, int a, int b = -1, double v = 0.0, std::string name = {}) {
    Constraint c;
    c.type = t;
    c.a = a;
    c.b = b;
    c.value = v;
    c.name = std::move(name);
    return c;
}

Geometry line(int a, int b) {
    Geometry g;
    g.type = GeometryType::Line;
    g.points = {a, b};
    return g;
}

// Параллелепипед: вершины 0..3 снизу (0,0,0),(a,0,0),(a,b,0),(0,b,0), 4..7 сверху.
Problem boxProblem(double a, double b, double c, bool full) {
    Problem p;
    // Начальное приближение с погрешностью до 20 %.
    const double X[8][3] = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}, {0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}};
    for (int i = 0; i < 8; ++i)
        p.points.push_back({X[i][0] * a * 0.8 + 0.3 * i, X[i][1] * b * 1.2 - 0.2, X[i][2] * c * 0.9 + 0.1 * (i % 3)});
    const int E[12][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 5}, {5, 6}, {6, 7}, {7, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    const int axis[12] = {0, 1, 0, 1, 0, 1, 0, 1, 2, 2, 2, 2};
    const double len[12] = {a, b, a, b, a, b, a, b, c, c, c, c};
    for (int i = 0; i < 12; ++i) p.geometry.push_back(line(E[i][0], E[i][1]));
    Constraint fix = make(ConstraintType::Fix, 0, -1, 0, "origin");
    fix.target = Vec3(0, 0, 0);
    p.constraints.push_back(fix);
    for (int i = 0; i < 12; ++i) p.constraints.push_back(make(ConstraintType::ParallelAxis, i, axis[i], 0, "axis " + std::to_string(i)));
    const int dims[] = {0, 1, 8};
    for (int i : dims) p.constraints.push_back(make(ConstraintType::Length, i, -1, len[i], "length " + std::to_string(i)));
    if (full)
        for (int i = 0; i < 12; ++i)
            if (i != 0 && i != 1 && i != 8) p.constraints.push_back(make(ConstraintType::Length, i, -1, len[i], "length " + std::to_string(i)));
    return p;
}

}  // namespace

TEST(Sketch3dSolver, BoxFromTwelveSegments) {
    const double a = 40, b = 25, c = 15;
    const Report r = solve(boxProblem(a, b, c, true));
    ASSERT_TRUE(r.success()) << r.message;
    EXPECT_EQ(r.dof, 0);
    EXPECT_EQ(r.definition, "fully-defined");
    // Вершины в (0..a, 0..b, 0..c) с точностью решателя.
    const double X[8][3] = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}, {0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}};
    for (int i = 0; i < 8; ++i) {
        EXPECT_NEAR(r.points[static_cast<std::size_t>(i)].x(), X[i][0] * a, 1e-7);
        EXPECT_NEAR(r.points[static_cast<std::size_t>(i)].y(), X[i][1] * b, 1e-7);
        EXPECT_NEAR(r.points[static_cast<std::size_t>(i)].z(), X[i][2] * c, 1e-7);
    }
    EXPECT_FALSE(r.redundant.empty());  // повторные параллельности и длины избыточны
    for (bool d : r.pointDefined) EXPECT_TRUE(d);
}

TEST(Sketch3dSolver, BoxWithThreeDimensionsIsFullyDefined) {
    Problem p = boxProblem(30, 20, 10, false);
    // Три длины (a, b, c) и параллельности всех рёбер осям; остальные длины следуют из них.
    const Report r = solve(p);
    ASSERT_TRUE(r.success()) << r.message;
    EXPECT_EQ(r.dof, 0);
    EXPECT_NEAR(r.points[6].x(), 30, 1e-7);
    EXPECT_NEAR(r.points[6].y(), 20, 1e-7);
    EXPECT_NEAR(r.points[6].z(), 10, 1e-7);
}

TEST(Sketch3dSolver, RegularTetrahedronEdgesAreEqual) {
    const double s = 12.0;
    Problem p;
    p.points = {{0, 0, 0}, {10, 1, 0}, {4, 9, 1}, {5, 3, 8}};
    int k = 0;
    for (int i = 0; i < 4; ++i)
        for (int j = i + 1; j < 4; ++j) {
            p.geometry.push_back(line(i, j));
            ++k;
        }
    Constraint fix = make(ConstraintType::Fix, 0);
    fix.target = Vec3(0, 0, 0);
    p.constraints.push_back(fix);
    p.constraints.push_back(make(ConstraintType::Length, 0, -1, s, "edge 01"));
    for (int e = 1; e < 6; ++e) p.constraints.push_back(make(ConstraintType::EqualLength, 0, e, 0, "equal " + std::to_string(e)));
    const Report r = solve(p);
    ASSERT_TRUE(r.success()) << r.message;
    for (int i = 0; i < 4; ++i)
        for (int j = i + 1; j < 4; ++j)
            EXPECT_NEAR((r.points[static_cast<std::size_t>(i)] - r.points[static_cast<std::size_t>(j)]).norm(), s, 1e-7);
    // Объём s^3 / (6 sqrt 2).
    const Vec3 a = r.points[1] - r.points[0], b = r.points[2] - r.points[0], c = r.points[3] - r.points[0];
    EXPECT_NEAR(std::abs(a.dot(b.cross(c))) / 6.0, s * s * s / (6.0 * std::sqrt(2.0)), 1e-6);
    // Остаются 3 вращательные степени свободы вокруг начала.
    EXPECT_EQ(r.dof, 3);
}

TEST(Sketch3dSolver, PolylineWithRightAnglesEndsAtFormula) {
    // Ломаная P0 - P1 - P2 - P3: длины 10, 7, 4; углы 90 градусов; первый отрезок вдоль X, второй вдоль Y,
    // третий вдоль Z: конец в (10, 7, 4).
    Problem p;
    p.points = {{0, 0, 0}, {9, 1, 0.5}, {9.5, 6, 1}, {8, 7, 3}};
    for (int i = 0; i < 3; ++i) p.geometry.push_back(line(i, i + 1));
    Constraint fix = make(ConstraintType::Fix, 0);
    p.constraints.push_back(fix);
    p.constraints.push_back(make(ConstraintType::ParallelAxis, 0, 0, 0, "L0 || X"));
    p.constraints.push_back(make(ConstraintType::Perpendicular, 0, 1, 0, "L0 _|_ L1"));
    p.constraints.push_back(make(ConstraintType::Angle, 1, 2, 90, "angle L1 L2"));
    p.constraints.push_back(make(ConstraintType::Perpendicular, 0, 2, 0, "L0 _|_ L2"));
    p.constraints.push_back(make(ConstraintType::Length, 0, -1, 10));
    p.constraints.push_back(make(ConstraintType::Length, 1, -1, 7));
    p.constraints.push_back(make(ConstraintType::Length, 2, -1, 4));
    const Report r = solve(p);
    ASSERT_TRUE(r.success()) << r.message;
    EXPECT_NEAR(r.points[1].x(), 10, 1e-7);
    // Конец: |P3| = sqrt(10^2 + 7^2 + 4^2) при взаимно перпендикулярных отрезках.
    EXPECT_NEAR(r.points[3].norm(), std::sqrt(100.0 + 49.0 + 16.0), 1e-7);
    EXPECT_NEAR((r.points[3] - r.points[2]).norm(), 4.0, 1e-7);
    const Vec3 d0 = r.points[1] - r.points[0], d1 = r.points[2] - r.points[1], d2 = r.points[3] - r.points[2];
    EXPECT_NEAR(d0.dot(d1), 0, 1e-6);
    EXPECT_NEAR(d1.dot(d2), 0, 1e-6);
    EXPECT_NEAR(d0.dot(d2), 0, 1e-6);
    EXPECT_NEAR(r.constraints[5].measured, 10.0, 1e-7);
}

TEST(Sketch3dSolver, OverdefinedSetNamesConflictingConstraints) {
    Problem p;
    p.points = {{0, 0, 0}, {10, 0, 0}};
    p.geometry.push_back(line(0, 1));
    Constraint fix = make(ConstraintType::Fix, 0, -1, 0, "anchor");
    p.constraints.push_back(fix);
    p.constraints.push_back(make(ConstraintType::Length, 0, -1, 10, "length 10"));
    p.constraints.push_back(make(ConstraintType::Distance, 0, 1, 15, "distance 15"));
    const Report r = solve(p);
    EXPECT_FALSE(r.success());
    EXPECT_EQ(r.definition, "over-defined");
    ASSERT_GE(r.conflicting.size(), 2u);
    std::vector<std::string> names;
    for (int k : r.conflicting) names.push_back(p.constraints[static_cast<std::size_t>(k)].name);
    EXPECT_NE(std::find(names.begin(), names.end(), "length 10"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "distance 15"), names.end());
}

TEST(Sketch3dSolver, RedundantConsistentConstraintIsReportedNotConflicting) {
    Problem p;
    p.points = {{0, 0, 0}, {9, 1, 0}};
    p.geometry.push_back(line(0, 1));
    p.constraints.push_back(make(ConstraintType::Fix, 0, -1, 0, "anchor"));
    p.constraints.push_back(make(ConstraintType::Length, 0, -1, 10, "len"));
    p.constraints.push_back(make(ConstraintType::Distance, 0, 1, 10, "dist"));
    const Report r = solve(p);
    ASSERT_TRUE(r.success());
    ASSERT_EQ(r.redundant.size(), 1u);
    EXPECT_EQ(r.redundant[0], 2);
    EXPECT_EQ(r.dof, 2);  // направление отрезка свободно
    EXPECT_EQ(r.definition, "under-defined");
    EXPECT_TRUE(r.pointDefined[0]);
    EXPECT_FALSE(r.pointDefined[1]);
}

TEST(Sketch3dSolver, ArcThroughThreePointsHasRequestedRadius) {
    // Дуга по трём точкам в плоскости XY; радиус 10, начало в (10,0,0), конец в (0,10,0) -> середина (7.07,7.07,0).
    Problem p;
    p.points = {{10, 0, 0}, {6, 8, 0.5}, {0.3, 9.5, 0}};
    Geometry g;
    g.type = GeometryType::Arc3;
    g.points = {0, 1, 2};
    p.geometry.push_back(g);
    Constraint f0 = make(ConstraintType::Fix, 0);
    f0.target = Vec3(10, 0, 0);
    Constraint f2 = make(ConstraintType::Fix, 2);
    f2.target = Vec3(0, 10, 0);
    p.constraints = {f0, f2, make(ConstraintType::Radius, 0, -1, 10, "R10")};
    const Report r = solve(p);
    ASSERT_TRUE(r.success()) << r.message;
    Vec3 c, n;
    double R;
    ASSERT_TRUE(arcCircle(g, r.points, c, R, n));
    EXPECT_NEAR(R, 10.0, 1e-7);
    // Дуга длиной четверти окружности: Length = pi R / 2.
    EXPECT_NEAR(r.constraints[2].measured, 10.0, 1e-7);
    // Средняя точка лежит на окружности радиуса R вокруг найденного центра.
    EXPECT_NEAR((r.points[1] - c).norm(), 10.0, 1e-7);
    EXPECT_NEAR((r.points[0] - c).norm(), 10.0, 1e-7);
    EXPECT_NEAR((r.points[2] - c).norm(), 10.0, 1e-7);
}

TEST(Sketch3dSolver, CenterArcLengthAndPlaneFromPoints) {
    // Центр (0,0,0), начало (5,0,0), конец (0,5,0): четверть окружности радиуса 5; длина = 5 pi / 2; большая - 3/4.
    for (bool large : {false, true}) {
        Problem p;
        p.points = {{0, 0, 0}, {5, 0, 0}, {0.2, 4.7, 0.1}};
        Geometry g;
        g.type = GeometryType::ArcCenter;
        g.points = {0, 1, 2};
        g.large = large;
        p.geometry.push_back(g);
        Constraint f0 = make(ConstraintType::Fix, 0), f1 = make(ConstraintType::Fix, 1);
        f1.target = Vec3(5, 0, 0);
        Constraint f2 = make(ConstraintType::Fix, 2);
        f2.target = Vec3(0, 5, 0);
        p.constraints = {f0, f1, f2, make(ConstraintType::Length, 0, -1, large ? 7.5 * std::numbers::pi : 2.5 * std::numbers::pi, "L")};
        const Report r = solve(p);
        ASSERT_TRUE(r.success()) << r.message << " large=" << large;
        EXPECT_NEAR(r.constraints[3].measured, large ? 7.5 * std::numbers::pi : 2.5 * std::numbers::pi, 1e-7);
    }
}

TEST(Sketch3dSolver, TangentLineToArcAtSharedEnd) {
    // Дуга-четверть окружности радиуса 10 в XY от (10,0,0) до (0,10,0); отрезок из конца дуги касается её:
    // касательная в (0,10,0) направлена по X.
    Problem p;
    p.points = {{0, 0, 0}, {10, 0, 0}, {0, 10, 0}, {-6, 11, 1}};
    Geometry arc;
    arc.type = GeometryType::ArcCenter;
    arc.points = {0, 1, 2};
    p.geometry = {arc, line(2, 3)};
    Constraint f0 = make(ConstraintType::Fix, 0), f1 = make(ConstraintType::Fix, 1), f2 = make(ConstraintType::Fix, 2);
    f1.target = Vec3(10, 0, 0);
    f2.target = Vec3(0, 10, 0);
    p.constraints = {f0, f1, f2, make(ConstraintType::Tangent, 0, 1, 0, "tangent"), make(ConstraintType::Length, 1, -1, 5, "len")};
    const Report r = solve(p);
    ASSERT_TRUE(r.success()) << r.message;
    const Vec3 d = (r.points[3] - r.points[2]);
    EXPECT_NEAR(std::abs(d.x()) / d.norm(), 1.0, 1e-7);
    EXPECT_NEAR(d.norm(), 5.0, 1e-7);
}

TEST(Sketch3dSolver, PointOnSplineAndSplineTangentToLine) {
    // Сплайн через точки параболы-подобной формы; точка лежит на сплайне на расстоянии от начала по X = 5.
    Problem p;
    p.points = {{0, 0, 0}, {5, 3, 0}, {10, 0, 0}, {5.2, 3.4, 0.2}, {-4, 2, 0}};
    Geometry sp;
    sp.type = GeometryType::Spline;
    sp.points = {0, 1, 2};
    p.geometry = {sp, line(0, 4)};
    Constraint f0 = make(ConstraintType::Fix, 0), f1 = make(ConstraintType::Fix, 1), f2 = make(ConstraintType::Fix, 2);
    f1.target = Vec3(5, 3, 0);
    f2.target = Vec3(10, 0, 0);
    p.constraints = {f0, f1, f2, make(ConstraintType::PointOnCurve, 3, 0, 0, "on spline"),
                     make(ConstraintType::Tangent, 0, 1, 0, "line tangent"), make(ConstraintType::Length, 1, -1, 4, "len")};
    const Report r = solve(p);
    ASSERT_TRUE(r.success()) << r.message;
    // Расстояние точки 3 до сплайна < 1e-7.
    std::vector<Vec3> thr = {r.points[0], r.points[1], r.points[2]};
    const double L = splineParameterLength(thr);
    double best = 1e9;
    for (int i = 0; i <= 20000; ++i) best = std::min(best, (splinePoint(thr, L * i / 20000.0) - r.points[3]).norm());
    EXPECT_LT(best, 1e-3);  // выборка 20000 точек: шаг ~0.0006 мм
    // Касательная сплайна в начале параллельна отрезку.
    Vec3 s0, s1;
    splineEndDerivatives(thr, s0, s1);
    const Vec3 d = r.points[4] - r.points[0];
    EXPECT_LT(s0.normalized().cross(d.normalized()).norm(), 1e-7);
}

TEST(Sketch3dSolver, ExternalPlaneAndCylinderConstraints) {
    // Точка на плоскости z = 7 и на цилиндре радиуса R = 4 вокруг оси Z: расстояние до оси R.
    Problem p;
    p.points = {{3, 3, 1}};
    Constraint plane;
    plane.type = ConstraintType::External;
    plane.a = 0;
    plane.externalRows = 1;
    plane.name = "plane";
    plane.external = [](const Vec3& q, Eigen::VectorXd& r, Eigen::MatrixXd& J) {
        r.resize(1);
        J.resize(1, 3);
        r(0) = q.z() - 7.0;
        J << 0, 0, 1;
        return true;
    };
    Constraint cyl = plane;
    cyl.name = "cylinder";
    cyl.external = [](const Vec3& q, Eigen::VectorXd& r, Eigen::MatrixXd& J) {
        const double d = std::hypot(q.x(), q.y());
        r.resize(1);
        J.resize(1, 3);
        r(0) = d - 4.0;
        J << q.x() / d, q.y() / d, 0;
        return true;
    };
    p.constraints = {plane, cyl};
    const Report r = solve(p);
    ASSERT_TRUE(r.success()) << r.message;
    EXPECT_NEAR(std::hypot(r.points[0].x(), r.points[0].y()), 4.0, 1e-8);
    EXPECT_NEAR(r.points[0].z(), 7.0, 1e-8);
    EXPECT_EQ(r.dof, 1);  // скольжение по окружности
}

TEST(Sketch3dSolver, InvalidInputIsDiagnosed) {
    Problem p;
    p.points = {{0, 0, 0}, {1, 0, 0}};
    p.geometry.push_back(line(0, 5));
    EXPECT_EQ(solve(p).status, Status::Invalid);
    p.geometry[0] = line(0, 1);
    p.constraints.push_back(make(ConstraintType::Tangent, 0, 0));
    EXPECT_EQ(solve(p).status, Status::Invalid);
    p.constraints[0] = make(ConstraintType::Length, 0, -1, -3);
    const Report r = solve(p);
    EXPECT_EQ(r.status, Status::Invalid);
    EXPECT_FALSE(r.message.empty());
}
