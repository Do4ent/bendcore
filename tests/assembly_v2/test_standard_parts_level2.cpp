// Стандартные изделия уровня 2 (docs/assembly/FASTENERS.md, разделы 10–13): размеры моделей
// измеряются по геометрии (габарит, диаметры граней) и сравниваются с рядами, переписанными в
// тест; объёмы — с аналитическими формулами по условным размерам из документации; массы —
// объём × плотность; ссылки сопряжений, грани, BOM, сохранение и загрузка.

#include <bendcore/assembly_v2/bom.hpp>
#include <bendcore/assembly_v2/standard_parts.hpp>

#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepBndLib.hxx>
#include <BRep_Tool.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <gtest/gtest.h>

#include <cmath>
#include <cstdio>
#include <numbers>
#include <string>
#include <vector>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::fasteners;
using bendcore::kernel::ErrorCode;
using bendcore::modeling::ElementKind;
using F = StandardFamily;

namespace {

constexpr double kPi = std::numbers::pi;

double volume(const TopoDS_Shape& s) {
    GProp_GProps p;
    BRepGProp::VolumeProperties(s, p);
    return p.Mass();
}

struct Box {
    double x = 0, y = 0, z = 0, zMin = 0;
};
Box boxOf(const TopoDS_Shape& s) {
    Bnd_Box b;
    BRepBndLib::AddOptimal(s, b, false, false);
    double x0, y0, z0, x1, y1, z1;
    b.Get(x0, y0, z0, x1, y1, z1);
    return {x1 - x0, y1 - y0, z1 - z0, z0};
}

std::vector<TopoDS_Shape> bodies(const TopoDS_Shape& s) {
    std::vector<TopoDS_Shape> out;
    for (TopExp_Explorer ex(s, TopAbs_SOLID); ex.More(); ex.Next()) out.push_back(ex.Current());
    return out;
}

StandardPart make(F family, const std::string& key) {
    auto p = makeStandardPart(family, key);
    EXPECT_TRUE(p.ok()) << key << ": " << (p.ok() ? "" : p.error().message);
    return p.value();
}

BRepAdaptor_Surface face(const StandardPart& p, const std::string& name) {
    auto i = p.elementMap->find(ElementKind::Face, name);
    EXPECT_TRUE(i.has_value()) << p.key << " " << name;
    return BRepAdaptor_Surface(TopoDS::Face(p.elementMap->element(ElementKind::Face, *i)));
}

double radius(const StandardPart& p, const std::string& name) { return face(p, name).Cylinder().Radius(); }

// Угол квадрата r×r без четверти круга, объём его тела вращения; rc0 — радиус вершины угла,
// sign = +1, если тело угла лежит от вершины наружу (угол отверстия), −1 — внутрь.
double corner(double rc0, double r, int sign) {
    return 2 * kPi * (rc0 + sign * (10 - 3 * kPi) / (12 - 3 * kPi) * r) * r * r * (1 - kPi / 4);
}

// Круговой сегмент желоба: площадь и расстояние центра тяжести от центра окружности.
struct Segment {
    double area, offset;
};
Segment segment(double rg, double depth) {
    const double t = 2 * std::acos((rg - depth) / rg);
    return {rg * rg / 2 * (t - std::sin(t)), 4 * rg * std::pow(std::sin(t / 2), 3) / (3 * (t - std::sin(t)))};
}

void checkMass(const StandardPart& p, double formula, double density) {
    EXPECT_NEAR(volume(p.shape), formula, 1e-7 * formula) << p.key;
    EXPECT_NEAR(p.properties.volume, formula, 1e-7 * formula) << p.key;
    EXPECT_NEAR(p.properties.mass, formula * 1e-9 * density, 1e-7 * p.properties.mass) << p.key;
    EXPECT_TRUE(BRepCheck_Analyzer(p.shape).IsValid()) << p.key;
}

void expectDisjoint(const StandardPart& p) {
    const auto s = bodies(p.shape);
    const std::size_t rings = 2;
    for (std::size_t i = 0; i < rings; ++i)
        for (std::size_t k = i + 1; k < s.size(); ++k) {
            BRepAlgoAPI_Common common(s[i], s[k]);
            ASSERT_TRUE(common.IsDone()) << p.key;
            EXPECT_LT(volume(common.Shape()), 1e-9) << p.key << " bodies " << i << " " << k;
        }
}

struct Row {
    const char* key;
    double d, D, B, r;
};

}  // namespace

