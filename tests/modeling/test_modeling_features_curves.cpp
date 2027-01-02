// Пространственные кривые, пружины и моделированная резьба (B2a, docs/modeling/CURVES_LEVEL2.md).
// Эталоны — формулы и независимое численное интегрирование: длина винтовой линии
// n * sqrt((2 pi r)^2 + p^2), объём витка пружины pi r^2 L, длина спирали Архимеда, эллипс как
// пересечение цилиндра плоскостью, кривая через точки, профиль и объём канавки метрической
// резьбы по ГОСТ 9150 (H = sqrt(3)/2 P), площадь осевого сечения резьбового стержня.

#include "features_test_util.hpp"

#include <bendcore/modeling/curves.hpp>
#include <bendcore/modeling/modeled_thread.hpp>
#include <bendcore/modeling/thread_standards.hpp>

#include <BRepAdaptor_Curve.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <Geom_Curve.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <GeomAPI_ProjectPointOnCurve.hxx>
#include <gtest/gtest.h>

using namespace ft;

namespace {

constexpr double kPi = 3.14159265358979323846;

double preciseVolume(const TopoDS_Shape& s) {
    GProp_GProps props;
    BRepGProp::VolumeProperties(s, props, 1e-7, false, false);
    return props.Mass();
}

// Расстояние от точки до кривой-формы (наименьшее по рёбрам).
double distanceToCurve(const TopoDS_Shape& curve, const gp_Pnt& p) {
    double best = 1e300;
    for (TopExp_Explorer ex(curve, TopAbs_EDGE); ex.More(); ex.Next()) {
        double f = 0.0, l = 0.0;
        occ::handle<Geom_Curve> c = BRep_Tool::Curve(TopoDS::Edge(ex.Current()), f, l);
        if (c.IsNull()) continue;
        GeomAPI_ProjectPointOnCurve proj(p, c, f, l);
        if (proj.NbPoints() > 0) best = std::min(best, proj.LowerDistance());
        best = std::min(best, std::min(p.Distance(c->Value(f)), p.Distance(c->Value(l))));
    }
    return best;
}

// Длина кривой по формуле Симпсона от модуля производной (независимо от OCCT).
double numericLength(const std::function<gp_Pnt(double)>& f, double a, double b, int n = 20000) {
    auto speed = [&](double t) {
        const double h = 1e-6 * (b - a);
        return f(t + h).Distance(f(t - h)) / (2.0 * h);
    };
    double s = speed(a + 1e-9) + speed(b - 1e-9);
    for (int i = 1; i < n; ++i) s += speed(a + (b - a) * i / n) * (i % 2 ? 4.0 : 2.0);
    return s * (b - a) / n / 3.0;
}

HelixParams cylinderHelix(double r, double p, double turns) {
    HelixParams h;
    h.definition = HelixDefinition::PitchTurns;
    h.radius = r;
    h.pitch = p;
    h.turns = turns;
    h.frame = gp_Ax3(gp::Origin(), gp::DZ(), gp::DX());
    return h;
}

gp_Pnt edgePoint(const TopoDS_Edge& e, bool end) {
    TopoDS_Vertex a, b;
    TopExp::Vertices(e, a, b, true);
    return BRep_Tool::Pnt(end ? b : a);
}

}  // namespace

// ---------------------------------------------------------------- винтовая линия

TEST(Helix, LengthFollowsFormulaForPitchAndTurns) {
    for (const auto& [r, p, n] : {std::tuple{10.0, 5.0, 5.0}, {3.5, 1.25, 12.0}, {40.0, 2.0, 2.5}}) {
        auto e = helixEdge(cylinderHelix(r, p, n));
        ASSERT_TRUE(e) << e.error().message;
        const double expected = n * std::sqrt(std::pow(2 * kPi * r, 2) + p * p);
        EXPECT_NEAR(curveLength(e.value()), expected, 1e-5 * expected) << "r=" << r << " p=" << p << " n=" << n;
        EXPECT_NEAR(edgePoint(e.value(), false).Distance(gp_Pnt(r, 0, 0)), 0.0, 1e-6);
        // Конец: угол 2 pi n, высота n p.
        const double ang = 2 * kPi * n;
        EXPECT_NEAR(edgePoint(e.value(), true).Distance(gp_Pnt(r * std::cos(ang), r * std::sin(ang), n * p)), 0.0, 1e-5);
    }
}

TEST(Helix, DefinitionsGiveTheSameCurve) {
    HelixParams a = cylinderHelix(8, 4, 6);
    HelixParams b = a;
    b.definition = HelixDefinition::HeightPitch;
    b.height = 24;
    HelixParams c = a;
    c.definition = HelixDefinition::HeightTurns;
    c.height = 24;
    auto ea = helixEdge(a), eb = helixEdge(b), ec = helixEdge(c);
    ASSERT_TRUE(ea && eb && ec);
    EXPECT_NEAR(curveLength(ea.value()), curveLength(eb.value()), 1e-6);
    EXPECT_NEAR(curveLength(ea.value()), curveLength(ec.value()), 1e-6);
    auto s = helixSize(b);
    ASSERT_TRUE(s);
    EXPECT_DOUBLE_EQ(s.value().turns, 6.0);
}

