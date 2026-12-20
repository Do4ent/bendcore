// Граничная операция (B3): сеть кривых и контур из N кривых. Эталоны — формулы: площадь
// прямоугольника и шестиугольника, аналитическая седловая поверхность, цилиндр, сфера; отклонение
// нормалей на границе меньше 0,1 градуса.

#include "features_test_util.hpp"

#include <bendcore/modeling/boundary.hpp>

#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <Poly_Triangulation.hxx>
#include <GC_MakeArcOfCircle.hxx>
#include <GeomAPI_Interpolate.hxx>
#include <GeomAPI_ProjectPointOnSurf.hxx>
#include <Geom_Plane.hxx>
#include <Geom_Surface.hxx>
#include <GeomLProp_SLProps.hxx>
#include <NCollection_HArray1.hxx>
#include <gtest/gtest.h>

using namespace ft;

namespace {

constexpr double kPi = 3.14159265358979323846;

TopoDS_Edge line(const gp_Pnt& a, const gp_Pnt& b) { return BRepBuilderAPI_MakeEdge(a, b).Edge(); }

BoundaryCurve curve(const TopoDS_Shape& s, BoundaryContinuity c = BoundaryContinuity::G0, const TopoDS_Face& support = {}) {
    BoundaryCurve bc;
    bc.curve = s;
    bc.continuity = c;
    bc.support = support;
    return bc;
}

TopoDS_Edge arc3(const gp_Pnt& a, const gp_Pnt& m, const gp_Pnt& b) {
    GC_MakeArcOfCircle mk(a, m, b);
    return BRepBuilderAPI_MakeEdge(mk.Value()).Edge();
}

double accurateArea(const TopoDS_Shape& s) {
    GProp_GProps p;
    BRepGProp::SurfaceProperties(s, p, 1e-9, false);
    return p.Mass();
}

double accurateVolume(const TopoDS_Shape& s) {
    GProp_GProps p;
    BRepGProp::VolumeProperties(s, p, 1e-9, false, false);
    return p.Mass();
}

// Угол (рад) между нормалью поверхности в ближайшей к точке p точке и направлением n.
double normalAngleAt(const Handle(Geom_Surface)& s, const gp_Pnt& p, const gp_Dir& n) {
    GeomAPI_ProjectPointOnSurf proj(p, s);
    double u, v;
    proj.LowerDistanceParameters(u, v);
    GeomLProp_SLProps props(s, u, v, 1, 1e-9);
    if (!props.IsNormalDefined()) return 1.0;
    const gp_Dir nn = props.Normal();
    return std::min(nn.Angle(n), kPi - nn.Angle(n));
}

TopoDS_Face firstFace(const TopoDS_Shape& s) {
    TopExp_Explorer ex(s, TopAbs_FACE);
    return TopoDS::Face(ex.Current());
}

}  // namespace

