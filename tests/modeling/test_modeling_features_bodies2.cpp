// Тела детали, этап A6: разделение, перемещение и сопряжение, масштаб (в том числе неравномерный)
// и зеркальная деталь. Эталоны — формулы: сумма объёмов частей равна объёму тела; объём шара
// и цилиндра; объём × kx·ky·kz; объём при отражении сохраняется, а знак ориентации (определитель
// тройки рёбер из общей вершины) меняется.

#include "features_test_util.hpp"

#include <BRepBuilderAPI_Transform.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <gp_Ax2.hxx>

#include <algorithm>
#include <tuple>

#include <gtest/gtest.h>

using namespace ft;

namespace {

constexpr double kPi = 3.14159265358979323846;

TopoDS_Face planeTool(const gp_Pnt& origin, const gp_Dir& normal, double half = 500.0) {
    return TopoDS::Face(BRepBuilderAPI_MakeFace(gp_Pln(origin, normal), -half, half, -half, half).Face());
}

double preciseVolume(const TopoDS_Shape& s) {
    GProp_GProps p;
    BRepGProp::VolumeProperties(s, p, 1e-9, false, true);
    return p.Mass();
}

TopoDS_Shape applied(const TopoDS_Shape& s, const gp_Trsf& t) { return BRepBuilderAPI_Transform(s, t, true).Shape(); }

gp_Pnt centreOf(const TopoDS_Shape& s) {
    GProp_GProps g;
    BRepGProp::VolumeProperties(s, g);
    return g.CentreOfMass();
}

std::vector<TopoDS_Shape> sortedByX(const TopoDS_Shape& s) {
    std::vector<TopoDS_Shape> b = solidsOf(s);
    std::sort(b.begin(), b.end(), [](const TopoDS_Shape& x, const TopoDS_Shape& y) { return centreOf(x).X() < centreOf(y).X(); });
    return b;
}

void bounds(const TopoDS_Shape& s, double* lo, double* hi) {
    Bnd_Box box;
    BRepBndLib::AddOptimal(s, box, false, false);
    box.Get(lo[0], lo[1], lo[2], hi[0], hi[1], hi[2]);
}

// Два тела: куб A = [0,10]³ и B = [20,30]×[0,10]×[0,10].
TopoDS_Shape twoCubes() {
    ExtrudeParams p;
    p.mode = FeatureMode::NewBody;
    p.distance = 10;
    auto r = extrude(rect(20, 0, 30, 10), box(10, 10, 10), p);
    EXPECT_TRUE(r.ok());
    return r.value().shape;
}

}  // namespace

// ---------------------------------------------------------------- разделение

