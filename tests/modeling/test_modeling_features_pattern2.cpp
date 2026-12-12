// Массивы уровня 2 (этап A5): пропуск и зеркальные экземпляры, массив по кривой, заполнение
// области, таблица точек, вариационные экземпляры, CSV. Эталоны — формулы: координаты узлов,
// точки окружности и прямой, объём n × объём экземпляра.

#include "features_test_util.hpp"

#include <bendcore/modeling/pattern_level2.hpp>

#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>

using namespace ft;

namespace {

constexpr double kPi = 3.14159265358979323846;

FeatureResult holeAt(const TopoDS_Shape& body, double topZ, double x, double y, double d) {
    HoleParams hp;
    hp.diameter = d;
    hp.end = HoleEnd::Through;
    auto r = hole(body, planeFaceAt(body, 2, topZ), gp_Pnt(x, y, topZ), hp);
    EXPECT_TRUE(r.ok()) << (r.ok() ? "" : r.error().message);
    return r.ok() ? r.value() : FeatureResult{};
}

// Оси цилиндрических стенок результата (центры отверстий в плане), по возрастанию (x, y).
std::vector<std::pair<double, double>> holeCenters(const TopoDS_Shape& s) {
    std::vector<std::pair<double, double>> out;
    for (TopExp_Explorer ex(s, TopAbs_FACE); ex.More(); ex.Next()) {
        const TopoDS_Face f = TopoDS::Face(ex.Current());
        if (BRepAdaptor_Surface(f).GetType() != GeomAbs_Cylinder) continue;
        const gp_Pnt c = faceCentroid(f);
        out.emplace_back(c.X(), c.Y());
    }
    std::sort(out.begin(), out.end());
    return out;
}

bool hasCenter(const std::vector<std::pair<double, double>>& v, double x, double y, double tol = 1e-5) {
    return std::any_of(v.begin(), v.end(), [&](const auto& c) { return std::abs(c.first - x) < tol && std::abs(c.second - y) < tol; });
}

// Призма прямоугольного треугольника (0,0)-(a,0)-(0,a) высотой h от плоскости z = z0 вверх.
TopoDS_Shape trianglePrismProfileShape(double x0, double y0, double a, double z0, double h, TopoDS_Face& profile) {
    BRepBuilderAPI_MakePolygon poly(gp_Pnt(x0, y0, z0), gp_Pnt(x0 + a, y0, z0), gp_Pnt(x0, y0 + a, z0), true);
    BRepBuilderAPI_MakeFace mf(gp_Pln(gp_Pnt(0, 0, z0), gp::DZ()), poly.Wire(), true);
    profile = mf.Face();
    (void)h;
    return profile;
}

bool hasVertex(const TopoDS_Shape& s, double x, double y, double z, double tol = 1e-6) {
    for (TopExp_Explorer ex(s, TopAbs_VERTEX); ex.More(); ex.Next())
        if (BRep_Tool::Pnt(TopoDS::Vertex(ex.Current())).Distance(gp_Pnt(x, y, z)) < tol) return true;
    return false;
}

FeatureResult triangleBoss(const TopoDS_Shape& plate, double x0, double y0, double a, double z0, double h) {
    TopoDS_Face f;
    trianglePrismProfileShape(x0, y0, a, z0, h, f);
    ExtrudeParams ep;
    ep.distance = h;
    auto r = extrude(Profile{f, gp_Ax3(gp_Pnt(0, 0, z0), gp::DZ(), gp::DX())}, plate, ep);
    EXPECT_TRUE(r.ok()) << (r.ok() ? "" : r.error().message);
    return r.ok() ? r.value() : FeatureResult{};
}

TopoDS_Edge circleEdge(double cx, double cy, double z, double r) {
    return BRepBuilderAPI_MakeEdge(gp_Circ(gp_Ax2(gp_Pnt(cx, cy, z), gp::DZ(), gp::DX()), r));
}

TopoDS_Edge lineEdge(const gp_Pnt& a, const gp_Pnt& b) { return BRepBuilderAPI_MakeEdge(a, b); }

}  // namespace

// ---------------------------------------------------------------- пропуск и зеркало

TEST(PatternLevel2, SkippedInstancesOfLinearPattern) {
    const TopoDS_Shape plate = box(100, 60, 10);
    const FeatureResult seed = holeAt(plate, 10, 10, 10, 6);
    LinearPatternParams lp;
    lp.direction1 = gp::DX();
    lp.spacing1 = 20;
    lp.count1 = 5;  // x = 10, 30, 50, 70, 90
    lp.instances.skip = {2, 4};
    auto r = linearPattern(seed.shape, seed.tool, FeatureMode::Cut, lp);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(volume(r.value().shape), 100 * 60 * 10 - 3 * kPi * 9 * 10, 1e-5);
    const auto centers = holeCenters(r.value().shape);
    EXPECT_EQ(centers.size(), 3u);
    for (double x : {10.0, 30.0, 70.0}) EXPECT_TRUE(hasCenter(centers, x, 10)) << x;
    EXPECT_FALSE(hasCenter(centers, 50, 10));
    EXPECT_FALSE(hasCenter(centers, 90, 10));
    EXPECT_EQ(r.value().copies.size(), 2u);  // копии 1 и 3
}

