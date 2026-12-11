// Мастер отверстий (этап A4): таблицы стандартов, отверстия под крепёж, опорные поверхности,
// штифт, коническое и ступенчатое отверстия, резьбы ГОСТ 6357 / 6211 / 6111 / 25229 и
// косметическая резьба на грани. Эталоны - аналитические объёмы по числам таблиц, введённым
// в тесте вручную, и измеренная геометрия (конусность по углу поверхности), не вызов кода.

#include "features_test_util.hpp"

#include <bendcore/modeling/hole_standards.hpp>
#include <bendcore/modeling/thread_standards.hpp>

#include <BRepPrimAPI_MakeCone.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <gp_Cone.hxx>
#include <gtest/gtest.h>

#include <algorithm>

using namespace ft;

namespace {

constexpr double kPi = 3.14159265358979323846;

double cylinderVolume(double d, double h) { return kPi * d * d / 4.0 * h; }
// Усечённый конус радиусов r0, r1 и высоты h.
double frustum(double r0, double r1, double h) { return kPi * h / 3.0 * (r0 * r0 + r0 * r1 + r1 * r1); }

const TopoDS_Shape kNone;

TopoDS_Face topOf(const TopoDS_Shape& b, double z) { return planeFaceAt(b, 2, z); }

std::vector<BRepAdaptor_Surface> conesOf(const TopoDS_Shape& s) {
    std::vector<BRepAdaptor_Surface> out;
    for (TopExp_Explorer ex(s, TopAbs_FACE); ex.More(); ex.Next()) {
        BRepAdaptor_Surface a(TopoDS::Face(ex.Current()), false);
        if (a.GetType() == GeomAbs_Cone) out.push_back(a);
    }
    return out;
}

}  // namespace

// ---------------------------------------------------------------- таблицы

TEST(HoleStandards, ClearanceGost11284AndIso273) {
    // Ряды 1-3 ГОСТ 11284 (значения набраны вручную из стандарта, сверены с bd_warehouse).
    struct Row { double d; double r1, r2, r3; };
    for (const Row& r : std::vector<Row>{{3, 3.2, 3.4, 3.6}, {6, 6.4, 6.6, 7.0}, {8, 8.4, 9.0, 10.0}, {10, 10.5, 11.0, 12.0},
                                         {12, 13.0, 14.0, 15.0}, {16, 17.0, 18.0, 19.0}, {20, 21.0, 22.0, 24.0}, {48, 50.0, 52.0, 56.0}}) {
        EXPECT_DOUBLE_EQ(clearanceDiameter("GOST 11284", r.d, 1).value(), r.r1) << "M" << r.d;
        EXPECT_DOUBLE_EQ(clearanceDiameter("GOST 11284", r.d, 2).value(), r.r2) << "M" << r.d;
        EXPECT_DOUBLE_EQ(clearanceDiameter("GOST 11284", r.d, 3).value(), r.r3) << "M" << r.d;
    }
    // ISO 273 отличается у M12 (13 / 13,5 / 14,5).
    EXPECT_DOUBLE_EQ(clearanceDiameter("ISO 273", 12, 2).value(), 13.5);
    EXPECT_DOUBLE_EQ(clearanceDiameter("ISO 273", 12, 3).value(), 14.5);
    EXPECT_DOUBLE_EQ(clearanceDiameter("ISO 273", 10, 2).value(), 11.0);
    // Размер вне ряда: Unsupported со списком; неверный ряд и стандарт.
    auto bad = clearanceDiameter("GOST 11284", 7, 2);
    ASSERT_FALSE(bad.ok());
    EXPECT_EQ(bad.error().code, ErrorCode::Unsupported);
    EXPECT_NE(bad.error().message.find("M6"), std::string::npos) << bad.error().message;
    EXPECT_NE(bad.error().message.find("M48"), std::string::npos);
    EXPECT_EQ(clearanceDiameter("GOST 11284", 6, 4).error().code, ErrorCode::InvalidInput);
    EXPECT_EQ(clearanceDiameter("DIN 69", 6, 1).error().code, ErrorCode::Unsupported);
    EXPECT_EQ(clearanceThreadSizes("GOST 11284").value().front(), 1.0);
    EXPECT_EQ(clearanceThreadSizes("GOST 11284").value().back(), 48.0);
}