TEST(Boundary, PlanarRectangleFromFourLines) {
    const double w = 12, h = 7;
    BoundaryParams p;
    p.dir1 = {curve(line({0, 0, 0}, {w, 0, 0})), curve(line({0, h, 0}, {w, h, 0}))};
    p.dir2 = {curve(line({0, 0, 0}, {0, h, 0})), curve(line({w, 0, 0}, {w, h, 0}))};
    auto r = boundary({}, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(count(r.value().tool, TopAbs_FACE), 1);
    EXPECT_NEAR(area(r.value().tool), w * h, 1e-7 * w * h);
    EXPECT_TRUE(valid(r.value().tool));
    EXPECT_FALSE(r.value().roles.empty());
}

TEST(Boundary, SaddleFromFourArcsMatchesAnalyticSurface) {
    // S(u, v) = (R sin u, R sin v, R (cos u - cos v)): четыре дуги окружностей радиуса R на сторонах
    // квадрата параметров; z(x, y) = sqrt(R^2 - x^2) - sqrt(R^2 - y^2).
    const double R = 10, a = 0.6;
    auto P = [&](double u, double v) { return gp_Pnt(R * std::sin(u), R * std::sin(v), R * (std::cos(u) - std::cos(v))); };
    BoundaryParams p;
    p.dir1 = {curve(arc3(P(-a, -a), P(0, -a), P(a, -a))), curve(arc3(P(-a, a), P(0, a), P(a, a)))};
    p.dir2 = {curve(arc3(P(-a, -a), P(-a, 0), P(-a, a))), curve(arc3(P(a, -a), P(a, 0), P(a, a)))};
    auto r = boundary({}, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    ASSERT_EQ(count(r.value().tool, TopAbs_FACE), 1);
    BRepAdaptor_Surface s(firstFace(r.value().tool));
    double worst = 0.0;
    for (int i = 0; i <= 8; ++i)
        for (int j = 0; j <= 8; ++j) {
            const double u = s.FirstUParameter() + (s.LastUParameter() - s.FirstUParameter()) * i / 8;
            const double v = s.FirstVParameter() + (s.LastVParameter() - s.FirstVParameter()) * j / 8;
            const gp_Pnt q = s.Value(u, v);
            const double z = std::sqrt(R * R - q.X() * q.X()) - std::sqrt(R * R - q.Y() * q.Y());
            worst = std::max(worst, std::abs(q.Z() - z));
        }
    EXPECT_LT(worst, 1e-3) << "deviation from the analytic saddle";
}

TEST(Boundary, TangencyToSupportFaceWithinTenthOfDegree) {
    // Опорная грань — плоскость z = 0; ячейка касается её вдоль отрезка y = 0.
    TopoDS_Face support = BRepBuilderAPI_MakeFace(gp_Pln(gp::XOY()), -5, 20, -5, 20).Face();
    auto rising = [&](double x, double tilt) {
        auto pts = new NCollection_HArray1<gp_Pnt>(1, 4);
        pts->SetValue(1, gp_Pnt(x, 0, 0));
        pts->SetValue(2, gp_Pnt(x, 3, 0.2));
        pts->SetValue(3, gp_Pnt(x, 6, 1.0));
        pts->SetValue(4, gp_Pnt(x, 10, 3.0));
        GeomAPI_Interpolate interp(pts, false, 1e-9);
        interp.Load(gp_Vec(0, 1, tilt), gp_Vec(0, 1, 0.5), true);
        interp.Perform();
        return BRepBuilderAPI_MakeEdge(interp.Curve()).Edge();
    };
    BoundaryParams p;
    p.dir1 = {curve(line({0, 0, 0}, {10, 0, 0}), BoundaryContinuity::G1, support), curve(line({0, 10, 3}, {10, 10, 3}))};
    p.dir2 = {curve(rising(0, 0.0)), curve(rising(10, 0.15))};
    auto r = boundary({}, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    Handle(Geom_Surface) surf = BRep_Tool::Surface(firstFace(r.value().tool));
    double worst = 0.0;
    for (int i = 0; i <= 20; ++i) worst = std::max(worst, normalAngleAt(surf, gp_Pnt(10.0 * i / 20, 0, 0), gp::DZ()));
    EXPECT_LT(worst, 0.1 * kPi / 180.0);
    // Без условия касания поверхность не лежит в касательной плоскости.
    BoundaryParams free = p;
    free.dir1[0].continuity = BoundaryContinuity::G0;
    auto f = boundary({}, free);
    ASSERT_TRUE(f.ok());
    Handle(Geom_Surface) fs = BRep_Tool::Surface(firstFace(f.value().tool));
    double freeWorst = 0.0;
    for (int i = 0; i <= 20; ++i) freeWorst = std::max(freeWorst, normalAngleAt(fs, gp_Pnt(10.0 * i / 20, 0, 0), gp::DZ()));
    EXPECT_GT(freeWorst, 0.1 * kPi / 180.0);
}

TEST(Boundary, NetworkOfTwoByThreeCurvesBuildsTwoCells) {
    // Две кривые направления 1 и три направления 2: две ячейки с общей кривой; плоскость.
    BoundaryParams p;
    p.dir1 = {curve(line({0, 0, 0}, {20, 0, 0})), curve(line({0, 5, 0}, {20, 5, 0}))};
    p.dir2 = {curve(line({0, 0, 0}, {0, 5, 0})), curve(line({10, 0, 0}, {10, 5, 0})), curve(line({20, 0, 0}, {20, 5, 0}))};
    auto r = boundary({}, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(count(r.value().tool, TopAbs_FACE), 2);
    EXPECT_NEAR(area(r.value().tool), 100.0, 1e-6);
    EXPECT_EQ(r.value().roles.size(), 2u);
}

TEST(Boundary, TubeCapsIntoCylinderSolid) {
    const double R = 3, H = 10;
    auto circle = [&](double z) {
        const gp_Ax2 ax(gp_Pnt(0, 0, z), gp::DZ(), gp::DX());
        return BRepBuilderAPI_MakeEdge(gp_Circ(ax, R)).Edge();
    };
    BoundaryParams p;
    p.result = BoundaryResult::Solid;
    p.dir1 = {curve(circle(0)), curve(circle(H))};
    p.dir2 = {curve(line({R, 0, 0}, {R, 0, H})), curve(line({-R, 0, 0}, {-R, 0, H}))};
    auto r = boundary({}, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_TRUE(valid(r.value().shape));
    EXPECT_NEAR(accurateVolume(r.value().shape), kPi * R * R * H, 2e-4 * kPi * R * R * H);
    EXPECT_NEAR(accurateArea(r.value().shape), 2 * kPi * R * H + 2 * kPi * R * R, 1e-4 * 2 * kPi * R * (H + R));
    EXPECT_EQ(count(r.value().shape, TopAbs_SOLID), 1);
}

TEST(Boundary, SolidFromOpenSurfaceIsDiagnosed) {
    BoundaryParams p;
    p.result = BoundaryResult::Solid;
    p.dir1 = {curve(line({0, 0, 0}, {10, 0, 0})), curve(line({0, 10, 0}, {10, 10, 3}))};
    p.dir2 = {curve(line({0, 0, 0}, {0, 10, 0})), curve(line({10, 0, 0}, {10, 10, 3}))};
    auto r = boundary({}, p);
    ASSERT_FALSE(r.ok());
    EXPECT_NE(r.error().message.find("not closed"), std::string::npos) << r.error().message;
}

TEST(Boundary, SurfaceResultKeepsTargetAndAddsFreeFace) {
    TopoDS_Shape b = box(10, 10, 10);
    BoundaryParams p;
    p.dir1 = {curve(line({20, 0, 0}, {30, 0, 0})), curve(line({20, 5, 0}, {30, 5, 0}))};
    p.dir2 = {curve(line({20, 0, 0}, {20, 5, 0})), curve(line({30, 0, 0}, {30, 5, 0}))};
    auto r = boundary(b, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(count(r.value().shape, TopAbs_SOLID), 1);
    EXPECT_EQ(count(r.value().shape, TopAbs_FACE), 7);
    EXPECT_NEAR(area(r.value().tool), 50.0, 1e-7);
}

TEST(Boundary, SkinThroughClosedCurvesWithoutDirectionTwo) {
    const double R = 4, H = 9;
    auto circle = [&](double z) {
        const gp_Ax2 ax(gp_Pnt(0, 0, z), gp::DZ(), gp::DX());
        return BRepBuilderAPI_MakeEdge(gp_Circ(ax, R)).Edge();
    };
    BoundaryParams p;
    p.dir1 = {curve(circle(0)), curve(circle(H))};
    auto r = boundary({}, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(accurateArea(r.value().tool), 2 * kPi * R * H, 1e-5 * 2 * kPi * R * H);
}

TEST(Boundary, HexagonLoopIsFlat) {
    const double s = 5;
    BoundaryParams p;
    p.layout = BoundaryLayout::Loop;
    for (int k = 0; k < 6; ++k) {
        const double a0 = kPi / 3 * k, a1 = kPi / 3 * (k + 1);
        p.dir1.push_back(curve(line({s * std::cos(a0), s * std::sin(a0), 0}, {s * std::cos(a1), s * std::sin(a1), 0})));
    }
    auto r = boundary({}, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(area(r.value().tool), 1.5 * std::sqrt(3.0) * s * s, 1e-3 * s * s);
    EXPECT_TRUE(valid(r.value().tool));
}

TEST(Boundary, LoopThroughInnerCurve) {
    // Квадрат в плоскости z = 0 и внутренний отрезок на высоте 2: поверхность проходит через него.
    BoundaryParams p;
    p.layout = BoundaryLayout::Loop;
    p.dir1 = {curve(line({0, 0, 0}, {10, 0, 0})), curve(line({10, 0, 0}, {10, 10, 0})), curve(line({10, 10, 0}, {0, 10, 0})),
              curve(line({0, 10, 0}, {0, 0, 0}))};
    p.dir2 = {curve(line({3, 5, 2}, {7, 5, 2}))};
    auto r = boundary({}, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    Handle(Geom_Surface) surf = BRep_Tool::Surface(firstFace(r.value().tool));
    for (double x : {3.0, 5.0, 7.0}) {
        GeomAPI_ProjectPointOnSurf proj(gp_Pnt(x, 5, 2), surf);
        ASSERT_GT(proj.NbPoints(), 0);
        EXPECT_LT(proj.LowerDistance(), 2e-3);
    }
}

TEST(Boundary, LoopTangentAndCurvatureToSphere) {
    // Нижняя часть шара радиуса R до широты 45 градусов — опорная грань; контур — окружность широты,
    // верхняя часть заполняется с касанием (G1) и кривизной (G2) и близка к сферической шапке.
    const double R = 10;
    BRepPrimAPI_MakeSphere ms(R, -kPi / 2, kPi / 4);
    TopoDS_Face support;
    for (TopExp_Explorer ex(ms.Shape(), TopAbs_FACE); ex.More(); ex.Next()) {
        BRepAdaptor_Surface bs(TopoDS::Face(ex.Current()));
        if (bs.GetType() == GeomAbs_Sphere) support = TopoDS::Face(ex.Current());
    }
    ASSERT_FALSE(support.IsNull());
    const double z0 = R * std::sin(kPi / 4), r0 = R * std::cos(kPi / 4);
    for (BoundaryContinuity cont : {BoundaryContinuity::G1, BoundaryContinuity::G2}) {
        BoundaryParams p;
        p.layout = BoundaryLayout::Loop;
        for (int k = 0; k < 4; ++k) {
            const double a0 = kPi / 2 * k, am = a0 + kPi / 4, a1 = a0 + kPi / 2;
            p.dir1.push_back(curve(arc3({r0 * std::cos(a0), r0 * std::sin(a0), z0}, {r0 * std::cos(am), r0 * std::sin(am), z0},
                                        {r0 * std::cos(a1), r0 * std::sin(a1), z0}),
                                   cont, support));
        }
        auto r = boundary({}, p);
        ASSERT_TRUE(r.ok()) << r.error().message;
        Handle(Geom_Surface) surf = BRep_Tool::Surface(firstFace(r.value().tool));
        // Узлы триангуляции грани лежат внутри неё (параметрический прямоугольник поверхности шире грани).
        TopoDS_Face cap = firstFace(r.value().tool);
        BRepMesh_IncrementalMesh mesh(cap, 0.05);
        TopLoc_Location loc;
        Handle(Poly_Triangulation) tri = BRep_Tool::Triangulation(cap, loc);
        ASSERT_FALSE(tri.IsNull());
        double worst = 0.0, lo = 1e9, hi = -1e9;
        for (int i = 1; i <= tri->NbNodes(); ++i) {
            const double d = gp_Vec(gp::Origin(), tri->Node(i)).Magnitude() - R;
            worst = std::max(worst, std::abs(d));
            lo = std::min(lo, d);
            hi = std::max(hi, d);
        }
        // Заполнение минимизирует энергию, а не повторяет сферу: шапка выше сферы, но не ниже её.
        EXPECT_GT(lo, -0.01 * R);
        EXPECT_LT(hi, 0.2 * R) << "cap height above the sphere";
        // Нормаль у границы — радиальная (касание к сфере): отклонение меньше 0,1 градуса.
        double nd = 0.0;
        for (int k = 0; k < 8; ++k) {
            const double a = kPi / 4 * k + 0.2;
            const gp_Pnt q(r0 * std::cos(a), r0 * std::sin(a), z0);
            nd = std::max(nd, normalAngleAt(surf, q, gp_Dir(q.X(), q.Y(), q.Z())));
        }
        EXPECT_LT(nd, 0.1 * kPi / 180.0) << "continuity " << static_cast<int>(cont);
    }
}

TEST(Boundary, InputErrorsAreDiagnosed) {
    BoundaryParams p;
    p.dir1 = {curve(line({0, 0, 0}, {10, 0, 0}))};
    EXPECT_FALSE(boundary({}, p).ok());
    p.dir1.push_back(curve(line({0, 10, 0}, {10, 10, 0})));
    p.dir2 = {curve(line({0, 0, 0}, {0, 10, 0}))};
    auto one = boundary({}, p);
    ASSERT_FALSE(one.ok());
    EXPECT_EQ(one.error().code, bendcore::kernel::ErrorCode::InvalidInput);
    // Кривая направления 2 не встречает кривую направления 1.
    p.dir2.push_back(curve(line({10, 0, 5}, {10, 10, 5})));
    auto miss = boundary({}, p);
    ASSERT_FALSE(miss.ok());
    EXPECT_NE(miss.error().message.find("does not meet"), std::string::npos) << miss.error().message;
    // Касание без опорной грани.
    p.dir2.back() = curve(line({10, 0, 0}, {10, 10, 0}));
    p.dir1[0].continuity = BoundaryContinuity::G1;
    auto sup = boundary({}, p);
    ASSERT_FALSE(sup.ok());
    EXPECT_NE(sup.error().message.find("support face"), std::string::npos) << sup.error().message;
    // Незамкнутый контур.
    BoundaryParams loop;
    loop.layout = BoundaryLayout::Loop;
    loop.dir1 = {curve(line({0, 0, 0}, {1, 0, 0})), curve(line({1, 0, 0}, {1, 1, 0})), curve(line({5, 5, 0}, {0, 0, 0}))};
    auto open = boundary({}, loop);
    ASSERT_FALSE(open.ok());
    EXPECT_NE(open.error().message.find("closed loop"), std::string::npos) << open.error().message;
}

TEST(Boundary, G2InLargeNetworkIsDiagnosed) {
    TopoDS_Face support = BRepBuilderAPI_MakeFace(gp_Pln(gp::XOY()), -5, 30, -5, 30).Face();
    BoundaryParams p;
    p.dir1 = {curve(line({0, 0, 0}, {20, 0, 0}), BoundaryContinuity::G2, support), curve(line({0, 5, 0}, {20, 5, 0}))};
    p.dir2 = {curve(line({0, 0, 0}, {0, 5, 0})), curve(line({10, 0, 0}, {10, 5, 0})), curve(line({20, 0, 0}, {20, 5, 0}))};
    auto r = boundary({}, p);
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, bendcore::kernel::ErrorCode::Unsupported);
}
