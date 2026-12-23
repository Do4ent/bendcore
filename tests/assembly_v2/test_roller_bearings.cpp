// Роликовые подшипники ГОСТ 8328 / ISO 15 (N, NU) и ГОСТ 27365 / ISO 355 (docs/assembly/
// FASTENERS.md, раздел 8.7): каталог против таблиц стандартов (переписанных в тест независимо
// от кода), объём каждой модели против формул тел вращения (теорема Паппа — Гульдена для
// профилей колец, объёмы цилиндра и усечённого конуса для роликов), BRepCheck, отсутствие
// пересечений тел внутри подшипника, грани и атрибуты, постановка в опору «корпус —
// подшипник — вал» (степени свободы, касания), сохранение и загрузка.

#include <bendcore/assembly_v2/interference.hpp>
#include <bendcore/assembly_v2/roller_bearings.hpp>

#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepBndLib.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Ax2.hxx>

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>
#include <string>
#include <tuple>
#include <vector>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::fasteners;
using bendcore::kernel::ErrorCode;

namespace {

constexpr double kPi = std::numbers::pi;

double volume(const TopoDS_Shape& s) {
    GProp_GProps p;
    BRepGProp::VolumeProperties(s, p);
    return p.Mass();
}

std::vector<TopoDS_Shape> bodies(const TopoDS_Shape& s) {
    std::vector<TopoDS_Shape> out;
    for (TopExp_Explorer ex(s, TopAbs_SOLID); ex.More(); ex.Next()) out.push_back(ex.Current());
    return out;
}

// ISO 15 серии 02 и 03 (d, D, B, r_s min) для d = 20…60 — радиальные роликовые N2xx, NU2xx,
// N3xx, NU3xx (ГОСТ 8328: 2xxx, 32xxx).
struct Iso15 {
    int code;
    double d, D, B, r;
};
const std::vector<Iso15> kSeries02{{4, 20, 47, 14, 1},   {5, 25, 52, 15, 1},    {6, 30, 62, 16, 1},
                                   {7, 35, 72, 17, 1.1}, {8, 40, 80, 18, 1.1},  {9, 45, 85, 19, 1.1},
                                   {10, 50, 90, 20, 1.1}, {11, 55, 100, 21, 1.5}, {12, 60, 110, 22, 1.5}};
const std::vector<Iso15> kSeries03{{4, 20, 52, 15, 1.1},  {5, 25, 62, 17, 1.1},  {6, 30, 72, 19, 1.1},
                                   {7, 35, 80, 21, 1.5},  {8, 40, 90, 23, 1.5},  {9, 45, 100, 25, 1.5},
                                   {10, 50, 110, 27, 2},  {11, 55, 120, 29, 2},  {12, 60, 130, 31, 2.1}};

// ISO 355 (ГОСТ 27365-87): серия, d, D, T, B, C, r.
struct Iso355 {
    const char* iso;
    const char* gost;
    double d, D, T, B, C, r;
};
const std::vector<Iso355> kIso355{
    {"30204", "7204А", 20, 47, 15.25, 14, 12, 1},   {"30205", "7205А", 25, 52, 16.25, 15, 13, 1},
    {"30206", "7206А", 30, 62, 17.25, 16, 14, 1},   {"30207", "7207А", 35, 72, 18.25, 17, 15, 1.5},
    {"30208", "7208А", 40, 80, 19.75, 18, 16, 1.5}, {"30209", "7209А", 45, 85, 20.75, 19, 16, 1.5},
    {"30210", "7210А", 50, 90, 21.75, 20, 17, 1.5}, {"30211", "7211А", 55, 100, 22.75, 21, 18, 2},
    {"30212", "7212А", 60, 110, 23.75, 22, 19, 2},  {"30304", "7304А", 20, 52, 16.25, 15, 13, 1.5},
    {"30305", "7305А", 25, 62, 18.25, 17, 15, 1.5}, {"30306", "7306А", 30, 72, 20.75, 19, 16, 1.5},
    {"30307", "7307А", 35, 80, 22.75, 21, 18, 2},   {"30308", "7308А", 40, 90, 25.25, 23, 20, 2},
    {"30309", "7309А", 45, 100, 27.25, 25, 22, 2},  {"30310", "7310А", 50, 110, 29.25, 27, 23, 2.5},
    {"30311", "7311А", 55, 120, 31.5, 29, 25, 2.5}, {"30312", "7312А", 60, 130, 33.5, 31, 26, 3},
    {"32204", "7504А", 20, 47, 19.25, 18, 15, 1},   {"32205", "7505А", 25, 52, 19.25, 18, 16, 1},
    {"32206", "7506А", 30, 62, 21.25, 20, 17, 1},   {"32207", "7507А", 35, 72, 24.25, 23, 19, 1.5},
    {"32208", "7508А", 40, 80, 24.75, 23, 19, 1.5}, {"32209", "7509А", 45, 85, 24.75, 23, 19, 1.5},
    {"32210", "7510А", 50, 90, 24.75, 23, 19, 1.5}, {"32211", "7511А", 55, 100, 26.75, 25, 21, 2},
    {"32212", "7512А", 60, 110, 29.75, 28, 24, 2},
};

// Объём тела вращения многоугольного профиля (r, z) со скруглёнными прямыми углами: теорема
// Паппа — Гульдена V = 2π·Σ(площадь · радиус центра тяжести). Многоугольник — формула
// площади и центра тяжести по вершинам (знак обхода не важен); скругление угла радиуса k
// отнимает фигуру «квадрат k×k без четверти круга» площадью k²(1 − π/4) с центром тяжести на
// расстоянии (10 − 3π)/(12 − 3π)·k от вершины вдоль каждой стороны.
struct V {
    double r, z, k = 0;
};
double revolvedVolume(const std::vector<V>& p) {
    double A = 0, Mr = 0;
    for (std::size_t i = 0; i < p.size(); ++i) {
        const V& a = p[i];
        const V& b = p[(i + 1) % p.size()];
        const double c = a.r * b.z - b.r * a.z;
        A += c / 2;
        Mr += (a.r + b.r) * c / 6;
    }
    double M = std::abs(Mr);
    const double off = (10 - 3 * kPi) / (12 - 3 * kPi);
    for (std::size_t i = 0; i < p.size(); ++i) {
        const V& c = p[i];
        if (c.k <= 0) continue;
        const V& a = p[(i + p.size() - 1) % p.size()];
        const V& b = p[(i + 1) % p.size()];
        const double l1 = std::hypot(c.r - a.r, c.z - a.z), l2 = std::hypot(b.r - c.r, b.z - c.z);
        // Центр тяжести вырезаемой фигуры: от вершины назад по входящей стороне и вперёд по выходящей.
        const double rc = c.r - (c.r - a.r) / l1 * off * c.k + (b.r - c.r) / l2 * off * c.k;
        M -= c.k * c.k * (1 - kPi / 4) * rc;
    }
    (void)A;
    return 2 * kPi * M;
}

// Объём модели по формулам (профили колец восстановлены из размеров ряда и условной
// внутренней геометрии; ролики — цилиндр πDw²Lw/4 и усечённый конус πh(R1² + R1R2 + R2²)/3).
double formulaVolume(const RollerBearing& b) {
    const RollerBearingRow& R = b.row;
    const RollerBearingInternals& I = b.internals;
    const double a = R.d / 2, A = R.D / 2, r = R.r;
    double v = 0;
    if (R.type != RollerBearingType::Tapered) {
        const double B = R.B, ri = I.innerRaceway / 2, ro = I.outerRaceway / 2;
        const double z1 = B / 2 - I.Lw / 2 - I.axialGap, z2 = B / 2 + I.Lw / 2 + I.axialGap;
        // Кольца по профилям: внутреннее — прямоугольник до борта минус выточка дорожки;
        // наружное — аналогично. N: наружное гладкое, внутреннее с двумя бортами; NF: у
        // наружного один борт; NU: внутреннее гладкое; NJ: у внутреннего один борт; NUP: тот
        // же борт и приставное упорное кольцо.
        using RT = RollerBearingType;
        const double irr = (R.type == RT::CylindricalN || R.type == RT::CylindricalNF) ? I.Dpw / 2 - 0.25 * I.Dw
                                                                                      : I.Dpw / 2 - 0.25 * I.Dw;
        const double orr = I.Dpw / 2 + 0.25 * I.Dw;
        const double len = z2 - z1;  // длина дорожки между бортами
        // Внутреннее кольцо.
        switch (R.type) {
            case RT::CylindricalNU: v += revolvedVolume({{a, 0, r}, {ri, 0}, {ri, B}, {a, B, r}}); break;
            case RT::CylindricalN:
            case RT::CylindricalNF: v += revolvedVolume({{a, 0, r}, {irr, 0}, {irr, B}, {a, B, r}}) - kPi * (irr * irr - ri * ri) * len; break;
            case RT::CylindricalNJ: v += revolvedVolume({{a, 0, r}, {irr, 0}, {irr, z1}, {ri, z1}, {ri, B}, {a, B, r}}); break;
            case RT::CylindricalNUP: {
                const double zs = z2 - 0.01;  // торец внутреннего кольца перед упорным
                v += revolvedVolume({{a, 0, r}, {irr, 0}, {irr, z1}, {ri, z1}, {ri, zs}, {a, zs}});
                v += revolvedVolume({{a, z2}, {irr, z2}, {irr, B}, {a, B, r}});
                break;
            }
            default: break;
        }
        // Наружное кольцо.
        if (R.type == RT::CylindricalN)
            v += revolvedVolume({{ro, 0}, {A, 0, r}, {A, B, r}, {ro, B}});
        else if (R.type == RT::CylindricalNF)
            v += revolvedVolume({{orr, 0}, {A, 0, r}, {A, B, r}, {ro, B}, {ro, z1}, {orr, z1}});
        else
            v += revolvedVolume({{orr, 0}, {A, 0, r}, {A, B, r}, {orr, B}}) - kPi * (ro * ro - orr * orr) * len;
        v += I.Z * kPi * I.Dw * I.Dw / 4 * I.Lw;
        return v;
    }
    auto cone = [&](double alpha, double z) { return (I.apexZ - z) * std::tan(alpha); };
    const double z0 = R.T - R.C;
    v += revolvedVolume({{cone(I.cupAngle, z0), z0}, {A, z0, r}, {A, R.T, r}, {cone(I.cupAngle, R.T), R.T}});
    v += revolvedVolume({{a, 0, r},
                         {I.bigRibDiameter / 2, 0},
                         {I.bigRibDiameter / 2, I.zBigRib},
                         {cone(I.coneAngle, I.zBigRib), I.zBigRib},
                         {cone(I.coneAngle, I.zSmallRib), I.zSmallRib},
                         {I.smallRibDiameter / 2, I.zSmallRib},
                         {I.smallRibDiameter / 2, R.B},
                         {a, R.B, r}});
    const double t = std::tan(I.rollerHalfAngle), R1 = I.l1 * t, R2 = I.l2 * t, h = I.l2 - I.l1;
    v += I.Z * kPi * h * (R1 * R1 + R1 * R2 + R2 * R2) / 3;
    return v;
}

// Тел колец: у NUP — три (с упорным кольцом).
int rings(const RollerBearing& m) { return m.row.type == RollerBearingType::CylindricalNUP ? 3 : 2; }

std::string gostOf(RollerBearingType type, int series, int code) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%s%d%02d", type == RollerBearingType::CylindricalNU ? "32" : "2", series, code);
    return buf;
}

}  // namespace