TEST(Helix, HandAndStartAngleAndAxis) {
    HelixParams h = cylinderHelix(10, 6, 2);
    auto right = helixEdge(h);
    h.leftHand = true;
    auto left = helixEdge(h);
    ASSERT_TRUE(right && left);
    // После четверти витка: правая уходит в +Y, левая — в -Y, обе на высоте p/4.
    auto at = [](const TopoDS_Edge& e, double fraction) {
        BRepAdaptor_Curve c(e);
        return c.Value(c.FirstParameter() + fraction * (c.LastParameter() - c.FirstParameter()));
    };
    const gp_Pnt pr = at(right.value(), 0.125), pl = at(left.value(), 0.125);  // 0.25 витка из двух
    EXPECT_NEAR(pr.Y(), 10.0, 1e-3);
    EXPECT_NEAR(pl.Y(), -10.0, 1e-3);
    EXPECT_NEAR(pr.Z(), 1.5, 1e-3);
    EXPECT_NEAR(pl.Z(), 1.5, 1e-3);
    // Начальный угол и ось через точку (5, 5, 5) вдоль X.
    HelixParams g = cylinderHelix(4, 2, 3);
    g.frame = gp_Ax3(gp_Pnt(5, 5, 5), gp::DX(), gp::DY());
    g.startAngle = kPi / 2;
    auto e = helixEdge(g);
    ASSERT_TRUE(e);
    // Ось X: система (Z = X, X' = Y, Y' = Z): угол pi/2 от X' — направление +Z.
    EXPECT_NEAR(edgePoint(e.value(), false).Distance(gp_Pnt(5, 5, 9)), 0.0, 1e-6);
    EXPECT_NEAR(edgePoint(e.value(), true).X(), 5 + 6.0, 1e-5);
}

TEST(Helix, ConicalLengthMatchesNumericIntegral) {
    HelixParams h = cylinderHelix(6, 3, 4);
    h.taperAngle = 15.0 * kPi / 180.0;
    auto e = helixEdge(h);
    ASSERT_TRUE(e) << e.error().message;
    const double a = h.taperAngle, p = h.pitch, r0 = h.radius;
    auto f = [&](double th) {
        const double z = p * th / (2 * kPi);
        const double r = r0 + z * std::tan(a);
        return gp_Pnt(r * std::cos(th), r * std::sin(th), z);
    };
    const double expected = numericLength(f, 0.0, 2 * kPi * h.turns);
    EXPECT_NEAR(curveLength(e.value()), expected, 1e-5 * expected);
    // Радиус в конце: r0 + h tan(a).
    const gp_Pnt end = edgePoint(e.value(), true);
    EXPECT_NEAR(std::hypot(end.X(), end.Y()), r0 + p * h.turns * std::tan(a), 1e-5);
}

TEST(Helix, ArchimedeanSpiralLengthAndPitch) {
    HelixParams h;
    h.definition = HelixDefinition::Spiral;
    h.radius = 2.0;
    h.pitch = 3.0;
    h.turns = 4.0;
    h.frame = gp_Ax3(gp::Origin(), gp::DZ(), gp::DX());
    auto e = helixEdge(h);
    ASSERT_TRUE(e) << e.error().message;
    // L = b/2 [ th sqrt(1 + th^2) + asinh(th) ] между th0 = r0/b и th0 + 2 pi n, r = b th.
    const double b = h.pitch / (2 * kPi);
    auto s = [&](double th) { return 0.5 * b * (th * std::sqrt(1 + th * th) + std::asinh(th)); };
    const double th0 = h.radius / b;
    const double expected = s(th0 + 2 * kPi * h.turns) - s(th0);
    EXPECT_NEAR(curveLength(e.value()), expected, 2e-6 * expected);
    const gp_Pnt end = edgePoint(e.value(), true);
    EXPECT_NEAR(std::hypot(end.X(), end.Y()), h.radius + h.pitch * h.turns, 1e-5);
    EXPECT_NEAR(end.Z(), 0.0, 1e-9);
    // Обратный обход: начало на внешнем радиусе.
    h.reversed = true;
    auto back = helixEdge(h);
    ASSERT_TRUE(back);
    const gp_Pnt start = edgePoint(back.value(), false);
    EXPECT_NEAR(std::hypot(start.X(), start.Y()), h.radius + h.pitch * h.turns, 1e-5);
}

TEST(Helix, InvalidInputIsDiagnosed) {
    HelixParams h = cylinderHelix(10, 5, 5);
    h.radius = 0;
    EXPECT_EQ(helixEdge(h).error().code, ErrorCode::InvalidInput);
    h = cylinderHelix(10, 0, 5);
    EXPECT_EQ(helixEdge(h).error().code, ErrorCode::InvalidInput);
    h = cylinderHelix(10, 5, 5000);
    EXPECT_EQ(helixEdge(h).error().code, ErrorCode::InvalidInput);
    h = cylinderHelix(10, 5, 5);
    h.taperAngle = -0.6;  // конус закрывается раньше конца
    EXPECT_EQ(helixEdge(h).error().code, ErrorCode::InvalidInput);
    h = cylinderHelix(10, 5, 5);
    h.taperAngle = 1.5;
    EXPECT_EQ(helixEdge(h).error().code, ErrorCode::InvalidInput);
}

// ---------------------------------------------------------------- кривая через точки

