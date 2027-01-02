// Скругления, фаски и оболочка уровня 2 (docs/modeling/FEATURES.md, «Скругление уровня 2»):
// объёмы и площади против независимых эталонов — интегралов площади сечения, формул площади
// сегмента коники, численного интегрирования кривых сечения по формуле Грина, разности
// объёмов коробок.

#include "features_test_util.hpp"

#include <bendcore/modeling/dress_up.hpp>

#include <BRepAdaptor_Curve.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepLProp_SLProps.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepTools.hxx>
#include <GeomAPI_ProjectPointOnSurf.hxx>
#include <gtest/gtest.h>

#include <array>

using namespace ft;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double a = 40, b = 30, c = 20;

TopoDS_Edge verticalEdge(const TopoDS_Shape& s, double x, double y) {
    return edgeThrough(s, gp_Pnt(x, y, 0), gp_Pnt(x, y, c));
}

TopoDS_Shape boxAt(double x0, double y0, double z0, double x1, double y1, double z1) {
    return BRepPrimAPI_MakeBox(gp_Pnt(x0, y0, z0), gp_Pnt(x1, y1, z1)).Shape();
}

TopoDS_Shape fuse(const TopoDS_Shape& x, const TopoDS_Shape& y) { return BRepAlgoAPI_Fuse(x, y).Shape(); }
TopoDS_Shape cutOf(const TopoDS_Shape& x, const TopoDS_Shape& y) { return BRepAlgoAPI_Cut(x, y).Shape(); }
double commonVolume(const TopoDS_Shape& x, const TopoDS_Shape& y) { return volume(BRepAlgoAPI_Common(x, y).Shape()); }

// Точные объём и площадь (адаптивное интегрирование BRepGProp с относительной точностью 1e-10):
// кривые сечения коники и G2 — рациональные и полиномиальные сплайны высокой степени.
double preciseVolume(const TopoDS_Shape& s) {
    GProp_GProps p;
    BRepGProp::VolumeProperties(s, p, 1e-10);
    return p.Mass();
}
double preciseArea(const TopoDS_Shape& s) {
    GProp_GProps p;
    BRepGProp::SurfaceProperties(s, p, 1e-10);
    return p.Mass();
}

// Доля площади сегмента между хордой и кривой в контрольном треугольнике рациональной
// квадратичной кривой с весом w средней вершины (аффинный инвариант; вычисляется по дуге
// окружности с cos α = w, параболе w = 1 и гиперболе cosh β = w).
double segmentFraction(double w) {
    if (std::abs(w - 1) < 1e-12) return 2.0 / 3.0;
    if (w < 1) {
        const double al = std::acos(w);
        return (al - std::sin(al) * std::cos(al)) * std::cos(al) / std::pow(std::sin(al), 3);
    }
    const double be = std::acosh(w);
    return (std::sinh(be) * std::cosh(be) - be) * std::cosh(be) / std::pow(std::sinh(be), 3);
}

// Площадь сечения конического скругления прямого угла: треугольник d²/2 без сегмента.
double conicSectionArea(double d, double rho) { return d * d / 2 * (1 - segmentFraction(rho / (1 - rho))); }

// Область между осями и кривой B(t) от (d, 0) до (0, d) (угол в начале координат): площадь и
// момент ∫∫u dA — по формуле Грина численно (Симпсон, точки кривой по её явной формуле).
struct Region {
    double area = 0, momentU = 0;
};
template <class Curve>
Region greenRegion(const Curve& B) {
    const int n = 20000;
    Region r;
    auto integrand = [&](double t, double& da, double& dm) {
        const double h = 1e-6;
        const auto p = B(t);
        const auto p1 = B(std::min(1.0, t + h)), p0 = B(std::max(0.0, t - h));
        const double dt = std::min(1.0, t + h) - std::max(0.0, t - h);
        const double du = (p1[0] - p0[0]) / dt, dv = (p1[1] - p0[1]) / dt;
        da = 0.5 * (p[0] * dv - p[1] * du);
        dm = 0.5 * p[0] * p[0] * dv;
    };
    for (int i = 0; i <= n; ++i) {
        const double t = double(i) / n, wgt = (i == 0 || i == n) ? 1 : (i % 2 ? 4 : 2);
        double da, dm;
        integrand(t, da, dm);
        r.area += wgt * da;
        r.momentU += wgt * dm;
    }
    r.area *= 1.0 / (3 * n);
    r.momentU *= 1.0 / (3 * n);
    return r;
}

std::array<double, 2> conicPoint(double d, double w, double t) {
    const double b0 = (1 - t) * (1 - t), b1 = 2 * t * (1 - t) * w, b2 = t * t;
    const double s = b0 + b1 + b2;
    return {(b0 * d) / s, (b2 * d) / s};
}

std::array<double, 2> g2Point(double d, double t) {
    // Безье 4-й степени: (d,0), (d/2,0), (0,0), (0,d/2), (0,d).
    const double B[5] = {std::pow(1 - t, 4), 4 * t * std::pow(1 - t, 3), 6 * t * t * (1 - t) * (1 - t),
                         4 * t * t * t * (1 - t), std::pow(t, 4)};
    const double px[5] = {d, d / 2, 0, 0, 0}, py[5] = {0, 0, 0, d / 2, d};
    double x = 0, y = 0;
    for (int i = 0; i < 5; ++i) {
        x += B[i] * px[i];
        y += B[i] * py[i];
    }
    return {x, y};
}

double simpson(const std::function<double(double)>& f, double lo, double hi, int n = 2000) {
    double s = f(lo) + f(hi);
    for (int i = 1; i < n; ++i) s += (i % 2 ? 4 : 2) * f(lo + (hi - lo) * i / n);
    return s * (hi - lo) / (3 * n);
}