TEST(PatternLevel2, SkippedCircularInstance) {
    const TopoDS_Shape plate = box(100, 100, 10);
    const FeatureResult seed = holeAt(plate, 10, 80, 50, 8);
    CircularPatternParams cp;
    cp.axis = gp_Ax1(gp_Pnt(50, 50, 0), gp::DZ());
    cp.count = 6;
    cp.instances.skip = {3};  // 180°: (20, 50)
    auto r = circularPattern(seed.shape, seed.tool, FeatureMode::Cut, cp);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(volume(r.value().shape), 100 * 100 * 10 - 5 * kPi * 16 * 10, 1e-5);
    const auto centers = holeCenters(r.value().shape);
    EXPECT_FALSE(hasCenter(centers, 20, 50));
    for (int k : {0, 1, 2, 4, 5})
        EXPECT_TRUE(hasCenter(centers, 50 + 30 * std::cos(k * kPi / 3), 50 + 30 * std::sin(k * kPi / 3))) << k;
}

TEST(PatternLevel2, MirroredInstancesOfAsymmetricTool) {
    const TopoDS_Shape plate = box(100, 100, 10);
    // Бобышка-треугольник с катетом 10 высотой 5; центр масс по плану (10/3, 10/3).
    const FeatureResult seed = triangleBoss(plate, 0, 0, 10, 10, 5);
    ASSERT_FALSE(seed.shape.IsNull());
    LinearPatternParams lp;
    lp.direction1 = gp::DX();
    lp.spacing1 = 40;
    lp.count1 = 3;
    lp.instances.mirror = {1};
    lp.instances.mirrorNormal = gp_Dir(1, 0, 0);
    auto r = linearPattern(seed.shape, seed.tool, FeatureMode::Boss, lp);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(volume(r.value().shape), 100 * 100 * 10 + 3 * 250.0, 1e-5);
    // Экземпляр 1 отражён в плоскости x = 10/3 и сдвинут на 40: x' = 20/3 - x + 40.
    const double cx = 10.0 / 3.0;
    EXPECT_TRUE(hasVertex(r.value().shape, 2 * cx - 0 + 40, 0, 15));
    EXPECT_TRUE(hasVertex(r.value().shape, 2 * cx - 10 + 40, 0, 15));
    EXPECT_TRUE(hasVertex(r.value().shape, 2 * cx - 0 + 40, 10, 15));
    EXPECT_FALSE(hasVertex(r.value().shape, 40 + 10, 0, 15));  // неотражённый экземпляр 1 был бы здесь
    // Экземпляр 2 не отражён: вершины сдвинуты на 80.
    EXPECT_TRUE(hasVertex(r.value().shape, 80 + 10, 0, 15));
    EXPECT_TRUE(hasVertex(r.value().shape, 80, 10, 15));
    EXPECT_EQ(r.value().copies.size(), 2u);
}

TEST(PatternLevel2, MirrorAllFlagKeepsTheSeed) {
    const TopoDS_Shape plate = box(100, 100, 10);
    const FeatureResult seed = triangleBoss(plate, 0, 0, 10, 10, 5);
    LinearPatternParams lp;
    lp.direction1 = gp::DY();
    lp.spacing1 = 30;
    lp.count1 = 3;
    lp.instances.mirrorAll = true;
    lp.instances.mirrorNormal = gp_Dir(0, 1, 0);  // отражение по y в плоскости через центр масс
    auto r = linearPattern(seed.shape, seed.tool, FeatureMode::Boss, lp);
    ASSERT_TRUE(r.ok()) << r.error().message;
    const double cy = 10.0 / 3.0;
    // Исходный: (0,0) (10,0) (0,10). Копии: y' = 2cy - y + 30 j.
    EXPECT_TRUE(hasVertex(r.value().shape, 0, 0, 15));
    EXPECT_TRUE(hasVertex(r.value().shape, 10, 2 * cy - 0 + 30, 15));
    EXPECT_TRUE(hasVertex(r.value().shape, 0, 2 * cy - 10 + 30, 15));
    EXPECT_TRUE(hasVertex(r.value().shape, 10, 2 * cy - 0 + 60, 15));
    EXPECT_NEAR(volume(r.value().shape), 100 * 100 * 10 + 3 * 250.0, 1e-5);
}

