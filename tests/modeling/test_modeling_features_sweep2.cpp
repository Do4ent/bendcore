// Кинематика уровня 2 (A3): закручивание (угол на длину), вспомогательная поверхность и
// сохранение нормали (постоянная ориентация профиля). Эталоны — формулы в тестах: объём тела с
// центрально-симметричным сечением по траектории — площадь сечения × длина траектории (первый
// член теоремы Паппа — Гульдина для сечения с центром на траектории), положение вершин
// повёрнутого сечения — по формуле поворота.

#include "features_test_util.hpp"

#include <BRepAlgoAPI_Section.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepLib.hxx>
#include <Geom2d_Line.hxx>
#include <Geom_CylindricalSurface.hxx>
#include <gtest/gtest.h>

using namespace ft;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDeg = kPi / 180.0;

// Прямоугольник a × b с центром в начале плоскости: оси профиля — X и Y, нормаль — вдоль пути.
Profile centredRect(const gp_Ax3& ax, double a, double b) {
    const gp_Pnt c = ax.Location();
    auto pt = [&](double x, double y) {
        return gp_Pnt(c.XYZ() + ax.XDirection().XYZ() * x + ax.YDirection().XYZ() * y);
    };
    BRepBuilderAPI_MakePolygon poly(pt(-a / 2, -b / 2), pt(a / 2, -b / 2), pt(a / 2, b / 2), pt(-a / 2, b / 2), true);
    BRepBuilderAPI_MakeFace mf(gp_Pln(ax), poly.Wire(), true);
    return Profile{mf.Face(), ax};
}

// Объём с адаптивным интегрированием: поверхности закрученной ленты — B-сплайны, и
// BRepGProp::VolumeProperties с фиксированным порядком Гаусса даёт на них погрешность в проценты.
double preciseVolume(const TopoDS_Shape& s) {
    GProp_GProps props;
    BRepGProp::VolumeProperties(s, props, 1e-7, false, false);
    return props.Mass();
}

TopoDS_Wire line(const gp_Pnt& a, const gp_Pnt& b) {
    return BRepBuilderAPI_MakeWire(BRepBuilderAPI_MakeEdge(a, b).Edge()).Wire();
}

// Вершины сечения тела плоскостью z = z0.
std::vector<gp_Pnt> sectionVertices(const TopoDS_Shape& solid, double z0) {
    BRepAlgoAPI_Section sec(solid, gp_Pln(gp_Pnt(0, 0, z0), gp::DZ()));
    sec.Build();
    std::vector<gp_Pnt> out;
    ShapeMap m;
    TopExp::MapShapes(sec.Shape(), TopAbs_VERTEX, m);
    for (int i = 1; i <= m.Extent(); ++i) out.push_back(BRep_Tool::Pnt(TopoDS::Vertex(m(i))));
    return out;
}

// Наибольшее расстояние от ожидаемых углов прямоугольника a × b, повёрнутого на angle, до ближайшей
// вершины сечения.
double cornerError(const std::vector<gp_Pnt>& vertices, double a, double b, double angle) {
    double worst = 0.0;
    for (int sx : {-1, 1})
        for (int sy : {-1, 1}) {
            const double x = sx * a / 2, y = sy * b / 2;
            const gp_Pnt expect(x * std::cos(angle) - y * std::sin(angle), x * std::sin(angle) + y * std::cos(angle), 0.0);
            double best = 1e300;
            for (const gp_Pnt& v : vertices) best = std::min(best, std::hypot(v.X() - expect.X(), v.Y() - expect.Y()));
            worst = std::max(worst, best);
        }
    return worst;
}

}  // namespace