TopoDS_Face faceOfType(const TopoDS_Shape& s, GeomAbs_SurfaceType type) {
    return findFace(s, [&](const TopoDS_Face& f) { return BRepAdaptor_Surface(f).GetType() == type; });
}

}  // namespace

// ---------------------------------------------------------------- переменный радиус

TEST(VariableFillet, LinearLawVolumeMatchesSectionIntegral) {
    const TopoDS_Shape bx = box(a, b, c);
    const TopoDS_Edge e = verticalEdge(bx, a, b);
    FilletParams p;
    p.variable = {{0.0, 2.0}, {1.0, 6.0}};
    p.law = RadiusLaw::Linear;
    auto f = filletEdges(bx, {e}, p);
    ASSERT_TRUE(f.ok()) << f.error().message;
    EXPECT_TRUE(valid(f.value().shape));
    // ∫(1 − π/4)·r(z)² dz, r(z) = 2 + 4·z/c — первая вершина ребра коробки при z = 0.
    auto r = [](double z) { return 2.0 + 4.0 * z / c; };
    const double k = 1 - kPi / 4;
    const double removed = k * c * (4.0 + 12.0 + 36.0) / 3;
    EXPECT_NEAR(volume(f.value().shape), a * b * c - removed, 2e-3 * removed);
    // Направление закона: нижняя половина ребра (z < c/2) снимает меньше.
    const double lowerRemoved = k * simpson([&](double z) { return r(z) * r(z); }, 0, c / 2);
    const double lower = commonVolume(f.value().shape, boxAt(0, 0, 0, a, b, c / 2));
    EXPECT_NEAR(a * b * c / 2 - lower, lowerRemoved, 3e-3 * lowerRemoved);

    // Обратный закон: та же масса, но большая часть снята внизу.
    p.reverseLaw = true;
    auto g = filletEdges(bx, {e}, p);
    ASSERT_TRUE(g.ok()) << g.error().message;
    EXPECT_NEAR(volume(g.value().shape), a * b * c - removed, 2e-3 * removed);
    const double lowerRev = commonVolume(g.value().shape, boxAt(0, 0, 0, a, b, c / 2));
    const double lowerRevRemoved = k * simpson([&](double z) { return r(c - z) * r(c - z); }, 0, c / 2);
    EXPECT_NEAR(a * b * c / 2 - lowerRev, lowerRevRemoved, 3e-3 * lowerRevRemoved);
}

TEST(VariableFillet, ThreePointLinearAndSmoothLaws) {
    const TopoDS_Shape bx = box(a, b, c);
    const TopoDS_Edge e = verticalEdge(bx, a, b);
    const double k = 1 - kPi / 4;
    FilletParams p;
    p.variable = {{0.0, 2.0}, {0.5, 6.0}, {1.0, 3.0}};
    auto lin = filletEdges(bx, {e}, p);
    ASSERT_TRUE(lin.ok()) << lin.error().message;
    auto rl = [](double t) { return t < 0.5 ? 2.0 + 8.0 * t : 6.0 - 6.0 * (t - 0.5); };
    const double removedLin = k * c * simpson([&](double t) { return rl(t) * rl(t); }, 0, 1);
    EXPECT_NEAR(a * b * c - volume(lin.value().shape), removedLin, 4e-3 * removedLin);

    // Гладкий закон по двум точкам: r(t) = r1 + (r2 − r1)(3t² − 2t³) (сплайн с r' = 0 на концах).
    FilletParams s;
    s.variable = {{0.0, 2.0}, {1.0, 6.0}};
    s.law = RadiusLaw::Smooth;
    auto sm = filletEdges(bx, {e}, s);
    ASSERT_TRUE(sm.ok()) << sm.error().message;
    auto rs = [](double t) { return 2.0 + 4.0 * (3 * t * t - 2 * t * t * t); };
    const double removedSm = k * c * simpson([&](double t) { return rs(t) * rs(t); }, 0, 1);
    EXPECT_NEAR(a * b * c - volume(sm.value().shape), removedSm, 2e-3 * removedSm);
}

TEST(VariableFillet, InvalidLawsAreRejected) {
    const TopoDS_Shape bx = box(a, b, c);
    const TopoDS_Edge e = verticalEdge(bx, a, b);
    FilletParams p;
    p.variable = {{0.0, 2.0}};
    EXPECT_EQ(filletEdges(bx, {e}, p).error().code, ErrorCode::InvalidInput);
    p.variable = {{0.0, 2.0}, {0.5, 3.0}};
    EXPECT_EQ(filletEdges(bx, {e}, p).error().code, ErrorCode::InvalidInput);
    p.variable = {{0.0, 2.0}, {1.0, -1.0}};
    EXPECT_EQ(filletEdges(bx, {e}, p).error().code, ErrorCode::InvalidInput);
    p.variable = {{0.0, 2.0}, {1.0, 3.0}};
    p.profile = FilletProfile::Conic;
    EXPECT_EQ(filletEdges(bx, {e}, p).error().code, ErrorCode::Unsupported);
}

// ---------------------------------------------------------------- коника и G2

