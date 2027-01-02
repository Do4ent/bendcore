// По сечениям уровня 2 (B3): точки синхронизации, условия на концах, центральная кривая и
// направляющие. Эталоны — формулы: усечённая пирамида, усечённый конус, скрученная призма,
// объём тела вращения, теорема Паппа, принцип Кавальери, нормали и кривизна конуса и сферы.

#include "features_test_util.hpp"
#include "../../src/modeling/features/loft_network.hpp"

#include <BRepAlgoAPI_Common.hxx>
#include <BRepOffsetAPI_ThruSections.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepPrimAPI_MakeCone.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <GeomAPI_ProjectPointOnSurf.hxx>
#include <GeomLProp_SLProps.hxx>
#include <Geom_Circle.hxx>
#include <GC_MakeArcOfCircle.hxx>
#include <GC_MakeSegment.hxx>
#include <GeomConvert.hxx>
#include <Geom_TrimmedCurve.hxx>
#include <gtest/gtest.h>

using namespace ft;
using namespace bendcore::modeling::detail;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDeg = kPi / 180.0;

Profile square(double a, double z) { return rect(-a / 2, -a / 2, a / 2, a / 2, z); }

Profile disk(double r, double z) {
    const gp_Ax2 ax(gp_Pnt(0, 0, z), gp::DZ(), gp::DX());
    BRepBuilderAPI_MakeFace mf(gp_Pln(gp_Ax3(ax)),
                               BRepBuilderAPI_MakeWire(BRepBuilderAPI_MakeEdge(gp_Circ(ax, r)).Edge()).Wire(), true);
    return Profile{mf.Face(), gp_Ax3(ax)};
}

// Многоугольник из точек в плоскости z = z0.
Profile polygon(const std::vector<gp_Pnt>& pts) {
    BRepBuilderAPI_MakePolygon poly;
    for (const auto& p : pts) poly.Add(p);
    poly.Close();
    const double z0 = pts.front().Z();
    BRepBuilderAPI_MakeFace mf(gp_Pln(gp_Pnt(0, 0, z0), gp::DZ()), poly.Wire(), true);
    return Profile{mf.Face(), gp_Ax3(gp_Pnt(0, 0, z0), gp::DZ(), gp::DX())};
}

TopoDS_Wire lineWire(const gp_Pnt& a, const gp_Pnt& b) { return BRepBuilderAPI_MakeWire(BRepBuilderAPI_MakeEdge(a, b).Edge()).Wire(); }

// Объём адаптивным интегрированием: стандартная квадратура OCCT даёт ошибку до процента на гранях
// высокой степени.
double accurateVolume(const TopoDS_Shape& s) {
    GProp_GProps p;
    BRepGProp::VolumeProperties(s, p, 1e-9, false, false);
    return p.Mass();
}

double frustum(double a1, double a2, double h) { return h / 3 * (a1 + a2 + std::sqrt(a1 * a2)); }

bool lateralHasFace(const TopoDS_Shape& s, GeomAbs_SurfaceType t) {
    for (TopExp_Explorer ex(s, TopAbs_FACE); ex.More(); ex.Next())
        if (BRepAdaptor_Surface(TopoDS::Face(ex.Current())).GetType() == t) return true;
    return false;
}

// Наибольший угол (рад) между нормалью к телу в точках границы с плоскостью z = z0 (кольцо радиуса r)
// и заданной функцией ожидаемых нормалей expected(point).
double normalDeviationAtRing(const TopoDS_Shape& body, double z0, double r, const std::function<gp_Dir(const gp_Pnt&)>& expected) {
    double worst = 0.0;
    for (TopExp_Explorer ex(body, TopAbs_FACE); ex.More(); ex.Next()) {
        const TopoDS_Face f = TopoDS::Face(ex.Current());
        BRepAdaptor_Surface a(f);
        if (a.GetType() == GeomAbs_Plane) continue;
        for (int i = 0; i < 24; ++i) {
            const double t = 2 * kPi * (i + 0.37) / 24;
            const gp_Pnt target(r * std::cos(t), r * std::sin(t), z0);
            GeomAPI_ProjectPointOnSurf proj(target, BRep_Tool::Surface(f));
            if (proj.NbPoints() == 0 || proj.LowerDistance() > 1e-5) continue;
            double u, v;
            proj.LowerDistanceParameters(u, v);
            gp_Pnt p;
            gp_Vec su, sv;
            BRep_Tool::Surface(f)->D1(u, v, p, su, sv);
            gp_Vec n = su.Crossed(sv);
            if (n.Magnitude() < 1e-12) continue;
            const gp_Dir e = expected(p);
            const double c = std::min(1.0, std::abs(n.Normalized().Dot(gp_Vec(e))));
            worst = std::max(worst, std::acos(c));
        }
    }
    return worst;
}

}  // namespace