// ---------------------------------------------------------------- каталог

TEST(RollerBearingCatalogue, CylindricalRowsMatchIso15) {
    // ГОСТ 8328 (ГОСТ 3189): 2000 — N, 12000 — NF, 32000 — NU, 42000 — NJ, 92000 — NUP.
    const std::vector<std::tuple<RollerBearingType, std::string, std::string>> types{
        {RollerBearingType::CylindricalN, "2", "N"},       {RollerBearingType::CylindricalNU, "32", "NU"},
        {RollerBearingType::CylindricalNF, "12", "NF"},    {RollerBearingType::CylindricalNJ, "42", "NJ"},
        {RollerBearingType::CylindricalNUP, "92", "NUP"}};
    int n = 0;
    for (const auto& [type, prefix, isoPrefix] : types)
        for (int series : {2, 3})
            for (const Iso15& t : series == 2 ? kSeries02 : kSeries03) {
                char tail[8];
                std::snprintf(tail, sizeof tail, "%d%02d", series, t.code);
                const std::string gost = prefix + tail, iso = isoPrefix + tail;
                auto r = rollerBearingRow(gost);
                ASSERT_TRUE(r.ok()) << gost;
                EXPECT_EQ(r.value().iso, iso);
                EXPECT_EQ(r.value().type, type);
                EXPECT_DOUBLE_EQ(r.value().d, t.d) << gost;
                EXPECT_DOUBLE_EQ(r.value().D, t.D) << gost;
                EXPECT_DOUBLE_EQ(r.value().B, t.B) << gost;
                EXPECT_DOUBLE_EQ(r.value().C, t.B);
                EXPECT_DOUBLE_EQ(r.value().T, t.B);
                EXPECT_DOUBLE_EQ(r.value().r, t.r) << gost;
                auto byIso = rollerBearingRow(iso);
                ASSERT_TRUE(byIso.ok()) << iso;
                EXPECT_EQ(byIso.value().number, gost);
                ++n;
            }
    EXPECT_EQ(n, 90);
    EXPECT_FALSE(rollerBearingTableInfo(RollerBearingType::CylindricalNU).verified);
}