// ---------------------------------------------------------------- подшипники

TEST(StandardBearings, SelfAligningBallBearings) {
    const std::vector<Row> rows{{"1204", 20, 47, 14, 1},    {"1205", 25, 52, 15, 1},    {"1206", 30, 62, 16, 1},
                                {"1207", 35, 72, 17, 1.1},  {"1208", 40, 80, 18, 1.1},  {"1209", 45, 85, 19, 1.1},
                                {"1210", 50, 90, 20, 1.1},  {"1211", 55, 100, 21, 1.5}, {"1212", 60, 110, 22, 1.5},
                                {"1304", 20, 52, 15, 1.1},  {"1305", 25, 62, 17, 1.1},  {"1306", 30, 72, 19, 1.1},
                                {"1307", 35, 80, 21, 1.5},  {"1308", 40, 90, 23, 1.5},  {"1309", 45, 100, 25, 1.5},
                                {"1310", 50, 110, 27, 2},   {"1311", 55, 120, 29, 2},   {"1312", 60, 130, 31, 2.1}};
    EXPECT_EQ(standardDesignations(F::BallSelfAligning).size(), rows.size());
    for (const Row& t : rows) {
        const StandardPart p = make(F::BallSelfAligning, t.key);
        const Box b = boxOf(p.shape);
        EXPECT_NEAR(b.x, t.D, 1e-6) << t.key;
        EXPECT_NEAR(b.z, t.B, 1e-6) << t.key;
        EXPECT_NEAR(radius(p, "Bearing:Bore"), t.d / 2, 1e-9);
        EXPECT_NEAR(radius(p, "Bearing:Outer"), t.D / 2, 1e-9);
        const double Dw = 0.18 * (t.D - t.d), rc = (t.d + t.D) / 4, e = 0.55 * Dw, a = t.d / 2, A = t.D / 2;
        const double Rs = std::hypot(rc, e) + Dw / 2 + 0.01, rg = 0.52 * Dw, rb = rc - Dw / 2 - 0.01, rs = rc - 0.25 * Dw;
        const Segment sg = segment(rg, rs - rb);
        const int Z = static_cast<int>(std::floor(kPi * 2 * rc / (1.25 * Dw)));
        const double outer = kPi * A * A * t.B - kPi * (Rs * Rs * t.B - t.B * t.B * t.B / 12) - 2 * corner(A, t.r, -1);
        const double inner = kPi * (rs * rs - a * a) * t.B - 2 * corner(a, t.r, 1) - 2 * 2 * kPi * sg.area * (rb + rg - sg.offset);
        EXPECT_EQ(bodies(p.shape).size(), static_cast<std::size_t>(2 + 2 * Z));
        checkMass(p, outer + inner + 2 * Z * kPi * Dw * Dw * Dw / 6, 7810);
        // Наружная дорожка — сфера с центром в середине ширины (самоустановка).
        const BRepAdaptor_Surface s = face(p, "Bearing:OuterRaceway1");
        ASSERT_EQ(s.GetType(), GeomAbs_Sphere);
        EXPECT_NEAR(s.Sphere().Radius(), Rs, 1e-9);
        EXPECT_NEAR(s.Sphere().Location().Z(), t.B / 2, 1e-9);
        EXPECT_EQ(p.properties.designation, std::string("Подшипник ") + t.key + " ГОСТ 5720-75");
    }
    for (const char* k : {"1204", "1212", "1312"}) expectDisjoint(make(F::BallSelfAligning, k));
}