TEST(ConicFillet, SectionAreaMatchesConicSegmentFormula) {
    const TopoDS_Shape bx = box(a, b, c);
    const TopoDS_Edge e = verticalEdge(bx, a, b);
    const double r = 5;
    for (double rho : {0.3, 0.5, 0.7, std::sqrt(2.0) - 1}) {
        FilletParams p;
        p.radius = r;
        p.profile = FilletProfile::Conic;
        p.rho = rho;
        auto f = filletEdges(bx, {e}, p);
        ASSERT_TRUE(f.ok()) << "rho " << rho << ": " << f.error().message;
        EXPECT_TRUE(valid(f.value().shape)) << rho;
        const double section = conicSectionArea(r, rho);  // для 90° точки касания на расстоянии r
        EXPECT_NEAR(a * b - preciseArea(planeFaceAt(f.value().shape, 2, 0, 0.5)), section, 1e-6) << rho;
        // Объём — численное интегрирование BRepGProp по сплайновой поверхности: точность 1e-4.
        EXPECT_NEAR(a * b * c - volume(f.value().shape), section * c, 1e-4 * section * c) << rho;
        // Новая грань — Generated(ребро).
        EXPECT_GE(f.value().history->Generated(e).Size(), 1) << rho;
    }
    // rho = √2 − 1 при 90° — дуга окружности: тот же объём, что у кругового скругления.
    EXPECT_NEAR(conicSectionArea(r, std::sqrt(2.0) - 1), (1 - kPi / 4) * r * r, 1e-9);
}

TEST(ConicFillet, CurvatureContinuousSectionArea) {
    const TopoDS_Shape bx = box(a, b, c);
    const TopoDS_Edge e = verticalEdge(bx, a, b);
    const double r = 5;
    FilletParams p;
    p.radius = r;
    p.profile = FilletProfile::CurvatureContinuous;
    auto f = filletEdges(bx, {e}, p);
    ASSERT_TRUE(f.ok()) << f.error().message;
    EXPECT_TRUE(valid(f.value().shape));
    const Region reg = greenRegion([&](double t) { return g2Point(r, t); });
    const double section = reg.area;  // область между гранями (осями) и кривой
    EXPECT_NEAR(a * b * c - preciseVolume(f.value().shape), section * c, 1e-4);
    // Кривизна на краю скругления (точка касания с плоской гранью) равна нулю.
    const auto& gen = f.value().history->Generated(e);
    ASSERT_GE(gen.Size(), 1);
    const TopoDS_Face ff = TopoDS::Face(gen.First());
    Handle(Geom_Surface) surf = BRep_Tool::Surface(ff);
    GeomAPI_ProjectPointOnSurf proj(gp_Pnt(a - r, b, c / 2), surf);
    double u, v;
    proj.LowerDistanceParameters(u, v);
    BRepAdaptor_Surface as(ff);
    BRepLProp_SLProps props(as, u, v, 2, 1e-9);
    ASSERT_TRUE(props.IsCurvatureDefined());
    EXPECT_LT(std::max(std::abs(props.MaxCurvature()), std::abs(props.MinCurvature())), 1e-6);
}

TEST(ConicFillet, CircularEdgeVolumeByPappus) {
    const double R = 20, H = 30, r = 4, rho = 0.5;
    const TopoDS_Shape cyl = BRepPrimAPI_MakeCylinder(R, H).Shape();
    TopoDS_Edge top;
    for (TopExp_Explorer ex(cyl, TopAbs_EDGE); ex.More(); ex.Next()) {
        BRepAdaptor_Curve cv(TopoDS::Edge(ex.Current()));
        if (cv.GetType() == GeomAbs_Circle && std::abs(cv.Value(cv.FirstParameter()).Z() - H) < 1e-9)
            top = TopoDS::Edge(ex.Current());
    }
    ASSERT_FALSE(top.IsNull());
    FilletParams p;
    p.radius = r;
    p.profile = FilletProfile::Conic;
    p.rho = rho;
    auto f = filletEdges(cyl, {top}, p);
    ASSERT_TRUE(f.ok()) << f.error().message;
    EXPECT_TRUE(valid(f.value().shape));
    // Сечение в меридиане: u — от угла внутрь по радиусу, v — вниз; объём = 2π·(R − ū)·A.
    const Region reg = greenRegion([&](double t) { return conicPoint(r, rho / (1 - rho), t); });
    const double A = reg.area;
    EXPECT_NEAR(A, conicSectionArea(r, rho), 1e-6);  // два независимых способа
    const double ubar = reg.momentU / A;
    const double removed = 2 * kPi * (R - ubar) * A;
    EXPECT_NEAR(kPi * R * R * H - preciseVolume(f.value().shape), removed, 1e-4 * removed);
}

TEST(ConicFillet, ConcaveEdgeAddsMaterial) {
    // Ступенька: вогнутое ребро на линии x = 20, z = 10.
    const TopoDS_Shape step = fuse(boxAt(0, 0, 0, 40, 30, 10), boxAt(0, 0, 10, 20, 30, 25));
    const TopoDS_Edge e = edgeThrough(step, gp_Pnt(20, 0, 10), gp_Pnt(20, 30, 10));
    ASSERT_FALSE(e.IsNull());
    const double v0 = volume(step), r = 4, rho = 0.6;
    FilletParams p;
    p.radius = r;
    p.profile = FilletProfile::Conic;
    p.rho = rho;
    auto f = filletEdges(step, {e}, p);
    ASSERT_TRUE(f.ok()) << f.error().message;
    EXPECT_TRUE(valid(f.value().shape));
    EXPECT_NEAR(preciseVolume(f.value().shape) - v0, conicSectionArea(r, rho) * 30, 1e-5);
}

TEST(ConicFillet, UnsupportedFacesAreDiagnosed) {
    // Ребро между сферой и плоскостью — сечение не прямое.
    TopoDS_Shape s = cutOf(box(20, 20, 20), BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(10, 10, -1), gp_Dir(1, 1, 3)), 4, 40).Shape());
    TopoDS_Edge curved;
    for (TopExp_Explorer ex(s, TopAbs_EDGE); ex.More(); ex.Next()) {
        BRepAdaptor_Curve cv(TopoDS::Edge(ex.Current()));
        if (cv.GetType() != GeomAbs_Line && cv.GetType() != GeomAbs_Circle) curved = TopoDS::Edge(ex.Current());
    }
    ASSERT_FALSE(curved.IsNull());
    FilletParams p;
    p.radius = 1;
    p.profile = FilletProfile::Conic;
    auto f = filletEdges(s, {curved}, p);
    ASSERT_FALSE(f.ok());
    EXPECT_EQ(f.error().code, ErrorCode::Unsupported);
    p.rho = 1.0;
    EXPECT_EQ(filletEdges(s, {curved}, p).error().code, ErrorCode::InvalidInput);
}

