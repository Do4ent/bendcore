// Листовой металл (docs/modeling/SHEET_METAL.md): развёртка уголка, П-профиля, коробки против
// ручного расчёта L = π·(R + K·s)·α/180, площадь развёртки = площадь средней поверхности при
// K = 0,5, цикл развернуть → согнуть (объём, топология), фланцы, подгибки, ступенька, гиб по
// линии, вырезы, формовка, ошибки.

#include "features_test_util.hpp"

#include <bendcore/modeling/sheet_metal.hpp>

#include <BRepAdaptor_Curve.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <Bnd_Box.hxx>
#include <gtest/gtest.h>

using namespace ft;

namespace {

constexpr double kPi = 3.14159265358979323846;

SheetParams sheet(double t = 2.0, double r = 3.0, double k = 0.44) {
    SheetParams p;
    p.thickness = t;
    p.radius = r;
    p.kFactor = k;
    return p;
}

// Грань с ролью role (первая).
TopoDS_Face roleFace(const FeatureResult& r, const std::string& role) {
    for (const auto& [s, name] : r.roles)
        if (name == role) {
            for (TopExp_Explorer ex(r.shape, TopAbs_FACE); ex.More(); ex.Next())
                if (ex.Current().IsSame(s)) return TopoDS::Face(ex.Current());
        }
    return {};
}

// Профиль с гибами: уголок 40 × 60 (по наружной стороне), глубина 30, s = 2, R = 3.
FeatureResult angleBracket(double k = 0.44) {
    BaseFlangeParams p;
    p.sheet = sheet(2.0, 3.0, k);
    p.depth = 30.0;
    p.thicknessLeft = true;
    auto r = baseFlangeOpen({gp_Pnt(0, 40, 0), gp_Pnt(0, 0, 0), gp_Pnt(60, 0, 0)}, gp_Ax3(gp::Origin(), gp::DZ(), gp::DX()), p);
    EXPECT_TRUE(r.ok()) << (r.ok() ? "" : r.error().message);
    return r.value();
}

// Ручной расчёт: длина зоны гиба по нейтральному слою, α в градусах.
double ba(double R, double K, double s, double deg) { return kPi * (R + K * s) * deg / 180.0; }

double sizeAlong(const TopoDS_Shape& s, const gp_Dir& d) {
    Bnd_Box b;
    BRepBndLib::AddOptimal(s, b, false, false);
    double lo = 1e300, hi = -1e300;
    double x0, y0, z0, x1, y1, z1;
    b.Get(x0, y0, z0, x1, y1, z1);
    for (double x : {x0, x1})
        for (double y : {y0, y1})
            for (double z : {z0, z1}) {
                const double v = gp_Vec(x, y, z).Dot(gp_Vec(d));
                lo = std::min(lo, v);
                hi = std::max(hi, v);
            }
    return hi - lo;
}

TopoDS_Shape plate(double a, double b, double t) {
    Profile pr = rect(0, 0, a, b);
    BaseFlangeParams p;
    p.sheet = sheet(t);
    auto r = baseFlange(pr, p);
    EXPECT_TRUE(r.ok()) << (r.ok() ? "" : r.error().message);
    return r.value().shape;
}

// Прямое ребро тела с концами на заданных координатах (предикат по середине).
TopoDS_Edge edgeWhere(const TopoDS_Shape& s, const std::function<bool(const gp_Pnt&)>& pred) {
    for (TopExp_Explorer ex(s, TopAbs_EDGE); ex.More(); ex.Next()) {
        BRepAdaptor_Curve c(TopoDS::Edge(ex.Current()));
        if (c.GetType() != GeomAbs_Line) continue;
        if (pred(c.Value(0.5 * (c.FirstParameter() + c.LastParameter())))) return TopoDS::Edge(ex.Current());
    }
    return {};
}

TopoDS_Face faceWhere(const TopoDS_Shape& s, const std::function<bool(const gp_Pnt&, const gp_Dir&)>& pred) {
    for (TopExp_Explorer ex(s, TopAbs_FACE); ex.More(); ex.Next()) {
        BRepAdaptor_Surface a(TopoDS::Face(ex.Current()), false);
        if (a.GetType() != GeomAbs_Plane) continue;
        gp_Dir n = a.Plane().Axis().Direction();
        if (ex.Current().Orientation() == TopAbs_REVERSED) n.Reverse();
        if (pred(faceCentroid(ex.Current()), n)) return TopoDS::Face(ex.Current());
    }
    return {};
}

}  // namespace

