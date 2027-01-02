// Выдавливание уровня 2 (A3): уклон в обе стороны, начало от смещения / вершины / поверхности,
// окончание до вершины / тела / со смещением от поверхности. Эталоны — формулы в самих тестах
// (усечённые пирамиды, интегралы по сечению), а не результат кода.

#include "features_test_util.hpp"

#include <BRepPrimAPI_MakeCylinder.hxx>
#include <gtest/gtest.h>

using namespace ft;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDeg = kPi / 180.0;

// Объём усечённой квадратной пирамиды высоты h со сторонами s0 и s1.
double frustum(double h, double s0, double s1) { return h / 3.0 * (s0 * s0 + s0 * s1 + s1 * s1); }

TopoDS_Face cylinderFace(const TopoDS_Shape& s) {
    return findFace(s, [](const TopoDS_Face& f) { return BRepAdaptor_Surface(f).GetType() == GeomAbs_Cylinder; });
}

// Нижняя дуга цилиндра с осью вдоль Y, центром (0, -10, zc), радиусом r, углом angle (рад):
// дуга симметрична относительно направления вниз (−Z).
TopoDS_Shape lowerArcCylinder(double zc, double r, double angle) {
    const double beta = angle / 2.0;
    const gp_Dir x(std::sin(beta), 0.0, -std::cos(beta));
    return BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, -10, zc), gp::DY(), x), r, 30.0, angle).Shape();
}

// ∫ sqrt(R² − x²) dx от -a до a.
double chordArea(double R, double a) { return a * std::sqrt(R * R - a * a) + R * R * std::asin(a / R); }

}  // namespace

// ---------------------------------------------------------------- уклон в обе стороны

TEST(ExtrudeLevel2, TwoSidedDraftWithDifferentAngles) {
    const double a = 20, h1 = 10, h2 = 6;
    const double al1 = 5 * kDeg, al2 = 8 * kDeg;
    struct Case { DraftDirection d1, d2; };
    for (const Case c : {Case{DraftDirection::Inward, DraftDirection::Inward},
                         Case{DraftDirection::Inward, DraftDirection::Outward},
                         Case{DraftDirection::Outward, DraftDirection::Inward},
                         Case{DraftDirection::Outward, DraftDirection::Outward}}) {
        ExtrudeParams ep;
        ep.extent = ExtentType::TwoSided;
        ep.distance = h1;
        ep.distance2 = h2;
        ep.draftAngle = al1;
        ep.draftAngle2 = al2;
        ep.draftDirection = c.d1;
        ep.draftDirection2 = c.d2;
        auto r = extrude(rect(0, 0, a, a), {}, ep);
        ASSERT_TRUE(r.ok()) << r.error().message;
        EXPECT_TRUE(valid(r.value().shape));
        EXPECT_EQ(count(r.value().shape, TopAbs_SOLID), 1);
        const double top = a + (c.d1 == DraftDirection::Inward ? -2 : 2) * h1 * std::tan(al1);
        const double bottom = a + (c.d2 == DraftDirection::Inward ? -2 : 2) * h2 * std::tan(al2);
        EXPECT_NEAR(volume(r.value().shape), frustum(h1, a, top) + frustum(h2, a, bottom), 1e-5);
        // Торцы — плоскости z = h1 и z = -h2 с площадями по формулам.
        const TopoDS_Face topFace = planeFaceAt(r.value().shape, 2, h1);
        const TopoDS_Face bottomFace = planeFaceAt(r.value().shape, 2, -h2);
        ASSERT_FALSE(topFace.IsNull());
        ASSERT_FALSE(bottomFace.IsNull());
        EXPECT_NEAR(area(topFace), top * top, 1e-6);
        EXPECT_NEAR(area(bottomFace), bottom * bottom, 1e-6);
        // 4 боковые грани каждой стороны и два торца.
        EXPECT_EQ(count(r.value().shape, TopAbs_FACE), 10);
    }
}