TEST(FeaturesBodies2Split, PlaneCutsCubeIntoParts) {
    const TopoDS_Shape cube = box(10, 10, 10);
    SplitParams p;
    p.targets = {cube};
    p.tools = {planeTool(gp_Pnt(4, 0, 0), gp_Dir(1, 0, 0))};
    auto r = splitBodies(cube, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    const auto parts = sortedByX(r.value().shape);
    ASSERT_EQ(parts.size(), 2u);
    EXPECT_NEAR(volume(parts[0]), 400.0, 1e-8);
    EXPECT_NEAR(volume(parts[1]), 600.0, 1e-8);
    EXPECT_NEAR(volume(parts[0]) + volume(parts[1]), 1000.0, 1e-8);  // сумма частей = объём тела
    EXPECT_TRUE(valid(r.value().shape));
    // Грань разреза: общая, площадь 100; роль выдана одному образу инструмента.
    ASSERT_EQ(r.value().roles.size(), 1u);
    EXPECT_EQ(r.value().roles.front().second, "Cut1.1");
    EXPECT_NEAR(area(r.value().roles.front().first), 100.0, 1e-8);
    // История: грань x = 0 куба осталась гранью левой части (без изменений), грань y = 0 разрезана
    // на два образа — по одному в каждой части.
    const TopoDS_Face left = planeFaceAt(cube, 0, 0);
    EXPECT_TRUE(contains(parts[0], left));
    const TopoDS_Face front = planeFaceAt(cube, 1, 0);
    ASSERT_EQ(r.value().history->Modified(front).Size(), 2u);
    int inLeft = 0, inRight = 0;
    for (const TopoDS_Shape& m : r.value().history->Modified(front)) {
        inLeft += contains(parts[0], m) ? 1 : 0;
        inRight += contains(parts[1], m) ? 1 : 0;
    }
    EXPECT_EQ(inLeft, 1);
    EXPECT_EQ(inRight, 1);
}

TEST(FeaturesBodies2Split, KeepBySideAndByElement) {
    const TopoDS_Shape cube = box(10, 10, 10);
    for (auto [keep, v, cx] : {std::tuple{SplitKeep::Positive, 600.0, 7.0}, std::tuple{SplitKeep::Negative, 400.0, 2.0}}) {
        SplitParams p;
        p.targets = {cube};
        p.tools = {planeTool(gp_Pnt(4, 0, 0), gp_Dir(1, 0, 0))};
        p.keep = keep;
        auto r = splitBodies(cube, p);
        ASSERT_TRUE(r.ok()) << r.error().message;
        ASSERT_EQ(solidsOf(r.value().shape).size(), 1u);
        EXPECT_NEAR(volume(r.value().shape), v, 1e-8);
        EXPECT_NEAR(centreOf(r.value().shape).X(), cx, 1e-8);
    }
    // Нормаль инструмента -X меняет стороны.
    SplitParams q;
    q.targets = {cube};
    q.tools = {planeTool(gp_Pnt(4, 0, 0), gp_Dir(-1, 0, 0))};
    q.keep = SplitKeep::Positive;
    auto flipped = splitBodies(cube, q);
    ASSERT_TRUE(flipped.ok());
    EXPECT_NEAR(volume(flipped.value().shape), 400.0, 1e-8);
    // По элементу: грань x = 10 — остаётся правая часть.
    SplitParams e;
    e.targets = {cube};
    e.tools = {planeTool(gp_Pnt(4, 0, 0), gp_Dir(1, 0, 0))};
    e.keepElements = {planeFaceAt(cube, 0, 10)};
    auto byElement = splitBodies(cube, e);
    ASSERT_TRUE(byElement.ok()) << byElement.error().message;
    EXPECT_NEAR(volume(byElement.value().shape), 600.0, 1e-8);
    // Удалённые элементы — IsRemoved: грань x = 0 исчезла.
    EXPECT_TRUE(byElement.value().history->IsRemoved(planeFaceAt(cube, 0, 0)));
}

TEST(FeaturesBodies2Split, SphereAndCylinderAgainstFormulas) {
    const double r = 5.0;
    const TopoDS_Shape sphere = BRepPrimAPI_MakeSphere(gp_Pnt(0, 0, 0), r).Shape();
    SplitParams p;
    p.targets = {sphere};
    p.tools = {planeTool(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1))};
    auto half = splitBodies(sphere, p);
    ASSERT_TRUE(half.ok()) << half.error().message;
    const auto hemis = solidsOf(half.value().shape);
    ASSERT_EQ(hemis.size(), 2u);
    for (const auto& h : hemis) EXPECT_NEAR(volume(h), 2.0 / 3.0 * kPi * r * r * r, 1e-6);

    // Поверхность разреза — цилиндр радиуса 3 внутри бруса: части — цилиндр πr²h и остаток.
    const TopoDS_Shape block = BRepPrimAPI_MakeBox(gp_Pnt(-10, -10, 0), 20, 20, 20).Shape();
    const TopoDS_Shape drum = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, -5), gp_Dir(0, 0, 1)), 3.0, 30.0).Shape();
    TopoDS_Face lateral;
    for (TopExp_Explorer ex(drum, TopAbs_FACE); ex.More(); ex.Next())
        if (BRepAdaptor_Surface(TopoDS::Face(ex.Current())).GetType() == GeomAbs_Cylinder) lateral = TopoDS::Face(ex.Current());
    ASSERT_FALSE(lateral.IsNull());
    SplitParams c;
    c.targets = {block};
    c.tools = {lateral};
    auto cyl = splitBodies(block, c);
    ASSERT_TRUE(cyl.ok()) << cyl.error().message;
    auto pieces = solidsOf(cyl.value().shape);
    ASSERT_EQ(pieces.size(), 2u);
    std::vector<double> volumes{volume(pieces[0]), volume(pieces[1])};
    std::sort(volumes.begin(), volumes.end());
    EXPECT_NEAR(volumes[0], kPi * 9.0 * 20.0, 1e-6);
    EXPECT_NEAR(volumes[1], 8000.0 - kPi * 9.0 * 20.0, 1e-6);
}