TEST(SheetMetal, KFactorAndAllowanceFormulas) {
    // DIN 6935: k = 0,65 + 0,5·lg(R/s); K = k/2. R/s = 1 → K = 0,325; R/s = 5 и больше → 0,5.
    EXPECT_NEAR(kFactorDin6935(2.0, 2.0), 0.325, 1e-12);
    EXPECT_NEAR(kFactorDin6935(20.0, 2.0), 0.5, 1e-12);
    EXPECT_NEAR(kFactorDin6935(1.0, 2.0), (0.65 + 0.5 * std::log10(0.5)) / 2, 1e-12);
    // BA = π·(R + K·s)·α/180: R = 3, K = 0,44, s = 2, α = 90° → 6,0947…
    EXPECT_NEAR(bendAllowance(3.0, 0.44, 2.0, kPi / 2), 3.88 * kPi / 2, 1e-12);
    // BD = 2·(R + s)·tg(α/2) − BA.
    EXPECT_NEAR(bendDeduction(3.0, 0.44, 2.0, kPi / 2), 10.0 - 3.88 * kPi / 2, 1e-12);
    EXPECT_TRUE(nearestSheetGauge(1.5).standard);
    EXPECT_FALSE(nearestSheetGauge(1.55).standard);
    EXPECT_NEAR(*minimumBendRadius("steel", 2.0), 1.0, 1e-12);
    auto attrs = sheetAttributes(sheet(1.5, 2.5, 0.4));
    auto back = sheetFromAttributes(attrs);
    ASSERT_TRUE(back.ok());
    EXPECT_DOUBLE_EQ(back.value().thickness, 1.5);
    EXPECT_DOUBLE_EQ(back.value().radius, 2.5);
}

TEST(SheetMetal, AngleBracketFlatLengthMatchesHandCalculation) {
    const FeatureResult b = angleBracket();
    ASSERT_TRUE(valid(b.shape));
    // Сторона A — наружная (материал внутрь гиба): R_A = R + s = 5. Прямые участки 40 − 5 и 60 − 5.
    const double folded = 30.0 * 2.0 * (35.0 + 55.0) + 30.0 * (kPi / 4) * (5.0 * 5.0 - 3.0 * 3.0);
    EXPECT_NEAR(volume(b.shape), folded, 1e-6);
    const TopoDS_Face fixed = roleFace(b, "W2.A");
    ASSERT_FALSE(fixed.IsNull());
    SheetAnalysisOptions opt;
    opt.kFactor = 0.44;
    auto flat = unfoldSheet(b.shape, fixed, opt);
    ASSERT_TRUE(flat.ok()) << flat.error().message;
    const FlatPattern& f = flat.value();
    ASSERT_TRUE(valid(f.shape));
    const double L = 35.0 + 55.0 + ba(3.0, 0.44, 2.0, 90.0);
    EXPECT_NEAR(std::max(f.maxX - f.minX, f.maxY - f.minY), L, 1e-6);
    EXPECT_NEAR(std::min(f.maxX - f.minX, f.maxY - f.minY), 30.0, 1e-6);
    EXPECT_NEAR(volume(f.shape), L * 30.0 * 2.0, 1e-5);
    EXPECT_NEAR(f.area, L * 30.0, 1e-5);
    ASSERT_EQ(f.bends.size(), 1u);
    EXPECT_NEAR(f.bends[0].angle, kPi / 2, 1e-9);
    EXPECT_NEAR(f.bends[0].innerRadius, 3.0, 1e-9);
    EXPECT_NEAR(f.bends[0].allowance, ba(3.0, 0.44, 2.0, 90.0), 1e-9);
    EXPECT_NEAR(f.bends[0].length, 30.0, 1e-6);
    // Линия гиба — на середине зоны гиба: 55 + BA/2 от свободного конца стенки 60.
}