TEST(HoleStandards, BearingSurfacesFitScrewHeads) {
    // Независимая проверка цековок: диаметр не меньше наибольшего диаметра головки dk ISO 4762,
    // глубина не меньше высоты головки k (значения dk и k - bd_warehouse, введены вручную).
    struct Head { double thread, dk, k; };
    for (const Head& h : std::vector<Head>{{3, 5.68, 3}, {4, 7.22, 4}, {5, 8.72, 5}, {6, 10.22, 6}, {8, 13.27, 8},
                                           {10, 16.27, 10}, {12, 18.27, 12}, {16, 24.33, 16}, {20, 30.33, 20}, {24, 36.39, 24}}) {
        auto cb = counterboreSize(h.thread);
        ASSERT_TRUE(cb.ok()) << "M" << h.thread;
        EXPECT_GE(cb.value().diameter, h.dk) << "M" << h.thread;
        EXPECT_GE(cb.value().depth, h.k) << "M" << h.thread;
        EXPECT_LE(cb.value().depth, h.k + 1.5) << "M" << h.thread;
    }
    EXPECT_DOUBLE_EQ(counterboreSize(6).value().diameter, 11.0);
    EXPECT_DOUBLE_EQ(counterboreSize(6).value().depth, 6.8);
    EXPECT_DOUBLE_EQ(countersinkSize(6).value().diameter, 11.3);
    EXPECT_NEAR(countersinkSize(6).value().angle, kPi / 2, 1e-15);
    auto no = counterboreSize(7);
    ASSERT_FALSE(no.ok());
    EXPECT_EQ(no.error().code, ErrorCode::Unsupported);
    EXPECT_NE(no.error().message.find("M24"), std::string::npos);
    EXPECT_EQ(countersinkSize(14).error().code, ErrorCode::Unsupported);
}

TEST(HoleStandards, PinsAndTableRegistry) {
    EXPECT_DOUBLE_EQ(pinHoleDiameter("GOST 3128", 6).value(), 6.0);
    EXPECT_DOUBLE_EQ(pinHoleDiameter("ISO 2338", 0.6).value(), 0.6);
    auto a = pinHoleDiameter("GOST 3128", 0.6);  // в ГОСТ 3128 по принятой таблице нет 0,6
    ASSERT_FALSE(a.ok());
    EXPECT_EQ(a.error().code, ErrorCode::Unsupported);
    EXPECT_NE(a.error().message.find("50"), std::string::npos);
    EXPECT_EQ(pinHoleFit("ISO 2338").value(), "H7");
    EXPECT_EQ(pinHoleDiameter("DIN 7", 6).error().code, ErrorCode::Unsupported);
    // Все таблицы помечены «не сверено».
    const auto tables = holeStandardTables();
    ASSERT_GE(tables.size(), 10u);
    for (const auto& t : tables) {
        EXPECT_FALSE(t.verified) << t.id;
        EXPECT_FALSE(t.source.empty()) << t.id;
    }
}