TEST(FeaturesBodies2Split, FaceOfAnotherBodyAndOtherBodiesUntouched) {
    const TopoDS_Shape part = twoCubes();
    const auto bodies = sortedByX(part);
    ASSERT_EQ(bodies.size(), 2u);
    // Инструмент — плоскость x = 5 (самостоятельная грань); тело B не затронуто.
    SplitParams p;
    p.targets = {bodies[0]};
    p.tools = {planeTool(gp_Pnt(5, 0, 0), gp_Dir(1, 0, 0))};
    auto r = splitBodies(part, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(solidsOf(r.value().shape).size(), 3u);
    EXPECT_NEAR(volume(r.value().shape), 2000.0, 1e-8);
    EXPECT_TRUE(contains(r.value().shape, bodies[1]));  // B — тот же solid

    // Инструмент — грань тела детали: плоскость x = 20 грани B не пересекает A (ошибка), а продолженная — делит.
    SplitParams q;
    q.targets = {bodies[0]};
    q.tools = {planeFaceAt(bodies[1], 0, 20)};
    auto miss = splitBodies(part, q);
    ASSERT_FALSE(miss.ok());
    EXPECT_NE(miss.error().message.find("does not divide"), std::string::npos);
}

TEST(FeaturesBodies2Split, Errors) {
    const TopoDS_Shape cube = box(10, 10, 10);
    SplitParams p;
    p.targets = {cube};
    p.tools = {planeTool(gp_Pnt(50, 0, 0), gp_Dir(1, 0, 0))};
    auto miss = splitBodies(cube, p);
    ASSERT_FALSE(miss.ok());
    EXPECT_NE(miss.error().message.find("does not divide"), std::string::npos);
    p.tools.clear();
    EXPECT_FALSE(splitBodies(cube, p).ok());
    p.tools = {planeTool(gp_Pnt(4, 0, 0), gp_Dir(1, 0, 0)), planeTool(gp_Pnt(6, 0, 0), gp_Dir(1, 0, 0))};
    p.keep = SplitKeep::Positive;
    auto many = splitBodies(cube, p);
    ASSERT_FALSE(many.ok());
    EXPECT_NE(many.error().message.find("exactly one tool"), std::string::npos);
    // Грань самого тела — не инструмент.
    SplitParams own;
    own.targets = {cube};
    own.tools = {planeFaceAt(cube, 0, 10)};
    EXPECT_FALSE(splitBodies(cube, own).ok());
    // Тело не из детали.
    SplitParams alien;
    alien.targets = {box(1, 1, 1)};
    alien.tools = {planeTool(gp_Pnt(0.5, 0, 0), gp_Dir(1, 0, 0))};
    EXPECT_FALSE(splitBodies(cube, alien).ok());
    // Две плоскости: три части, сумма объёмов равна объёму.
    SplitParams two;
    two.targets = {cube};
    two.tools = {planeTool(gp_Pnt(3, 0, 0), gp_Dir(1, 0, 0)), planeTool(gp_Pnt(0, 7, 0), gp_Dir(0, 1, 0))};
    auto four = splitBodies(cube, two);
    ASSERT_TRUE(four.ok()) << four.error().message;
    const auto quarters = solidsOf(four.value().shape);
    ASSERT_EQ(quarters.size(), 4u);
    double sum = 0.0;
    for (const auto& s : quarters) sum += volume(s);
    EXPECT_NEAR(sum, 1000.0, 1e-8);
}

// ---------------------------------------------------------------- перемещение

TEST(FeaturesBodies2Move, TranslateRotateCopy) {
    const TopoDS_Shape part = twoCubes();
    const auto bodies = sortedByX(part);
    gp_Trsf t;
    t.SetTranslation(gp_Vec(0, 0, 7));
    auto moved = moveBodies(part, {bodies[0]}, t, false);
    ASSERT_TRUE(moved.ok()) << moved.error().message;
    const auto after = sortedByX(moved.value().shape);
    ASSERT_EQ(after.size(), 2u);
    EXPECT_NEAR(volume(moved.value().shape), 2000.0, 1e-9);
    EXPECT_NEAR(centreOf(after[0]).Z(), 12.0, 1e-9);
    EXPECT_NEAR(centreOf(after[1]).Z(), 5.0, 1e-9);  // неперемещённое тело — прежнее
    EXPECT_TRUE(contains(moved.value().shape, bodies[1]));
    // Грань моего тела — Modified образ на расстоянии 7.
    const TopoDS_Face top = planeFaceAt(bodies[0], 2, 10);
    ASSERT_EQ(moved.value().history->Modified(top).Size(), 1u);
    EXPECT_NEAR(faceCentroid(moved.value().history->Modified(top).First()).Z(), 17.0, 1e-9);

    // Поворот на 90° вокруг оси Z через (20, 5): куб A = [0,10]² переходит в [15,25]×[-5, 5]...
    gp_Trsf r;
    r.SetRotation(gp_Ax1(gp_Pnt(20, 5, 0), gp_Dir(0, 0, 1)), kPi / 2);
    auto rotated = moveBodies(part, {bodies[0]}, r, false);
    ASSERT_TRUE(rotated.ok()) << rotated.error().message;
    const gp_Pnt c = centreOf(sortedByX(rotated.value().shape)[0]);
    // Центр (5,5,5) вокруг (20,5): (x-20, y-5) = (-15, 0) -> (0, -15): (20, -10, 5).
    EXPECT_NEAR(c.X(), 20.0, 1e-9);
    EXPECT_NEAR(c.Y(), -10.0, 1e-9);
    EXPECT_NEAR(c.Z(), 5.0, 1e-9);
    EXPECT_NEAR(volume(rotated.value().shape), 2000.0, 1e-9);

    // Копия: тело остаётся, добавляется копия.
    auto copy = moveBodies(part, {bodies[0]}, t, true);
    ASSERT_TRUE(copy.ok()) << copy.error().message;
    EXPECT_EQ(solidsOf(copy.value().shape).size(), 3u);
    EXPECT_NEAR(volume(copy.value().shape), 3000.0, 1e-9);
    EXPECT_TRUE(contains(copy.value().shape, bodies[0]));
}

TEST(FeaturesBodies2Move, Errors) {
    const TopoDS_Shape part = twoCubes();
    const auto bodies = sortedByX(part);
    EXPECT_FALSE(moveBodies(part, {bodies[0]}, gp_Trsf(), false).ok());  // нулевое перемещение
    gp_Trsf mirror;
    mirror.SetMirror(gp_Ax2(gp_Pnt(0, 0, 0), gp_Dir(1, 0, 0)));
    EXPECT_FALSE(moveBodies(part, {bodies[0]}, mirror, false).ok());
    gp_Trsf scale;
    scale.SetScale(gp_Pnt(0, 0, 0), 2.0);
    EXPECT_FALSE(moveBodies(part, {bodies[0]}, scale, false).ok());
    gp_Trsf t;
    t.SetTranslation(gp_Vec(1, 0, 0));
    EXPECT_FALSE(moveBodies(part, {}, t, false).ok());
    EXPECT_FALSE(moveBodies(part, {box(1, 1, 1)}, t, false).ok());
}

TEST(FeaturesBodies2Move, Mates) {
    // Неподвижный куб A = [0,10]³ (верх z = 10, нормаль +Z); подвижный B = [0,4]³ рядом.
    const TopoDS_Shape a = box(10, 10, 10);
    const TopoDS_Shape b = BRepPrimAPI_MakeBox(gp_Pnt(30, 30, 30), 4, 4, 4).Shape();
    const TopoDS_Face top = planeFaceAt(a, 2, 10);

    // Совпадение: боковая грань x = 34 тела B (нормаль +X) ложится на верх A, тело B — над A.
    auto t1 = mateTransform(planeFaceAt(b, 0, 34), top, MateType::Coincident, 0.0);
    ASSERT_TRUE(t1.ok()) << t1.error().message;
    const TopoDS_Shape m1 = applied(b, t1.value());
    double lo[3], hi[3];
    bounds(m1, lo, hi);
    EXPECT_NEAR(lo[2], 10.0, 1e-7);   // тело B начинается на верхней грани A
    EXPECT_NEAR(hi[2], 14.0, 1e-7);   // и не пересекает A
    EXPECT_NEAR(volume(m1), 64.0, 1e-9);

    // Зазор 2 мм вдоль нормали неподвижной грани.
    auto t2 = mateTransform(planeFaceAt(b, 0, 34), top, MateType::Coincident, 2.0);
    ASSERT_TRUE(t2.ok());
    bounds(applied(b, t2.value()), lo, hi);
    EXPECT_NEAR(lo[2], 12.0, 1e-7);

    // Выравнивание заподлицо: верх B (z = 34, нормаль +Z) в одной плоскости с верхом A.
    auto t3 = mateTransform(planeFaceAt(b, 2, 34), top, MateType::Aligned, 0.0);
    ASSERT_TRUE(t3.ok());
    bounds(applied(b, t3.value()), lo, hi);
    EXPECT_NEAR(hi[2], 10.0, 1e-7);
    EXPECT_NEAR(lo[0], 30.0, 1e-7);  // в плоскости грани тело не сдвигается

    // Соосность: цилиндры радиуса 2 с осями Z через (0,0) и (20,5); ось подвижного приходит на ось неподвижного.
    const TopoDS_Shape fixedCyl = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)), 2.0, 10.0).Shape();
    const TopoDS_Shape movingCyl = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(20, 5, 3), gp_Dir(0, 0, 1)), 2.0, 6.0).Shape();
    auto lateral = [](const TopoDS_Shape& s) {
        for (TopExp_Explorer ex(s, TopAbs_FACE); ex.More(); ex.Next())
            if (BRepAdaptor_Surface(TopoDS::Face(ex.Current())).GetType() == GeomAbs_Cylinder) return TopoDS::Face(ex.Current());
        return TopoDS_Face();
    };
    auto t4 = mateTransform(lateral(movingCyl), lateral(fixedCyl), MateType::Concentric, 1.5);
    ASSERT_TRUE(t4.ok()) << t4.error().message;
    const gp_Pnt c = centreOf(applied(movingCyl, t4.value()));
    EXPECT_NEAR(c.X(), 0.0, 1e-7);
    EXPECT_NEAR(c.Y(), 0.0, 1e-7);
    EXPECT_NEAR(c.Z(), 6.0 + 1.5, 1e-7);  // середина 3..9 плюс сдвиг вдоль оси 1.5

    // Ось подвижного цилиндра наклонена: после сопряжения оси параллельны.
    gp_Trsf tilt;
    tilt.SetRotation(gp_Ax1(gp_Pnt(20, 5, 3), gp_Dir(1, 0, 0)), 0.3);
    const TopoDS_Shape tilted = applied(movingCyl, tilt);
    auto t5 = mateTransform(lateral(tilted), lateral(fixedCyl), MateType::Concentric, 0.0);
    ASSERT_TRUE(t5.ok());
    const TopoDS_Shape m5 = applied(tilted, t5.value());
    EXPECT_NEAR(centreOf(m5).X(), 0.0, 1e-7);
    EXPECT_NEAR(centreOf(m5).Y(), 0.0, 1e-7);
    BRepAdaptor_Surface s5(lateral(m5), false);
    EXPECT_NEAR(std::abs(s5.Cylinder().Axis().Direction().Z()), 1.0, 1e-9);

    // Ошибки: грани не того типа.
    EXPECT_FALSE(mateTransform(lateral(movingCyl), top, MateType::Coincident, 0.0).ok());
    EXPECT_FALSE(mateTransform(top, planeFaceAt(a, 0, 10), MateType::Concentric, 0.0).ok());
}