// ---------------------------------------------------------------- точки синхронизации

TEST(FeaturesLoft2, SyncVertexRotatesMappingTwistedPrism) {
    // Квадрат a на z = 0 и тот же квадрат на z = h; вершина 0 нижнего сечения сопоставлена вершине 1
    // верхнего: линейчатая скрученная призма, сечение — квадрат со стороной a·s(t), s² = 1 - 2t(1-t)
    // при повороте 90°: V = a² h (2/3 + cos 90°/3).
    const double a = 10, h = 12;
    LoftParams p;
    p.ruled = true;
    p.syncPoints = {{0}, {1}};
    auto res = loft({square(a, 0), square(a, h)}, {}, p);
    ASSERT_TRUE(res.ok()) << res.error().message;
    EXPECT_TRUE(valid(res.value().shape));
    EXPECT_NEAR(accurateVolume(res.value().shape), a * a * h * (2.0 / 3.0), 1e-6 * a * a * h);
    // Без синхронизации — прямая призма.
    LoftParams plain;
    plain.ruled = true;
    plain.syncPoints = {{0}, {0}};
    auto prism = loft({square(a, 0), square(a, h)}, {}, plain);
    ASSERT_TRUE(prism.ok()) << prism.error().message;
    EXPECT_NEAR(accurateVolume(prism.value().shape), a * a * h, 1e-6 * a * a * h);
}

TEST(FeaturesLoft2, SyncPairsMergeSegmentsOfDifferentContours) {
    // Квадрат и тот же квадрат с вершинами в серединах сторон (8 вершин): пары вершин (0, 4)
    // сопоставляют противоположные углы, отрезки между ними склеиваются: тело — призма, две
    // боковые грани.
    const double a = 8, h = 10;
    const Profile plain = square(a, 0);
    std::vector<gp_Pnt> eight;
    const double c = a / 2;
    for (auto [x, y] : std::vector<std::pair<double, double>>{{-c, -c}, {0, -c}, {c, -c}, {c, 0}, {c, c}, {0, c}, {-c, c}, {-c, 0}})
        eight.emplace_back(x, y, h);
    LoftParams p;
    p.ruled = true;
    p.syncPoints = {{0, 2}, {0, 4}};
    auto res = loft({plain, polygon(eight)}, {}, p);
    ASSERT_TRUE(res.ok()) << res.error().message;
    EXPECT_TRUE(valid(res.value().shape));
    EXPECT_NEAR(accurateVolume(res.value().shape), a * a * h, 1e-6 * a * a * h);
    EXPECT_EQ(count(res.value().shape, TopAbs_FACE), 10);  // 8 боковых (по рёбрам) + 2 торца
}

TEST(FeaturesLoft2, SyncErrors) {
    LoftParams p;
    p.syncPoints = {{0, 2}, {0}};
    auto counts = loft({square(5, 0), square(5, 4)}, {}, p);
    ASSERT_FALSE(counts.ok());
    EXPECT_NE(counts.error().message.find("synchronisation"), std::string::npos) << counts.error().message;
    p.syncPoints = {{0}, {7}};
    auto range = loft({square(5, 0), square(5, 4)}, {}, p);
    ASSERT_FALSE(range.ok());
    p.syncPoints = {{0, 2, 1}, {0, 1, 2}};
    auto order = loft({square(5, 0), square(5, 4)}, {}, p);
    ASSERT_FALSE(order.ok());
}

// ---------------------------------------------------------------- условия на концах