TEST(RollerBearingCatalogue, TaperedRowsMatchIso355) {
    for (const Iso355& t : kIso355) {
        auto r = rollerBearingRow(t.gost);
        ASSERT_TRUE(r.ok()) << t.gost;
        EXPECT_EQ(r.value().iso, t.iso);
        EXPECT_EQ(r.value().type, RollerBearingType::Tapered);
        EXPECT_DOUBLE_EQ(r.value().d, t.d);
        EXPECT_DOUBLE_EQ(r.value().D, t.D) << t.iso;
        EXPECT_DOUBLE_EQ(r.value().T, t.T) << t.iso;
        EXPECT_DOUBLE_EQ(r.value().B, t.B) << t.iso;
        EXPECT_DOUBLE_EQ(r.value().C, t.C) << t.iso;
        EXPECT_DOUBLE_EQ(r.value().r, t.r) << t.iso;
        // ISO 322xx совпадает с обозначением ГОСТ 8328 исполнения NU (32204…32212): обозначение
        // ГОСТ имеет приоритет, конический 322xx выбирается по ГОСТ 27365 (7504А…).
        const std::string iso = t.iso;
        if (iso.rfind("322", 0) == 0) EXPECT_EQ(rollerBearingRow(t.iso).value().type, RollerBearingType::CylindricalNU);
        else EXPECT_EQ(rollerBearingRow(t.iso).value().number, t.gost);
    }
    // Латинская «A» — то же обозначение.
    EXPECT_EQ(rollerBearingRow("7205A").value().iso, "30205");
    EXPECT_EQ(rollerBearingNumbers().size(), 90u + kIso355.size());
    for (const char* bad : {"7205", "32213", "NU203", "30213", "6205", ""}) {
        auto r = rollerBearingRow(bad);
        ASSERT_FALSE(r.ok()) << bad;
        EXPECT_EQ(r.error().code, ErrorCode::Unsupported);
    }
    EXPECT_FALSE(rollerBearingTableInfo(RollerBearingType::Tapered).verified);
}