TEST(CurveThroughPoints, PassesThroughEveryPoint) {
    const std::vector<gp_Pnt> pts = {{0, 0, 0}, {10, 5, 2}, {15, -3, 7}, {22, 8, -4}, {30, 0, 1}};
    auto e = curveThroughPoints(pts, false);
    ASSERT_TRUE(e) << e.error().message;
    for (const auto& p : pts) EXPECT_LT(distanceToCurve(e.value(), p), 1e-7);
    EXPECT_LT(edgePoint(e.value(), false).Distance(pts.front()), 1e-7);
    EXPECT_LT(edgePoint(e.value(), true).Distance(pts.back()), 1e-7);
}

TEST(CurveThroughPoints, ClosedCurveIsClosedAndPassesThroughPoints) {
    std::vector<gp_Pnt> pts;
    for (int i = 0; i < 8; ++i) pts.push_back(gp_Pnt(10 * std::cos(i * kPi / 4), 10 * std::sin(i * kPi / 4), 0));
    auto e = curveThroughPoints(pts, true);
    ASSERT_TRUE(e) << e.error().message;
    for (const auto& p : pts) EXPECT_LT(distanceToCurve(e.value(), p), 1e-7);
    // Длина близка к окружности (8 точек на круге — кубический сплайн с ошибкой доли процента).
    EXPECT_NEAR(curveLength(e.value()), 2 * kPi * 10, 0.01 * 2 * kPi * 10);
}

TEST(CurveThroughPoints, ErrorsAreDiagnosed) {
    EXPECT_EQ(curveThroughPoints({{0, 0, 0}}, false).error().code, ErrorCode::InvalidInput);
    EXPECT_EQ(curveThroughPoints({{0, 0, 0}, {1, 0, 0}}, true).error().code, ErrorCode::InvalidInput);
    auto same = curveThroughPoints({{0, 0, 0}, {5, 0, 0}, {5, 0, 0}, {9, 1, 0}}, false);
    ASSERT_FALSE(same);
    EXPECT_NE(same.error().message.find("coincide"), std::string::npos);
    EXPECT_EQ(curveThroughPoints({{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 0, 0}}, true).error().code, ErrorCode::InvalidInput);
}

// ---------------------------------------------------------------- проекция

TEST(ProjectCurve, CircleOntoSphereAlongZHasTheCircleLength) {
    // Окружность радиуса 5 в плоскости z = 20 проецируется вдоль Z на верхнюю часть сферы R = 10.
    const TopoDS_Shape sphere = BRepPrimAPI_MakeSphere(10.0).Shape();
    const TopoDS_Face face = findFace(sphere, [](const TopoDS_Face&) { return true; });
    ASSERT_FALSE(face.IsNull());
    const TopoDS_Edge circle = BRepBuilderAPI_MakeEdge(gp_Circ(gp_Ax2(gp_Pnt(0, 0, 20), gp::DZ()), 5.0));
    ProjectionDirection d;
    d.along = gp_Dir(0, 0, -1);
    auto r = projectCurve(circle, face, d);
    ASSERT_TRUE(r) << r.error().message;
    // На сфере две проекции (верхняя и нижняя полусфера): длина каждой 2 pi 5.
    EXPECT_NEAR(curveLength(r.value()), 2.0 * 2 * kPi * 5.0, 1e-3);
    for (TopExp_Explorer ex(r.value(), TopAbs_VERTEX); ex.More(); ex.Next()) {
        const gp_Pnt p = BRep_Tool::Pnt(TopoDS::Vertex(ex.Current()));
        EXPECT_NEAR(p.Distance(gp::Origin()), 10.0, 1e-4);
        EXPECT_NEAR(std::abs(p.Z()), std::sqrt(75.0), 1e-4);
    }
}

TEST(ProjectCurve, ParallelToTargetPlaneAndNormalProjection) {
    // Отрезок над плоской гранью: проекция вдоль Z — тот же отрезок на грани.
    const TopoDS_Shape b = box(40, 40, 10);
    const TopoDS_Face top = planeFaceAt(b, 2, 10.0);
    const TopoDS_Edge e = BRepBuilderAPI_MakeEdge(gp_Pnt(5, 5, 30), gp_Pnt(25, 15, 30));
    ProjectionDirection d;
    d.along = gp_Dir(0, 0, -1);
    auto r = projectCurve(e, top, d);
    ASSERT_TRUE(r) << r.error().message;
    EXPECT_NEAR(curveLength(r.value()), std::hypot(20.0, 10.0), 1e-6);
    ProjectionDirection normal;
    auto n = projectCurve(e, top, normal);
    ASSERT_TRUE(n) << n.error().message;
    EXPECT_NEAR(curveLength(n.value()), std::hypot(20.0, 10.0), 1e-5);
    // Линия в стороне от грани не проецируется.
    const TopoDS_Edge away = BRepBuilderAPI_MakeEdge(gp_Pnt(100, 100, 30), gp_Pnt(120, 100, 30));
    auto none = projectCurve(away, top, d);
    ASSERT_FALSE(none);
    EXPECT_EQ(none.error().code, ErrorCode::InvalidInput);
}

// ---------------------------------------------------------------- пересечение

namespace {

// Длина эллипса с полуосями a, b численным интегрированием (независимо от OCCT).
double ellipseLength(double a, double b) {
    return numericLength([&](double t) { return gp_Pnt(a * std::cos(t), b * std::sin(t), 0); }, 0.0, 2 * kPi);
}

}  // namespace