TEST(FeaturesLoft2, NormalToProfileEndsMatchHermiteBarrel) {
    // Круги R = 5 и r = 3, высота h = 10, у обоих концов поверхность выходит по нормали к сечению:
    // радиус r(v) = 5 - 2(3v² - 2v³), z = h·v. V = π h ∫ r² dv = π h (15 + 52/35).
    const double R = 5, r = 3, h = 10;
    LoftParams p;
    p.start.type = LoftEndType::NormalToProfile;
    p.end.type = LoftEndType::NormalToProfile;
    auto res = loft({disk(R, 0), disk(r, h)}, {}, p);
    ASSERT_TRUE(res.ok()) << res.error().message;
    EXPECT_TRUE(valid(res.value().shape));
    const double expected = kPi * h * (15.0 + 52.0 / 35.0);
    EXPECT_NEAR(accurateVolume(res.value().shape), expected, 1e-5 * expected);
    // Нормаль к боковой поверхности на торцах лежит в плоскости сечения (нет составляющей по z).
    const auto horizontal = [](const gp_Pnt& pt) { return gp_Dir(pt.X(), pt.Y(), 0.0); };
    EXPECT_LT(normalDeviationAtRing(res.value().shape, 0.0, R, horizontal), 0.1 * kDeg);
    EXPECT_LT(normalDeviationAtRing(res.value().shape, h, r, horizontal), 0.1 * kDeg);
    // Без условий — усечённый конус, объём больше «бочки»: условие действительно меняет форму.
    auto cone = loft({disk(R, 0), disk(r, h)}, {}, LoftParams{});
    ASSERT_TRUE(cone.ok());
    EXPECT_GT(std::abs(volume(cone.value().shape) - volume(res.value().shape)), 0.01 * expected);
}

TEST(FeaturesLoft2, WeightScalesTangentLength) {
    // Вес 0 запрещён; больший вес даёт более «полную» бочку: объём растёт.
    LoftParams p;
    p.start.type = LoftEndType::NormalToProfile;
    p.start.weight = 0.0;
    auto bad = loft({disk(5, 0), disk(5, 10)}, {}, p);
    ASSERT_FALSE(bad.ok());
    EXPECT_EQ(bad.error().code, ErrorCode::InvalidInput);
    double last = 0.0;
    for (double w : {0.5, 1.0, 1.5}) {
        LoftParams q;
        q.start.type = LoftEndType::NormalToProfile;
        q.start.weight = w;
        q.end.type = LoftEndType::NormalToProfile;
        q.end.weight = w;
        auto res = loft({disk(5, 0), disk(3, 10)}, {}, q);
        ASSERT_TRUE(res.ok()) << res.error().message;
        const double v = volume(res.value().shape);
        EXPECT_NE(v, last);
        last = v;
    }
}

TEST(FeaturesLoft2, TangentToConeFaceAtStart) {
    // Сечение — окружность r0 = 5 на боковой грани конуса (полуугол α = 20°); поверхность выходит
    // по касательной к конусу: нормаль в точках границы (cosα·радиально, sinα·z).
    const double alpha = 20 * kDeg, r0 = 5;
    // Конус: радиус r0 при z = 0, сужается вверх.
    const TopoDS_Shape cone = BRepPrimAPI_MakeCone(gp_Ax2(gp_Pnt(0, 0, -10), gp::DZ()), r0 + 10 * std::tan(alpha), 0.0, (r0 + 10 * std::tan(alpha)) / std::tan(alpha)).Shape();
    TopoDS_Face side = findFace(cone, [](const TopoDS_Face& f) { return BRepAdaptor_Surface(f).GetType() == GeomAbs_Cone; });
    ASSERT_FALSE(side.IsNull());
    LoftParams p;
    p.start.type = LoftEndType::TangentToFace;
    p.start.face = side;
    auto res = loft({disk(r0, 0), disk(2.5, 8)}, {}, p);
    ASSERT_TRUE(res.ok()) << res.error().message;
    EXPECT_TRUE(valid(res.value().shape));
    const auto onCone = [&](const gp_Pnt& pt) {
        const double rr = std::hypot(pt.X(), pt.Y());
        return gp_Dir(std::cos(alpha) * pt.X() / rr, std::cos(alpha) * pt.Y() / rr, std::sin(alpha));
    };
    EXPECT_LT(normalDeviationAtRing(res.value().shape, 0.0, r0, onCone), 0.1 * kDeg);
}