TEST(PatternLevel2, SelectionErrorsAreDiagnosed) {
    const TopoDS_Shape plate = box(100, 60, 10);
    const FeatureResult seed = holeAt(plate, 10, 10, 10, 6);
    LinearPatternParams lp;
    lp.direction1 = gp::DX();
    lp.spacing1 = 20;
    lp.count1 = 4;
    lp.instances.skip = {0};
    auto seedSkipped = linearPattern(seed.shape, seed.tool, FeatureMode::Cut, lp);
    ASSERT_FALSE(seedSkipped.ok());
    EXPECT_EQ(seedSkipped.error().code, ErrorCode::InvalidInput);
    EXPECT_NE(seedSkipped.error().message.find("seed"), std::string::npos);

    lp.instances.skip = {7};
    auto outOfRange = linearPattern(seed.shape, seed.tool, FeatureMode::Cut, lp);
    ASSERT_FALSE(outOfRange.ok());
    EXPECT_NE(outOfRange.error().message.find("outside 0..3"), std::string::npos);

    lp.instances.skip = {1, 2, 3};
    auto none = linearPattern(seed.shape, seed.tool, FeatureMode::Cut, lp);
    ASSERT_FALSE(none.ok());
    EXPECT_NE(none.error().message.find("no instances"), std::string::npos);

    lp.instances.skip = {};
    lp.instances.mirror = {0};
    EXPECT_FALSE(linearPattern(seed.shape, seed.tool, FeatureMode::Cut, lp).ok());
}

// ---------------------------------------------------------------- по кривой

TEST(PatternLevel2, CurveCountOnStraightPath) {
    // Прямая от (10,50) до (90,50), 5 точек: шаг 20 по длине.
    auto p = curvePlacements({lineEdge(gp_Pnt(10, 50, 10), gp_Pnt(90, 50, 10))}, [] {
        CurvePatternParams c;
        c.count = 5;
        return c;
    }());
    ASSERT_TRUE(p.ok()) << p.error().message;
    ASSERT_EQ(p.value().size(), 5u);
    for (int i = 0; i < 5; ++i) {
        EXPECT_NEAR(p.value()[i].point.X(), 10 + 20.0 * i, 1e-9);
        EXPECT_NEAR(p.value()[i].point.Y(), 50, 1e-9);
    }
}

TEST(PatternLevel2, CurveDistanceAndOffset) {
    CurvePatternParams c;
    c.spacing = CurveSpacing::Distance;
    c.distance = 20;
    auto p = curvePlacements({lineEdge(gp_Pnt(10, 50, 10), gp_Pnt(90, 50, 10))}, c);
    ASSERT_TRUE(p.ok()) << p.error().message;
    ASSERT_EQ(p.value().size(), 5u);  // x = 10, 30, 50, 70, 90
    EXPECT_NEAR(p.value().back().point.X(), 90, 1e-9);

    c.offset = 5;  // длина 75 от первой точки: 15, 35, 55, 75
    auto q = curvePlacements({lineEdge(gp_Pnt(10, 50, 10), gp_Pnt(90, 50, 10))}, c);
    ASSERT_TRUE(q.ok()) << q.error().message;
    ASSERT_EQ(q.value().size(), 4u);
    EXPECT_NEAR(q.value().front().point.X(), 15, 1e-9);
    EXPECT_NEAR(q.value().back().point.X(), 75, 1e-9);
}

TEST(PatternLevel2, CurveOverTwoEdgesIsUniformByLength) {
    // Ломаная (0,0)-(30,0)-(30,40): длина 70; 8 точек — шаг 10.
    CurvePatternParams c;
    c.count = 8;
    auto p = curvePlacements({lineEdge(gp_Pnt(0, 0, 0), gp_Pnt(30, 0, 0)), lineEdge(gp_Pnt(30, 0, 0), gp_Pnt(30, 40, 0))}, c);
    ASSERT_TRUE(p.ok()) << p.error().message;
    ASSERT_EQ(p.value().size(), 8u);
    const double expectX[8] = {0, 10, 20, 30, 30, 30, 30, 30};
    const double expectY[8] = {0, 0, 0, 0, 10, 20, 30, 40};
    for (int i = 0; i < 8; ++i) {
        EXPECT_NEAR(p.value()[i].point.X(), expectX[i], 1e-7) << i;
        EXPECT_NEAR(p.value()[i].point.Y(), expectY[i], 1e-7) << i;
    }
}

TEST(PatternLevel2, ClosedCurveHasNoDuplicatePoint) {
    CurvePatternParams c;
    c.count = 6;
    auto p = curvePlacements({circleEdge(50, 50, 10, 20)}, c);
    ASSERT_TRUE(p.ok()) << p.error().message;
    ASSERT_EQ(p.value().size(), 6u);
    for (int k = 0; k < 6; ++k) {
        EXPECT_NEAR(p.value()[k].point.X(), 50 + 20 * std::cos(k * kPi / 3), 1e-7) << k;
        EXPECT_NEAR(p.value()[k].point.Y(), 50 + 20 * std::sin(k * kPi / 3), 1e-7) << k;
    }
    // С шагом по длине: 2 pi 20 / 10 = 12.566 -> 12 точек, хорда соседних 2 R sin(d / 2R).
    CurvePatternParams d;
    d.spacing = CurveSpacing::Distance;
    d.distance = 10;
    auto q = curvePlacements({circleEdge(50, 50, 10, 20)}, d);
    ASSERT_TRUE(q.ok()) << q.error().message;
    ASSERT_EQ(q.value().size(), 13u);  // 0, 10, ..., 120 < 125.66
    const double chord = 2 * 20 * std::sin(10.0 / 40.0);
    for (std::size_t i = 0; i + 1 < q.value().size(); ++i)
        EXPECT_NEAR(q.value()[i].point.Distance(q.value()[i + 1].point), chord, 1e-6) << i;
}