TEST(StandardBearings, DoubleRowCylindricalRollerBearings) {
    const std::vector<Row> rows{{"NN3005", 25, 47, 16, 0.6}, {"NN3006", 30, 55, 19, 1},   {"NN3007", 35, 62, 20, 1},
                                {"NN3008", 40, 68, 21, 1},   {"NN3009", 45, 75, 23, 1},   {"NN3010", 50, 80, 23, 1},
                                {"NN3011", 55, 90, 26, 1.1}, {"NN3012", 60, 95, 26, 1.1}};
    EXPECT_EQ(standardDesignations(F::RollerDoubleRow).size(), rows.size());
    for (const Row& t : rows) {
        const StandardPart p = make(F::RollerDoubleRow, t.key);
        const Box b = boxOf(p.shape);
        EXPECT_NEAR(b.x, t.D, 1e-6) << t.key;
        EXPECT_NEAR(b.z, t.B, 1e-6) << t.key;
        EXPECT_NEAR(radius(p, "Bearing:Bore"), t.d / 2, 1e-9);
        const double Dw = 0.25 * (t.D - t.d), Dpw = (t.d + t.D) / 2, Lw = 0.3 * t.B, a = t.d / 2, A = t.D / 2;
        const double ri = Dpw / 2 - Dw / 2 - 0.01, ro = Dpw / 2 + Dw / 2 + 0.01, rr = Dpw / 2 - 0.25 * Dw, L = Lw + 0.1;
        const int Z = static_cast<int>(std::floor(kPi * Dpw / (1.25 * Dw)));
        const double outer = kPi * (A * A - ro * ro) * t.B - 2 * corner(A, t.r, -1);
        const double inner = kPi * (rr * rr - a * a) * t.B - 2 * kPi * (rr * rr - ri * ri) * L - 2 * corner(a, t.r, 1);
        checkMass(p, outer + inner + 2 * Z * kPi * Dw * Dw / 4 * Lw, 7810);
        EXPECT_NEAR(radius(p, "Bearing:InnerRaceway2"), ri, 1e-9);
        EXPECT_NEAR(radius(p, "Bearing:OuterRaceway1"), ro, 1e-9);
    }
    for (const char* k : {"NN3005", "NN3012"}) expectDisjoint(make(F::RollerDoubleRow, k));
}

TEST(StandardBearings, NeedleRollerBearings) {
    const std::vector<Row> rows{{"NA4904", 20, 37, 17, 0.3}, {"NA4905", 25, 42, 17, 0.3}, {"NA4906", 30, 47, 17, 0.3},
                                {"NA4907", 35, 55, 20, 0.6}, {"NA4908", 40, 62, 22, 0.6}, {"NA4909", 45, 68, 22, 0.6},
                                {"NA4910", 50, 72, 22, 0.6}, {"NA4911", 55, 80, 25, 1},   {"NA4912", 60, 85, 25, 1}};
    EXPECT_EQ(standardDesignations(F::NeedleRoller).size(), rows.size());
    for (const Row& t : rows) {
        const StandardPart p = make(F::NeedleRoller, t.key);
        const Box b = boxOf(p.shape);
        EXPECT_NEAR(b.x, t.D, 1e-6) << t.key;
        EXPECT_NEAR(b.z, t.B, 1e-6) << t.key;
        EXPECT_NEAR(radius(p, "Bearing:Bore"), t.d / 2, 1e-9);
        const double Dw = 0.14 * (t.D - t.d), Dpw = (t.d + t.D) / 2, Lw = 0.7 * t.B, a = t.d / 2, A = t.D / 2;
        const double ri = Dpw / 2 - Dw / 2 - 0.01, ro = Dpw / 2 + Dw / 2 + 0.01, rr = Dpw / 2 + 0.25 * Dw;
        const int Z = static_cast<int>(std::floor(kPi * Dpw / (1.15 * Dw)));
        // Наружное кольцо: прямоугольник до бортов (rr) минус выточка дорожки (ro > rr).
        const double outerRing = kPi * (A * A - rr * rr) * t.B - 2 * corner(A, t.r, -1) - kPi * (ro * ro - rr * rr) * (Lw + 0.1);
        const double inner = kPi * (ri * ri - a * a) * t.B - 2 * corner(a, t.r, 1);
        checkMass(p, outerRing + inner + Z * kPi * Dw * Dw / 4 * Lw, 7810);
        EXPECT_GE(Lw / Dw, 2.5) << "needle is slender " << t.key;
    }
    for (const char* k : {"NA4904", "NA4912"}) expectDisjoint(make(F::NeedleRoller, k));
}