TEST(IntersectionCurve, PlaneThroughCylinderIsEllipseOrCircle) {
    const double r = 10.0, h = 60.0;
    const TopoDS_Shape cyl = BRepPrimAPI_MakeCylinder(r, h).Shape();
    // Перпендикулярная оси плоскость — окружность 2 pi r.
    auto circle = intersectBodyPlane(cyl, gp_Pln(gp_Pnt(0, 0, 30), gp::DZ()));
    ASSERT_TRUE(circle) << circle.error().message;
    EXPECT_NEAR(curveLength(circle.value()), 2 * kPi * r, 1e-5);
    EXPECT_EQ(curveWires(circle.value()).size(), 1u);
    // Плоскость под углом 30 градусов к нормали оси — эллипс с полуосями r / cos(30) и r.
    const double tilt = 30.0 * kPi / 180.0;
    const gp_Pln inclined(gp_Pnt(0, 0, 30), gp_Dir(std::sin(tilt), 0, std::cos(tilt)));
    auto ell = intersectBodyPlane(cyl, inclined);
    ASSERT_TRUE(ell) << ell.error().message;
    const double expected = ellipseLength(r / std::cos(tilt), r);
    EXPECT_NEAR(curveLength(ell.value()), expected, 1e-4 * expected);
    EXPECT_TRUE(curveClosed(ell.value()));
    // Плоскость мимо тела.
    EXPECT_EQ(intersectBodyPlane(cyl, gp_Pln(gp_Pnt(0, 0, 100), gp::DZ())).error().code, ErrorCode::InvalidInput);
}

TEST(IntersectionCurve, FaceWithFace) {
    // Боковая грань цилиндра R = 10 и плоская грань x = 4: две образующие длиной h.
    const TopoDS_Shape cyl = BRepPrimAPI_MakeCylinder(10.0, 20.0).Shape();
    const TopoDS_Face side = findFace(cyl, [](const TopoDS_Face& f) { return BRepAdaptor_Surface(f).GetType() == GeomAbs_Cylinder; });
    const TopoDS_Face plane = planeFace(gp_Pln(gp_Pnt(4, 0, 0), gp::DX()), gp_Pnt(4, 0, 10), 100.0);
    auto r = intersectFaces(side, plane);
    ASSERT_TRUE(r) << r.error().message;
    EXPECT_NEAR(curveLength(r.value()), 2 * 20.0, 1e-6);
    EXPECT_EQ(curveEdges(r.value()).size(), 2u);
}

// ---------------------------------------------------------------- составная кривая

TEST(CompositeCurve, ChainsEdgesInAnyOrderAndRejectsGaps) {
    const TopoDS_Edge a = BRepBuilderAPI_MakeEdge(gp_Pnt(0, 0, 0), gp_Pnt(10, 0, 0));
    const TopoDS_Edge arc = BRepBuilderAPI_MakeEdge(gp_Circ(gp_Ax2(gp_Pnt(10, 5, 0), gp::DZ()), 5.0), -kPi / 2, 0.0);
    const TopoDS_Edge c = BRepBuilderAPI_MakeEdge(gp_Pnt(15, 5, 0), gp_Pnt(15, 12, 3));
    auto r = compositeCurve({c, a, arc}, 1e-6);
    ASSERT_TRUE(r) << r.error().message;
    EXPECT_EQ(curveWires(r.value()).size(), 1u);
    EXPECT_NEAR(curveLength(r.value()), 10.0 + kPi * 5.0 / 2.0 + std::sqrt(49.0 + 9.0), 1e-6);
    // Разрыв 0.5 мм.
    const TopoDS_Edge far = BRepBuilderAPI_MakeEdge(gp_Pnt(15, 5.5, 0), gp_Pnt(15, 12, 3));
    auto bad = compositeCurve({a, arc, far}, 1e-3);
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code, ErrorCode::InvalidInput);
    EXPECT_NE(bad.error().message.find("0.5"), std::string::npos) << bad.error().message;
    // Допуск шире разрыва — цепочка собирается.
    EXPECT_TRUE(compositeCurve({a, arc, far}, 1.0));
    // Ветвление.
    const TopoDS_Edge branch = BRepBuilderAPI_MakeEdge(gp_Pnt(10, 0, 0), gp_Pnt(10, -4, 0));
    const TopoDS_Edge more = BRepBuilderAPI_MakeEdge(gp_Pnt(10, 0, 0), gp_Pnt(12, -4, 0));
    auto fork = compositeCurve({a, branch, more}, 1e-6);
    ASSERT_FALSE(fork);
    EXPECT_NE(fork.error().message.find("branches"), std::string::npos);
}

// ---------------------------------------------------------------- линия разделения