TEST(PatternLevel2, ClosedCurveWithOffsetWrapsAround) {
    CurvePatternParams c;
    c.count = 4;
    c.offset = 2 * kPi * 20 / 8;  // 45° по окружности радиуса 20
    auto p = curvePlacements({circleEdge(0, 0, 0, 20)}, c);
    ASSERT_TRUE(p.ok()) << p.error().message;
    ASSERT_EQ(p.value().size(), 4u);
    for (int k = 0; k < 4; ++k) {
        const double a = kPi / 4 + k * kPi / 2;
        EXPECT_NEAR(p.value()[k].point.X(), 20 * std::cos(a), 1e-6) << k;
        EXPECT_NEAR(p.value()[k].point.Y(), 20 * std::sin(a), 1e-6) << k;
    }
}

TEST(PatternLevel2, CutPatternAlongCircle) {
    const TopoDS_Shape plate = box(100, 100, 10);
    const FeatureResult seed = holeAt(plate, 10, 70, 50, 4);  // начало окружности (50 + 20, 50)
    CurvePatternParams c;
    c.count = 6;
    auto pts = curvePlacements({circleEdge(50, 50, 10, 20)}, c);
    ASSERT_TRUE(pts.ok());
    auto r = placeInstances(seed.shape, seed.tool, FeatureMode::Cut, placementsAt(pts.value(), pts.value().front().point), {});
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(volume(r.value().shape), 100 * 100 * 10 - 6 * kPi * 4 * 10, 1e-5);
    const auto centers = holeCenters(r.value().shape);
    EXPECT_EQ(centers.size(), 6u);
    for (int k = 0; k < 6; ++k) EXPECT_TRUE(hasCenter(centers, 50 + 20 * std::cos(k * kPi / 3), 50 + 20 * std::sin(k * kPi / 3))) << k;
}

TEST(PatternLevel2, TangentOrientationRotatesWithTheCircle) {
    const TopoDS_Shape plate = box(100, 100, 10);
    // Треугольник у начала окружности радиуса 20 вокруг (50, 50): вершины (70,50) (80,50) (70,60).
    const FeatureResult seed = triangleBoss(plate, 70, 50, 10, 10, 5);
    CurvePatternParams c;
    c.count = 4;
    c.orientation = CurveOrientation::Tangent;
    auto pts = curvePlacements({circleEdge(50, 50, 10, 20)}, c);
    ASSERT_TRUE(pts.ok()) << pts.error().message;
    auto r = placeInstances(seed.shape, seed.tool, FeatureMode::Boss, placementsAt(pts.value(), pts.value().front().point), {});
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(volume(r.value().shape), 100 * 100 * 10 + 4 * 250.0, 1e-4);
    // Экземпляр k — поворот исходного вокруг центра окружности на 90° k: точка (70 + a, 50 + b) -> повёрнута.
    for (int k = 0; k < 4; ++k) {
        const double th = k * kPi / 2;
        for (auto [dx, dy] : {std::pair<double, double>{20, 0}, {30, 0}, {20, 10}}) {
            EXPECT_TRUE(hasVertex(r.value().shape, 50 + dx * std::cos(th) - dy * std::sin(th),
                                  50 + dx * std::sin(th) + dy * std::cos(th), 15, 1e-6))
                << k << " " << dx << " " << dy;
        }
    }
}

TEST(PatternLevel2, FaceNormalOrientationFollowsTheFaceNotThePath) {
    // Цилиндр радиуса 30 вокруг оси Z; путь — хорда между двумя точками цилиндра на разной высоте. По
    // нормали грани экземпляр поворачивается вокруг Z на разность азимутов; по касательной прямой хорды
    // поворота нет.
    const TopoDS_Shape cyl = BRepPrimAPI_MakeCylinder(gp_Ax2(gp::Origin(), gp::DZ()), 30, 100).Shape();
    TopoDS_Face side = findFace(cyl, [](const TopoDS_Face& f) { return BRepAdaptor_Surface(f).GetType() == GeomAbs_Cylinder; });
    ASSERT_FALSE(side.IsNull());
    const double a0 = 0.3, a1 = 1.1;
    const gp_Pnt p0(30 * std::cos(a0), 30 * std::sin(a0), 40), p1(30 * std::cos(a1), 30 * std::sin(a1), 60);
    CurvePatternParams byFace;
    byFace.count = 2;
    byFace.orientation = CurveOrientation::FaceNormal;
    byFace.normalFace = side;
    auto p = curvePlacements({lineEdge(p0, p1)}, byFace);
    ASSERT_TRUE(p.ok()) << p.error().message;
    ASSERT_EQ(p.value().size(), 2u);
    gp_Trsf rot;
    rot.SetRotation(p.value()[1].rotation);
    const gp_Vec ez = gp_Vec(0, 0, 1).Transformed(rot);
    EXPECT_NEAR(ez.Z(), 1.0, 1e-9);
    const gp_Vec ex = gp_Vec(1, 0, 0).Transformed(rot);
    EXPECT_NEAR(ex.X(), std::cos(a1 - a0), 1e-9);
    EXPECT_NEAR(ex.Y(), std::sin(a1 - a0), 1e-9);
    EXPECT_NEAR(p.value()[1].point.Distance(p1), 0.0, 1e-9);

    CurvePatternParams byTangent;
    byTangent.count = 2;
    byTangent.orientation = CurveOrientation::Tangent;
    auto q = curvePlacements({lineEdge(p0, p1)}, byTangent);
    ASSERT_TRUE(q.ok());
    gp_Trsf rot2;
    rot2.SetRotation(q.value()[1].rotation);
    EXPECT_TRUE(isIdentityTrsf(rot2));

    // Точка вне грани диагностируется.
    auto off = curvePlacements({lineEdge(gp_Pnt(20, 0, 50), gp_Pnt(25, 0, 50))}, byFace);
    ASSERT_FALSE(off.ok());
    EXPECT_NE(off.error().message.find("away from the face"), std::string::npos);
}