TEST(StandardBearings, ThrustBallBearings) {
    struct T {
        const char *gost, *iso;
        double d, D, H, r;
    };
    const std::vector<T> rows{{"8104", "51104", 20, 35, 10, 0.3}, {"8105", "51105", 25, 42, 11, 0.6},
                              {"8106", "51106", 30, 47, 11, 0.6}, {"8107", "51107", 35, 52, 12, 0.6},
                              {"8108", "51108", 40, 60, 13, 0.6}, {"8109", "51109", 45, 65, 14, 0.6},
                              {"8110", "51110", 50, 70, 14, 0.6}, {"8111", "51111", 55, 78, 16, 0.6},
                              {"8112", "51112", 60, 85, 17, 1},   {"8204", "51204", 20, 40, 14, 0.6},
                              {"8205", "51205", 25, 47, 15, 0.6}, {"8206", "51206", 30, 52, 16, 0.6},
                              {"8207", "51207", 35, 62, 18, 1},   {"8208", "51208", 40, 68, 19, 1},
                              {"8209", "51209", 45, 73, 20, 1},   {"8210", "51210", 50, 78, 22, 1},
                              {"8211", "51211", 55, 90, 25, 1},   {"8212", "51212", 60, 95, 26, 1}};
    EXPECT_EQ(standardDesignations(F::ThrustBall).size(), rows.size());
    for (const T& t : rows) {
        const StandardPart p = make(F::ThrustBall, t.gost);
        EXPECT_EQ(make(F::ThrustBall, t.iso).key, t.gost);
        const Box b = boxOf(p.shape);
        EXPECT_NEAR(b.x, t.D, 1e-6) << t.gost;
        EXPECT_NEAR(b.z, t.H, 1e-6) << t.gost;
        EXPECT_NEAR(radius(p, "Bearing:Bore"), t.d / 2, 1e-9);
        EXPECT_NEAR(radius(p, "Bearing:Outer"), t.D / 2, 1e-9);
        const double Dw = 0.55 * t.H, rc = (t.d + t.D) / 4, h = 0.35 * t.H, rg = 0.52 * Dw;
        const double depth = h - (t.H / 2 - Dw / 2 - 0.01);
        const Segment sg = segment(rg, depth);
        const int Z = static_cast<int>(std::floor(kPi * 2 * rc / (1.15 * Dw)));
        auto washer = [&](double in, double out) {
            return kPi * (out * out - in * in) * h - 2 * kPi * rc * sg.area - corner(in, t.r, 1) - corner(out, t.r, -1);
        };
        checkMass(p, washer(t.d / 2, (t.D - 1) / 2) + washer((t.d + 1) / 2, t.D / 2) + Z * kPi * Dw * Dw * Dw / 6, 7810);
        EXPECT_EQ(p.properties.designation, std::string("Подшипник ") + t.gost + " ГОСТ 7872-89");
        EXPECT_EQ(p.properties.equivalentDesignation, std::string("Подшипник ") + t.iso + " ISO 104");
    }
    for (const char* k : {"8104", "8212"}) expectDisjoint(make(F::ThrustBall, k));
}

// ---------------------------------------------------------------- стопорные кольца