// ---------------------------------------------------------------- «грань — грань»

TEST(FaceFillet, AdjacentSetsFilletTheSharedEdge) {
    const TopoDS_Shape bx = box(a, b, c);
    const double r = 4;
    auto f = faceFillet(bx, {planeFaceAt(bx, 0, a)}, {planeFaceAt(bx, 1, b)}, r, BallSide::Inside);
    ASSERT_TRUE(f.ok()) << f.error().message;
    EXPECT_NEAR(volume(f.value().shape), a * b * c - (1 - kPi / 4) * r * r * c, 1e-5);
}

TEST(FaceFillet, NonAdjacentFacesAcrossAGroove) {
    // Пол z = 10 (x ≥ 12) и стена x = 10, между ними паз 2×2 вдоль y.
    TopoDS_Shape body = fuse(boxAt(0, 0, 0, 40, 30, 10), boxAt(0, 0, 10, 10, 30, 30));
    body = cutOf(body, boxAt(10, -1, 8, 12, 31, 10.5));
    const TopoDS_Face floor = planeFaceAt(body, 2, 10, 1e-6);
    const TopoDS_Face wall = findFace(body, [](const TopoDS_Face& f) {
        BRepAdaptor_Surface s(f);
        return s.GetType() == GeomAbs_Plane && s.Plane().Axis().Direction().IsParallel(gp::DX(), 1e-9) &&
               std::abs(faceCentroid(f).X() - 10) < 1e-9 && faceCentroid(f).Z() > 15;
    });
    ASSERT_FALSE(floor.IsNull());
    ASSERT_FALSE(wall.IsNull());
    const double v0 = volume(body), r = 5;
    auto f = faceFillet(body, {floor}, {wall}, r, BallSide::Outside);
    ASSERT_TRUE(f.ok()) << f.error().message;
    EXPECT_TRUE(valid(f.value().shape));
    // Добавлено (1 − π/4)·r² на длине 30; паз под скруглением остаётся.
    EXPECT_NEAR(volume(f.value().shape) - v0, (1 - kPi / 4) * r * r * 30, 1e-4);
    const TopoDS_Face cylFace = faceOfType(f.value().shape, GeomAbs_Cylinder);
    ASSERT_FALSE(cylFace.IsNull());
    EXPECT_NEAR(BRepAdaptor_Surface(cylFace).Cylinder().Radius(), r, 1e-9);
    EXPECT_GE(f.value().history->Generated(floor).Size(), 1);

    // Радиус больше, чем ширина пола от паза: шар касается пола вне грани.
    auto big = faceFillet(body, {floor}, {wall}, 35, BallSide::Outside);
    ASSERT_FALSE(big.ok());
    EXPECT_EQ(big.error().code, ErrorCode::OperationFailed);
}

TEST(FaceFillet, InsideBallReplacesAChamfer) {
    const TopoDS_Shape bx = box(a, b, c);
    const TopoDS_Edge e = verticalEdge(bx, a, b);
    ChamferParams cp;
    cp.distance = 2;  // линия фаски целиком вне шара r = 5 (расстояние от центра 8/√2 > 5)
    auto ch = chamfer(bx, {e}, cp);
    ASSERT_TRUE(ch.ok());
    const TopoDS_Shape s = ch.value().shape;
    const double r = 5;
    auto f = faceFillet(s, {planeFaceAt(s, 0, a)}, {planeFaceAt(s, 1, b)}, r, BallSide::Inside);
    ASSERT_TRUE(f.ok()) << f.error().message;
    EXPECT_TRUE(valid(f.value().shape));
    EXPECT_NEAR(volume(f.value().shape), a * b * c - (1 - kPi / 4) * r * r * c, 1e-4);
    EXPECT_EQ(count(f.value().shape, TopAbs_FACE), 7);

    auto parallel = faceFillet(s, {planeFaceAt(s, 0, 0)}, {planeFaceAt(s, 0, a)}, r, BallSide::Inside);
    ASSERT_FALSE(parallel.ok());
    EXPECT_EQ(parallel.error().code, ErrorCode::Unsupported);
}

// ---------------------------------------------------------------- полное скругление

TEST(FullRound, RibTopBecomesHalfCylinder) {
    const double w = 6, L = 30;
    const TopoDS_Shape body = fuse(boxAt(0, 0, 0, 40, L, 5), boxAt(17, 0, 5, 23, L, 15));
    const TopoDS_Face s1 = planeFaceAt(body, 0, 17), s2 = planeFaceAt(body, 0, 23), top = planeFaceAt(body, 2, 15);
    ASSERT_FALSE(s1.IsNull());
    ASSERT_FALSE(s2.IsNull());
    ASSERT_FALSE(top.IsNull());
    const double v0 = volume(body);
    auto f = fullRoundFillet(body, s1, top, s2);
    ASSERT_TRUE(f.ok()) << f.error().message;
    EXPECT_TRUE(valid(f.value().shape));
    const double rho = w / 2;
    EXPECT_NEAR(v0 - volume(f.value().shape), (w * rho - kPi * rho * rho / 2) * L, 1e-5);
    // Радиус скругления — половина ширины средней грани; средняя грань исчезла.
    const TopoDS_Face cyl = faceOfType(f.value().shape, GeomAbs_Cylinder);
    ASSERT_FALSE(cyl.IsNull());
    EXPECT_NEAR(BRepAdaptor_Surface(cyl).Cylinder().Radius(), w / 2, 1e-9);
    EXPECT_TRUE(f.value().history->IsRemoved(top));
    EXPECT_GE(f.value().history->Generated(top).Size(), 1);
}