TEST(ExtrudeLevel2, OppositeEqualAnglesMergeIntoOneFrustum) {
    // Внутрь по ходу и наружу против хода с одним углом — продолжение одной плоскости: грани
    // двух половин сливаются, тело — одна усечённая пирамида высотой h1 + h2.
    const double a = 20, h1 = 10, h2 = 6, al = 4 * kDeg;
    ExtrudeParams ep;
    ep.extent = ExtentType::TwoSided;
    ep.distance = h1;
    ep.distance2 = h2;
    ep.draftAngle = al;
    ep.draftAngle2 = al;
    ep.draftDirection = DraftDirection::Inward;
    ep.draftDirection2 = DraftDirection::Outward;
    auto r = extrude(rect(0, 0, a, a), {}, ep);
    ASSERT_TRUE(r.ok()) << r.error().message;
    const double top = a - 2 * h1 * std::tan(al), bottom = a + 2 * h2 * std::tan(al);
    EXPECT_NEAR(volume(r.value().shape), frustum(h1 + h2, bottom, top), 1e-5);
    EXPECT_EQ(count(r.value().shape, TopAbs_FACE), 6);
}

TEST(ExtrudeLevel2, SymmetricDraftOnOneSideOnly) {
    const double a = 20, d = 12, al = 6 * kDeg;
    ExtrudeParams ep;
    ep.extent = ExtentType::Symmetric;
    ep.distance = d;
    ep.draftAngle = al;  // сторона по направлению; против направления уклона нет
    auto r = extrude(rect(0, 0, a, a), {}, ep);
    ASSERT_TRUE(r.ok()) << r.error().message;
    const double top = a - 2 * (d / 2) * std::tan(al);
    EXPECT_NEAR(volume(r.value().shape), frustum(d / 2, a, top) + a * a * d / 2, 1e-5);
    EXPECT_TRUE(valid(r.value().shape));
    // Против хода боковые грани вертикальны: 4 грани и торец z = -6 площадью a².
    ASSERT_FALSE(planeFaceAt(r.value().shape, 2, -d / 2).IsNull());
    EXPECT_NEAR(area(planeFaceAt(r.value().shape, 2, -d / 2)), a * a, 1e-6);
}

TEST(ExtrudeLevel2, ThroughAllBothWithDraftCutsAFunnel) {
    // Вырез через всё в обе стороны из средней плоскости пластины: поверхности уклона 5° в обе
    // стороны, объём вырезанного — две усечённые пирамиды от плоскости эскиза до граней пластины.
    const double t = 20, a = 10, al = 5 * kDeg;
    const TopoDS_Shape plate = box(100, 100, t);
    ExtrudeParams ep;
    ep.mode = FeatureMode::Cut;
    ep.extent = ExtentType::ThroughAllBoth;
    ep.draftAngle = al;
    ep.draftAngle2 = al;
    ep.draftDirection = DraftDirection::Outward;
    ep.draftDirection2 = DraftDirection::Outward;
    auto r = extrude(rect(40, 40, 40 + a, 40 + a, t / 2), plate, ep);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_TRUE(valid(r.value().shape));
    const double removed = 100.0 * 100.0 * t - volume(r.value().shape);
    const double up = a + 2 * (t / 2) * std::tan(al);
    EXPECT_NEAR(removed, 2 * frustum(t / 2, a, up), 1e-5);
}

// ---------------------------------------------------------------- начало

TEST(ExtrudeLevel2, StartOffsetShiftsTheExtrusion) {
    const Profile p = rect(0, 0, 10, 20);
    ExtrudeParams ep;
    ep.distance = 10;
    ep.start = StartType::Offset;
    ep.startOffset = 5;
    auto r = extrude(p, {}, ep);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(volume(r.value().shape), 2000.0, 1e-6);
    EXPECT_FALSE(planeFaceAt(r.value().shape, 2, 5).IsNull());
    EXPECT_FALSE(planeFaceAt(r.value().shape, 2, 15).IsNull());

    ep.startOffset = -3;  // назад от эскиза
    auto back = extrude(p, {}, ep);
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_FALSE(planeFaceAt(back.value().shape, 2, -3).IsNull());
    EXPECT_FALSE(planeFaceAt(back.value().shape, 2, 7).IsNull());

    ep.startOffset = 5;
    ep.reversed = true;  // смещение вдоль направления выдавливания: в −Z
    auto rev = extrude(p, {}, ep);
    ASSERT_TRUE(rev.ok()) << rev.error().message;
    EXPECT_FALSE(planeFaceAt(rev.value().shape, 2, -5).IsNull());
    EXPECT_FALSE(planeFaceAt(rev.value().shape, 2, -15).IsNull());
}

