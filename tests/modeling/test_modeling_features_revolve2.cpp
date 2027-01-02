// Вращение уровня 2 (A3): окончание до вершины и до поверхности, в две стороны. Эталоны — теорема
// Паппа (V = θ · A · x̄) и интегралы по радиусу, записанные в самих тестах.

#include "features_test_util.hpp"

#include <BRepPrimAPI_MakeCylinder.hxx>
#include <gtest/gtest.h>

using namespace ft;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDeg = kPi / 180.0;

// Профиль x ∈ [x0, x1], y ∈ [0, h] в плоскости z = 0 (нормаль +Z); ось — ось Y.
Profile band(double x0, double x1, double h) { return rect(x0, 0, x1, h); }

RevolveParams aroundY() {
    RevolveParams p;
    p.axis = gp_Ax1(gp::Origin(), gp::DY());
    return p;
}

// Точка на расстоянии r от оси Y, повёрнутая от +X на θ вокруг +Y (правило правой руки: +X → −Z).
gp_Pnt atAngle(double r, double y, double theta) { return gp_Pnt(r * std::cos(theta), y, -r * std::sin(theta)); }

// Грань плоскости, проходящей через ось Y под углом θ (полуплоскость θ и её продолжение).
TopoDS_Face meridianPlane(double theta) {
    const gp_Dir d(std::cos(theta), 0.0, -std::sin(theta));
    const gp_Dir n = gp_Dir(gp_Vec(d).Crossed(gp_Vec(gp::DY())));
    return BRepBuilderAPI_MakeFace(gp_Pln(gp::Origin(), n), -3, 3, -3, 3).Face();  // мала: продолжается
}

RevolveEnd angleEnd(double a) { RevolveEnd e; e.type = RevolveEndType::Angle; e.angle = a; return e; }
RevolveEnd vertexEnd(const gp_Pnt& v) { RevolveEnd e; e.type = RevolveEndType::ToVertex; e.vertex = v; return e; }
RevolveEnd surfaceEnd(const TopoDS_Face& f) { RevolveEnd e; e.type = RevolveEndType::ToSurface; e.face = f; return e; }

// F(r) = ∫ r·asin(a/r) dr = r²/2·asin(a/r) + a/2·sqrt(r² − a²).
double asinIntegral(double r, double a) { return r * r / 2 * std::asin(a / r) + a / 2 * std::sqrt(r * r - a * a); }

}  // namespace

TEST(RevolveLevel2, UpToVertexMatchesPappus) {
    const double x0 = 10, x1 = 20, h = 5, A = (x1 - x0) * h, xc = (x0 + x1) / 2;
    for (double deg : {60.0, 135.0, 200.0, 300.0}) {
        RevolveParams p = aroundY();
        p.toward1 = vertexEnd(atAngle(33, 7, deg * kDeg));  // радиус и высота вершины не важны
        auto r = revolve(band(x0, x1, h), {}, p);
        ASSERT_TRUE(r.ok()) << deg << ": " << r.error().message;
        EXPECT_TRUE(valid(r.value().shape));
        EXPECT_NEAR(volume(r.value().shape), deg * kDeg * A * xc, 1e-5) << deg;
    }
}