TEST(PatternLevel2, CurveErrorsAreDiagnosed) {
    CurvePatternParams c;
    c.count = 1;
    EXPECT_FALSE(curvePlacements({lineEdge(gp_Pnt(0, 0, 0), gp_Pnt(10, 0, 0))}, c).ok());
    c.count = 3;
    c.offset = 11;
    auto off = curvePlacements({lineEdge(gp_Pnt(0, 0, 0), gp_Pnt(10, 0, 0))}, c);
    ASSERT_FALSE(off.ok());
    EXPECT_EQ(off.error().code, ErrorCode::InvalidInput);
    c.offset = 0;
    c.spacing = CurveSpacing::Distance;
    c.distance = 0;
    EXPECT_FALSE(curvePlacements({lineEdge(gp_Pnt(0, 0, 0), gp_Pnt(10, 0, 0))}, c).ok());
    EXPECT_FALSE(curvePlacements({}, c).ok());
    // Разрыв цепочки.
    c.distance = 1;
    EXPECT_FALSE(curvePlacements({lineEdge(gp_Pnt(0, 0, 0), gp_Pnt(10, 0, 0)), lineEdge(gp_Pnt(20, 0, 0), gp_Pnt(30, 0, 0))}, c).ok());
    // Слишком много точек.
    c.distance = 0.001;
    auto many = curvePlacements({lineEdge(gp_Pnt(0, 0, 0), gp_Pnt(100, 0, 0))}, c);
    ASSERT_FALSE(many.ok());
    EXPECT_NE(many.error().message.find("limit"), std::string::npos);
}

// ---------------------------------------------------------------- заполнение области

namespace {

struct FillCase {
    TopoDS_Shape shape;
    FeatureResult seed;
    TopoDS_Face top;
};

FillCase platePlusSeed(double w, double h, double sx, double sy) {
    FillCase fc;
    fc.shape = box(w, h, 10);
    fc.seed = holeAt(fc.shape, 10, sx, sy, 2);
    fc.top = planeFaceAt(fc.shape, 2, 10);
    return fc;
}

}  // namespace

TEST(PatternLevel2, SquareFillWithMargin) {
    FillCase fc = platePlusSeed(100, 60, 50, 30);
    FillPatternParams p;
    p.pitch1 = 20;
    p.margin = 10;
    // Сетка от центра грани (50, 30): x = 10..90 шаг 20, y = 10, 30, 50 — 15 узлов (край рамки включён).
    p.originAtFaceCenter = true;
    auto fill = fillPlacements(fc.top, gp_Pnt(50, 30, 10), p);
    ASSERT_TRUE(fill.ok()) << fill.error().message;
    EXPECT_EQ(fill.value().points.size(), 15u);
    auto r = placeInstances(fc.seed.shape, fc.seed.tool, FeatureMode::Cut, placementsAt(fill.value().points, gp_Pnt(50, 30, 10)), {});
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(volume(r.value().shape), 100 * 60 * 10 - 15 * kPi * 1 * 10, 1e-5);
    const auto centers = holeCenters(r.value().shape);
    EXPECT_EQ(centers.size(), 15u);
    for (double x : {10.0, 30.0, 50.0, 70.0, 90.0})
        for (double y : {10.0, 30.0, 50.0}) EXPECT_TRUE(hasCenter(centers, x, y)) << x << "," << y;
}