// ---------------------------------------------------------------- масштаб

TEST(FeaturesBodies2Scale, UniformAndNonUniformAgainstFormulas) {
    const TopoDS_Shape cube = box(10, 10, 10);
    auto u = scaleBodies(cube, {cube}, 2, 2, 2, gp_Pnt(0, 0, 0), false);
    ASSERT_TRUE(u.ok()) << u.error().message;
    EXPECT_NEAR(volume(u.value().shape), 8000.0, 1e-8);
    EXPECT_NEAR(area(u.value().shape), 4.0 * 600.0, 1e-8);
    double lo[3], hi[3];
    bounds(u.value().shape, lo, hi);
    EXPECT_NEAR(hi[0], 20.0, 1e-7);

    // Относительно центра куба (5,5,5): [-5,15]³.
    auto about = scaleBodies(cube, {cube}, 2, 2, 2, gp_Pnt(5, 5, 5), false);
    ASSERT_TRUE(about.ok());
    bounds(about.value().shape, lo, hi);
    EXPECT_NEAR(lo[0], -5.0, 1e-7);
    EXPECT_NEAR(hi[2], 15.0, 1e-7);

    // Неравномерный: брус — объём × kx·ky·kz.
    auto n = scaleBodies(cube, {cube}, 2, 3, 0.5, gp_Pnt(0, 0, 0), false);
    ASSERT_TRUE(n.ok()) << n.error().message;
    EXPECT_NEAR(volume(n.value().shape), 1000.0 * 2 * 3 * 0.5, 1e-6);
    bounds(n.value().shape, lo, hi);
    EXPECT_NEAR(hi[0], 20.0, 1e-6);
    EXPECT_NEAR(hi[1], 30.0, 1e-6);
    EXPECT_NEAR(hi[2], 5.0, 1e-6);
    EXPECT_TRUE(valid(n.value().shape));

    // Шар → эллипсоид: V = 4/3·π·a·b·c.
    const double r = 5.0;
    const TopoDS_Shape sphere = BRepPrimAPI_MakeSphere(gp_Pnt(0, 0, 0), r).Shape();
    auto e = scaleBodies(sphere, {sphere}, 1, 2, 3, gp_Pnt(0, 0, 0), false);
    ASSERT_TRUE(e.ok()) << e.error().message;
    EXPECT_NEAR(preciseVolume(e.value().shape), 4.0 / 3.0 * kPi * (1 * r) * (2 * r) * (3 * r), 1e-6 * 3141.6);  // B-сплайн аппроксимирует сферу: ~1e-7
    // Цилиндр с неравномерным масштабом по оси: V = πr²h·kx·ky·kz.
    const TopoDS_Shape cyl = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)), 3.0, 8.0).Shape();
    auto c = scaleBodies(cyl, {cyl}, 2, 2, 5, gp_Pnt(0, 0, 0), false);
    ASSERT_TRUE(c.ok());
    EXPECT_NEAR(preciseVolume(c.value().shape), kPi * 9.0 * 8.0 * 20.0, 1e-6 * 4523.9);  // равные kx = ky — по оси цилиндра масштаб 5
    auto cn = scaleBodies(cyl, {cyl}, 2, 4, 1, gp_Pnt(0, 0, 0), false);
    ASSERT_TRUE(cn.ok());
    EXPECT_NEAR(preciseVolume(cn.value().shape), kPi * 9.0 * 8.0 * 8.0, 1e-6 * 1809.6);
}