TEST(FullRound, SlotBottomIsFilled) {
    const double w = 6, L = 30;
    const TopoDS_Shape body = cutOf(boxAt(0, 0, 0, 40, L, 15), boxAt(17, -1, 5, 23, L + 1, 16));
    const TopoDS_Face s1 = planeFaceAt(body, 0, 17), s2 = planeFaceAt(body, 0, 23), floor = planeFaceAt(body, 2, 5);
    ASSERT_FALSE(floor.IsNull());
    const double v0 = volume(body);
    auto f = fullRoundFillet(body, s1, floor, s2);
    ASSERT_TRUE(f.ok()) << f.error().message;
    EXPECT_TRUE(valid(f.value().shape));
    const double rho = w / 2;
    EXPECT_NEAR(volume(f.value().shape) - v0, (w * rho - kPi * rho * rho / 2) * L, 1e-5);
}

// Ребро жёсткости с уклоном боковых граней: сечение — трапеция, шар касается верха и обеих боковых
// граней (вписанная в верх трапеции окружность), радиус постоянный. Эталон — площадь области над
// хордой касания без круглого сегмента, выведенная в плоскости сечения (ρ = (wt/2)·cosθ/(1 − sinθ)).
TEST(FullRound, DraftedRibIsACylinderOfTheInscribedCircle) {
    const double wt = 6, theta = 10 * kPi / 180, L = 30, zb = 5, zt = 15, cx = 20;
    const double hb = wt / 2 + (zt - zb) * std::tan(theta);
    BRepBuilderAPI_MakePolygon poly;
    for (const auto& pt : {gp_Pnt(cx - hb, 0, zb), gp_Pnt(cx + hb, 0, zb), gp_Pnt(cx + wt / 2, 0, zt), gp_Pnt(cx - wt / 2, 0, zt)}) poly.Add(pt);
    poly.Close();
    const TopoDS_Shape rib = BRepPrimAPI_MakePrism(BRepBuilderAPI_MakeFace(poly.Wire()).Face(), gp_Vec(0, L, 0)).Shape();
    const TopoDS_Shape body = fuse(boxAt(0, 0, 0, 40, L, zb), rib);
    const TopoDS_Face top = planeFaceAt(body, 2, zt);
    auto slanted = [&](double sign) {
        return findFace(body, [&](const TopoDS_Face& f) {
            BRepAdaptor_Surface s(f);
            if (s.GetType() != GeomAbs_Plane) return false;
            const gp_Pnt g = faceCentroid(f);
            return sign * (g.X() - cx) > 2.9 && g.Z() > zb + 1;
        });
    };
    const TopoDS_Face s1 = slanted(-1), s2 = slanted(1);
    ASSERT_FALSE(top.IsNull());
    ASSERT_FALSE(s1.IsNull());
    ASSERT_FALSE(s2.IsNull());
    const double v0 = volume(body);
    auto f = fullRoundFillet(body, s1, top, s2);
    ASSERT_TRUE(f.ok()) << f.error().message;
    EXPECT_TRUE(valid(f.value().shape));
    const double rho = wt / 2 * std::cos(theta) / (1 - std::sin(theta));
    const double trapezoid = (2 * rho * std::cos(theta) + wt) / 2 * rho * (1 - std::sin(theta));
    const double segment = rho * rho * (kPi / 2 - theta) - rho * rho * std::sin(theta) * std::cos(theta);
    EXPECT_NEAR(v0 - volume(f.value().shape), (trapezoid - segment) * L, 1e-5);
    const TopoDS_Face cyl = faceOfType(f.value().shape, GeomAbs_Cylinder);
    ASSERT_FALSE(cyl.IsNull());
    EXPECT_NEAR(BRepAdaptor_Surface(cyl).Cylinder().Radius(), rho, 1e-9);
    EXPECT_TRUE(f.value().history->IsRemoved(top));
    EXPECT_GE(f.value().history->Generated(top).Size(), 1);
}