TEST(StandardRings, Circlips) {
    struct C {
        double d1, s, d3, a, b, d5;
    };
    const std::vector<C> shaft{{10, 1, 9.3, 3.3, 1.8, 1.5},     {12, 1, 11, 3.3, 1.8, 1.7},       {14, 1, 12.9, 3.5, 2.1, 1.7},
                               {15, 1, 13.8, 3.6, 2.2, 1.7},    {16, 1, 14.7, 3.7, 2.2, 1.7},     {17, 1, 15.7, 3.8, 2.3, 1.7},
                               {18, 1.2, 16.5, 3.9, 2.4, 2},    {20, 1.2, 18.5, 4, 2.6, 2},       {22, 1.2, 20.5, 4.2, 2.8, 2},
                               {25, 1.2, 23.2, 4.4, 3, 2},      {28, 1.5, 25.9, 4.7, 3.2, 2},     {30, 1.5, 27.9, 5, 3.5, 2},
                               {32, 1.5, 29.6, 5.2, 3.6, 2.5},  {35, 1.5, 32.2, 5.6, 3.9, 2.5},   {40, 1.75, 36.5, 6, 4.4, 2.5},
                               {45, 1.75, 41.5, 6.7, 4.7, 2.5}, {50, 2, 45.8, 6.9, 5.1, 2.5}};
    const std::vector<C> bore{{10, 1, 10.8, 3.2, 1.4, 1.2},    {12, 1, 13, 3.4, 1.7, 1.5},       {14, 1, 15.1, 3.7, 1.9, 1.7},
                              {16, 1, 17.3, 3.8, 2, 1.7},      {18, 1, 19.5, 4.1, 2.2, 2},       {20, 1, 21.5, 4.2, 2.3, 2},
                              {22, 1, 23.5, 4.2, 2.5, 2},      {25, 1.2, 26.9, 4.5, 2.7, 2},     {28, 1.2, 30.1, 4.8, 2.9, 2},
                              {30, 1.2, 32.1, 4.8, 3, 2},      {32, 1.2, 34.4, 5.4, 3.2, 2.5},   {35, 1.5, 37.8, 5.4, 3.4, 2.5},
                              {40, 1.75, 43.5, 5.8, 3.9, 2.5}, {47, 1.75, 50.5, 6.4, 4.4, 2.5},  {50, 2, 54.2, 6.5, 4.6, 2.5}};
    for (const auto& [family, rows, isBore] :
         {std::tuple{F::CirclipShaftDin, &shaft, false}, std::tuple{F::CirclipShaftGost, &shaft, false},
          std::tuple{F::CirclipBoreDin, &bore, true}, std::tuple{F::CirclipBoreGost, &bore, true}}) {
        EXPECT_EQ(standardDesignations(family).size(), rows->size());
        for (const C& t : *rows) {
            char key[16];
            std::snprintf(key, sizeof key, "%g", t.d1);
            const StandardPart p = make(family, key);
            const double R = t.d3 / 2, sign = isBore ? -1 : 1, Rb = R + sign * t.b, Ra = R + sign * t.a;
            const double rc = R + sign * t.a / 2, gap = t.d5 / R, lug = 2 * t.d5 / rc;
            const double area = (2 * kPi - gap) / 2 * std::abs(Rb * Rb - R * R) + lug * std::abs(Ra * Ra - Rb * Rb) -
                                2 * kPi * t.d5 * t.d5 / 4;
            checkMass(p, area * t.s, 7850);
            const Box b = boxOf(p.shape);
            EXPECT_NEAR(b.z, t.s, 1e-6) << key;
            // Свободный диаметр d3 — посадочная грань, ширина b и проушины a — по габариту в
            // направлении −X (напротив зазора).
            EXPECT_NEAR(radius(p, "Circlip:Seat"), R, 1e-9) << key;
            Bnd_Box box;
            BRepBndLib::AddOptimal(p.shape, box, false, false);
            double x0, y0, z0, x1, y1, z1;
            box.Get(x0, y0, z0, x1, y1, z1);
            EXPECT_NEAR(-x0, isBore ? R : R + t.b, 1e-6) << key;
            // Отверстия проушин — диаметр d5.
            EXPECT_NEAR(radius(p, "Circlip:Hole1"), t.d5 / 2, 1e-9) << key;
            EXPECT_NEAR(radius(p, "Circlip:Hole2"), t.d5 / 2, 1e-9) << key;
        }
    }
    EXPECT_EQ(make(F::CirclipShaftDin, "20").properties.designation, "Кольцо 20\xC3\x97""1,2 DIN 471");
    EXPECT_EQ(make(F::CirclipBoreGost, "20").properties.designation, "Кольцо 20 ГОСТ 13943-86");
}