TEST(RollerBearingCatalogue, ConventionalInternals) {
    // NU205: Dw = 0,25·27, Lw = 0,6·15, Dpw = 38,5, Z = ⌊π·38,5/(1,25·6,75)⌋ = 14.
    auto c = rollerBearingInternals(rollerBearingRow("32205").value()).value();
    EXPECT_NEAR(c.Dw, 6.75, 1e-12);
    EXPECT_NEAR(c.Lw, 9.0, 1e-12);
    EXPECT_NEAR(c.Dpw, 38.5, 1e-12);
    EXPECT_EQ(c.Z, 14);
    EXPECT_NEAR(c.outerRaceway - c.innerRaceway, 2 * 6.75 + 2 * 0.02, 1e-12);
    // 7205А: ось ролика проходит через вершину и точку (Dpw/2, T/2) под 12° к оси подшипника.
    auto t = rollerBearingInternals(rollerBearingRow("7205А").value()).value();
    EXPECT_NEAR(t.beta, 12 * kPi / 180, 1e-12);
    EXPECT_NEAR((t.apexZ - 16.25 / 2) * std::tan(t.beta), 38.5 / 2, 1e-9);
    EXPECT_NEAR(t.cupAngle + t.coneAngle, 2 * t.beta, 1e-12);
    EXPECT_NEAR(std::sin(t.gamma) * (t.l1 + t.l2) / 2, 0.22 * 27 / 2, 1e-9);
    EXPECT_NEAR(t.l2 - t.l1, 0.7 * 13, 1e-12);
    // Угол контакта в диапазоне 10…16° — как у каталожных подшипников серии 302.
    EXPECT_GT(t.cupAngle * 180 / kPi, 10);
    EXPECT_LT(t.cupAngle * 180 / kPi, 16);
}