TEST(SplitLine, LineAcrossTopFaceAddsOneFaceAndKeepsVolume) {
    const TopoDS_Shape b = box(40, 20, 10);
    const TopoDS_Face top = planeFaceAt(b, 2, 10.0);
    const TopoDS_Edge line = BRepBuilderAPI_MakeEdge(gp_Pnt(15, 0, 10), gp_Pnt(15, 20, 10));
    auto r = splitFacesByCurve(b, {top}, line);
    ASSERT_TRUE(r) << r.error().message;
    EXPECT_EQ(count(r.value().shape, TopAbs_FACE), 7);
    EXPECT_NEAR(volume(r.value().shape), 40.0 * 20.0 * 10.0, 1e-6);
    // Две части верхней грани с площадями 15*20 и 25*20.
    std::vector<double> areas;
    for (TopExp_Explorer ex(r.value().shape, TopAbs_FACE); ex.More(); ex.Next())
        if (std::abs(faceCentroid(ex.Current()).Z() - 10.0) < 1e-9 &&
            BRepAdaptor_Surface(TopoDS::Face(ex.Current())).GetType() == GeomAbs_Plane)
            areas.push_back(area(ex.Current()));
    std::sort(areas.begin(), areas.end());
    ASSERT_EQ(areas.size(), 2u);
    EXPECT_NEAR(areas[0], 15.0 * 20.0, 1e-6);
    EXPECT_NEAR(areas[1], 25.0 * 20.0, 1e-6);
    ASSERT_TRUE(r.value().history);
    EXPECT_FALSE(r.value().history->Modified(top).IsEmpty());
}

TEST(SplitLine, ClosedCircleInsideFaceMakesAFaceWithAHole) {
    const TopoDS_Shape b = box(40, 40, 10);
    const TopoDS_Face top = planeFaceAt(b, 2, 10.0);
    const TopoDS_Edge circle = BRepBuilderAPI_MakeEdge(gp_Circ(gp_Ax2(gp_Pnt(20, 20, 10), gp::DZ()), 6.0));
    auto r = splitFacesByCurve(b, {top}, circle);
    ASSERT_TRUE(r) << r.error().message;
    EXPECT_EQ(count(r.value().shape, TopAbs_FACE), 7);
    bool disc = false;
    for (TopExp_Explorer ex(r.value().shape, TopAbs_FACE); ex.More(); ex.Next())
        if (std::abs(area(ex.Current()) - kPi * 36.0) < 1e-6) disc = true;
    EXPECT_TRUE(disc);
    EXPECT_NEAR(volume(r.value().shape), 40.0 * 40.0 * 10.0, 1e-6);
}

TEST(SplitLine, DiagnosesCurvesOffTheFace) {
    const TopoDS_Shape b = box(40, 20, 10);
    const TopoDS_Face top = planeFaceAt(b, 2, 10.0);
    // Линия не на грани (выше на 3 мм) и линия, которая обрывается внутри грани.
    auto off = splitFacesByCurve(b, {top}, BRepBuilderAPI_MakeEdge(gp_Pnt(15, 0, 13), gp_Pnt(15, 20, 13)));
    ASSERT_FALSE(off);
    EXPECT_EQ(off.error().code, ErrorCode::InvalidInput);
    auto openCut = splitFacesByCurve(b, {top}, BRepBuilderAPI_MakeEdge(gp_Pnt(15, 5, 10), gp_Pnt(15, 15, 10)));
    ASSERT_FALSE(openCut);
}

// ---------------------------------------------------------------- кривая по уравнению

TEST(EquationCurve, HelixDeviationIsWithinTolerance) {
    const double R = 12.0, p = 5.0;
    auto fn = [&](double t) -> Result<gp_Pnt> { return gp_Pnt(R * std::cos(t), R * std::sin(t), p * t / (2 * kPi)); };
    EquationCurveParams params;
    params.tMin = 0.0;
    params.tMax = 4 * kPi;
    params.samples = 60;
    params.tolerance = 0.005;
    auto r = equationCurve(fn, params);
    ASSERT_TRUE(r) << r.error().message;
    EXPECT_LE(r.value().deviation, params.tolerance);
    // Независимая проверка: расстояние от точек аналитической кривой до построенной.
    TopoDS_Edge edge = r.value().edge;
    double worst = 0;
    for (int i = 0; i <= 400; ++i) {
        const double t = params.tMax * i / 400.0;
        worst = std::max(worst, distanceToCurve(edge, fn(t).value()));
    }
    EXPECT_LE(worst, params.tolerance);
    const double expected = 2 * std::sqrt(std::pow(2 * kPi * R, 2) + p * p);
    EXPECT_NEAR(curveLength(edge), expected, 1e-3 * expected);
}

TEST(EquationCurve, RefinesUntilToleranceAndReportsFailure) {
    auto fn = [](double t) -> Result<gp_Pnt> { return gp_Pnt(t, std::sin(5 * t), 0); };
    EquationCurveParams params;
    params.tMin = 0.0;
    params.tMax = 20.0;
    params.samples = 8;  // слишком грубо: число отрезков удваивается
    params.tolerance = 0.002;
    auto r = equationCurve(fn, params);
    ASSERT_TRUE(r) << r.error().message;
    EXPECT_GT(r.value().samples, 8);
    EXPECT_LE(r.value().deviation, 0.002);
    // Слишком быстро колеблющаяся функция не аппроксимируется 1024 отрезками.
    auto jump = [](double t) -> Result<gp_Pnt> { return gp_Pnt(t, 5.0 * std::sin(1.0e4 * t), 0); };
    params.samples = 16;
    params.tolerance = 1e-4;
    params.tMax = 10.0;
    auto bad = equationCurve(jump, params);
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code, ErrorCode::InvalidInput);
    // Ошибка функции и диапазон.
    auto failing = [](double) -> Result<gp_Pnt> { return Error{ErrorCode::InvalidInput, "division by zero"}; };
    EXPECT_NE(equationCurve(failing, params).error().message.find("division by zero"), std::string::npos);
    params.tMax = params.tMin;
    EXPECT_FALSE(equationCurve(fn, params));
}