TEST(FeaturesLoft2, CurvatureToSphereAtBothEnds) {
    // Сечения на сфере R = 20 с центром в начале координат: z1 = 10 (r1 = √300) и z2 = 18 (r2 = √76).
    // Касание и кривизна сферы на обоих концах: тело близко к шаровому поясу
    // V = π h (3 r1² + 3 r2² + h²)/6, и нормальная кривизна на границе равна 1/R.
    const double R = 20, z1 = 10, z2 = 18;
    const double r1 = std::sqrt(R * R - z1 * z1), r2 = std::sqrt(R * R - z2 * z2);
    const TopoDS_Shape ball = BRepPrimAPI_MakeSphere(gp_Pnt(0, 0, 0), R).Shape();
    TopoDS_Face sphere = findFace(ball, [](const TopoDS_Face& f) { return BRepAdaptor_Surface(f).GetType() == GeomAbs_Sphere; });
    ASSERT_FALSE(sphere.IsNull());
    LoftParams p;
    p.start = {LoftEndType::CurvatureToFace, sphere, 1.0};
    p.end = {LoftEndType::CurvatureToFace, sphere, 1.0};
    auto res = loft({disk(r1, z1), disk(r2, z2)}, {}, p);
    ASSERT_TRUE(res.ok()) << res.error().message;
    EXPECT_TRUE(valid(res.value().shape));
    const double h = z2 - z1;
    const double zone = kPi * h * (3 * r1 * r1 + 3 * r2 * r2 + h * h) / 6.0;
    // Квинтика Эрмита приближает дугу окружности образующей пояса: объём отличается менее чем на 0,6 %.
    EXPECT_NEAR(accurateVolume(res.value().shape), zone, 6e-3 * zone);
    // Нормаль в точках границ — радиальная от центра сферы.
    const auto radial = [](const gp_Pnt& pt) { return gp_Dir(pt.X(), pt.Y(), pt.Z()); };
    EXPECT_LT(normalDeviationAtRing(res.value().shape, z1, r1, radial), 0.1 * kDeg);
    EXPECT_LT(normalDeviationAtRing(res.value().shape, z2, r2, radial), 0.1 * kDeg);
    // Нормальная кривизна вдоль хода у нижней границы: 1/R.
    const TopoDS_Face lat = findFace(res.value().shape, [](const TopoDS_Face& f) { return BRepAdaptor_Surface(f).GetType() != GeomAbs_Plane; });
    ASSERT_FALSE(lat.IsNull());
    Handle(Geom_Surface) surf = BRep_Tool::Surface(lat);
    GeomAPI_ProjectPointOnSurf proj(gp_Pnt(r1, 0, z1), surf);
    ASSERT_GT(proj.NbPoints(), 0);
    double u, v;
    proj.LowerDistanceParameters(u, v);
    gp_Pnt pt;
    gp_Vec su, sv, suu, svv, suv;
    surf->D2(u, v, pt, su, sv, suu, svv, suv);
    gp_Vec n = su.Crossed(sv).Normalized();
    const double kappa = std::abs(svv.Dot(n)) / sv.SquareMagnitude();
    EXPECT_NEAR(kappa, 1.0 / R, 0.02 / R);
}

TEST(FeaturesLoft2, EndConditionErrors) {
    LoftParams p;
    p.start.type = LoftEndType::TangentToFace;  // грань не задана
    auto noFace = loft({disk(5, 0), disk(3, 8)}, {}, p);
    ASSERT_FALSE(noFace.ok());
    EXPECT_EQ(noFace.error().code, ErrorCode::InvalidInput);
    LoftParams ruled;
    ruled.ruled = true;
    ruled.start.type = LoftEndType::NormalToProfile;
    auto r = loft({disk(5, 0), disk(3, 8)}, {}, ruled);
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::Unsupported);
    LoftParams guided;
    guided.start.type = LoftEndType::NormalToProfile;
    guided.guides = {lineWire(gp_Pnt(5, 0, 0), gp_Pnt(3, 0, 8))};
    auto g = loft({disk(5, 0), disk(3, 8)}, {}, guided);
    ASSERT_FALSE(g.ok());
    EXPECT_EQ(g.error().code, ErrorCode::Unsupported);
}

// ---------------------------------------------------------------- центральная кривая и направляющая

TEST(FeaturesLoft2, StraightCentrelineGivesFrustum) {
    LoftParams p;
    p.centerline = lineWire(gp_Pnt(0, 0, 0), gp_Pnt(0, 0, 15));
    auto res = loft({square(20, 0), square(8, 15)}, {}, p);
    ASSERT_TRUE(res.ok()) << res.error().message;
    EXPECT_TRUE(valid(res.value().shape));
    const double v = frustum(400, 64, 15);
    EXPECT_NEAR(accurateVolume(res.value().shape), v, 1e-4 * v);
}