// ---------------------------------------------------------------- модели

TEST(RollerBearingModel, VolumeValidityAndBoundsForTheWholeCatalogue) {
    for (const std::string& n : rollerBearingNumbers()) {
        auto b = makeRollerBearing(n);
        ASSERT_TRUE(b.ok()) << n << ": " << b.error().message;
        const RollerBearing& m = b.value();
        EXPECT_TRUE(BRepCheck_Analyzer(m.shape).IsValid()) << n;
        EXPECT_EQ(bodies(m.shape).size(), static_cast<std::size_t>(rings(m) + m.internals.Z)) << n;
        const double f = formulaVolume(m);
        EXPECT_NEAR(volume(m.shape), f, 1e-7 * f) << n;
        EXPECT_NEAR(m.properties.volume, f, 1e-7 * f) << n;
        EXPECT_NEAR(m.properties.mass, f * 1e-9 * 7810.0, 1e-7 * m.properties.mass) << n;
        Bnd_Box box;
        BRepBndLib::AddOptimal(m.shape, box, false, false);
        double x0, y0, z0, x1, y1, z1;
        box.Get(x0, y0, z0, x1, y1, z1);
        EXPECT_NEAR(x1 - x0, m.row.D, 1e-6) << n;
        EXPECT_NEAR(z0, 0, 1e-6) << n;
        EXPECT_NEAR(z1, m.row.T, 1e-6) << n;
    }
    const RollerBearing nu = makeRollerBearing("32205").value();
    const RollerBearing tp = makeRollerBearing("7205А").value();
    std::printf("[bearing] NU205: V = %.1f mm3, m = %.4f kg; 30205: V = %.1f mm3, m = %.4f kg\n", nu.properties.volume,
                nu.properties.mass, tp.properties.volume, tp.properties.mass);
}

// Тела внутри подшипника не пересекаются (булево пересечение колец с каждым роликом пусто) —
// для крайних типоразмеров каждой серии и исполнения.
TEST(RollerBearingModel, BodiesDoNotIntersect) {
    for (const char* n : {"2204", "2312", "32204", "32312", "12204", "12312", "42204", "42312", "92204", "92312", "7204А", "7312А", "7504А", "7512А"}) {
        const RollerBearing b = makeRollerBearing(n).value();
        const auto s = bodies(b.shape);
        ASSERT_GE(s.size(), 5u);
        const std::size_t first = static_cast<std::size_t>(rings(b));
        for (std::size_t ring = 0; ring < first; ++ring)
            for (std::size_t k = first; k < s.size(); ++k) {
                BRepAlgoAPI_Common common(s[ring], s[k]);
                ASSERT_TRUE(common.IsDone()) << n;
                EXPECT_LT(volume(common.Shape()), 1e-9) << n << " ring " << ring << " roller " << k;
            }
        for (std::size_t i = 0; i < first; ++i)
            for (std::size_t j = i + 1; j < first; ++j) {
                BRepAlgoAPI_Common common(s[i], s[j]);
                EXPECT_LT(volume(common.Shape()), 1e-9) << n << " rings " << i << j;
            }
        // Соседние ролики.
        BRepAlgoAPI_Common rollers(s[first], s[first + 1]);
        EXPECT_LT(volume(rollers.Shape()), 1e-9) << n;
    }
}