TEST(ThreadStandards, PipeAndTaperTables) {
    // ISO 228-1 / ГОСТ 6357 (значения введены вручную; сверены с bd_warehouse iso_228_1.csv).
    auto g = threadSize(ThreadFamily::PipeParallel, "1/2");
    ASSERT_TRUE(g.ok());
    EXPECT_DOUBLE_EQ(g.value().nominal, 20.955);
    EXPECT_DOUBLE_EQ(g.value().minor, 18.631);
    EXPECT_NEAR(g.value().pitch, 1.814, 5e-4);  // 25,4 / 14
    EXPECT_EQ(g.value().taper, 0.0);
    EXPECT_EQ(threadSizeDesignation(g.value(), ThreadHand::Right, true), "G1/2");
    EXPECT_EQ(threadSizeDesignation(g.value(), ThreadHand::Left, true), "G1/2LH");
    EXPECT_NEAR(threadSize(ThreadFamily::PipeParallel, "1").value().pitch, 2.309, 5e-4);   // 11 ниток
    EXPECT_NEAR(threadSize(ThreadFamily::PipeParallel, "1/8").value().pitch, 0.907, 5e-4); // 28 ниток
    // d1 = d - 1,280327 P (ISO 228-1): 20,955 - 1,280327 * 1,81429 = 18,632.
    EXPECT_NEAR(g.value().nominal - 1.280327 * g.value().pitch, g.value().minor, 2e-3);
    // ГОСТ 6211: те же d, d1, шаг; конусность 1:16; базорасстояние 8,2 мм у 1/2.
    auto r = threadSize(ThreadFamily::PipeTaper, "1/2");
    ASSERT_TRUE(r.ok());
    EXPECT_DOUBLE_EQ(r.value().nominal, 20.955);
    EXPECT_DOUBLE_EQ(r.value().taper, 1.0 / 16.0);
    EXPECT_DOUBLE_EQ(r.value().gaugeLength, 8.2);
    EXPECT_EQ(threadSizeDesignation(r.value(), ThreadHand::Right, true), "Rc1/2");
    EXPECT_EQ(threadSizeDesignation(r.value(), ThreadHand::Right, false), "R1/2");
    // NPT 1/2 (ГОСТ 6111): E0 = 0,75843", E1 = 0,77843" (ASME B1.20.1), высота профиля 0,8 P:
    // d1 = (0,77843 - 0,8 / 14) * 25,4 = 18,3205 мм; d = (0,77843 + 0,8 / 14) * 25,4 = 21,2233 мм; P = 1,8143.
    auto k = threadSize(ThreadFamily::InchTaper, "1/2");
    ASSERT_TRUE(k.ok());
    EXPECT_NEAR(k.value().minor, 18.3205, 2e-3);
    EXPECT_NEAR(k.value().nominal, 21.2233, 2e-3);
    EXPECT_NEAR(k.value().pitch, 1.8143, 5e-4);
    EXPECT_EQ(threadSizeDesignation(k.value(), ThreadHand::Right, true), "K1/2");
    // NPT 1/4: E1 = 0,53 (0,540 - (0,027 + 1,1)/18 + 0,0625 * 0,2278 = 0,49140 + ... см. стандарт): d1 = E1 - 0,8/18.
    auto k4 = threadSize(ThreadFamily::InchTaper, "1/4");
    ASSERT_TRUE(k4.ok());
    EXPECT_NEAR(k4.value().minor, ((0.540 - (0.05 * 0.540 + 1.1) / 18.0) + 0.0625 * 0.2278 - 0.8 / 18.0) * 25.4, 1e-9);
    // ГОСТ 25229: MK12x1.5, d1 = 12 - 1,0825 * 1,5 = 10,376.
    auto m = threadSize(ThreadFamily::MetricTaper, "12");
    ASSERT_TRUE(m.ok());
    EXPECT_DOUBLE_EQ(m.value().pitch, 1.5);
    EXPECT_NEAR(m.value().minor, 10.376, 1e-3);
    EXPECT_EQ(threadSizeDesignation(m.value(), ThreadHand::Right, true), "MK12x1.5");
    // Метрическая ISO 261 через ту же функцию; размер вне ряда - Unsupported со списком.
    auto iso = threadSize(ThreadFamily::Metric, "10");
    ASSERT_TRUE(iso.ok());
    EXPECT_DOUBLE_EQ(iso.value().pitch, 1.5);
    EXPECT_DOUBLE_EQ(iso.value().drill, 8.5);
    EXPECT_EQ(threadSizeDesignation(threadSize(ThreadFamily::Metric, "10", 1.25).value(), ThreadHand::Right, true), "M10x1.25");
    auto bad = threadSize(ThreadFamily::PipeParallel, "9/16");
    ASSERT_FALSE(bad.ok());
    EXPECT_EQ(bad.error().code, ErrorCode::Unsupported);
    EXPECT_NE(bad.error().message.find("1/16"), std::string::npos);
    EXPECT_EQ(threadSize(ThreadFamily::MetricTaper, "14").error().code, ErrorCode::Unsupported);
    EXPECT_EQ(threadSize(ThreadFamily::PipeTaper, "5/8").error().code, ErrorCode::Unsupported);  // R/Rc без 5/8
    EXPECT_EQ(threadSize(ThreadFamily::Metric, "11").error().code, ErrorCode::Unsupported);
}

// ---------------------------------------------------------------- отверстия

TEST(Holes, CounterboreFromTableVolume) {
    // M6, ряд 2: Ø6,6; цековка Ø11 × 6,8; сквозное в плите 40.
    const TopoDS_Shape b = box(60, 60, 40);
    HoleParams p;
    p.type = HoleType::Counterbore;
    p.end = HoleEnd::Through;
    p.diameter = clearanceDiameter("GOST 11284", 6, 2).value();
    p.counterboreDiameter = counterboreSize(6).value().diameter;
    p.counterboreDepth = counterboreSize(6).value().depth;
    auto res = hole(b, topOf(b, 40), gp_Pnt(30, 30, 40), p);
    ASSERT_TRUE(res.ok()) << res.error().message;
    EXPECT_TRUE(valid(res.value().shape));
    const double removed = kPi * (3.3 * 3.3 * 40 + (5.5 * 5.5 - 3.3 * 3.3) * 6.8);
    EXPECT_NEAR(volume(b) - volume(res.value().shape), removed, 1e-6 * removed);
    // Роли граней инструмента.
    std::vector<std::string> roles;
    for (const auto& [f, role] : res.value().roles) roles.push_back(role);
    for (const char* want : {"CounterboreWall", "CounterboreFloor", "Wall", "Top"})
        EXPECT_NE(std::find(roles.begin(), roles.end(), want), roles.end()) << want;
}