// ---------------------------------------------------------------- уплотнения

TEST(StandardSeals, ORings) {
    const std::vector<std::pair<std::string, std::pair<double, double>>> rows{
        {"10x1.8", {10, 1.8}},     {"17x1.8", {17, 1.8}},   {"14x2.65", {14, 2.65}},  {"22.4x2.65", {22.4, 2.65}},
        {"35.5x2.65", {35.5, 2.65}}, {"20x3.55", {20, 3.55}}, {"50x3.55", {50, 3.55}}, {"40x5.3", {40, 5.3}},
        {"50x5.3", {50, 5.3}}};
    EXPECT_EQ(standardDesignations(F::ORing).size(), 27u);
    for (const std::string& k : standardDesignations(F::ORing)) make(F::ORing, k);
    for (const auto& [key, dd] : rows) {
        const auto [d1, d2] = dd;
        const StandardPart p = make(F::ORing, key);
        const Box b = boxOf(p.shape);
        EXPECT_NEAR(b.x, d1 + 2 * d2, 1e-6) << key;
        EXPECT_NEAR(b.z, d2, 1e-6) << key;
        const double R = (d1 + d2) / 2;
        checkMass(p, 2 * kPi * kPi * R * d2 * d2 / 4, 1300);
    }
    // Знак «×» и десятичная запятая принимаются.
    EXPECT_EQ(make(F::ORing, "20\xC3\x97""3,55").key, "20x3.55");
    EXPECT_EQ(make(F::ORing, "20x3.55").properties.designation, "Кольцо 20\xC3\x97""3,55 ISO 3601-1");
}

TEST(StandardSeals, LipSeals) {
    const std::vector<std::array<double, 3>> rows{{20, 40, 10}, {25, 42, 10}, {25, 47, 10}, {30, 52, 10}, {35, 58, 10},
                                                  {40, 60, 10}, {45, 65, 10}, {50, 70, 10}, {55, 80, 10}, {60, 85, 12}};
    EXPECT_EQ(standardDesignations(F::LipSeal).size(), rows.size());
    for (const auto& [d, D, h] : rows) {
        char key[32];
        std::snprintf(key, sizeof key, "%gx%gx%g", d, D, h);
        const StandardPart p = make(F::LipSeal, key);
        const Box b = boxOf(p.shape);
        EXPECT_NEAR(b.x, D, 1e-6) << key;
        EXPECT_NEAR(b.z, h, 1e-6) << key;
        EXPECT_NEAR(radius(p, "LipSeal:Outer"), D / 2, 1e-9);
        // Теорема Паппа — Гульдена по вершинам профиля.
        const double a = d / 2, A = D / 2, t = (D - d) / 10;
        const std::vector<std::pair<double, double>> v{{A, 0},        {A, h},           {A - t, h},    {A - t, t},       {a + 2 * t, t},
                                                       {a + 2 * t, 0.7 * h}, {a + t, h}, {a, 0.8 * h}, {a + t, 0.45 * h}, {a + t, 0}};
        double moment = 0;
        for (std::size_t i = 0; i < v.size(); ++i) {
            const auto& p0 = v[i];
            const auto& p1 = v[(i + 1) % v.size()];
            moment += (p0.first + p1.first) * (p0.first * p1.second - p1.first * p0.second) / 6;
        }
        checkMass(p, 2 * kPi * std::abs(moment), 1400);
        // Рабочая кромка — на диаметре вала d: ближайшая к оси вершина.
        double minRadius = 1e9;
        for (TopExp_Explorer ex(p.shape, TopAbs_VERTEX); ex.More(); ex.Next()) {
            const gp_Pnt q = BRep_Tool::Pnt(TopoDS::Vertex(ex.Current()));
            minRadius = std::min(minRadius, std::hypot(q.X(), q.Y()));
        }
        EXPECT_NEAR(minRadius, d / 2, 1e-6) << key;
    }
}