// Ребро жёсткости, сужающееся по длине: плоскости независимы, шар касается трёх граней по конусу с
// вершиной в общей точке плоскостей. Эталон — численный интеграл по сетке (y, z) от длины по x
// области «между боковыми гранями, за хордой касания, вне конуса»; конус задан независимо:
// ось в плоскости симметрии, tg(полуугла) = sin(угла сужения), вершина — на пересечении сторон и верха.
TEST(FullRound, TaperingRibIsACone) {
    const double w0 = 16, w1 = 8, L = 30, zb = 5, zt = 15, cx = 20;
    const double tanPhi = (w0 - w1) / (2 * L), phi = std::atan(tanPhi), yA = w0 / (2 * tanPhi);
    BRepBuilderAPI_MakePolygon poly;
    for (const auto& pt : {gp_Pnt(cx - w0 / 2, 0, zb), gp_Pnt(cx + w0 / 2, 0, zb), gp_Pnt(cx + w1 / 2, L, zb), gp_Pnt(cx - w1 / 2, L, zb)}) poly.Add(pt);
    poly.Close();
    const TopoDS_Shape rib = BRepPrimAPI_MakePrism(BRepBuilderAPI_MakeFace(poly.Wire()).Face(), gp_Vec(0, 0, zt - zb)).Shape();
    const TopoDS_Shape body = fuse(boxAt(0, 0, 0, 40, L, zb), rib);
    const TopoDS_Face top = planeFaceAt(body, 2, zt);
    auto slanted = [&](double sign) {
        return findFace(body, [&](const TopoDS_Face& f) {
            BRepAdaptor_Surface s(f);
            if (s.GetType() != GeomAbs_Plane) return false;
            const gp_Pnt g = faceCentroid(f);
            return sign * (g.X() - cx) > 2.0 && g.Z() > zb + 1;
        });
    };
    const TopoDS_Face s1 = slanted(-1), s2 = slanted(1);
    ASSERT_FALSE(top.IsNull());
    ASSERT_FALSE(s1.IsNull());
    ASSERT_FALSE(s2.IsNull());
    const double v0 = volume(body);
    auto f = fullRoundFillet(body, s1, top, s2);
    ASSERT_TRUE(f.ok()) << f.error().message;
    EXPECT_TRUE(valid(f.value().shape));
    const TopoDS_Face cone = faceOfType(f.value().shape, GeomAbs_Cone);
    ASSERT_FALSE(cone.IsNull()) << "the new face is a cone";
    // Независимая модель: ось конуса (0, −cosα, −sinα), tgα = sinφ.
    const double tanA = std::sin(phi), al = std::atan(tanA), ca = std::cos(al), sa = std::sin(al);
    EXPECT_NEAR(BRepAdaptor_Surface(cone).Cone().SemiAngle(), al, 1e-9);
    const double s0 = 20;  // любое сечение: хорда определяется касанием
    const gp_Vec ax(0, -ca, -sa);
    const gp_Pnt A(cx, yA, zt);
    const gp_Pnt c = A.Translated(ax * s0);
    const double rho = s0 * sa;
    const gp_Pnt F1 = c.Translated(gp_Vec(std::cos(phi), std::sin(phi), 0) * rho),
                 F2 = c.Translated(gp_Vec(-std::cos(phi), std::sin(phi), 0) * rho), FM = c.Translated(gp_Vec(0, 0, rho));
    const gp_Vec N = gp_Vec(A, F1).Crossed(gp_Vec(A, F2));
    const double side = N.Dot(gp_Vec(A, FM));
    const int ny = 3000, nz = 1000;
    double removed = 0;
    for (int i = 0; i < ny; ++i) {
        const double y = (i + 0.5) * L / ny, h = (yA - y) * tanPhi;
        for (int j = 0; j < nz; ++j) {
            const double z = zb + (j + 0.5) * (zt - zb) / nz;
            if (N.Dot(gp_Vec(A, gp_Pnt(cx, y, z))) * side <= 0) continue;
            const double sx = (yA - y) * ca + (zt - z) * sa;
            const double r2 = (y - yA) * (y - yA) + (z - zt) * (z - zt) - sx * sx;
            const double inside = sx > 0 ? sx * sx * tanA * tanA - r2 : -1;
            const double xc = inside > 0 ? std::sqrt(inside) : 0;
            removed += 2 * (h - std::min(xc, h)) * (L / ny) * ((zt - zb) / nz);
        }
    }
    EXPECT_NEAR(v0 - volume(f.value().shape), removed, 3e-4 * removed);
    EXPECT_TRUE(f.value().history->IsRemoved(top));
}

TEST(FullRound, InvalidInputsAreDiagnosed) {
    const TopoDS_Shape bx = box(a, b, c);
    // Три взаимно перпендикулярные грани угла коробки: ни один шар не заменяет среднюю грань целиком.
    auto np = fullRoundFillet(bx, planeFaceAt(bx, 0, 0), planeFaceAt(bx, 2, c), planeFaceAt(bx, 1, 0));
    ASSERT_FALSE(np.ok());
    EXPECT_EQ(np.error().code, ErrorCode::OperationFailed);
    EXPECT_NE(np.error().message.find("full round fillet"), std::string::npos) << np.error().message;
    // Ребро ниже половины ширины: боковые грани короче радиуса.
    const TopoDS_Shape low = fuse(boxAt(0, 0, 0, 40, 30, 5), boxAt(10, 0, 5, 30, 30, 8));
    auto lo = fullRoundFillet(low, planeFaceAt(low, 0, 10), planeFaceAt(low, 2, 8), planeFaceAt(low, 0, 30));
    ASSERT_FALSE(lo.ok());
    EXPECT_EQ(lo.error().code, ErrorCode::OperationFailed);
}

// ---------------------------------------------------------------- отступы в вершине