TEST(SheetMetal, FlatAreaEqualsMidSurfaceAreaAtHalfK) {
    const FeatureResult b = angleBracket(0.5);
    SheetAnalysisOptions opt;
    opt.kFactor = 0.5;
    auto flat = unfoldSheet(b.shape, roleFace(b, "W1.A"), opt);
    ASSERT_TRUE(flat.ok()) << flat.error().message;
    // Средняя поверхность: прямые 35 и 55, дуга радиусом R + s/2 = 4 на 90°.
    const double mid = 30.0 * (35.0 + 55.0 + 4.0 * kPi / 2);
    EXPECT_NEAR(flat.value().area, mid, 1e-5);
    // При K = 0,5 объём сохраняется.
    EXPECT_NEAR(volume(flat.value().shape), volume(b.shape), 1e-5);
}

TEST(SheetMetal, ChannelFlatLength) {
    BaseFlangeParams p;
    p.sheet = sheet(1.5, 2.0, 0.4);
    p.depth = 25.0;
    p.thicknessLeft = false;  // материал снаружи П: сторона A внутренняя, R_A = R
    auto r = baseFlangeOpen({gp_Pnt(0, 30, 0), gp_Pnt(0, 0, 0), gp_Pnt(50, 0, 0), gp_Pnt(50, 30, 0)},
                            gp_Ax3(gp::Origin(), gp::DZ(), gp::DX()), p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    auto flat = unfoldSheet(r.value().shape, roleFace(r.value(), "W2.A"), SheetAnalysisOptions{0.0, 0.4});
    ASSERT_TRUE(flat.ok()) << flat.error().message;
    const double L = (30 - 2) + (50 - 4) + (30 - 2) + 2 * ba(2.0, 0.4, 1.5, 90.0);
    EXPECT_NEAR(flat.value().maxX - flat.value().minX + flat.value().maxY - flat.value().minY, L + 25.0, 1e-6);
    EXPECT_EQ(flat.value().bends.size(), 2u);
}

TEST(SheetMetal, FoldUnfoldCycleKeepsVolumeAndTopology) {
    const FeatureResult b = angleBracket();
    auto flat = unfoldSheet(b.shape, roleFace(b, "W2.A"), SheetAnalysisOptions{0.0, 0.44});
    ASSERT_TRUE(flat.ok()) << flat.error().message;
    auto folded = foldFlat(flat.value().shape, flat.value().foldData);
    ASSERT_TRUE(folded.ok()) << folded.error().message;
    ASSERT_TRUE(valid(folded.value().shape));
    EXPECT_NEAR(volume(folded.value().shape), volume(b.shape), 1e-5);
    EXPECT_EQ(count(folded.value().shape, TopAbs_FACE), count(b.shape, TopAbs_FACE));
    EXPECT_EQ(count(folded.value().shape, TopAbs_EDGE), count(b.shape, TopAbs_EDGE));
    // Второй цикл: та же развёртка.
    auto fixed2 = faceWhere(folded.value().shape, [](const gp_Pnt& c, const gp_Dir& n) {
        return std::abs(c.Y() - 0.0) < 1e-6 && n.Y() < -0.99;
    });
    ASSERT_FALSE(fixed2.IsNull());
    auto flat2 = unfoldSheet(folded.value().shape, fixed2, SheetAnalysisOptions{0.0, 0.44});
    ASSERT_TRUE(flat2.ok()) << flat2.error().message;
    EXPECT_NEAR(volume(flat2.value().shape), volume(flat.value().shape), 1e-5);
    EXPECT_EQ(count(flat2.value().shape, TopAbs_FACE), count(flat.value().shape, TopAbs_FACE));
}

TEST(SheetMetal, EdgeFlangesOnPlateFlatPattern) {
    // Пластина 100 × 60 × 2, фланцы по рёбрам x = 100 и y = 60 верхней грани, материал внутри,
    // длина 20 до наружной виртуальной вершины, R = 3, K = 0,44.
    TopoDS_Shape body = plate(100, 60, 2);
    EdgeFlangeParams p;
    p.sheet = sheet();
    p.length = 20;
    auto e1 = edgeWhere(body, [](const gp_Pnt& m) { return std::abs(m.X() - 100) < 1e-9 && std::abs(m.Z() - 2) < 1e-9; });
    ASSERT_FALSE(e1.IsNull());
    auto r1 = edgeFlange(body, e1, p);
    ASSERT_TRUE(r1.ok()) << r1.error().message;
    // Внешний габарит по X не меняется (наружная грань фланца по торцу), высота 20 по наружной стороне.
    EXPECT_NEAR(sizeAlong(r1.value().shape, gp::DX()), 100.0, 1e-6);
    EXPECT_NEAR(sizeAlong(r1.value().shape, gp::DZ()), 20.0, 1e-6);
    p.offsetStart = 5;
    p.offsetEnd = 5;
    auto e2 = edgeWhere(r1.value().shape, [](const gp_Pnt& m) { return std::abs(m.Y() - 60) < 1e-9 && std::abs(m.Z() - 2) < 1e-9; });
    ASSERT_FALSE(e2.IsNull());
    auto r2 = edgeFlange(r1.value().shape, e2, p);
    ASSERT_TRUE(r2.ok()) << r2.error().message;
    ASSERT_TRUE(valid(r2.value().shape));
    auto fixed = faceWhere(r2.value().shape, [](const gp_Pnt& c, const gp_Dir& n) { return std::abs(c.Z()) < 1e-9 && n.Z() < -0.99; });
    ASSERT_FALSE(fixed.IsNull());
    auto flat = unfoldSheet(r2.value().shape, fixed, SheetAnalysisOptions{0.0, 0.44});
    ASSERT_TRUE(flat.ok()) << flat.error().message;
    // Классический расчёт: наружные размеры минус вычет на гиб BD = 2·(R + s) − BA.
    const double BD = 2 * (3.0 + 2.0) - ba(3.0, 0.44, 2.0, 90.0);
    const double lx = 100 + 20 - BD, ly = 60 + 20 - BD;
    const double w = flat.value().maxX - flat.value().minX, h = flat.value().maxY - flat.value().minY;
    EXPECT_NEAR(std::max(w, h), lx, 1e-6);
    EXPECT_NEAR(std::min(w, h), ly, 1e-6);
    EXPECT_EQ(flat.value().bends.size(), 2u);
    auto folded = foldFlat(flat.value().shape, flat.value().foldData);
    ASSERT_TRUE(folded.ok()) << folded.error().message;
    EXPECT_NEAR(volume(folded.value().shape), volume(r2.value().shape), 1e-5);
    EXPECT_EQ(count(folded.value().shape, TopAbs_FACE), count(r2.value().shape, TopAbs_FACE));
}

TEST(SheetMetal, FlangesIntersectIsDiagnosed) {
    // Пластина шириной 40: фланцы 135° длиной 50 с противоположных рёбер перекрещиваются над ней.
    TopoDS_Shape body = plate(40, 30, 2);
    EdgeFlangeParams p;
    p.sheet = sheet();
    p.length = 50;
    p.angle = 135.0 * kPi / 180.0;
    auto e1 = edgeWhere(body, [](const gp_Pnt& m) { return std::abs(m.X() - 40) < 1e-9 && std::abs(m.Z() - 2) < 1e-9; });
    auto r1 = edgeFlange(body, e1, p);
    ASSERT_TRUE(r1.ok()) << r1.error().message;
    auto e2 = edgeWhere(r1.value().shape, [](const gp_Pnt& m) { return std::abs(m.X()) < 1e-9 && std::abs(m.Z() - 2) < 1e-9; });
    ASSERT_FALSE(e2.IsNull());
    auto r2 = edgeFlange(r1.value().shape, e2, p);
    ASSERT_FALSE(r2.ok());
    EXPECT_NE(r2.error().message.find("flanges intersect"), std::string::npos) << r2.error().message;
}