TEST(FeaturesLoft2, CentrelineArcIsTorusSegmentByPappus) {
    // Круги r = 3, перпендикулярные дуге радиуса R = 20 (угол 60°): V = π r² · R·θ.
    const double r = 3, R = 20, theta = kPi / 3;
    const gp_Pnt p0(R, 0, 0), p1(R * std::cos(theta), R * std::sin(theta), 0);
    Handle(Geom_Circle) circ = new Geom_Circle(gp_Ax2(gp_Pnt(0, 0, 0), gp::DZ(), gp::DX()), R);
    Handle(Geom_TrimmedCurve) arc = new Geom_TrimmedCurve(circ, 0.0, theta);
    LoftParams p;
    p.centerline = BRepBuilderAPI_MakeWire(BRepBuilderAPI_MakeEdge(arc).Edge()).Wire();
    auto sec = [&](const gp_Pnt& c, const gp_Dir& tangent) {
        const gp_Ax2 ax(c, tangent);
        BRepBuilderAPI_MakeFace mf(gp_Pln(gp_Ax3(ax)), BRepBuilderAPI_MakeWire(BRepBuilderAPI_MakeEdge(gp_Circ(ax, r)).Edge()).Wire(), true);
        return Profile{mf.Face(), gp_Ax3(ax)};
    };
    auto res = loft({sec(p0, gp::DY()), sec(p1, gp_Dir(-std::sin(theta), std::cos(theta), 0))}, {}, p);
    ASSERT_TRUE(res.ok()) << res.error().message;
    EXPECT_TRUE(valid(res.value().shape));
    const double v = kPi * r * r * R * theta;
    EXPECT_NEAR(accurateVolume(res.value().shape), v, 1e-4 * v);
}

TEST(FeaturesLoft2, SingleGuideScalesSectionLikeCone) {
    // Круги R = 5 и r = 2 на расстоянии h = 10 с направляющей-образующей: усечённый конус.
    const double R = 5, r = 2, h = 10;
    LoftParams p;
    p.guides = {lineWire(gp_Pnt(R, 0, 0), gp_Pnt(r, 0, h))};
    auto res = loft({disk(R, 0), disk(r, h)}, {}, p);
    ASSERT_TRUE(res.ok()) << res.error().message;
    EXPECT_TRUE(valid(res.value().shape));
    const double v = kPi * h / 3 * (R * R + R * r + r * r);
    EXPECT_NEAR(accurateVolume(res.value().shape), v, 1e-3 * v);
}

TEST(FeaturesLoft2, CentrelineAndSeveralGuidesAreRejected) {
    LoftParams p;
    p.centerline = lineWire(gp_Pnt(0, 0, 0), gp_Pnt(0, 0, 10));
    p.guides = {lineWire(gp_Pnt(5, 0, 0), gp_Pnt(3, 0, 10)), lineWire(gp_Pnt(-5, 0, 0), gp_Pnt(-3, 0, 10))};
    auto res = loft({disk(5, 0), disk(3, 10)}, {}, p);
    ASSERT_FALSE(res.ok());
    EXPECT_EQ(res.error().code, ErrorCode::Unsupported);
}

// ---------------------------------------------------------------- сеть направляющих

namespace {
std::vector<TopoDS_Wire> cornerGuides(double a0, double z0, double a1, double z1) {
    std::vector<TopoDS_Wire> out;
    for (auto [sx, sy] : std::vector<std::pair<int, int>>{{-1, -1}, {1, -1}, {1, 1}, {-1, 1}})
        out.push_back(lineWire(gp_Pnt(sx * a0 / 2, sy * a0 / 2, z0), gp_Pnt(sx * a1 / 2, sy * a1 / 2, z1)));
    return out;
}
}  // namespace

TEST(FeaturesLoft2, FourStraightGuidesGiveFrustumOfPyramid) {
    const double a = 20, b = 8, h = 15;
    LoftParams p;
    p.guides = cornerGuides(a, 0, b, h);
    auto res = loft({square(a, 0), square(b, h)}, {}, p);
    ASSERT_TRUE(res.ok()) << res.error().message;
    EXPECT_TRUE(valid(res.value().shape));
    const double v = frustum(a * a, b * b, h);
    EXPECT_NEAR(accurateVolume(res.value().shape), v, 1e-6 * v);
    EXPECT_EQ(count(res.value().shape, TopAbs_FACE), 6);
    EXPECT_GT(area(res.value().shape), 0.0);
}