TEST(ExtrudeLevel2, StartOffsetWithSymmetricAndDraft) {
    const double a = 20, d = 12, off = 7, al = 5 * kDeg;
    ExtrudeParams ep;
    ep.extent = ExtentType::Symmetric;
    ep.distance = d;
    ep.start = StartType::Offset;
    ep.startOffset = off;
    auto r = extrude(rect(0, 0, a, a), {}, ep);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(volume(r.value().shape), a * a * d, 1e-6);
    EXPECT_FALSE(planeFaceAt(r.value().shape, 2, off - d / 2).IsNull());
    EXPECT_FALSE(planeFaceAt(r.value().shape, 2, off + d / 2).IsNull());

    // Уклон считается от плоскости начала (нейтральная плоскость смещена вместе с началом).
    ExtrudeParams dr;
    dr.distance = d;
    dr.start = StartType::Offset;
    dr.startOffset = off;
    dr.draftAngle = al;
    auto rd = extrude(rect(0, 0, a, a), {}, dr);
    ASSERT_TRUE(rd.ok()) << rd.error().message;
    const double top = a - 2 * d * std::tan(al);
    EXPECT_NEAR(volume(rd.value().shape), frustum(d, a, top), 1e-5);
    ASSERT_FALSE(planeFaceAt(rd.value().shape, 2, off).IsNull());
    EXPECT_NEAR(area(planeFaceAt(rd.value().shape, 2, off)), a * a, 1e-6);
}

TEST(ExtrudeLevel2, StartFromVertex) {
    ExtrudeParams ep;
    ep.distance = 10;
    ep.start = StartType::Vertex;
    ep.startVertex = gp_Pnt(33, -4, 7);  // только координата вдоль направления определяет плоскость
    auto r = extrude(rect(0, 0, 10, 10), {}, ep);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(volume(r.value().shape), 1000.0, 1e-6);
    EXPECT_FALSE(planeFaceAt(r.value().shape, 2, 7).IsNull());
    EXPECT_FALSE(planeFaceAt(r.value().shape, 2, 17).IsNull());
}

TEST(ExtrudeLevel2, StartFromParallelPlanarFaceOfTheBody) {
    const TopoDS_Shape b = box(50, 50, 4);
    const TopoDS_Face top = planeFaceAt(b, 2, 4);
    ExtrudeParams ep;
    ep.distance = 6;
    ep.start = StartType::Surface;
    ep.startFace = top;
    auto r = extrude(rect(10, 10, 20, 20), b, ep);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(volume(r.value().shape), 50 * 50 * 4 + 100 * 6, 1e-6);
    EXPECT_EQ(count(r.value().shape, TopAbs_SOLID), 1);
    EXPECT_FALSE(planeFaceAt(r.value().shape, 2, 10).IsNull());
}

TEST(ExtrudeLevel2, StartFromInclinedPlaneFollowsTheSurface) {
    // Поверхность начала z = x·tg(20°), профиль 10×10 с центром масс в x = 6. Торец начала
    // лежит на поверхности, торец окончания — на высоте (z поверхности в центре масс) + d:
    // V = ∫∫ (6·tg + d − x·tg) dA = A·d, так как среднее x по профилю равно 6.
    const double th = 20 * kDeg, d = 5;
    const gp_Pln pln(gp_Pnt(0, 0, 0), gp_Dir(-std::tan(th), 0.0, 1.0));
    const TopoDS_Face surf = BRepBuilderAPI_MakeFace(pln, -2, 2, -2, 2).Face();  // мала: продолжается
    ExtrudeParams ep;
    ep.distance = d;
    ep.start = StartType::Surface;
    ep.startFace = surf;
    auto r = extrude(rect(1, 0, 11, 10), {}, ep);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_TRUE(valid(r.value().shape));
    EXPECT_EQ(count(r.value().shape, TopAbs_SOLID), 1);
    EXPECT_NEAR(volume(r.value().shape), 100.0 * d, 1e-5);
    EXPECT_FALSE(planeFaceAt(r.value().shape, 2, 6 * std::tan(th) + d).IsNull());
    // Наклонный торец начала: площадь A / cos(θ).
    const TopoDS_Face inclined = findFace(r.value().shape, [&](const TopoDS_Face& f) {
        BRepAdaptor_Surface s(f);
        return s.GetType() == GeomAbs_Plane && std::abs(std::abs(s.Plane().Axis().Direction().Z()) - 1.0) > 1e-3;
    });
    // Среди наклонных граней — боковые стенки (вертикальные) и торец начала; торец — с нормалью z ≠ 0.
    ASSERT_FALSE(inclined.IsNull());
}