TEST(EquationCurve, ClosedCircleIsClosed) {
    auto fn = [](double t) -> Result<gp_Pnt> { return gp_Pnt(7 * std::cos(t), 7 * std::sin(t), 1); };
    EquationCurveParams params;
    params.tMin = 0.0;
    params.tMax = 2 * kPi;
    params.samples = 48;
    params.tolerance = 0.002;
    params.closed = true;
    auto r = equationCurve(fn, params);
    ASSERT_TRUE(r) << r.error().message;
    EXPECT_TRUE(curveClosed(r.value().edge));
    EXPECT_NEAR(curveLength(r.value().edge), 2 * kPi * 7, 2e-3 * 2 * kPi * 7);
}

// ---------------------------------------------------------------- пружина

TEST(Spring, VolumeIsWireAreaTimesHelixLength) {
    SpringParams sp;
    sp.helix = cylinderHelix(10.0, 6.0, 5.0);
    sp.wireDiameter = 2.0;
    auto r = spring({}, sp);
    ASSERT_TRUE(r) << r.error().message;
    ASSERT_TRUE(valid(r.value().shape));
    const double L = 5.0 * std::sqrt(std::pow(2 * kPi * 10.0, 2) + 36.0);
    const double expected = kPi * 1.0 * L;
    EXPECT_NEAR(preciseVolume(r.value().shape), expected, 2e-3 * expected);
    // Конец проволоки — круг: два торца среди граней, одно тело.
    EXPECT_EQ(count(r.value().shape, TopAbs_SOLID), 1);
}

TEST(Spring, ConicalSpringAndOverlapDiagnostics) {
    SpringParams sp;
    sp.helix = cylinderHelix(8.0, 5.0, 4.0);
    sp.helix.taperAngle = 10.0 * kPi / 180.0;
    sp.wireDiameter = 1.5;
    auto r = spring({}, sp);
    ASSERT_TRUE(r) << r.error().message;
    ASSERT_TRUE(valid(r.value().shape));
    const double a = sp.helix.taperAngle, p = 5.0, r0 = 8.0;
    auto f = [&](double th) {
        const double z = p * th / (2 * kPi);
        const double rr = r0 + z * std::tan(a);
        return gp_Pnt(rr * std::cos(th), rr * std::sin(th), z);
    };
    const double L = numericLength(f, 0.0, 2 * kPi * 4.0);
    EXPECT_NEAR(preciseVolume(r.value().shape), kPi * 0.75 * 0.75 * L, 3e-3 * kPi * 0.5625 * L);
    // Витки касаются: шаг меньше диаметра проволоки.
    sp.helix = cylinderHelix(8.0, 1.0, 4.0);
    sp.wireDiameter = 2.0;
    auto bad = spring({}, sp);
    ASSERT_FALSE(bad);
    EXPECT_NE(bad.error().message.find("overlap"), std::string::npos);
    sp.helix = cylinderHelix(0.5, 5.0, 4.0);
    EXPECT_FALSE(spring({}, sp));
    sp.helix.definition = HelixDefinition::Spiral;
    EXPECT_FALSE(spring({}, sp));
}

TEST(Spring, AddsToAnExistingBodyAsANewBody) {
    SpringParams sp;
    sp.helix = cylinderHelix(10.0, 6.0, 3.0);
    sp.helix.frame = gp_Ax3(gp_Pnt(50, 0, 0), gp::DZ(), gp::DX());
    sp.wireDiameter = 2.0;
    sp.mode = FeatureMode::NewBody;
    auto r = spring(box(20, 20, 20), sp);
    ASSERT_TRUE(r) << r.error().message;
    EXPECT_EQ(count(r.value().shape, TopAbs_SOLID), 2);
}

TEST(ScrewSweep, AxialSectionVolumeFollowsPappusForScrews) {
    // Прямоугольник 2 x 1 (r in [9, 11], z in [-0.5, 0.5]) движется по винтовой линии шага 4: объём
    // тела 2 pi n A r_c (винтовое движение: объём = площадь сечения * длина окружности центра тяжести * n).
    HelixParams hp = cylinderHelix(10.0, 4.0, 6.0);
    auto helix = helixEdge(hp);
    ASSERT_TRUE(helix);
    BRepBuilderAPI_MakePolygon poly(gp_Pnt(9, 0, -0.5), gp_Pnt(11, 0, -0.5), gp_Pnt(11, 0, 0.5), gp_Pnt(9, 0, 0.5), true);
    auto r = screwSweep(helix.value(), poly.Wire(), gp::DZ(), {});
    ASSERT_TRUE(r) << r.error().message;
    const double expected = 2 * kPi * 6.0 * (2.0 * 1.0) * 10.0;
    EXPECT_NEAR(preciseVolume(r.value().solid), expected, 2e-3 * expected);
}

// ---------------------------------------------------------------- профиль и моделированная резьба