TEST(Holes, CountersinkFromTableVolume) {
    // M6, ряд 2: Ø6,6; зенковка 90° Ø11,3 -> глубина (11,3 - 6,6) / 2 = 2,35.
    const TopoDS_Shape b = box(60, 60, 40);
    HoleParams p;
    p.type = HoleType::Countersink;
    p.end = HoleEnd::Through;
    p.diameter = 6.6;
    p.countersinkDiameter = countersinkSize(6).value().diameter;
    p.countersinkAngle = countersinkSize(6).value().angle;
    auto res = hole(b, topOf(b, 40), gp_Pnt(30, 30, 40), p);
    ASSERT_TRUE(res.ok()) << res.error().message;
    const double h = 2.35;
    const double removed = cylinderVolume(6.6, 40) + frustum(5.65, 3.3, h) - cylinderVolume(6.6, h);
    EXPECT_NEAR(volume(b) - volume(res.value().shape), removed, 1e-6 * removed);
}

TEST(Holes, PinHoleHasNominalDiameter) {
    // Штифт Ø6 ISO 2338: отверстие Ø6 H7 глубиной 15, плоское дно.
    const TopoDS_Shape b = box(60, 60, 40);
    HoleParams p;
    p.diameter = pinHoleDiameter("ISO 2338", 6).value();
    p.depth = 15;
    p.drillPoint = false;
    auto res = hole(b, topOf(b, 40), gp_Pnt(20, 20, 40), p);
    ASSERT_TRUE(res.ok());
    EXPECT_NEAR(volume(b) - volume(res.value().shape), cylinderVolume(6, 15), 1e-6 * cylinderVolume(6, 15));
}

TEST(Holes, ConicalHoleTaper1To50) {
    const TopoDS_Shape b = box(60, 60, 40);
    ConicalHoleParams p;
    p.entryDiameter = 10;
    p.taper = 1.0 / 50.0;
    p.depth = 30;
    auto res = conicalHole(b, topOf(b, 40), gp_Pnt(30, 30, 40), p);
    ASSERT_TRUE(res.ok()) << res.error().message;
    EXPECT_TRUE(valid(res.value().shape));
    // r0 = 5, r1 = 5 - 30 / 100 = 4,7.
    const double removed = frustum(5.0, 4.7, 30);
    EXPECT_NEAR(volume(b) - volume(res.value().shape), removed, 1e-6 * removed);
    // Конусность по измеренной поверхности: tan(полуугол) = (1/50) / 2.
    const auto cones = conesOf(res.value().shape);
    ASSERT_EQ(cones.size(), 1u);
    EXPECT_NEAR(std::tan(std::abs(cones.front().Cone().SemiAngle())), 0.01, 1e-12);
    // Сквозное: диаметр на выходе 10 - 40 / 50 = 9,2 (радиус 4,6).
    p.end = HoleEnd::Through;
    auto thr = conicalHole(b, topOf(b, 40), gp_Pnt(30, 30, 40), p);
    ASSERT_TRUE(thr.ok()) << thr.error().message;
    EXPECT_NEAR(volume(b) - volume(thr.value().shape), frustum(5.0, 4.6, 40), 1e-6 * frustum(5.0, 4.6, 40));
    // Конус закрывается раньше глубины: ошибка.
    p.entryDiameter = 1;
    p.taper = 0.1;
    p.end = HoleEnd::Blind;
    p.depth = 30;
    EXPECT_FALSE(conicalHole(b, topOf(b, 40), gp_Pnt(30, 30, 40), p).ok());
}