TEST(SweepLevel2, TwistAlongStraightPathIsHelicalRibbon) {
    // Прямоугольник 10 × 4 вдоль оси Z на длине 50, закручивание 60° на каждые 20 мм: полный угол
    // 150°. Поперечные сечения сохраняют площадь: V = a·b·L (винтовая лента), а сечение на высоте z
    // повёрнуто на 60° · z / 20.
    const double a = 10, b = 4, L = 50, rate = 60 * kDeg, per = 20;
    SweepParams p;
    p.twist = SweepTwist{rate, per};
    auto r = sweep(centredRect(gp_Ax3(gp::Origin(), gp::DZ(), gp::DX()), a, b), line(gp::Origin(), gp_Pnt(0, 0, L)), {}, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_TRUE(valid(r.value().shape));
    EXPECT_EQ(count(r.value().shape, TopAbs_SOLID), 1);
    EXPECT_NEAR(preciseVolume(r.value().shape), a * b * L, 1e-4 * a * b * L);
    // Конечное сечение — на 150°, среднее — на 75°, начальное — не повёрнуто.
    EXPECT_LT(cornerError(sectionVertices(r.value().shape, L - 1e-6), a, b, rate * L / per), 0.02);
    EXPECT_LT(cornerError(sectionVertices(r.value().shape, L / 2), a, b, rate * (L / 2) / per), 0.02);
    EXPECT_LT(cornerError(sectionVertices(r.value().shape, 1e-6), a, b, 0.0), 0.02);
    // Торцы: начало — Modified грани профиля, конец — Generated.
    const TopoDS_Face top = planeFaceAt(r.value().shape, 2, L);
    ASSERT_FALSE(top.IsNull());
    EXPECT_NEAR(area(top), a * b, 1e-6);
}

TEST(SweepLevel2, TwistDirectionAndZeroTwist) {
    const double a = 10, b = 4, L = 30;
    const Profile prof = centredRect(gp_Ax3(gp::Origin(), gp::DZ(), gp::DX()), a, b);
    SweepParams neg;
    neg.twist = SweepTwist{-90 * kDeg, 30};  // 90° против положительного направления
    auto r = sweep(prof, line(gp::Origin(), gp_Pnt(0, 0, L)), {}, neg);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_LT(cornerError(sectionVertices(r.value().shape, L - 1e-6), a, b, -90 * kDeg), 0.02);
    EXPECT_NEAR(preciseVolume(r.value().shape), a * b * L, 2e-4 * a * b * L);

    // Нулевое закручивание — обычная кинематика: призма.
    SweepParams zero;
    zero.twist = SweepTwist{0.0, 10};
    auto z = sweep(prof, line(gp::Origin(), gp_Pnt(0, 0, L)), {}, zero);
    ASSERT_TRUE(z.ok()) << z.error().message;
    EXPECT_NEAR(volume(z.value().shape), a * b * L, 1e-6);
    EXPECT_EQ(count(z.value().shape, TopAbs_FACE), 6);
}

TEST(SweepLevel2, TwistAlongArcKeepsCrossSectionArea) {
    // Четверть дуги R = 30 в плоскости XY, профиль в точке (30, 0, 0) с нормалью +Y; закручивание
    // 120° на всю дугу. Сечение центрально-симметрично и центрировано на траектории: V = a·b·(π/2)·R.
    const double R = 30, a = 6, b = 3;
    const gp_Ax3 ax(gp_Pnt(R, 0, 0), gp::DY(), gp::DX());
    const TopoDS_Wire arc = BRepBuilderAPI_MakeWire(
        BRepBuilderAPI_MakeEdge(gp_Circ(gp_Ax2(gp::Origin(), gp::DZ()), R), 0.0, kPi / 2).Edge()).Wire();
    SweepParams p;
    p.twist = SweepTwist{120 * kDeg, R * kPi / 2};
    auto r = sweep(centredRect(ax, a, b), arc, {}, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_TRUE(valid(r.value().shape));
    const double v = a * b * (kPi / 2) * R;
    EXPECT_NEAR(preciseVolume(r.value().shape), v, 5e-4 * v);
}

TEST(SweepLevel2, TwistDiagnostics) {
    const Profile prof = centredRect(gp_Ax3(gp::Origin(), gp::DZ(), gp::DX()), 10, 4);
    const TopoDS_Wire path = line(gp::Origin(), gp_Pnt(0, 0, 20));
    SweepParams badLen;
    badLen.twist = SweepTwist{0.5, 0.0};
    EXPECT_EQ(sweep(prof, path, {}, badLen).error().code, ErrorCode::InvalidInput);
    SweepParams fixed;
    fixed.orientation = SweepOrientation::Fixed;
    fixed.twist = SweepTwist{0.5, 10};
    EXPECT_EQ(sweep(prof, path, {}, fixed).error().code, ErrorCode::Unsupported);
    SweepParams closed;
    closed.twist = SweepTwist{0.5, 10};
    const TopoDS_Wire circ = BRepBuilderAPI_MakeWire(
        BRepBuilderAPI_MakeEdge(gp_Circ(gp_Ax2(gp::Origin(), gp::DX()), 15.0)).Edge()).Wire();
    const Profile cprof = centredRect(gp_Ax3(gp_Pnt(0, 0, 15), gp::DY(), gp::DX()), 4, 2);
    EXPECT_FALSE(sweep(cprof, circ, {}, closed).ok());
}

TEST(SweepLevel2, KeepNormalConstantGivesParallelEnds) {
    // Профиль 8 × 6 в плоскости z = 0, траектория — четверть дуги R = 20, поднимающаяся от z = 0
    // до z = 20 с касательной +Z в начале: (R − R·cos φ, 0, R·sin φ). Постоянная ориентация
    // (профиль переносится без поворота): объём заметания — A · Δz = A · R (z растёт монотонно),
    // торец окончания параллелен профилю и лежит на z = R.
    const double R = 20, a = 8, b = 6;
    const Profile prof = centredRect(gp_Ax3(gp::Origin(), gp::DZ(), gp::DX()), a, b);
    const TopoDS_Wire arc = BRepBuilderAPI_MakeWire(
        BRepBuilderAPI_MakeEdge(gp_Circ(gp_Ax2(gp_Pnt(R, 0, 0), gp::DY(), gp::DZ()), R), 1.5 * kPi, 2 * kPi).Edge()).Wire();
    SweepParams p;
    p.orientation = SweepOrientation::Fixed;
    auto r = sweep(prof, arc, {}, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_TRUE(valid(r.value().shape));
    EXPECT_NEAR(volume(r.value().shape), a * b * R, 1e-4 * a * b * R);
    const TopoDS_Face end = planeFaceAt(r.value().shape, 2, R);
    ASSERT_FALSE(end.IsNull()) << "the end cap must stay parallel to the profile";
    EXPECT_NEAR(area(end), a * b, 1e-6);
    // Сравнение: поворот профиля по Френе даёт торец с нормалью вдоль +X (профиль ⟂ траектории).
    SweepParams follow;
    auto f = sweep(prof, arc, {}, follow);
    ASSERT_TRUE(f.ok()) << f.error().message;
    EXPECT_TRUE(planeFaceAt(f.value().shape, 2, R).IsNull());
}

TEST(SweepLevel2, SupportSurfaceOnPlane) {
    // Траектория — дуга на плоской опорной грани z = 0: бинормаль профиля — нормаль грани, поэтому
    // профиль не кренится; объём тора-сектора: Папп — Гульдин, угол · R · площадь (центр профиля на пути).
    const double R = 20, a = 6, b = 4;
    const Profile prof = centredRect(gp_Ax3(gp_Pnt(R, 0, 0), gp::DY(), gp::DX()), a, b);
    const TopoDS_Wire arc = BRepBuilderAPI_MakeWire(
        BRepBuilderAPI_MakeEdge(gp_Circ(gp_Ax2(gp::Origin(), gp::DZ()), R), 0.0, kPi / 2).Edge()).Wire();
    SweepParams p;
    p.orientation = SweepOrientation::Support;
    p.support = BRepBuilderAPI_MakeFace(gp_Pln(gp::Origin(), gp::DZ()), -50, 50, -50, 50).Face();
    auto r = sweep(prof, arc, {}, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_TRUE(valid(r.value().shape));
    const double v = (kPi / 2) * R * a * b;
    EXPECT_NEAR(volume(r.value().shape), v, 1e-4 * v);

    // Траектория вне опорной грани — диагностика.
    SweepParams off = p;
    off.support = BRepBuilderAPI_MakeFace(gp_Pln(gp_Pnt(0, 0, 5), gp::DZ()), -50, 50, -50, 50).Face();
    auto bad = sweep(prof, arc, {}, off);
    ASSERT_FALSE(bad.ok());
    EXPECT_EQ(bad.error().code, ErrorCode::InvalidInput);
}

TEST(SweepLevel2, SupportSurfaceOnCylinderFollowsHelix) {
    // Винтовая линия на цилиндре R = 20 с шагом 30 на 1,25 витка; профиль 4 × 2 с центром на линии
    // (ось профиля X — радиальная). Сечение центрально-симметрично: V = a·b·L, L — длина винтовой линии.
    const double R = 20, pitch = 30, turns = 1.25, a = 4, b = 2;
    opencascade::handle<Geom_CylindricalSurface> cyl = new Geom_CylindricalSurface(gp_Ax3(gp::Origin(), gp::DZ(), gp::DX()), R);
    const double theta1 = turns * 2 * kPi;
    opencascade::handle<Geom2d_Line> l2d = new Geom2d_Line(gp_Pnt2d(0, 0), gp_Dir2d(1.0, pitch / (2 * kPi)));
    // Параметр Geom2d_Line — длина по единичному направлению (1, k) с k = pitch / 2π: du = t / sqrt(1 + k²).
    const double k = pitch / (2 * kPi);
    BRepBuilderAPI_MakeEdge helix(l2d, cyl, 0.0, theta1 * std::sqrt(1.0 + k * k));
    ASSERT_TRUE(helix.IsDone());
    TopoDS_Edge e = helix.Edge();
    BRepLib::BuildCurves3d(e);
    const TopoDS_Wire path = BRepBuilderAPI_MakeWire(e).Wire();
    const double L = turns * std::hypot(2 * kPi * R, pitch);
    // Касательная в начале (R, 0, 0): (0, 2πR, pitch) / норма; плоскость профиля ей перпендикулярна.
    const gp_Dir t(0.0, 2 * kPi * R, pitch);
    const gp_Dir xr = gp::DX();  // радиальное направление, ⟂ t
    const gp_Ax3 ax(gp_Pnt(R, 0, 0), t, xr);
    const Profile prof = centredRect(ax, a, b);
    SweepParams p;
    p.orientation = SweepOrientation::Support;
    p.support = BRepBuilderAPI_MakeFace(cyl, 0.0, 2 * kPi, -10.0, 60.0, 1e-7).Face();
    auto r = sweep(prof, path, {}, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_TRUE(valid(r.value().shape));
    EXPECT_EQ(count(r.value().shape, TopAbs_SOLID), 1);
    EXPECT_NEAR(preciseVolume(r.value().shape), a * b * L, 2e-3 * a * b * L);
}

TEST(SweepLevel2, TwistHistoryNamesCapsAndWalls) {
    // Грань профиля: торец начала — Modified, торец окончания — Generated; ребро профиля порождает
    // одну боковую грань (гладкая поверхность по сечениям), вершина — боковое ребро.
    const double a = 10, b = 4, L = 40;
    const Profile prof = centredRect(gp_Ax3(gp::Origin(), gp::DZ(), gp::DX()), a, b);
    SweepParams p;
    p.twist = SweepTwist{45 * kDeg, 20};
    auto r = sweep(prof, line(gp::Origin(), gp_Pnt(0, 0, L)), {}, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    const auto& h = r.value().history;
    ASSERT_EQ(h->Modified(prof.face).Extent(), 1);
    EXPECT_NEAR(faceCentroid(h->Modified(prof.face).First()).Z(), 0.0, 1e-9);
    bool top = false;
    for (const TopoDS_Shape& g : h->Generated(prof.face))
        if (g.ShapeType() == TopAbs_FACE && std::abs(faceCentroid(g).Z() - L) < 1e-9) top = true;
    EXPECT_TRUE(top);
    int walls = 0;
    for (TopExp_Explorer ex(prof.face, TopAbs_EDGE); ex.More(); ex.Next()) {
        ASSERT_EQ(h->Generated(ex.Current()).Extent(), 1);
        ++walls;
    }
    EXPECT_EQ(walls, 4);
    EXPECT_EQ(count(r.value().shape, TopAbs_FACE), 6);
}