TEST(FeaturesBodies2Scale, CopyHistoryAndErrors) {
    const TopoDS_Shape part = twoCubes();
    const auto bodies = sortedByX(part);
    auto copy = scaleBodies(part, {bodies[0]}, 3, 3, 3, gp_Pnt(0, 0, 0), true);
    ASSERT_TRUE(copy.ok()) << copy.error().message;
    EXPECT_EQ(solidsOf(copy.value().shape).size(), 3u);
    EXPECT_NEAR(volume(copy.value().shape), 2000.0 + 27000.0, 1e-7);
    EXPECT_TRUE(contains(copy.value().shape, bodies[0]));

    auto replaced = scaleBodies(part, {bodies[0]}, 0.5, 0.5, 0.5, gp_Pnt(0, 0, 0), false);
    ASSERT_TRUE(replaced.ok());
    EXPECT_NEAR(volume(replaced.value().shape), 1000.0 + 125.0, 1e-8);
    const TopoDS_Face top = planeFaceAt(bodies[0], 2, 10);
    ASSERT_EQ(replaced.value().history->Modified(top).Size(), 1u);
    EXPECT_NEAR(faceCentroid(replaced.value().history->Modified(top).First()).Z(), 5.0, 1e-9);

    EXPECT_FALSE(scaleBodies(part, {bodies[0]}, -1, 1, 1, gp_Pnt(0, 0, 0), false).ok());
    EXPECT_FALSE(scaleBodies(part, {bodies[0]}, 0, 1, 1, gp_Pnt(0, 0, 0), false).ok());
    EXPECT_FALSE(scaleBodies(part, {bodies[0]}, 1, 1, 1, gp_Pnt(0, 0, 0), false).ok());
    EXPECT_FALSE(scaleBodies(part, {}, 2, 2, 2, gp_Pnt(0, 0, 0), false).ok());
    EXPECT_FALSE(scaleBodies(part, {box(1, 1, 1)}, 2, 2, 2, gp_Pnt(0, 0, 0), false).ok());
}