TEST(PatternLevel2, SquareFillFromTheSeedAndRotation) {
    FillCase fc = platePlusSeed(100, 60, 10, 10);
    FillPatternParams p;
    p.pitch1 = 30;
    p.margin = 5;
    auto fill = fillPlacements(fc.top, gp_Pnt(10, 10, 10), p);  // сетка проходит через центр исходного отверстия
    ASSERT_TRUE(fill.ok()) << fill.error().message;
    // Узлы x = 10, 40, 70 (100 - 5 = 95 >= 70, 100 нет), y = 10, 40 (60 - 5 = 55 >= 40) -> 6 узлов; левее и ниже
    // 10 - 30 < 5 нет.
    EXPECT_EQ(fill.value().points.size(), 6u);
    auto seedOnly = placementsAt(fill.value().points, gp_Pnt(10, 10, 10));
    int identity = 0;
    for (const auto& t : seedOnly) identity += isIdentityTrsf(t) ? 1 : 0;
    EXPECT_EQ(identity, 1);  // узел (10, 10) — сам исходный экземпляр
    auto r = placeInstances(fc.seed.shape, fc.seed.tool, FeatureMode::Cut, seedOnly, {});
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(volume(r.value().shape), 100 * 60 * 10 - 6 * kPi * 10, 1e-5);

    // Поворот сетки на 90°: узлы (10 - j 30, 10 + i 30)... строки идут вдоль y.
    p.angle = kPi / 2;
    auto turned = fillPlacements(fc.top, gp_Pnt(10, 10, 10), p);
    ASSERT_TRUE(turned.ok());
    EXPECT_EQ(turned.value().points.size(), 6u);
}

TEST(PatternLevel2, DiamondFillOffsetsOddRows) {
    FillCase fc = platePlusSeed(100, 60, 50, 30);
    FillPatternParams p;
    p.layout = FillLayout::Diamond;
    p.pitch1 = 20;
    p.pitch2 = 20;
    p.margin = 10;
    p.originAtFaceCenter = true;
    auto fill = fillPlacements(fc.top, gp_Pnt(50, 30, 10), p);
    ASSERT_TRUE(fill.ok()) << fill.error().message;
    // Ряд y = 30: x = 10, 30, 50, 70, 90 (5); ряды y = 10 и 50 сдвинуты на 10: x = 20, 40, 60, 80 (4 + 4).
    EXPECT_EQ(fill.value().points.size(), 13u);
    int row30 = 0, row10 = 0;
    for (const auto& pp : fill.value().points) {
        if (std::abs(pp.point.Y() - 30) < 1e-9) ++row30;
        if (std::abs(pp.point.Y() - 10) < 1e-9) {
            ++row10;
            EXPECT_NEAR(std::fmod(pp.point.X() - 20 + 100, 20.0), 0.0, 1e-9);
        }
    }
    EXPECT_EQ(row30, 5);
    EXPECT_EQ(row10, 4);
}

TEST(PatternLevel2, ConcentricFillOfADisc) {
    const TopoDS_Shape cyl = BRepPrimAPI_MakeCylinder(gp_Ax2(gp::Origin(), gp::DZ()), 30, 10).Shape();
    const FeatureResult seed = holeAt(cyl, 10, 0, 0, 2);
    const TopoDS_Face top = planeFaceAt(cyl, 2, 10);
    ASSERT_FALSE(top.IsNull());
    FillPatternParams p;
    p.layout = FillLayout::Concentric;
    p.pitch1 = 10;
    p.margin = 1;  // кольцо r = 30 отсекается
    auto fill = fillPlacements(top, gp_Pnt(0, 0, 10), p);
    ASSERT_TRUE(fill.ok()) << fill.error().message;
    // Кольца r = 10 (floor(2 pi) = 6 точек) и r = 20 (floor(4 pi) = 12) плюс центр.
    EXPECT_EQ(fill.value().points.size(), 1u + 6u + 12u);
    auto r = placeInstances(seed.shape, seed.tool, FeatureMode::Cut, placementsAt(fill.value().points, gp_Pnt(0, 0, 10)), {});
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(volume(r.value().shape), kPi * 900 * 10 - 19 * kPi * 10, 1e-4);
    const auto centers = holeCenters(r.value().shape);
    for (int j = 0; j < 6; ++j) EXPECT_TRUE(hasCenter(centers, 10 * std::cos(2 * kPi * j / 6), 10 * std::sin(2 * kPi * j / 6))) << j;
    for (int j = 0; j < 12; ++j) EXPECT_TRUE(hasCenter(centers, 20 * std::cos(2 * kPi * j / 12), 20 * std::sin(2 * kPi * j / 12))) << j;
}

TEST(PatternLevel2, FillSkipsHolesOfTheFace) {
    // Пластина с круглым окном радиуса 12 в центре: узлы внутри окна не принимаются.
    const TopoDS_Shape plate = box(100, 100, 10);
    const FeatureResult window = holeAt(plate, 10, 50, 50, 24);
    const TopoDS_Face top = planeFaceAt(window.shape, 2, 10);
    FillPatternParams p;
    p.pitch1 = 20;
    p.originAtFaceCenter = true;
    p.margin = 5;
    auto fill = fillPlacements(top, gp_Pnt(50, 50, 10), p);
    ASSERT_TRUE(fill.ok()) << fill.error().message;
    for (const auto& pp : fill.value().points) EXPECT_GE(std::hypot(pp.point.X() - 50, pp.point.Y() - 50), 12 + 5 - 1e-9);
    // Узлы x, y = 10..90 шаг 20 (25 узлов) минус центр (50, 50) и лежащие ближе 17 к окну: (30,50), (70,50), (50,30), (50,70).
    // Расстояния 20 >= 17, остаются; значит исключён только центр.
    EXPECT_EQ(fill.value().points.size(), 24u);
}