TEST(Holes, SteppedHoleIsSumOfCylinders) {
    const TopoDS_Shape b = box(80, 80, 40);
    SteppedHoleParams p;
    p.steps = {{20, 10}, {12, 15}, {6, 8}};
    p.drillPoint = false;
    auto res = steppedHole(b, topOf(b, 40), gp_Pnt(40, 40, 40), p);
    ASSERT_TRUE(res.ok()) << res.error().message;
    EXPECT_TRUE(valid(res.value().shape));
    const double removed = cylinderVolume(20, 10) + cylinderVolume(12, 15) + cylinderVolume(6, 8);
    EXPECT_NEAR(volume(b) - volume(res.value().shape), removed, 1e-6 * removed);
    std::vector<std::string> roles;
    for (const auto& [f, role] : res.value().roles) roles.push_back(role);
    for (const char* want : {"Step1Wall", "Step2Floor", "Step2Wall", "Step3Floor", "Step3Wall", "Bottom"})
        EXPECT_NE(std::find(roles.begin(), roles.end(), want), roles.end()) << want;
    // Сквозное: последняя ступень Ø12 насквозь.
    SteppedHoleParams t;
    t.steps = {{20, 10}, {12, 0}};
    t.end = HoleEnd::Through;
    auto thr = steppedHole(b, topOf(b, 40), gp_Pnt(40, 40, 40), t);
    ASSERT_TRUE(thr.ok()) << thr.error().message;
    const double removedThrough = cylinderVolume(20, 10) + cylinderVolume(12, 30);
    EXPECT_NEAR(volume(b) - volume(thr.value().shape), removedThrough, 1e-6 * removedThrough);
    // Пять ступеней с конусом сверла на дне: 4 цилиндра + остриё (конус 118° у Ø5).
    SteppedHoleParams five;
    five.steps = {{30, 4}, {24, 4}, {18, 4}, {12, 4}, {5, 4}};
    five.drillPoint = true;
    auto fiveRes = steppedHole(b, topOf(b, 40), gp_Pnt(40, 40, 40), five);
    ASSERT_TRUE(fiveRes.ok()) << fiveRes.error().message;
    const double tip = kPi * 2.5 * 2.5 * (2.5 / std::tan(2.0594885173533086 / 2)) / 3.0;
    const double removedFive = 4 * 0 + cylinderVolume(30, 4) + cylinderVolume(24, 4) + cylinderVolume(18, 4) + cylinderVolume(12, 4) +
                               cylinderVolume(5, 4) + tip;
    EXPECT_NEAR(volume(b) - volume(fiveRes.value().shape), removedFive, 1e-6 * removedFive);
    // Ошибки: пустой список, нулевая длина, равные диаметры соседних ступеней.
    EXPECT_FALSE(steppedHole(b, topOf(b, 40), gp_Pnt(40, 40, 40), SteppedHoleParams{}).ok());
    SteppedHoleParams bad;
    bad.steps = {{10, 5}, {10, 5}};
    EXPECT_FALSE(steppedHole(b, topOf(b, 40), gp_Pnt(40, 40, 40), bad).ok());
    bad.steps = {{10, 0}};
    EXPECT_FALSE(steppedHole(b, topOf(b, 40), gp_Pnt(40, 40, 40), bad).ok());
}

// ---------------------------------------------------------------- резьбы

TEST(Holes, PipeParallelTappedHole) {
    const TopoDS_Shape b = box(80, 80, 40);
    TappedHoleParams p;
    p.size = threadSize(ThreadFamily::PipeParallel, "1/2").value();
    p.threadLength = 15;
    p.drillPoint = false;
    auto res = tappedHole(b, topOf(b, 40), gp_Pnt(40, 40, 40), p);
    ASSERT_TRUE(res.ok()) << res.error().message;
    // Отверстие Ø18,631 (d1 ГОСТ 6357) глубиной 15 + 3 * 25,4 / 14.
    const double depth = 15 + 3 * 25.4 / 14.0;
    EXPECT_NEAR(volume(b) - volume(res.value().shape), cylinderVolume(18.631, depth), 1e-6 * cylinderVolume(18.631, depth));
    ASSERT_EQ(res.value().threads.size(), 1u);
    const ThreadSpec& t = res.value().threads.front().thread;
    EXPECT_EQ(t.designation, "G1/2");
    EXPECT_EQ(t.standard, "GOST 6357");
    EXPECT_DOUBLE_EQ(t.nominal, 20.955);
    EXPECT_DOUBLE_EQ(t.length, 15.0);
    EXPECT_EQ(t.taper, 0.0);
    EXPECT_TRUE(t.direction.IsEqual(gp_Dir(0, 0, -1), 1e-9));
    EXPECT_TRUE(t.internal);
    // Атрибуты: taper не пишется у цилиндрической резьбы.
    const auto attrs = threadAttributes(t);
    EXPECT_TRUE(std::none_of(attrs.begin(), attrs.end(), [](const auto& kv) { return kv.first == "thread.taper"; }));
}