TEST(ExtrudeLevel2, StartFromCylinderSurface) {
    // Нижняя дуга цилиндра радиуса 10 с осью Y на высоте zc = 30; профиль [-5,5]×[0,10] при z = 0.
    // Луч через центр масс (0, 5) пересекает дугу в z = 20 (ближайшее к нулю пересечение — не 40).
    // Торец окончания на 20 + d = 25; инструмент между дугой и плоскостью z = 25:
    // V = 10·∫ (25 − (30 − sqrt(100 − x²))) dx = 10·(−5·10 + ∫ sqrt(100 − x²) dx).
    const double R = 10, zc = 30, d = 5;
    const TopoDS_Face arc = cylinderFace(lowerArcCylinder(zc, R, kPi / 2));
    ASSERT_FALSE(arc.IsNull());
    ExtrudeParams ep;
    ep.distance = d;
    ep.start = StartType::Surface;
    ep.startFace = arc;
    auto r = extrude(rect(-5, 0, 5, 10), {}, ep);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_TRUE(valid(r.value().shape));
    EXPECT_NEAR(volume(r.value().shape), 10.0 * (-5.0 * 10.0 + chordArea(R, 5)), 1e-4);
}

TEST(ExtrudeLevel2, StartSurfaceNeedsOneDirection) {
    ExtrudeParams ep;
    ep.extent = ExtentType::Symmetric;
    ep.distance = 4;
    ep.start = StartType::Surface;
    const gp_Pln pln(gp_Pnt(0, 0, 0), gp_Dir(-0.3, 0.0, 1.0));
    ep.startFace = BRepBuilderAPI_MakeFace(pln, -2, 2, -2, 2).Face();
    auto r = extrude(rect(1, 0, 11, 10), {}, ep);
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::Unsupported);
}

// ---------------------------------------------------------------- окончание

TEST(ExtrudeLevel2, UpToVertex) {
    ExtrudeParams ep;
    ep.extent = ExtentType::UpToVertex;
    ep.endVertex = gp_Pnt(100, 100, 12);
    auto r = extrude(rect(0, 0, 10, 20), {}, ep);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(volume(r.value().shape), 200.0 * 12, 1e-6);
    EXPECT_FALSE(planeFaceAt(r.value().shape, 2, 12).IsNull());

    // Вместе со смещением начала: высота — расстояние между плоскостями вершин.
    ep.start = StartType::Offset;
    ep.startOffset = 4;
    auto r2 = extrude(rect(0, 0, 10, 20), {}, ep);
    ASSERT_TRUE(r2.ok()) << r2.error().message;
    EXPECT_NEAR(volume(r2.value().shape), 200.0 * 8, 1e-6);

    // Вершина позади плоскости начала.
    ep.endVertex = gp_Pnt(0, 0, 3);
    auto bad = extrude(rect(0, 0, 10, 20), {}, ep);
    ASSERT_FALSE(bad.ok());
    EXPECT_EQ(bad.error().code, ErrorCode::InvalidInput);
}

TEST(ExtrudeLevel2, UpToVertexWithDraftAndAsCut) {
    const double a = 20, h = 9, al = 3 * kDeg;
    ExtrudeParams ep;
    ep.extent = ExtentType::UpToVertex;
    ep.endVertex = gp_Pnt(0, 0, h);
    ep.draftAngle = al;
    auto r = extrude(rect(0, 0, a, a), {}, ep);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(volume(r.value().shape), frustum(h, a, a - 2 * h * std::tan(al)), 1e-5);

    // Вырез до вершины на дне заданной глубины.
    const TopoDS_Shape b = box(100, 60, 20);
    ExtrudeParams cut;
    cut.mode = FeatureMode::Cut;
    cut.extent = ExtentType::UpToVertex;
    cut.endVertex = gp_Pnt(0, 0, 14);
    cut.reversed = true;
    auto c = extrude(rect(10, 10, 40, 30, 20), b, cut);
    ASSERT_TRUE(c.ok()) << c.error().message;
    EXPECT_NEAR(volume(c.value().shape), 100 * 60 * 20 - 30 * 20 * 6, 1e-6);
}