TEST(PatternLevel2, FillErrorsAreDiagnosed) {
    const TopoDS_Shape cyl = BRepPrimAPI_MakeCylinder(gp_Ax2(gp::Origin(), gp::DZ()), 30, 10).Shape();
    const TopoDS_Face side = findFace(cyl, [](const TopoDS_Face& f) { return BRepAdaptor_Surface(f).GetType() == GeomAbs_Cylinder; });
    FillPatternParams p;
    auto curved = fillPlacements(side, gp_Pnt(0, 0, 0), p);
    ASSERT_FALSE(curved.ok());
    EXPECT_EQ(curved.error().code, ErrorCode::Unsupported);

    const TopoDS_Face top = planeFaceAt(cyl, 2, 10);
    p.pitch1 = 0;
    EXPECT_FALSE(fillPlacements(top, gp_Pnt(0, 0, 10), p).ok());
    p.pitch1 = 10;
    p.margin = 50;
    auto empty = fillPlacements(top, gp_Pnt(0, 0, 10), p);
    ASSERT_FALSE(empty.ok());
    EXPECT_NE(empty.error().message.find("no fill point"), std::string::npos);
    p.margin = 0;
    p.pitch1 = 1e-4;
    auto dense = fillPlacements(top, gp_Pnt(0, 0, 10), p);
    ASSERT_FALSE(dense.ok());
    EXPECT_NE(dense.error().message.find("too small"), std::string::npos);
}

// ---------------------------------------------------------------- таблица

TEST(PatternLevel2, TablePlacementsAbsoluteAndRelative) {
    // Абсолютные: точка и поворот 90° вокруг Z у второй строки.
    const std::vector<std::array<double, 6>> rows = {{10, 20, 0, 0, 0, 0}, {30, 40, 5, 0, 0, 90}};
    auto abs = tablePlacements(rows, false, gp_Pnt(10, 20, 0));
    ASSERT_TRUE(abs.ok()) << abs.error().message;
    const auto t = placementsAt(abs.value(), gp_Pnt(10, 20, 0));
    EXPECT_TRUE(isIdentityTrsf(t[0]));
    // Точка (11, 20, 0) = опорная + (1, 0, 0) во втором экземпляре: поворот на 90° даёт (0, 1) от (30, 40, 5).
    const gp_Pnt moved = gp_Pnt(11, 20, 0).Transformed(t[1]);
    EXPECT_NEAR(moved.X(), 30, 1e-9);
    EXPECT_NEAR(moved.Y(), 41, 1e-9);
    EXPECT_NEAR(moved.Z(), 5, 1e-9);

    auto rel = tablePlacements({{5, 0, 0, 0, 0, 0}}, true, gp_Pnt(1, 2, 3));
    ASSERT_TRUE(rel.ok());
    EXPECT_NEAR(rel.value()[0].point.X(), 6, 1e-12);
    EXPECT_NEAR(rel.value()[0].point.Y(), 2, 1e-12);
    EXPECT_FALSE(tablePlacements({}, true, gp::Origin()).ok());
}

TEST(PatternLevel2, TableInstancesVolume) {
    const TopoDS_Shape plate = box(100, 60, 10);
    const FeatureResult seed = holeAt(plate, 10, 10, 10, 6);
    auto pts = tablePlacements({{10, 10, 0, 0, 0, 0}, {35, 20, 0, 0, 0, 0}, {60, 45, 0, 0, 0, 0}, {85, 10, 0, 0, 0, 0}}, false,
                               gp_Pnt(10, 10, 10));
    ASSERT_TRUE(pts.ok());
    // Строки без z: z = 0 — опорная точка отверстия лежит на z = 10, поэтому берём относительные координаты.
    auto rel = tablePlacements({{0, 0, 0, 0, 0, 0}, {25, 10, 0, 0, 0, 0}, {50, 35, 0, 0, 0, 0}, {75, 0, 0, 0, 0, 0}}, true, gp_Pnt(10, 10, 10));
    ASSERT_TRUE(rel.ok());
    InstanceSelection sel;
    sel.skip = {2};
    auto r = placeInstances(seed.shape, seed.tool, FeatureMode::Cut, placementsAt(rel.value(), gp_Pnt(10, 10, 10)), sel);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(volume(r.value().shape), 100 * 60 * 10 - 3 * kPi * 9 * 10, 1e-5);
    const auto centers = holeCenters(r.value().shape);
    EXPECT_TRUE(hasCenter(centers, 10, 10));
    EXPECT_TRUE(hasCenter(centers, 35, 20));
    EXPECT_FALSE(hasCenter(centers, 60, 45));
    EXPECT_TRUE(hasCenter(centers, 85, 10));
}

// ---------------------------------------------------------------- вариационные экземпляры