TEST(Holes, TaperedThreadHoleHasOneSixteenTaper) {
    const TopoDS_Shape b = box(80, 80, 40);
    TappedHoleParams p;
    p.size = threadSize(ThreadFamily::PipeTaper, "1/2").value();  // Rc1/2
    p.threadLength = 15;
    p.drillPoint = false;
    auto res = tappedHole(b, topOf(b, 40), gp_Pnt(40, 40, 40), p);
    ASSERT_TRUE(res.ok()) << res.error().message;
    EXPECT_TRUE(valid(res.value().shape));
    // Конус от Ø18,631 у входа, сужается 1:16: на глубине depth радиус r0 - depth / 32.
    const double depth = 15 + 3 * 25.4 / 14.0;
    const double r0 = 18.631 / 2, r1 = r0 - depth / 32.0;
    EXPECT_NEAR(volume(b) - volume(res.value().shape), frustum(r0, r1, depth), 1e-6 * frustum(r0, r1, depth));
    // Конусность по измеренной геометрии: tan(полуугол) = 1/32, диаметр на двух сечениях отличается на 1/16 длины.
    const auto cones = conesOf(res.value().shape);
    ASSERT_EQ(cones.size(), 1u);
    const gp_Cone c = cones.front().Cone();
    EXPECT_NEAR(std::tan(std::abs(c.SemiAngle())), 1.0 / 32.0, 1e-12);
    const gp_Pnt axisPoint = c.Location();
    const double z0 = 40.0, z1 = 40.0 - 10.0;
    auto diameterAt = [&](double z) { return 2.0 * std::abs(c.RefRadius() + (z - axisPoint.Z()) * std::tan(c.SemiAngle()) * (c.Axis().Direction().Z())); };
    EXPECT_NEAR(diameterAt(z0) - diameterAt(z1), 10.0 / 16.0, 1e-9);
    // Условная резьба конической стенки.
    ASSERT_EQ(res.value().threads.size(), 1u);
    const ThreadSpec& t = res.value().threads.front().thread;
    EXPECT_EQ(t.designation, "Rc1/2");
    EXPECT_EQ(t.standard, "GOST 6211");
    EXPECT_DOUBLE_EQ(t.taper, 1.0 / 16.0);
    EXPECT_NEAR(t.drill, 18.631, 1e-12);
    // Через атрибуты и обратно: коничность сохраняется.
    auto back = threadFromAttributes(threadAttributes(t));
    ASSERT_TRUE(back.ok());
    EXPECT_DOUBLE_EQ(back.value().taper, 1.0 / 16.0);
    // Сквозная резьба на всю толщину: диаметр на выходе 18,631 - 40 / 16.
    p.end = ThreadEnd::Through;
    p.threadLength = 0;
    auto thr = tappedHole(b, topOf(b, 40), gp_Pnt(40, 40, 40), p);
    ASSERT_TRUE(thr.ok()) << thr.error().message;
    EXPECT_NEAR(volume(b) - volume(thr.value().shape), frustum(r0, r0 - 40.0 / 32.0, 40), 1e-6 * frustum(r0, r0 - 40.0 / 32.0, 40));
    EXPECT_NEAR(thr.value().threads.front().thread.length, 40.0, 1e-6);
}