TEST(MetricProfile, MatchesGost9150AndTheThreadTable) {
    auto p = metricProfile(10.0, 1.5);
    ASSERT_TRUE(p);
    EXPECT_NEAR(p.value().H, 0.866025404 * 1.5, 1e-9);
    EXPECT_NEAR(p.value().H1, 0.541265877 * 1.5, 1e-8);
    EXPECT_NEAR(p.value().crestFlat, 1.5 / 8.0, 1e-12);
    EXPECT_NEAR(p.value().rootFlat, 1.5 / 4.0, 1e-12);
    // D1 из таблицы ISO 261 этапа A4 (M10: 8.376).
    auto row = threadSize(ThreadFamily::Metric, "10");
    ASSERT_TRUE(row) << row.error().message;
    EXPECT_NEAR(p.value().minor, row.value().minor, 1e-3);
    EXPECT_EQ(metricProfile(10.0, 0.0).error().code, ErrorCode::InvalidInput);
    EXPECT_EQ(metricProfile(2.0, 5.0).error().code, ErrorCode::InvalidInput);
}

TEST(MetricProfile, GrooveAreaMatchesTrapezoidOfGost) {
    // Наружная M10x1.5: ширина канавки на d — 7P/8, у основания — P/4, высота H1.
    auto p = metricProfile(10.0, 1.5);
    ASSERT_TRUE(p);
    const GroovePolygon ext = threadGroove(p.value(), false, 0.0);
    const double H = 0.866025403784 * 1.5;
    const double areaExt = 0.5 * (7.0 * 1.5 / 8.0 + 1.5 / 4.0) * (5.0 / 8.0 * H);
    EXPECT_NEAR(ext.area, areaExt, 1e-9);
    // Радиус центра тяжести трапеции.
    EXPECT_GT(ext.centroidRadius, p.value().minor / 2);
    EXPECT_LT(ext.centroidRadius, 5.0);
    // Внутренняя: ширина у основания (D) P/8, на D1 — 3P/4: та же площадь канавки.
    const GroovePolygon in = threadGroove(p.value(), true, 0.0);
    EXPECT_NEAR(in.area, 0.5 * (1.5 / 8.0 + 3.0 * 1.5 / 4.0) * (5.0 / 8.0 * H), 1e-9);
    // Сумма канавки наружной и зуба на радиусе d: P = ширина впадины + P/8 вершины.
    EXPECT_NEAR(7.0 * 1.5 / 8.0 + 1.5 / 8.0, 1.5, 1e-12);
}

namespace {

// Стержень диаметром d и длиной L вдоль Z от z = 0.
TopoDS_Shape rod(double d, double L) { return BRepPrimAPI_MakeCylinder(d / 2, L).Shape(); }

TopoDS_Face lateralFace(const TopoDS_Shape& s) {
    return findFace(s, [](const TopoDS_Face& f) { return BRepAdaptor_Surface(f).GetType() == GeomAbs_Cylinder; });
}

// Площадь осевого сечения тела плоскостью y = 0 (полное сечение, обе стороны).
double axialSectionArea(const TopoDS_Shape& solid, double halfWidth) {
    const gp_Pln pl(gp_Pnt(0, 0, 0), gp::DY());
    BRepBuilderAPI_MakeFace mf(pl, -4 * halfWidth, 4 * halfWidth, -4 * halfWidth, 4 * halfWidth);
    BRepAlgoAPI_Common common(mf.Face(), solid);
    common.Build();
    return area(common.Shape());
}

}  // namespace

TEST(ModeledThread, ExternalGrooveVolumeAndSectionAreaMatchTheProfile) {
    const double d = 10.0, P = 1.5, L = 12.0;  // 8 витков
    const TopoDS_Shape body = rod(d, L);
    ModeledThreadParams tp;
    tp.nominal = d;
    tp.pitch = P;
    tp.length = L;
    tp.runOut = true;  // канавка выходит за торцы: объём точно (L/P) * 2 pi A r_c
    auto r = modeledThread(body, lateralFace(body), tp);
    ASSERT_TRUE(r) << r.error().message;
    ASSERT_TRUE(valid(r.value().shape));
    // Эталон: профиль ГОСТ 9150 (числа из справочника, независимо от кода): H = 0.866025 P.
    const double H = 0.866025404 * P, H1 = 5.0 / 8.0 * H;
    const double wBase = P / 4.0, wMouth = 7.0 * P / 8.0;
    const double A = 0.5 * (wBase + wMouth) * H1;
    const double rBase = d / 2 - H1;
    const double rc = rBase + H1 * (wBase + 2 * wMouth) / (3 * (wBase + wMouth));
    const double expectedVolume = kPi * (d / 2) * (d / 2) * L - (L / P) * 2 * kPi * A * rc;
    EXPECT_NEAR(preciseVolume(r.value().shape), expectedVolume, 1.5e-3 * expectedVolume);
    // Площадь осевого сечения: L * (d - 2 A / P) (стержень без среза вершин за пределами d).
    const double expectedSection = L * (d - 2.0 * A / P);
    EXPECT_NEAR(axialSectionArea(r.value().shape, 10.0), expectedSection, 3e-3 * expectedSection);
    // Грани канавки получили роли.
    bool flank = false;
    for (const auto& [shape, role] : r.value().roles) flank = flank || role == "FlankA";
    EXPECT_TRUE(flank);
}