// ---------------------------------------------------------------- зеркальная деталь

TEST(FeaturesBodies2Mirror, VolumeKeptOrientationFlips) {
    // Ломаный брусок: основание 10×20×30 и штифт — объём и центр масс известны.
    const TopoDS_Shape base = BRepPrimAPI_MakeBox(10, 20, 30).Shape();
    auto r = mirrorPart(base, gp_Ax2(gp_Pnt(0, 0, 0), gp_Dir(1, 0, 0)));
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(volume(r.value().shape), 6000.0, 1e-8);  // объём зеркальной детали равен объёму исходной
    EXPECT_NEAR(centreOf(r.value().shape).X(), -5.0, 1e-9);
    EXPECT_TRUE(valid(r.value().shape));
    // Ориентация: определитель тройки рёбер из вершины (0,0,0) в образах.
    auto image = [&](const gp_Pnt& p) {
        for (TopExp_Explorer ex(base, TopAbs_VERTEX); ex.More(); ex.Next())
            if (BRep_Tool::Pnt(TopoDS::Vertex(ex.Current())).Distance(p) < 1e-9) {
                const auto& list = r.value().history->Modified(ex.Current());
                EXPECT_EQ(list.Size(), 1u);
                return BRep_Tool::Pnt(TopoDS::Vertex(list.First()));
            }
        ADD_FAILURE() << "no vertex";
        return gp_Pnt();
    };
    auto det = [](const gp_Pnt& o, const gp_Pnt& a, const gp_Pnt& b, const gp_Pnt& c) {
        return gp_Vec(o, a).Dot(gp_Vec(o, b).Crossed(gp_Vec(o, c)));
    };
    const double before = det(gp_Pnt(0, 0, 0), gp_Pnt(10, 0, 0), gp_Pnt(0, 20, 0), gp_Pnt(0, 0, 30));
    const double after = det(image(gp_Pnt(0, 0, 0)), image(gp_Pnt(10, 0, 0)), image(gp_Pnt(0, 20, 0)), image(gp_Pnt(0, 0, 30)));
    EXPECT_NEAR(before, 6000.0, 1e-9);
    EXPECT_NEAR(after, -6000.0, 1e-9);
    // Двойное отражение возвращает ориентацию.
    auto twice = mirrorPart(r.value().shape, gp_Ax2(gp_Pnt(0, 0, 0), gp_Dir(1, 0, 0)));
    ASSERT_TRUE(twice.ok());
    EXPECT_NEAR(centreOf(twice.value().shape).X(), 5.0, 1e-9);
}

TEST(FeaturesBodies2Mirror, AllBodiesAreMirrored) {
    const TopoDS_Shape part = twoCubes();
    auto r = mirrorPart(part, gp_Ax2(gp_Pnt(15, 0, 0), gp_Dir(1, 0, 0)));
    ASSERT_TRUE(r.ok());
    const auto after = sortedByX(r.value().shape);
    ASSERT_EQ(after.size(), 2u);
    EXPECT_NEAR(centreOf(after[0]).X(), 30.0 - 25.0, 1e-9);  // 25 → 5
    EXPECT_NEAR(centreOf(after[1]).X(), 30.0 - 5.0, 1e-9);   // 5 → 25
    EXPECT_NEAR(volume(r.value().shape), 2000.0, 1e-8);
}