TEST(Holes, InchTaperAndMetricTaperThreads) {
    const TopoDS_Shape b = box(80, 80, 40);
    // NPT 1/2 (ГОСТ 6111): диаметр у входа d1 = 18,3205.
    TappedHoleParams k;
    k.size = threadSize(ThreadFamily::InchTaper, "1/2").value();
    k.threadLength = 12;
    k.drillPoint = false;
    auto rk = tappedHole(b, topOf(b, 40), gp_Pnt(40, 40, 40), k);
    ASSERT_TRUE(rk.ok()) << rk.error().message;
    const double depthK = 12 + 3 * 25.4 / 14.0;
    const double rk0 = 18.3205 / 2;
    EXPECT_NEAR(volume(b) - volume(rk.value().shape), frustum(rk0, rk0 - depthK / 32.0, depthK), 2e-4 * frustum(rk0, rk0 - depthK / 32.0, depthK));
    EXPECT_EQ(rk.value().threads.front().thread.designation, "K1/2");
    // MK12x1.5 (ГОСТ 25229): d1 = 10,376, левая.
    TappedHoleParams m;
    m.size = threadSize(ThreadFamily::MetricTaper, "12").value();
    m.hand = ThreadHand::Left;
    m.threadLength = 10;
    m.drillPoint = true;
    auto rm = tappedHole(b, topOf(b, 40), gp_Pnt(40, 40, 40), m);
    ASSERT_TRUE(rm.ok()) << rm.error().message;
    EXPECT_EQ(rm.value().threads.front().thread.designation, "MK12x1.5LH");
    EXPECT_EQ(rm.value().threads.front().thread.hand, ThreadHand::Left);
    // Свободный ввод диаметра под резьбу.
    m.drillDiameter = 10.5;
    auto rm2 = tappedHole(b, topOf(b, 40), gp_Pnt(40, 40, 40), m);
    ASSERT_TRUE(rm2.ok());
    EXPECT_NEAR(rm2.value().threads.front().thread.drill, 10.5, 1e-12);
    m.drillDiameter = 12.0;  // не меньше номинала
    EXPECT_FALSE(tappedHole(b, topOf(b, 40), gp_Pnt(40, 40, 40), m).ok());
}

TEST(Holes, TaperedThreadCopiesKeepAttributes) {
    // Две конические резьбовые отверстия; копии seed по переносу находят стенку второго.
    const TopoDS_Shape b = box(100, 60, 40);
    TappedHoleParams p;
    p.size = threadSize(ThreadFamily::PipeTaper, "1/4").value();
    p.threadLength = 8;
    p.drillPoint = false;
    auto first = tappedHole(b, topOf(b, 40), gp_Pnt(25, 30, 40), p);
    ASSERT_TRUE(first.ok()) << first.error().message;
    TopoDS_Face top2 = topOf(first.value().shape, 40);
    auto second = tappedHole(first.value().shape, top2, gp_Pnt(75, 30, 40), p);
    ASSERT_TRUE(second.ok()) << second.error().message;
    gp_Trsf t;
    t.SetTranslation(gp_Vec(50, 0, 0));
    const auto copies = threadCopies({first.value().threads.front().thread}, {t}, second.value().shape);
    ASSERT_EQ(copies.size(), 1u);
    const gp_Pnt c = faceCentroid(copies.front().first);
    EXPECT_NEAR(c.X(), 75, 1e-6);
    auto spec = threadFromAttributes(copies.front().second);
    ASSERT_TRUE(spec.ok());
    EXPECT_EQ(spec.value().designation, "Rc1/4");
    EXPECT_NEAR(spec.value().entry.X(), 75, 1e-9);
}

// ---------------------------------------------------------------- косметическая резьба