TEST(ModeledThread, InternalThreadInAHole) {
    const double D = 10.0, P = 1.5, L = 15.0;
    auto prof = metricProfile(D, P);
    ASSERT_TRUE(prof);
    // Блок 30 x 30 x L с отверстием диаметра D1 вдоль Z.
    TopoDS_Shape block = BRepPrimAPI_MakeBox(gp_Pnt(-15, -15, 0), 30, 30, L).Shape();
    TopoDS_Shape hole = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, -1), gp::DZ()), prof.value().minor / 2, L + 2).Shape();
    BRepAlgoAPI_Cut cut(block, hole);
    cut.Build();
    const TopoDS_Shape body = cut.Shape();
    const TopoDS_Face wall = lateralFace(body);
    ModeledThreadParams tp;
    tp.nominal = D;
    tp.pitch = P;
    tp.length = L;  // 10 витков
    tp.runOut = true;
    auto r = modeledThread(body, wall, tp);
    ASSERT_TRUE(r) << r.error().message;
    ASSERT_TRUE(valid(r.value().shape));
    const double H = 0.866025404 * P, H1 = 5.0 / 8.0 * H;
    const double wIn = 3.0 * P / 4.0, wOut = P / 8.0;  // у D1 и у D
    const double A = 0.5 * (wIn + wOut) * H1;
    const double rIn = prof.value().minor / 2;
    const double rc = rIn + H1 * (wIn + 2 * wOut) / (3 * (wIn + wOut));
    const double expected = (30.0 * 30.0 - kPi * rIn * rIn) * L - (L / P) * 2 * kPi * A * rc;
    EXPECT_NEAR(preciseVolume(r.value().shape), expected, 1.5e-3 * expected);
    // Наружная резьба на отверстии отвергается.
    tp.internal = false;
    EXPECT_EQ(modeledThread(body, wall, tp).error().code, ErrorCode::InvalidInput);
}

TEST(ModeledThread, HandChangesTheHelixNotTheVolume) {
    const double d = 8.0, P = 1.25, L = 10.0;
    const TopoDS_Shape body = rod(d, L);
    ModeledThreadParams tp;
    tp.nominal = d;
    tp.pitch = P;
    tp.length = L;
    tp.runOut = true;
    auto right = modeledThread(body, lateralFace(body), tp);
    tp.hand = ThreadHand::Left;
    auto left = modeledThread(body, lateralFace(body), tp);
    ASSERT_TRUE(right && left);
    EXPECT_NEAR(preciseVolume(right.value().shape), preciseVolume(left.value().shape), 1e-3 * preciseVolume(right.value().shape));
    // Зеркало правой резьбы относительно плоскости XZ даёт левую: симметричная разность мала, а
    // правая и левая различаются.
    gp_Trsf mirror;
    mirror.SetMirror(gp_Ax2(gp::Origin(), gp::DY()));
    const TopoDS_Shape mirrored = BRepBuilderAPI_Transform(right.value().shape, mirror, true).Shape();
    BRepAlgoAPI_Cut diffLeft(mirrored, left.value().shape), diffRight(right.value().shape, left.value().shape);
    diffLeft.Build();
    diffRight.Build();
    EXPECT_LT(volume(diffLeft.Shape()), 0.02 * volume(right.value().shape));
    EXPECT_GT(volume(diffRight.Shape()), 5.0 * volume(diffLeft.Shape()));
}

TEST(ModeledThread, PartialThreadAndErrors) {
    const double d = 10.0, P = 1.5, L = 20.0;
    const TopoDS_Shape body = rod(d, L);
    ModeledThreadParams tp;
    tp.nominal = d;
    tp.pitch = P;
    tp.length = 6.0;  // 4 витка, абсолютно внутри: канавка с плоскими торцами
    tp.offset = 3.0;
    auto r = modeledThread(body, lateralFace(body), tp);
    ASSERT_TRUE(r) << r.error().message;
    const double H = 0.866025404 * P, H1 = 5.0 / 8.0 * H;
    const double A = 0.5 * (P / 4.0 + 7.0 * P / 8.0) * H1;
    const double rc = d / 2 - H1 + H1 * (P / 4.0 + 2 * 7.0 * P / 8.0) / (3 * (P / 4.0 + 7.0 * P / 8.0));
    const double expected = kPi * 25.0 * L - 4.0 * 2 * kPi * A * rc;
    EXPECT_NEAR(preciseVolume(r.value().shape), expected, 2e-3 * expected);
    // Входной торец с другой стороны даёт то же количество материала.
    tp.fromMaxEnd = true;
    auto back = modeledThread(body, lateralFace(body), tp);
    ASSERT_TRUE(back) << back.error().message;
    EXPECT_NEAR(preciseVolume(back.value().shape), preciseVolume(r.value().shape), 1e-3 * expected);
    // Ошибки.
    tp.fromMaxEnd = false;
    tp.length = 30.0;
    auto tooLong = modeledThread(body, lateralFace(body), tp);
    ASSERT_FALSE(tooLong);
    EXPECT_NE(tooLong.error().message.find("longer than the face"), std::string::npos);
    tp.length = 6.0;
    tp.nominal = 12.0;  // диаметр стержня не совпадает с резьбой
    EXPECT_EQ(modeledThread(body, lateralFace(body), tp).error().code, ErrorCode::InvalidInput);
    tp.nominal = d;
    EXPECT_EQ(modeledThread(body, planeFaceAt(body, 2, L), tp).error().code, ErrorCode::InvalidInput);
}