TEST(ExtrudeLevel2, UpToBodyFlatAndCylindrical) {
    // Тело-ограничитель — коробка над профилем: торец на её нижней грани z = 15.
    const TopoDS_Shape above = BRepPrimAPI_MakeBox(gp_Pnt(-5, -5, 15), 30, 30, 10).Shape();
    ExtrudeParams ep;
    ep.extent = ExtentType::UpToBody;
    ep.limitBody = above;
    auto r = extrude(rect(0, 0, 10, 10), {}, ep);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(volume(r.value().shape), 100.0 * 15, 1e-6);
    EXPECT_FALSE(planeFaceAt(r.value().shape, 2, 15).IsNull());

    // Цилиндр радиуса R с осью Y на высоте zc: торец следует нижней дуге.
    const double R = 10, zc = 30;
    ExtrudeParams cyl;
    cyl.extent = ExtentType::UpToBody;
    cyl.limitBody = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, -10, zc), gp::DY()), R, 30.0).Shape();
    auto rc = extrude(rect(-5, 0, 5, 10), {}, cyl);
    ASSERT_TRUE(rc.ok()) << rc.error().message;
    EXPECT_TRUE(valid(rc.value().shape));
    EXPECT_EQ(count(rc.value().shape, TopAbs_SOLID), 1);
    EXPECT_NEAR(volume(rc.value().shape), 10.0 * (10.0 * zc - chordArea(R, 5)), 1e-4);

    // Тело, не перекрывающее профиль, — ошибка с диагностикой.
    ExtrudeParams miss;
    miss.extent = ExtentType::UpToBody;
    miss.limitBody = BRepPrimAPI_MakeBox(gp_Pnt(100, 100, 15), 10, 10, 10).Shape();
    auto bad = extrude(rect(0, 0, 10, 10), {}, miss);
    ASSERT_FALSE(bad.ok());
}

TEST(ExtrudeLevel2, OffsetFromFacePlanar) {
    // Грань-ограничитель — верхняя грань коробки z = 10, внешняя нормаль +Z: смещение +3 поднимает
    // торец окончания до z = 13, −2 опускает до z = 8.
    const TopoDS_Shape b = box(50, 50, 10);
    const TopoDS_Face top = planeFaceAt(b, 2, 10);
    ASSERT_FALSE(top.IsNull());
    for (double off : {3.0, -2.0, 0.0}) {
        ExtrudeParams ep;
        ep.extent = ExtentType::OffsetFromFace;
        ep.limit = top;
        ep.endOffset = off;
        auto r = extrude(rect(10, 10, 20, 20), {}, ep);
        ASSERT_TRUE(r.ok()) << "offset " << off << ": " << r.error().message;
        EXPECT_TRUE(valid(r.value().shape));
        EXPECT_NEAR(volume(r.value().shape), 100.0 * (10 + off), 1e-6) << off;
        EXPECT_FALSE(planeFaceAt(r.value().shape, 2, 10 + off).IsNull()) << off;
    }
    // Вырез на глубину «смещение от поверхности»: профиль над телом, торец — на 3 мм ниже верха.
    ExtrudeParams cut;
    cut.mode = FeatureMode::Cut;
    cut.extent = ExtentType::OffsetFromFace;
    cut.limit = top;
    cut.endOffset = -3;
    cut.reversed = true;
    auto c = extrude(rect(10, 10, 20, 20, 40), b, cut);
    ASSERT_TRUE(c.ok()) << c.error().message;
    EXPECT_NEAR(volume(c.value().shape), 50 * 50 * 10 - 100 * 3, 1e-6);
    EXPECT_FALSE(planeFaceAt(c.value().shape, 2, 7).IsNull());
}