TEST(SetbackFillet, CornerPatchReplacesTheBallCorner) {
    const TopoDS_Shape bx = box(a, b, c);
    const TopoDS_Edge ex = edgeThrough(bx, gp_Pnt(0, b, c), gp_Pnt(a, b, c));
    const TopoDS_Edge ey = edgeThrough(bx, gp_Pnt(a, 0, c), gp_Pnt(a, b, c));
    const TopoDS_Edge ez = verticalEdge(bx, a, b);
    TopoDS_Vertex corner;
    for (TopExp_Explorer vx(bx, TopAbs_VERTEX); vx.More(); vx.Next())
        if (BRep_Tool::Pnt(TopoDS::Vertex(vx.Current())).Distance(gp_Pnt(a, b, c)) < 1e-9) corner = TopoDS::Vertex(vx.Current());
    const double r = 3, s = 8;
    FilletParams p;
    p.radius = r;
    p.setbackVertices = {corner};
    p.setback = s;
    auto f = filletEdges(bx, {ex, ey, ez}, p);
    ASSERT_TRUE(f.ok()) << f.error().message;
    EXPECT_TRUE(valid(f.value().shape));
    // Вне куба отступа [a−s, a]×[b−s, b]×[c−s, c] — прямые скругления: снято (1 − π/4)r²(len − s).
    // Объём внутри куба — разность полного объёма и этой аналитической части.
    const double k = 1 - kPi / 4;
    const double expectedOutside = (a * b * c - s * s * s) - k * r * r * ((a - s) + (b - s) + (c - s));
    const double inside = volume(f.value().shape) - expectedOutside;
    // Скругление с шаровым углом (другое построение, OCCT): у него в кубе материала больше —
    // заплатка с отступом снимает угол полнее; и угловая область не выходит за тетраэдр,
    // отсечённый плоскостью через точки отступа на рёбрах (s³/6).
    auto plain = fillet(bx, {ex, ey, ez}, r);
    ASSERT_TRUE(plain.ok());
    const double plainInside = volume(plain.value().shape) - expectedOutside;
    EXPECT_LT(inside, plainInside - 1.0);
    EXPECT_GT(inside, s * s * s - 3 * k * r * r * s - s * s * s / 6);
    // Угловая заплатка — Generated(вершина), сплайновая поверхность; вершина угла срезана.
    const auto& gen = f.value().history->Generated(corner);
    ASSERT_GE(gen.Size(), 1);
    const TopoDS_Face patch = TopoDS::Face(gen.First());
    EXPECT_EQ(BRepAdaptor_Surface(patch).GetType(), GeomAbs_BSplineSurface);
    BRepClass3d_SolidClassifier cls(f.value().shape, gp_Pnt(a - 0.5, b - 0.5, c - 0.5), 1e-7);
    EXPECT_EQ(cls.State(), TopAbs_OUT);
    // Заплатка касается соседних граней (G1): нормали в середине каждого граничного ребра.
    NCollection_IndexedDataMap<TopoDS_Shape, NCollection_List<TopoDS_Shape>, TopTools_ShapeMapHasher> efm;
    TopExp::MapShapesAndAncestors(f.value().shape, TopAbs_EDGE, TopAbs_FACE, efm);
    auto normalAt = [](const TopoDS_Face& face, const gp_Pnt& pt) {
        Handle(Geom_Surface) srf = BRep_Tool::Surface(face);
        GeomAPI_ProjectPointOnSurf pr(pt, srf);
        double u, v;
        pr.LowerDistanceParameters(u, v);
        BRepAdaptor_Surface as(face);
        BRepLProp_SLProps pp(as, u, v, 1, 1e-9);
        return pp.Normal();
    };
    int checked = 0;
    for (TopExp_Explorer ee(patch, TopAbs_EDGE); ee.More(); ee.Next()) {
        BRepAdaptor_Curve cv(TopoDS::Edge(ee.Current()));
        const gp_Pnt mid = cv.Value((cv.FirstParameter() + cv.LastParameter()) / 2);
        for (const auto& other : efm.FindFromKey(ee.Current())) {
            if (other.IsSame(patch)) continue;
            const double ang = normalAt(patch, mid).Angle(normalAt(TopoDS::Face(other), mid));
            EXPECT_LT(std::min(ang, kPi - ang), 0.02);
            ++checked;
        }
    }
    EXPECT_GE(checked, 6);
    // Больший отступ снимает больше материала у угла.
    p.setback = 10;
    auto g = filletEdges(bx, {ex, ey, ez}, p);
    ASSERT_TRUE(g.ok()) << g.error().message;
    EXPECT_TRUE(valid(g.value().shape));
    EXPECT_LT(volume(g.value().shape), volume(f.value().shape));
    // Границы объёма при отступе 10: прямые скругления вне куба отступа + угол не больше куба и
    // не меньше куба без тетраэдра s³/6 и без трёх скруглений на длине s.
    {
        const double s2 = 10;
        const double outside2 = (a * b * c - s2 * s2 * s2) - k * r * r * ((a - s2) + (b - s2) + (c - s2));
        const double in2 = volume(g.value().shape) - outside2;
        EXPECT_LT(in2, s2 * s2 * s2);
        EXPECT_GT(in2, s2 * s2 * s2 - 3 * k * r * r * s2 - s2 * s2 * s2 / 6);
    }

    p.setback = 1;  // меньше радиуса — внутри угловой заплатки скругления
    auto small = filletEdges(bx, {ex, ey, ez}, p);
    ASSERT_FALSE(small.ok());
    EXPECT_EQ(small.error().code, ErrorCode::OperationFailed);
}

// ---------------------------------------------------------------- выбор рёбер

TEST(EdgeSelection, TangentChainAndFaceEdges) {
    const TopoDS_Shape bx = box(a, b, c);
    std::vector<TopoDS_Shape> verticals = {verticalEdge(bx, 0, 0), verticalEdge(bx, a, 0), verticalEdge(bx, a, b),
                                           verticalEdge(bx, 0, b)};
    auto rounded = fillet(bx, verticals, 5);
    ASSERT_TRUE(rounded.ok());
    const TopoDS_Shape s = rounded.value().shape;
    const TopoDS_Edge topEdge = edgeThrough(s, gp_Pnt(5, 0, c), gp_Pnt(a - 5, 0, c));
    ASSERT_FALSE(topEdge.IsNull());
    auto chain = tangentChain(s, {topEdge});
    ASSERT_TRUE(chain.ok()) << chain.error().message;
    EXPECT_EQ(chain.value().size(), 8u);  // 4 прямых + 4 дуги верхнего контура
    double len = 0;
    for (const auto& e : chain.value()) {
        GProp_GProps g;
        BRepGProp::LinearProperties(e, g);
        len += g.Mass();
    }
    EXPECT_NEAR(len, 2 * (a - 10) + 2 * (b - 10) + 2 * kPi * 5, 1e-6);

    auto top = edgesOfFaces(bx, {planeFaceAt(bx, 2, c)});
    ASSERT_TRUE(top.ok());
    EXPECT_EQ(top.value().size(), 4u);
    auto bad = edgesOfFaces(bx, {verticals[0]});
    EXPECT_FALSE(bad.ok());
}