TEST(FeaturesLoft2, ThreeSectionsOnStraightGuidesStayFrustum) {
    const double h = 15;
    LoftParams p;
    p.guides = cornerGuides(20, 0, 8, h);
    auto res = loft({square(20, 0), square(14, h / 2), square(8, h)}, {}, p);
    ASSERT_TRUE(res.ok()) << res.error().message;
    const double v = frustum(400, 64, h);
    EXPECT_NEAR(accurateVolume(res.value().shape), v, 1e-6 * v);
    EXPECT_EQ(count(res.value().shape, TopAbs_FACE), 10);  // 4 × 2 боковых участка + 2 торца
}

TEST(FeaturesLoft2, TwoGuidesBetweenCirclesGiveFrustumOfCone) {
    const double R = 5, r = 2, h = 10;
    LoftParams p;
    p.guides = {lineWire(gp_Pnt(R, 0, 0), gp_Pnt(r, 0, h)), lineWire(gp_Pnt(-R, 0, 0), gp_Pnt(-r, 0, h))};
    auto res = loft({disk(R, 0), disk(r, h)}, {}, p);
    ASSERT_TRUE(res.ok()) << res.error().message;
    EXPECT_TRUE(valid(res.value().shape));
    const double v = kPi * h / 3 * (R * R + R * r + r * r);
    EXPECT_NEAR(accurateVolume(res.value().shape), v, 1e-4 * v);
}

TEST(FeaturesLoft2, ArcGuidesShearedPrismByCavalieri) {
    // Прямоугольники 12 × 6 в плоскостях z = 0 и z = H, сдвинутые по x на X; четыре направляющие —
    // дуги окружности в плоскостях y = const (трансляции одной дуги). Сечения по z — одинаковые
    // прямоугольники: V = 12·6·H (принцип Кавальери) и V(z ≤ H/2) = 12·6·H/2.
    const double a = 12, b = 6, H = 10, X = 4, Rg = 30;
    const gp_Pnt s(0, 0, 0), e(X, 0, H);
    const gp_Pnt mid(0.5 * X, 0, 0.5 * H);
    const double chord = s.Distance(e);
    const gp_Vec along(s, e);
    gp_Vec perp(-along.Z(), 0, along.X());
    perp.Normalize();
    const double d = std::sqrt(Rg * Rg - 0.25 * chord * chord);
    const gp_Pnt centre = mid.Translated(perp * (-d));
    const gp_Pnt arcMid = gp_Pnt(centre.XYZ() + (gp_Vec(centre, mid).Normalized() * Rg).XYZ());
    auto arcWire = [&](double dx, double dy) {
        gp_Trsf t;
        t.SetTranslation(gp_Vec(dx, dy, 0));
        Handle(Geom_TrimmedCurve) arc = GC_MakeArcOfCircle(s, arcMid, e).Value();
        arc->Transform(t);
        return BRepBuilderAPI_MakeWire(BRepBuilderAPI_MakeEdge(arc).Edge()).Wire();
    };
    LoftParams p;
    const double x0 = -a / 2, y0 = -b / 2;
    p.guides = {arcWire(x0, y0), arcWire(x0 + a, y0), arcWire(x0 + a, y0 + b), arcWire(x0, y0 + b)};
    auto bottom = rect(x0, y0, x0 + a, y0 + b, 0.0);
    auto top = rect(x0 + X, y0, x0 + X + a, y0 + b, H);
    auto res = loft({bottom, top}, {}, p);
    ASSERT_TRUE(res.ok()) << res.error().message;
    EXPECT_TRUE(valid(res.value().shape));
    EXPECT_NEAR(accurateVolume(res.value().shape), a * b * H, 1e-6 * a * b * H);
    const TopoDS_Shape slab = BRepPrimAPI_MakeBox(gp_Pnt(-50, -50, -1), 100, 100, 1 + H / 2).Shape();
    BRepAlgoAPI_Common common(res.value().shape, slab);
    ASSERT_TRUE(common.IsDone());
    EXPECT_NEAR(accurateVolume(common.Shape()), a * b * H / 2, 1e-5 * a * b * H);
}