TEST(RevolveLevel2, TwoDirectionsMixAngleAndVertex) {
    const double x0 = 10, x1 = 20, h = 5, A = (x1 - x0) * h, xc = (x0 + x1) / 2;
    // По +: 70° углом; против: до вершины на −50° (угол от профиля 310° в положительном счёте).
    RevolveParams p = aroundY();
    p.toward1 = angleEnd(70 * kDeg);
    p.toward2 = vertexEnd(atAngle(15, 2, -50 * kDeg));
    auto r = revolve(band(x0, x1, h), {}, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(volume(r.value().shape), 120 * kDeg * A * xc, 1e-5);

    // До вершин по обе стороны: +80° и −100°.
    RevolveParams q = aroundY();
    q.toward1 = vertexEnd(atAngle(15, 2, 80 * kDeg));
    q.toward2 = vertexEnd(atAngle(15, 2, -100 * kDeg));
    auto r2 = revolve(band(x0, x1, h), {}, q);
    ASSERT_TRUE(r2.ok()) << r2.error().message;
    EXPECT_NEAR(volume(r2.value().shape), 180 * kDeg * A * xc, 1e-5);

    // Сумма 360°: полный оборот.
    RevolveParams full = aroundY();
    full.toward1 = angleEnd(200 * kDeg);
    full.toward2 = angleEnd(160 * kDeg);
    auto r3 = revolve(band(x0, x1, h), {}, full);
    ASSERT_TRUE(r3.ok()) << r3.error().message;
    EXPECT_NEAR(volume(r3.value().shape), 2 * kPi * A * xc, 1e-5);
}

TEST(RevolveLevel2, UpToVertexDiagnostics) {
    RevolveParams onAxis = aroundY();
    onAxis.toward1 = vertexEnd(gp_Pnt(0, 3, 0));
    auto a = revolve(band(10, 20, 5), {}, onAxis);
    ASSERT_FALSE(a.ok());
    EXPECT_EQ(a.error().code, ErrorCode::InvalidInput);

    RevolveParams inPlane = aroundY();
    inPlane.toward1 = vertexEnd(gp_Pnt(50, 3, 0));  // в полуплоскости профиля: нулевой угол
    auto b = revolve(band(10, 20, 5), {}, inPlane);
    ASSERT_FALSE(b.ok());
    EXPECT_EQ(b.error().code, ErrorCode::InvalidInput);

    RevolveParams missing = aroundY();
    missing.toward1.type = RevolveEndType::ToVertex;
    EXPECT_EQ(revolve(band(10, 20, 5), {}, missing).error().code, ErrorCode::InvalidInput);

    RevolveParams second = aroundY();
    second.toward2 = angleEnd(0.5);  // вторая сторона без первой
    EXPECT_EQ(revolve(band(10, 20, 5), {}, second).error().code, ErrorCode::InvalidInput);
}

TEST(RevolveLevel2, UpToMeridianPlane) {
    const double x0 = 10, x1 = 20, h = 5, A = (x1 - x0) * h, xc = (x0 + x1) / 2;
    RevolveParams p = aroundY();
    p.toward1 = surfaceEnd(meridianPlane(75 * kDeg));
    auto r = revolve(band(x0, x1, h), {}, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_TRUE(valid(r.value().shape));
    EXPECT_EQ(count(r.value().shape, TopAbs_SOLID), 1);
    EXPECT_NEAR(volume(r.value().shape), 75 * kDeg * A * xc, 1e-4);
    // Торец окончания лежит в плоскости 75°: центр масс на луче под этим углом.
    const gp_Pnt expect = atAngle(xc, h / 2, 75 * kDeg);
    bool found = false;
    for (TopExp_Explorer ex(r.value().shape, TopAbs_FACE); ex.More(); ex.Next())
        found = found || faceCentroid(ex.Current()).Distance(expect) < 1e-6;
    EXPECT_TRUE(found);
}

TEST(RevolveLevel2, UpToMeridianPlanesOnBothSides) {
    const double x0 = 10, x1 = 20, h = 5, A = (x1 - x0) * h, xc = (x0 + x1) / 2;
    RevolveParams p = aroundY();
    p.toward1 = surfaceEnd(meridianPlane(50 * kDeg));
    p.toward2 = surfaceEnd(meridianPlane(-30 * kDeg));
    auto r = revolve(band(x0, x1, h), {}, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_TRUE(valid(r.value().shape));
    EXPECT_NEAR(volume(r.value().shape), 80 * kDeg * A * xc, 1e-4);

    // Угол в одну сторону, поверхность — в другую.
    RevolveParams q = aroundY();
    q.toward1 = angleEnd(40 * kDeg);
    q.toward2 = surfaceEnd(meridianPlane(-35 * kDeg));
    auto r2 = revolve(band(x0, x1, h), {}, q);
    ASSERT_TRUE(r2.ok()) << r2.error().message;
    EXPECT_NEAR(volume(r2.value().shape), 75 * kDeg * A * xc, 1e-4);

    // Поверхность по +, до вершины против хода.
    RevolveParams w = aroundY();
    w.toward1 = surfaceEnd(meridianPlane(110 * kDeg));
    w.toward2 = vertexEnd(atAngle(12, 1, -20 * kDeg));
    auto r3 = revolve(band(x0, x1, h), {}, w);
    ASSERT_TRUE(r3.ok()) << r3.error().message;
    EXPECT_NEAR(volume(r3.value().shape), 130 * kDeg * A * xc, 1e-4);
}

TEST(RevolveLevel2, UpToHorizontalPlaneNotThroughTheAxis) {
    // Профиль r ∈ [12, 20], y ∈ [0, 5]; плоскость z = −10. Точка радиуса r, вращаясь от +X к −Z,
    // достигает её при sin θ = 10 / r: V = h · ∫ r · asin(10/r) dr от 12 до 20.
    const double a = 10, r0 = 12, r1 = 20, h = 5;
    const gp_Pln pln(gp_Pnt(0, 0, -a), gp::DZ());
    RevolveParams p = aroundY();
    p.toward1 = surfaceEnd(BRepBuilderAPI_MakeFace(pln, -2, 2, -2, 2).Face());
    auto r = revolve(band(r0, r1, h), {}, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_TRUE(valid(r.value().shape));
    EXPECT_EQ(count(r.value().shape, TopAbs_SOLID), 1);
    EXPECT_NEAR(volume(r.value().shape), h * (asinIntegral(r1, a) - asinIntegral(r0, a)), 1e-3);
    // Торец окончания — плоская грань z = −10.
    EXPECT_FALSE(planeFaceAt(r.value().shape, 2, -a).IsNull());
}

TEST(RevolveLevel2, UpToSurfaceCutsABody) {
    // Вырез вращением до плоскости: из диска радиуса 30 и толщины 10 вырезается сектор до меридиональной
    // плоскости 90°: объём выреза — четверть кольца r ∈ [10, 20], высота 10.
    const TopoDS_Shape disk = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, 0), gp::DY()), 30, 10).Shape();
    RevolveParams p = aroundY();
    p.mode = FeatureMode::Cut;
    p.toward1 = surfaceEnd(meridianPlane(90 * kDeg));
    auto r = revolve(band(10, 20, 10), disk, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(volume(r.value().shape), kPi * 900 * 10 - 0.25 * kPi * (400 - 100) * 10, 1e-4);
}

TEST(RevolveLevel2, UpToSurfaceDiagnostics) {
    // Плоскость далеко от тела вращения — не рассекает.
    RevolveParams far = aroundY();
    far.toward1 = surfaceEnd(BRepBuilderAPI_MakeFace(gp_Pln(gp_Pnt(0, 0, -100), gp::DZ()), -2, 2, -2, 2).Face());
    auto a = revolve(band(10, 20, 5), {}, far);
    ASSERT_FALSE(a.ok());
    EXPECT_EQ(a.error().code, ErrorCode::InvalidInput);

    // Плоскость x = 15 рассекает сам профиль (r ∈ [10, 20]): не ограничивает.
    RevolveParams cross = aroundY();
    cross.toward1 = surfaceEnd(BRepBuilderAPI_MakeFace(gp_Pln(gp_Pnt(15, 0, 0), gp::DX()), -2, 2, -2, 2).Face());
    auto b = revolve(band(10, 20, 5), {}, cross);
    ASSERT_FALSE(b.ok());
    EXPECT_EQ(b.error().code, ErrorCode::InvalidInput);

    RevolveParams none = aroundY();
    none.toward1.type = RevolveEndType::ToSurface;
    EXPECT_EQ(revolve(band(10, 20, 5), {}, none).error().code, ErrorCode::InvalidInput);
}

TEST(RevolveLevel2, HistoryNamesStartAndEndCaps) {
    const Profile prof = band(10, 20, 5);
    RevolveParams p = aroundY();
    p.toward1 = surfaceEnd(meridianPlane(75 * kDeg));
    auto r = revolve(prof, {}, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    ASSERT_FALSE(r.value().history.IsNull());
    // Торец начала — профиль под 0° (Modified), торец окончания в плоскости 75° (Generated).
    const gp_Pnt c0(15, 2.5, 0), c1 = atAngle(15, 2.5, 75 * kDeg);
    bool startOk = false, endOk = false;
    for (const auto& m : r.value().history->Modified(prof.face)) startOk = startOk || faceCentroid(m).Distance(c0) < 1e-6;
    for (const auto& g : r.value().history->Generated(prof.face)) endOk = endOk || faceCentroid(g).Distance(c1) < 1e-6;
    EXPECT_TRUE(startOk);
    EXPECT_TRUE(endOk);
}