TEST(PatternLevel2, VariedInstancesEachHaveTheirOwnTool) {
    const TopoDS_Shape plate = box(100, 60, 10);
    const FeatureResult seed = holeAt(plate, 10, 10, 10, 6);
    // Исходное отверстие d = 6; копии: d = 4 (+20 по x), d = 8 (+40), d = 10 (+60).
    std::vector<VariedInstance> items;
    double expected = 100 * 60 * 10 - kPi * 9 * 10;
    for (auto [d, dx] : {std::pair<double, double>{4, 20}, {8, 40}, {10, 60}}) {
        const FeatureResult varied = holeAt(plate, 10, 10, 10, d);
        gp_Trsf t;
        t.SetTranslation(gp_Vec(dx, 0, 0));
        items.push_back({varied.tool, t});
        expected -= kPi * d * d / 4 * 10;
    }
    auto r = placeVariedInstances(seed.shape, FeatureMode::Cut, items, {}, centerOfMass(seed.tool));
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(volume(r.value().shape), expected, 1e-4);
    // Радиусы цилиндрических стенок: 2, 3, 4, 5.
    std::vector<double> radii;
    for (TopExp_Explorer ex(r.value().shape, TopAbs_FACE); ex.More(); ex.Next()) {
        BRepAdaptor_Surface s(TopoDS::Face(ex.Current()));
        if (s.GetType() == GeomAbs_Cylinder) radii.push_back(s.Cylinder().Radius());
    }
    std::sort(radii.begin(), radii.end());
    ASSERT_EQ(radii.size(), 4u);
    EXPECT_NEAR(radii[0], 2, 1e-9);
    EXPECT_NEAR(radii[1], 3, 1e-9);
    EXPECT_NEAR(radii[2], 4, 1e-9);
    EXPECT_NEAR(radii[3], 5, 1e-9);

    InstanceSelection skip;
    skip.skip = {1};
    auto s = placeVariedInstances(seed.shape, FeatureMode::Cut, items, skip, centerOfMass(seed.tool));
    ASSERT_TRUE(s.ok()) << s.error().message;
    EXPECT_NEAR(volume(s.value().shape), expected + kPi * 16 * 10, 1e-4);
    skip.skip = {5};
    EXPECT_FALSE(placeVariedInstances(seed.shape, FeatureMode::Cut, items, skip, centerOfMass(seed.tool)).ok());
}

// ---------------------------------------------------------------- CSV

TEST(PatternLevel2, CsvDelimitersHeadersAndDecimalComma) {
    auto semi = tableFromCsv("x;y;z\n1,5;2;3\n4;5,25;6\n", {"x", "y", "z", "rx", "ry", "rz"});
    ASSERT_TRUE(semi.ok()) << semi.error().message;
    ASSERT_EQ(semi.value().rows.size(), 2u);
    EXPECT_EQ(semi.value().rows[0][0], "1.5");
    EXPECT_EQ(semi.value().rows[1][1], "5.25");
    EXPECT_EQ(semi.value().rows[0][3], "");  // rx не задан
    EXPECT_EQ(semi.value().columns.size(), 6u);

    // Заголовок в другом порядке, запятая, BOM, CRLF, кавычки.
    auto comma = tableFromCsv("\xEF\xBB\xBF\"Z\",X,Y\r\n3,1,2\r\n", {"x", "y", "z", "rx", "ry", "rz"});
    ASSERT_TRUE(comma.ok()) << comma.error().message;
    EXPECT_EQ(comma.value().rows[0][0], "1");
    EXPECT_EQ(comma.value().rows[0][1], "2");
    EXPECT_EQ(comma.value().rows[0][2], "3");

    // Без заголовка: столбцы по порядку, табуляция.
    auto tab = tableFromCsv("10\t20\t30\n40\t50\t60", {"x", "y", "z", "rx", "ry", "rz"});
    ASSERT_TRUE(tab.ok()) << tab.error().message;
    EXPECT_EQ(tab.value().rows[1][2], "60");

    // Свободная таблица: имена из заголовка.
    auto freeTable = tableFromCsv("dx,diameter\n10,4\n20,6\n", {});
    ASSERT_TRUE(freeTable.ok());
    EXPECT_EQ(freeTable.value().columns[1], "diameter");
    EXPECT_EQ(freeTable.value().rows[1][1], "6");
}

TEST(PatternLevel2, CsvErrorsAreDiagnosedWithPosition) {
    auto bad = tableFromCsv("x,y,z\n1,2,3\n4,abc,6\n", {"x", "y", "z"});
    ASSERT_FALSE(bad.ok());
    EXPECT_EQ(bad.error().code, ErrorCode::ParseError);
    EXPECT_NE(bad.error().message.find("row 3, column 2"), std::string::npos) << bad.error().message;
    EXPECT_FALSE(tableFromCsv("", {"x"}).ok());
    EXPECT_FALSE(tableFromCsv("x,y\n1,2,3\n", {"x", "y"}).ok());
    auto unknown = tableFromCsv("x,w\n1,2\n", {"x", "y"});
    ASSERT_FALSE(unknown.ok());
    EXPECT_NE(unknown.error().message.find("'w'"), std::string::npos);
    EXPECT_FALSE(tableFromCsv("1,2\n3,4\n", {}).ok());  // свободная таблица без заголовка
    EXPECT_FALSE(tableFromCsv("x,y\n1,2\n3,4\n", {"x", "y"}, 1).ok());  // больше строк, чем допустимо
}