// ---------------------------------------------------------------- общее: ссылки, BOM, документ

TEST(StandardParts, CatalogueAndErrors) {
    EXPECT_GE(standardFamilies().size(), 31u);
    for (const StandardFamilyInfo& f : standardFamilies()) {
        EXPECT_FALSE(f.verified) << f.id;
        EXPECT_EQ(standardFamilyFromId(f.id), f.family);
        EXPECT_FALSE(standardDesignations(f.family).empty()) << f.id;
        auto bad = makeStandardPart(f.family, "999999");
        ASSERT_FALSE(bad.ok()) << f.id;
        EXPECT_EQ(bad.error().code, ErrorCode::Unsupported) << f.id;
    }
    EXPECT_FALSE(standardFamilyFromId("nope").has_value());
}

TEST(StandardParts, MateReferencesBomAndReload) {
    const std::vector<std::pair<F, std::string>> parts{
        {F::BallRadial, "205"},          {F::RollerCylindrical, "92206"}, {F::RollerTapered, "7205А"},
        {F::BallSelfAligning, "1205"},   {F::RollerDoubleRow, "NN3006"},  {F::NeedleRoller, "NA4905"},
        {F::ThrustBall, "8105"},         {F::CirclipShaftGost, "25"},     {F::CirclipBoreDin, "47"},
        {F::ORing, "25x3.55"},           {F::LipSeal, "25x42x10"}};
    AssemblyDocument doc;
    std::vector<double> masses;
    double total = 0;
    int x = 0;
    for (const auto& [family, key] : parts) {
        const StandardPart p = make(family, key);
        ASSERT_FALSE(p.mateReferences.empty()) << key;
        EXPECT_EQ(p.mateReferences.front().name, "Ось") << key;
        auto def = addStandardPart(doc, p);
        ASSERT_TRUE(def.ok()) << key;
        const Transform t = Transform::fromTranslation(Vec3(200.0 * x++, 0, 0));
        auto occ = doc.addOccurrence(def.value(), t);
        ASSERT_TRUE(occ.ok()) << key;
        // Ссылка сопряжения разрешается в геометрию (ось и, где есть, опорная плоскость).
        for (const PartMateReference& r : p.mateReferences) {
            auto g = doc.referenceGeometry({occ.value()}, r.name);
            EXPECT_TRUE(g.ok()) << key << " " << r.name;
        }
        masses.push_back(p.properties.mass);
        total += p.properties.mass;
    }
    auto bom = flatBom(doc);
    ASSERT_TRUE(bom.ok()) << bom.error().message;
    ASSERT_EQ(bom.value().rows.size(), parts.size());
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const BomRow& r = bom.value().rows[i];
        EXPECT_EQ(r.quantity, 1);
        ASSERT_TRUE(r.unitMass.has_value()) << r.name;
        EXPECT_NEAR(*r.unitMass, masses[i], 1e-9) << r.name;
        EXPECT_FALSE(r.material.empty());
    }
    EXPECT_NEAR(*bom.value().totalMass, total, 1e-9);

    auto text = doc.toJson();
    ASSERT_TRUE(text.ok()) << text.error().message;
    auto loaded = AssemblyDocument::fromJson(text.value(), LoadOptions{});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    const AssemblyDocument& restored = loaded.value().document;
    auto again = flatBom(restored);
    ASSERT_TRUE(again.ok());
    EXPECT_NEAR(*again.value().totalMass, total, 1e-9);
    for (const Occurrence& o : restored.topLevel()) EXPECT_TRUE(restored.referenceGeometry({o.id}, "Ось").ok());
}