TEST(FeaturesLoft2, GuideErrors) {
    LoftParams p;
    p.guides = {lineWire(gp_Pnt(50, 0, 0), gp_Pnt(3, 0, 10)), lineWire(gp_Pnt(-5, 0, 0), gp_Pnt(-3, 0, 10))};
    auto far = loft({disk(5, 0), disk(3, 10)}, {}, p);
    ASSERT_FALSE(far.ok());
    EXPECT_EQ(far.error().code, ErrorCode::InvalidInput);
    EXPECT_NE(far.error().message.find("guide #1"), std::string::npos) << far.error().message;
    LoftParams holes;
    holes.guides = cornerGuides(20, 0, 8, 15);
    auto sq = rect(-10, -10, 10, 10, 0.0, 2.0);
    auto withHole = loft({sq, square(8, 15)}, {}, holes);
    ASSERT_FALSE(withHole.ok());
}

TEST(FeaturesLoft2, HistoryOfGuidedLoft) {
    const Profile s0 = square(10, 0), s1 = square(6, 8);
    LoftParams p;
    p.guides = cornerGuides(10, 0, 6, 8);
    auto res = loft({s0, s1}, {}, p);
    ASSERT_TRUE(res.ok()) << res.error().message;
    const auto& h = res.value().history;
    ASSERT_EQ(h->Modified(s0.face).Extent(), 1);
    EXPECT_NEAR(faceCentroid(h->Modified(s0.face).First()).Z(), 0.0, 1e-9);
    int lateral = 0;
    for (TopExp_Explorer ex(s0.face, TopAbs_EDGE); ex.More(); ex.Next())
        for (const TopoDS_Shape& g : h->Generated(ex.Current()))
            if (g.ShapeType() == TopAbs_FACE) ++lateral;
    EXPECT_GE(lateral, 4);
    EXPECT_EQ(res.value().roles.size(), 4u);
}

TEST(FeaturesLoft2, GuideArcWithCornerIsDiagnosed) {
    // Две направляющие в серединах коротких сторон: дуги контура между ними содержат углы.
    const Profile big = rect(-10, -5, 10, 5, 0.0), small = rect(-5, -2.5, 5, 2.5, 10.0);
    LoftParams p;
    p.guides = {lineWire(gp_Pnt(-10, 0, 0), gp_Pnt(-5, 0, 10)), lineWire(gp_Pnt(10, 0, 0), gp_Pnt(5, 0, 10))};
    auto res = loft({big, small}, {}, p);
    ASSERT_FALSE(res.ok());
    EXPECT_EQ(res.error().code, ErrorCode::InvalidInput);
    EXPECT_NE(res.error().message.find("corner"), std::string::npos) << res.error().message;
}

TEST(FeaturesLoft2, ClosedLoftOfSectionsAroundRingIsTorusLike) {
    // Восемь кругов r = 2 по окружности R = 12, плоскости перпендикулярны кольцу: замкнутая
    // операция «по сечениям» (сопоставление вершин не меняет результат) — тор: V = 2π² R r² (в пределах 3 %: гладкая интерполяция через 8 сечений).
    const double r = 2, R = 12;
    std::vector<Profile> sections;
    for (int i = 0; i < 8; ++i) {
        const double a = 2 * kPi * i / 8;
        const gp_Ax2 ax(gp_Pnt(R * std::cos(a), R * std::sin(a), 0), gp_Dir(-std::sin(a), std::cos(a), 0));
        BRepBuilderAPI_MakeFace mf(gp_Pln(gp_Ax3(ax)), BRepBuilderAPI_MakeWire(BRepBuilderAPI_MakeEdge(gp_Circ(ax, r)).Edge()).Wire(), true);
        sections.push_back(Profile{mf.Face(), gp_Ax3(ax)});
    }
    LoftParams p;
    p.closed = true;
    p.syncPoints.assign(8, std::vector<int>{0});
    auto res = loft(sections, {}, p);
    ASSERT_TRUE(res.ok()) << res.error().message;
    EXPECT_TRUE(valid(res.value().shape));
    const double torus = 2 * kPi * kPi * R * r * r;
    EXPECT_NEAR(accurateVolume(res.value().shape), torus, 0.03 * torus);
}