TEST(RollerBearingModel, NamedFacesAndAttributes) {
    auto face = [](const RollerBearing& b, const std::string& role) {
        auto i = b.elementMap->find(bendcore::modeling::ElementKind::Face, bearingFaceName(role));
        EXPECT_TRUE(i.has_value()) << role;
        return BRepAdaptor_Surface(TopoDS::Face(b.elementMap->element(bendcore::modeling::ElementKind::Face, *i)));
    };
    const RollerBearing nu = makeRollerBearing("NU206").value();
    EXPECT_EQ(nu.properties.designation, "Подшипник 32206 ГОСТ 8328-75");
    EXPECT_EQ(nu.properties.equivalentDesignation, "Подшипник NU206 ISO 15");
    EXPECT_NEAR(face(nu, bearing_roles::kBore).Cylinder().Radius(), 15, 1e-9);
    EXPECT_NEAR(face(nu, bearing_roles::kOuter).Cylinder().Radius(), 31, 1e-9);
    EXPECT_NEAR(face(nu, bearing_roles::kInnerRaceway).Cylinder().Radius(), (46 - 8 - 0.02) / 2, 1e-9);
    EXPECT_NEAR(face(nu, "OuterShoulder1").Cylinder().Radius(), (46 + 0.5 * 8) / 2, 1e-9);
    EXPECT_NEAR(face(nu, "OuterRibFace2").Plane().Location().Z(), 8 + 0.6 * 16 / 2 + 0.05, 1e-9);
    EXPECT_NEAR(face(nu, "InnerFace2").Plane().Location().Z(), 16, 1e-9);
    EXPECT_EQ(face(nu, "Roller1").GetType(), GeomAbs_Cylinder);
    auto a = bearingOf(*nu.elementMap);
    ASSERT_TRUE(a.has_value());
    EXPECT_EQ(a->type, "cylindrical-roller-nu");
    EXPECT_EQ(a->number, "32206");
    EXPECT_EQ(a->iso, "NU206");
    EXPECT_DOUBLE_EQ(*a->Lw, 0.6 * 16);
    EXPECT_FALSE(a->angle.has_value());

    const RollerBearing n = makeRollerBearing("N306").value();
    EXPECT_EQ(n.properties.designation, "Подшипник 2306 ГОСТ 8328-75");
    EXPECT_NEAR(face(n, "InnerShoulder2").Cylinder().Radius(), (51 - 0.5 * 10.5) / 2, 1e-9);
    EXPECT_EQ(bearingOf(*n.elementMap)->type, "cylindrical-roller-n");

    // NJ206, NUP206, NF206: борта и приставное кольцо — по измерению граней.
    const RollerBearing nj = makeRollerBearing("NJ206").value();
    EXPECT_NEAR(face(nj, "InnerShoulder1").Cylinder().Radius(), (46 - 0.5 * 8) / 2, 1e-9);
    EXPECT_NEAR(face(nj, "InnerRibFace1").Plane().Location().Z(), 8 - 0.6 * 16 / 2 - 0.05, 1e-9);
    EXPECT_FALSE(nj.elementMap->find(bendcore::modeling::ElementKind::Face, bearingFaceName("InnerShoulder2")).has_value());
    const RollerBearing nup = makeRollerBearing("92206").value();
    EXPECT_EQ(nup.properties.equivalentDesignation, "Подшипник NUP206 ISO 15");
    EXPECT_NEAR(face(nup, "InnerRibFace2").Plane().Location().Z(), 8 + 0.6 * 16 / 2 + 0.05, 1e-9);
    EXPECT_NEAR(face(nup, "LooseRibBore").Cylinder().Radius(), 15, 1e-9);
    EXPECT_NEAR(face(nup, "InnerFace2").Plane().Location().Z(), 16, 1e-9);
    EXPECT_EQ(bearingOf(*nup.elementMap)->type, "cylindrical-roller-nup");
    const RollerBearing nf = makeRollerBearing("NF206").value();
    EXPECT_NEAR(face(nf, "OuterShoulder1").Cylinder().Radius(), (46 + 0.5 * 8) / 2, 1e-9);
    EXPECT_FALSE(nf.elementMap->find(bendcore::modeling::ElementKind::Face, bearingFaceName("OuterShoulder2")).has_value());

    const RollerBearing tp = makeRollerBearing("30206").value();
    EXPECT_EQ(tp.properties.designation, "Подшипник 7206А ГОСТ 27365-87");
    EXPECT_EQ(tp.properties.equivalentDesignation, "Подшипник 30206 ISO 355");
    const BRepAdaptor_Surface cup = face(tp, bearing_roles::kOuterRaceway);
    ASSERT_EQ(cup.GetType(), GeomAbs_Cone);
    EXPECT_NEAR(std::abs(cup.Cone().SemiAngle()), tp.internals.cupAngle, 1e-9);
    EXPECT_NEAR(std::abs(face(tp, bearing_roles::kInnerRaceway).Cone().SemiAngle()), tp.internals.coneAngle, 1e-9);
    EXPECT_NEAR(face(tp, "OuterFace1").Plane().Location().Z(), 17.25 - 14, 1e-9);
    EXPECT_NEAR(face(tp, "OuterFace2").Plane().Location().Z(), 17.25, 1e-9);
    EXPECT_NEAR(face(tp, "InnerFace2").Plane().Location().Z(), 16, 1e-9);
    EXPECT_EQ(face(tp, "Roller1").GetType(), GeomAbs_Cone);
    auto ta = bearingOf(*tp.elementMap);
    ASSERT_TRUE(ta.has_value());
    EXPECT_EQ(ta->type, "tapered-roller");
    EXPECT_DOUBLE_EQ(*ta->T, 17.25);
    EXPECT_DOUBLE_EQ(*ta->C, 14);
    EXPECT_NEAR(*ta->angle, tp.internals.cupAngle * 180 / kPi, 1e-7);  // 10 значащих цифр атрибута
    // Повреждённый необязательный ключ — ошибка разбора.
    auto attrs = bearingAttributes(*ta);
    for (auto& [k, v] : attrs)
        if (k == "bearing.T") v = "x";
    auto bad = bearingFromAttributes(attrs);
    ASSERT_FALSE(bad.ok());
    EXPECT_EQ(bad.error().code, ErrorCode::InvalidInput);
    // Каждая грань несёт атрибуты.
    for (const auto& rec : tp.elementMap->records(bendcore::modeling::ElementKind::Face))
        EXPECT_TRUE(bearingFromAttributes(rec.attributes).ok());
}