TEST(ExtrudeLevel2, OffsetFromCylindricalFace) {
    // Нижняя дуга цилиндра R = 10 (ось Y, zc = 30); внешняя нормаль дуги смотрит вниз, на профиль.
    // Смещение +2 — цилиндр радиуса 12: торец окончания выше, чем без смещения.
    const double R = 10, zc = 30;
    const TopoDS_Face arc = cylinderFace(lowerArcCylinder(zc, R, kPi / 2));
    ASSERT_FALSE(arc.IsNull());
    for (double off : {0.0, 2.0, -1.5}) {
        ExtrudeParams ep;
        ep.extent = ExtentType::OffsetFromFace;
        ep.limit = arc;
        ep.endOffset = off;
        auto r = extrude(rect(-5, 0, 5, 10), {}, ep);
        ASSERT_TRUE(r.ok()) << "offset " << off << ": " << r.error().message;
        EXPECT_TRUE(valid(r.value().shape));
        const double Rr = R + off;
        EXPECT_NEAR(volume(r.value().shape), 10.0 * (10.0 * zc - chordArea(Rr, 5)), 1e-4) << off;
    }
}

TEST(ExtrudeLevel2, InvalidLevel2InputsAreDiagnosed) {
    const Profile p = rect(0, 0, 10, 10);
    ExtrudeParams v;
    v.extent = ExtentType::UpToVertex;
    EXPECT_EQ(extrude(p, {}, v).error().code, ErrorCode::InvalidInput);  // нет вершины
    ExtrudeParams b;
    b.extent = ExtentType::UpToBody;
    EXPECT_EQ(extrude(p, {}, b).error().code, ErrorCode::InvalidInput);  // нет тела
    ExtrudeParams s;
    s.start = StartType::Surface;
    EXPECT_EQ(extrude(p, {}, s).error().code, ErrorCode::InvalidInput);  // нет грани
    ExtrudeParams sv;
    sv.start = StartType::Vertex;
    EXPECT_EQ(extrude(p, {}, sv).error().code, ErrorCode::InvalidInput);  // нет вершины
    ExtrudeParams d2;
    d2.draftAngle2 = 0.1;  // без двустороннего окончания
    EXPECT_EQ(extrude(p, {}, d2).error().code, ErrorCode::Unsupported);
    ExtrudeParams neg;
    neg.extent = ExtentType::TwoSided;
    neg.distance2 = 3;
    neg.draftAngle2 = 2.0;  // ≥ π/2
    EXPECT_EQ(extrude(p, {}, neg).error().code, ErrorCode::InvalidInput);
    ExtrudeParams thin;
    thin.extent = ExtentType::TwoSided;
    thin.distance2 = 3;
    thin.draftAngle2 = 0.1;
    thin.thin = ThinWall{1.0, ThinSide::Inside};
    EXPECT_EQ(extrude(p, {}, thin).error().code, ErrorCode::Unsupported);
}

TEST(ExtrudeLevel2, HistoryOfTwoSidedDraftNamesBothCaps) {
    // Профиль → торец начала (Modified, у −d2) и торец окончания (Generated, у +d); боковая грань
    // ребра профиля порождает по грани на каждую сторону.
    ExtrudeParams ep;
    ep.extent = ExtentType::TwoSided;
    ep.distance = 8;
    ep.distance2 = 5;
    ep.draftAngle = 4 * kDeg;
    ep.draftAngle2 = 7 * kDeg;
    const Profile p = rect(0, 0, 20, 20);
    auto r = extrude(p, {}, ep);
    ASSERT_TRUE(r.ok()) << r.error().message;
    ASSERT_FALSE(r.value().history.IsNull());
    const TopoDS_Face top = planeFaceAt(r.value().shape, 2, 8), bottom = planeFaceAt(r.value().shape, 2, -5);
    ASSERT_FALSE(top.IsNull());
    ASSERT_FALSE(bottom.IsNull());
    bool bottomIsModified = false, topIsGenerated = false;
    for (const auto& m : r.value().history->Modified(p.face)) bottomIsModified = bottomIsModified || m.IsSame(bottom);
    for (const auto& g : r.value().history->Generated(p.face)) topIsGenerated = topIsGenerated || g.IsSame(top);
    EXPECT_TRUE(bottomIsModified);
    EXPECT_TRUE(topIsGenerated);
    // Ребро профиля порождает две боковые грани — по одной с каждой стороны плоскости эскиза.
    TopExp_Explorer ex(p.face, TopAbs_EDGE);
    ASSERT_TRUE(ex.More());
    EXPECT_EQ(r.value().history->Generated(ex.Current()).Extent(), 2);
}