TEST(CosmeticThread, ExternalCylinderAndReversedEntry) {
    // Стержень Ø20 высотой 30: наружная резьба M20 (крупный шаг 2,5).
    const TopoDS_Shape rod = BRepPrimAPI_MakeCylinder(10.0, 30.0).Shape();
    const TopoDS_Face side = findFace(rod, [](const TopoDS_Face& f) { return BRepAdaptor_Surface(f).GetType() == GeomAbs_Cylinder; });
    ASSERT_FALSE(side.IsNull());
    CosmeticThreadParams p;
    p.size = threadSize(ThreadFamily::Metric, "20").value();
    auto r = cosmeticThreads(rod, {side}, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    ASSERT_EQ(r.value().size(), 1u);
    const ThreadSpec& t = r.value().front().thread;
    EXPECT_FALSE(t.internal);
    EXPECT_EQ(t.designation, "M20");
    EXPECT_NEAR(t.length, 30.0, 1e-9);
    EXPECT_NEAR(t.drill, 20.0, 1e-9);
    EXPECT_NEAR(t.entry.Z(), 0.0, 1e-9);
    EXPECT_TRUE(t.direction.IsEqual(gp_Dir(0, 0, 1), 1e-9));
    // Вход с другого торца, длина 12.
    p.reversed = true;
    p.length = 12;
    auto rev = cosmeticThreads(rod, {side}, p);
    ASSERT_TRUE(rev.ok());
    EXPECT_NEAR(rev.value().front().thread.entry.Z(), 30.0, 1e-9);
    EXPECT_TRUE(rev.value().front().thread.direction.IsEqual(gp_Dir(0, 0, -1), 1e-9));
    EXPECT_DOUBLE_EQ(rev.value().front().thread.length, 12.0);
    // Ошибки: длина больше грани, диаметр не подходит резьбе, грань не из тела, коническая резьба на цилиндре.
    p.length = 31;
    EXPECT_EQ(cosmeticThreads(rod, {side}, p).error().code, ErrorCode::InvalidInput);
    p.length = 0;
    p.reversed = false;
    p.size = threadSize(ThreadFamily::Metric, "12").value();
    EXPECT_EQ(cosmeticThreads(rod, {side}, p).error().code, ErrorCode::InvalidInput);
    p.size = threadSize(ThreadFamily::PipeTaper, "1/2").value();
    EXPECT_EQ(cosmeticThreads(rod, {side}, p).error().code, ErrorCode::Unsupported);
    p.size = threadSize(ThreadFamily::Metric, "20").value();
    const TopoDS_Shape other = BRepPrimAPI_MakeCylinder(10.0, 30.0).Shape();
    const TopoDS_Face foreign = findFace(other, [](const TopoDS_Face& f) { return BRepAdaptor_Surface(f).GetType() == GeomAbs_Cylinder; });
    EXPECT_EQ(cosmeticThreads(rod, {foreign}, p).error().code, ErrorCode::InvalidInput);
    EXPECT_EQ(cosmeticThreads(rod, {}, p).error().code, ErrorCode::InvalidInput);
}

TEST(CosmeticThread, InternalWallOfExistingHoleAndExternalCone) {
    // Отверстие Ø17,5 (под M20 по ГОСТ: сверло Ø17,5) в плите: стенка - внутренняя резьба.
    const TopoDS_Shape b = box(60, 60, 30);
    HoleParams hp;
    hp.diameter = 17.5;
    hp.end = HoleEnd::Through;
    auto drilled = hole(b, topOf(b, 30), gp_Pnt(30, 30, 30), hp);
    ASSERT_TRUE(drilled.ok());
    const TopoDS_Face wall = findFace(drilled.value().shape, [](const TopoDS_Face& f) { return BRepAdaptor_Surface(f).GetType() == GeomAbs_Cylinder; });
    CosmeticThreadParams p;
    p.size = threadSize(ThreadFamily::Metric, "20").value();
    auto r = cosmeticThreads(drilled.value().shape, {wall}, p);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_TRUE(r.value().front().thread.internal);
    EXPECT_NEAR(r.value().front().thread.drill, 17.5, 1e-9);
    // Конус Ø21 -> Ø19 на высоте 32 (конусность 2 / 32 = 1:16): наружная коническая резьба R1/2.
    const TopoDS_Shape cone = BRepPrimAPI_MakeCone(10.5, 9.5, 32.0).Shape();
    const TopoDS_Face cf = findFace(cone, [](const TopoDS_Face& f) { return BRepAdaptor_Surface(f).GetType() == GeomAbs_Cone; });
    ASSERT_FALSE(cf.IsNull());
    CosmeticThreadParams q;
    q.size = threadSize(ThreadFamily::PipeTaper, "1/2").value();
    auto rc = cosmeticThreads(cone, {cf}, q);
    ASSERT_TRUE(rc.ok()) << rc.error().message;
    const ThreadSpec& t = rc.value().front().thread;
    EXPECT_FALSE(t.internal);
    EXPECT_EQ(t.designation, "R1/2");
    EXPECT_NEAR(t.taper, 1.0 / 16.0, 1e-12);
    EXPECT_NEAR(t.drill, 21.0, 1e-9);
    EXPECT_NEAR(t.entry.Z(), 0.0, 1e-9);
    EXPECT_TRUE(t.direction.IsEqual(gp_Dir(0, 0, 1), 1e-9));
    // Цилиндрическая резьба на конусе - Unsupported; конус с другой конусностью - InvalidInput.
    q.size = threadSize(ThreadFamily::PipeParallel, "1/2").value();
    EXPECT_EQ(cosmeticThreads(cone, {cf}, q).error().code, ErrorCode::Unsupported);
    const TopoDS_Shape steep = BRepPrimAPI_MakeCone(10.5, 5.5, 32.0).Shape();
    const TopoDS_Face sf = findFace(steep, [](const TopoDS_Face& f) { return BRepAdaptor_Surface(f).GetType() == GeomAbs_Cone; });
    q.size = threadSize(ThreadFamily::PipeTaper, "1/2").value();
    EXPECT_EQ(cosmeticThreads(steep, {sf}, q).error().code, ErrorCode::InvalidInput);
}