// ---------------------------------------------------------------- фаски уровня 2

TEST(VertexChamfer, TetrahedronRemovedWithOrderedDistances) {
    const TopoDS_Shape bx = box(a, b, c);
    TopoDS_Vertex corner;
    for (TopExp_Explorer vx(bx, TopAbs_VERTEX); vx.More(); vx.Next())
        if (BRep_Tool::Pnt(TopoDS::Vertex(vx.Current())).Distance(gp_Pnt(a, b, c)) < 1e-9) corner = TopoDS::Vertex(vx.Current());
    // Рёбра из (a, b, c) идут по −x, −y, −z; порядок по убыванию x, y, z: −z, −y, −x.
    auto f = vertexChamfer(bx, {corner}, {3, 4, 5});
    ASSERT_TRUE(f.ok()) << f.error().message;
    EXPECT_TRUE(valid(f.value().shape));
    EXPECT_NEAR(volume(f.value().shape), a * b * c - 3.0 * 4.0 * 5.0 / 6, 1e-6);
    // Треугольник среза: (a, b, c−3), (a, b−4, c), (a−5, b, c).
    const gp_Vec p0(gp_Pnt(a, b, c - 3), gp_Pnt(a, b - 4, c)), p1(gp_Pnt(a, b, c - 3), gp_Pnt(a - 5, b, c));
    const auto& gen = f.value().history->Generated(corner);
    ASSERT_EQ(gen.Size(), 1);
    EXPECT_NEAR(area(gen.First()), p0.Crossed(p1).Magnitude() / 2, 1e-6);
    const gp_Pnt g = faceCentroid(gen.First());
    EXPECT_NEAR(g.X(), (a + a + a - 5) / 3, 1e-6);
    EXPECT_NEAR(g.Z(), (c - 3 + c + c) / 3, 1e-6);

    auto tooLong = vertexChamfer(bx, {corner}, {25});
    ASSERT_FALSE(tooLong.ok());
    EXPECT_EQ(tooLong.error().code, ErrorCode::InvalidInput);
}

TEST(VertexChamfer, ConcaveVertexIsRejected) {
    const TopoDS_Shape step = fuse(boxAt(0, 0, 0, 40, 30, 10), boxAt(0, 0, 10, 20, 30, 25));
    TopoDS_Vertex v;
    for (TopExp_Explorer vx(step, TopAbs_VERTEX); vx.More(); vx.Next())
        if (BRep_Tool::Pnt(TopoDS::Vertex(vx.Current())).Distance(gp_Pnt(20, 0, 10)) < 1e-9) v = TopoDS::Vertex(vx.Current());
    ASSERT_FALSE(v.IsNull());
    auto f = vertexChamfer(step, {v}, {2});
    ASSERT_FALSE(f.ok());
}

TEST(AsymmetricChamfer, FlipSwapsTheSides) {
    const TopoDS_Shape bx = box(a, b, c);
    const TopoDS_Edge e = verticalEdge(bx, a, b);
    ChamferParams p;
    p.type = ChamferType::TwoDistances;
    p.distance = 3;
    p.distance2 = 6;
    p.referenceFace = planeFaceAt(bx, 0, a);
    auto n = chamfer(bx, {e}, p);
    ASSERT_TRUE(n.ok());
    EXPECT_NEAR(area(planeFaceAt(n.value().shape, 0, a)), (b - 3) * c, 1e-6);
    EXPECT_NEAR(area(planeFaceAt(n.value().shape, 1, b)), (a - 6) * c, 1e-6);
    p.flip = true;
    auto fl = chamfer(bx, {e}, p);
    ASSERT_TRUE(fl.ok()) << fl.error().message;
    EXPECT_NEAR(area(planeFaceAt(fl.value().shape, 0, a)), (b - 6) * c, 1e-6);
    EXPECT_NEAR(area(planeFaceAt(fl.value().shape, 1, b)), (a - 3) * c, 1e-6);
    EXPECT_NEAR(volume(fl.value().shape), a * b * c - 9.0 * c, 1e-6);
}

// ---------------------------------------------------------------- оболочка уровня 2

TEST(ShellLevel2, FaceThicknessByVolumeDifference) {
    const TopoDS_Shape bx = box(a, b, c);
    const TopoDS_Face top = planeFaceAt(bx, 2, c), bottom = planeFaceAt(bx, 2, 0), side = planeFaceAt(bx, 0, a);
    const double t = 2, tb = 5, ts = 3;
    auto in = shellFaces(bx, {top}, t, ShellDirection::Inward, {{bottom, tb}});
    ASSERT_TRUE(in.ok()) << in.error().message;
    EXPECT_TRUE(valid(in.value().shape));
    EXPECT_NEAR(volume(in.value().shape), a * b * c - (a - 2 * t) * (b - 2 * t) * (c - tb), 1e-4);

    auto in2 = shellFaces(bx, {top}, t, ShellDirection::Inward, {{bottom, tb}, {side, ts}});
    ASSERT_TRUE(in2.ok()) << in2.error().message;
    EXPECT_NEAR(volume(in2.value().shape), a * b * c - (a - t - ts) * (b - 2 * t) * (c - tb), 1e-4);

    auto out = shellFaces(bx, {top}, t, ShellDirection::Outward, {{bottom, tb}});
    ASSERT_TRUE(out.ok()) << out.error().message;
    EXPECT_NEAR(volume(out.value().shape), (a + 2 * t) * (b + 2 * t) * (c + tb) - a * b * c, 1e-4);

    auto both = shellFaces(bx, {top}, t, ShellDirection::Inward, {{top, tb}});
    ASSERT_FALSE(both.ok());
    EXPECT_EQ(both.error().code, ErrorCode::InvalidInput);
}