// ---------------------------------------------------------------- вставка в сборку

namespace {

// Опора «корпус — подшипник — вал»: корпус с расточкой ⌀D глубиной T и уступом z = T
// (отверстие ⌀D − 8 дальше), вал ⌀d с заплечиком ⌀d + 5 (z ≤ 0). Сопряжения: наружная
// поверхность — соосность с расточкой, широкий торец наружного кольца (OuterFace2, z = T) —
// с уступом; отверстие — с валом, InnerFace1 (z = 0) — с заплечиком.
void checkSupport(const std::string& number) {
    SCOPED_TRACE(number);
    const RollerBearing brg = makeRollerBearing(number).value();
    const double D = brg.row.D, d = brg.row.d, T = brg.row.T;
    AssemblyDocument doc("Опора");
    TopoDS_Shape housing = BRepPrimAPI_MakeBox(gp_Pnt(-D, -D, 0), 2 * D, 2 * D, T + 10).Shape();
    housing = BRepAlgoAPI_Cut(housing, BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, -1), gp::DZ()), D / 2, T + 1).Shape()).Shape();
    housing = BRepAlgoAPI_Cut(housing, BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, T - 1), gp::DZ()), D / 2 - 4, 12).Shape()).Shape();
    const DefinitionId hd = doc.addPart("Корпус", {housing, nullptr}, {"К-01", "Корпус", "СЧ 20", 7200}).value();
    const OccurrenceId ho = doc.addOccurrence(hd, Transform::identity()).value();
    ASSERT_TRUE(doc.setFixed(ho, true).ok());
    const DefinitionId bd = addBearingPart(doc, brg).value();
    // Подшипник вставлен со смещением: положение находит решатель.
    Transform off = Transform::identity();
    off.position = Vec3(1.5, -2.0, 3.0);
    const OccurrenceId bo = doc.addOccurrence(bd, off).value();
    TopoDS_Shape shaft = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, 0), gp::DZ()), d / 2, T + 30).Shape();
    shaft = BRepAlgoAPI_Fuse(shaft, BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, -8), gp::DZ()), d / 2 + 2.5, 8).Shape()).Shape();
    const DefinitionId sd = doc.addPart("Вал", {shaft, nullptr}, {"В-01", "Вал", "Сталь 45", 7850}).value();
    Transform soff = Transform::identity();
    soff.position = Vec3(-1.0, 0.5, -4.0);
    const OccurrenceId so = doc.addOccurrence(sd, soff).value();

    auto faceOf = [&](DefinitionId def, OccurrenceId occ, auto pred) {
        const Definition& dd = doc.definition(def);
        for (TopExp_Explorer ex(dd.shape, TopAbs_FACE); ex.More(); ex.Next()) {
            const TopoDS_Face f = TopoDS::Face(ex.Current());
            if (pred(BRepAdaptor_Surface(f), f)) return GeometryRef{{occ}, ElementRef::face(*dd.topology->faceIndex(f)), EntityUse::Auto};
        }
        ADD_FAILURE() << "face not found";
        return GeometryRef{};
    };
    auto area = [](const TopoDS_Face& f) {
        GProp_GProps p;
        BRepGProp::SurfaceProperties(f, p);
        return p.Mass();
    };
    const GeometryRef bore = faceOf(hd, ho, [&](const BRepAdaptor_Surface& s, const TopoDS_Face&) {
        return s.GetType() == GeomAbs_Cylinder && std::abs(s.Cylinder().Radius() - D / 2) < 1e-9;
    });
    const GeometryRef step = faceOf(hd, ho, [&](const BRepAdaptor_Surface& s, const TopoDS_Face& f) {
        return s.GetType() == GeomAbs_Plane && std::abs(s.Plane().Location().Z() - T) < 1e-9 &&
               std::abs(area(f) - kPi * (D * D / 4 - (D / 2 - 4) * (D / 2 - 4))) < 1e-6;
    });
    const GeometryRef seat = faceOf(sd, so, [&](const BRepAdaptor_Surface& s, const TopoDS_Face&) {
        return s.GetType() == GeomAbs_Cylinder && std::abs(s.Cylinder().Radius() - d / 2) < 1e-9;
    });
    const GeometryRef shoulder = faceOf(sd, so, [&](const BRepAdaptor_Surface& s, const TopoDS_Face& f) {
        return s.GetType() == GeomAbs_Plane && std::abs(s.Plane().Location().Z()) < 1e-9 &&
               std::abs(area(f) - kPi * ((d / 2 + 2.5) * (d / 2 + 2.5) - d * d / 4)) < 1e-6;
    });
    auto named = [](OccurrenceId o, const std::string& name) {
        return GeometryRef{{o}, ElementRef::named(bendcore::modeling::ElementKind::Face, bearingFaceName(name)), EntityUse::Auto};
    };
    ASSERT_TRUE(doc.addMate(MateSpec::concentric(named(bo, bearing_roles::kOuter), bore)).ok());
    ASSERT_TRUE(doc.addMate(MateSpec::coincident(named(bo, "OuterFace2"), step, Alignment::AntiAligned)).ok());
    ASSERT_TRUE(doc.addMate(MateSpec::concentric(seat, named(bo, bearing_roles::kBore))).ok());
    ASSERT_TRUE(doc.addMate(MateSpec::coincident(shoulder, named(bo, "InnerFace1"), Alignment::AntiAligned)).ok());
    auto solved = doc.solve();
    ASSERT_TRUE(solved.ok()) << solved.error().message;
    EXPECT_TRUE(solved.value().success);
    EXPECT_LT(solved.value().residualNorm, 1e-9);
    EXPECT_EQ(solved.value().totalDof, 2);  // поворот подшипника и вала вокруг оси
    for (OccurrenceId o : {bo, so}) {
        const Vec3 p = doc.findOccurrence(o)->placement.position;
        EXPECT_NEAR(p.norm(), 0, 1e-7);
    }
    auto inter = checkInterference(doc);
    ASSERT_TRUE(inter.ok()) << inter.error().message;
    int touching = 0;
    for (const InterferencePair& p : inter.value().pairs) {
        EXPECT_EQ(p.kind, ContactKind::Touching) << p.volume;
        ++touching;
    }
    EXPECT_EQ(touching, 2);

    auto json = doc.toJson();
    ASSERT_TRUE(json.ok()) << json.error().message;
    auto loaded = AssemblyDocument::fromJson(json.value(), {});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    const Definition* bdef = nullptr;
    for (const Definition& dd : loaded.value().document.definitions())
        if (dd.name == brg.properties.designation) bdef = &dd;
    ASSERT_NE(bdef, nullptr);
    auto a = bearingOf(*bdef->elementMap);
    ASSERT_TRUE(a.has_value());
    EXPECT_EQ(a->designation, brg.properties.designation);
    EXPECT_EQ(a->T, brg.attributes.T);
    EXPECT_EQ(bdef->properties.sectionCut, std::optional<bool>(true));
    EXPECT_EQ(bdef->properties.material, "Сталь ШХ15 ГОСТ 801-78");
    auto again = loaded.value().document.solve();
    ASSERT_TRUE(again.ok());
    EXPECT_EQ(again.value().totalDof, 2);
}

}  // namespace

TEST(RollerBearingAssembly, CylindricalNUInHousing) { checkSupport("32205"); }
TEST(RollerBearingAssembly, CylindricalNInHousing) { checkSupport("2306"); }
TEST(RollerBearingAssembly, TaperedInHousing) { checkSupport("7205А"); }
TEST(RollerBearingAssembly, TaperedWideInHousing) { checkSupport("7508А"); }
