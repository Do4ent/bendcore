// Роликовые подшипники: радиальные с короткими цилиндрическими роликами ГОСТ 8328-75 / ISO 15
// (исполнения N, NU; серии 2, 3) и конические однорядные ГОСТ 27365-87 / ISO 355 (серии 302,
// 303, 322) — каталог и модели (docs/assembly/FASTENERS.md, раздел 8.7).

#include <bendcore/assembly_v2/roller_bearings.hpp>

#include "part_model.hpp"

#include <BRepPrimAPI_MakeCone.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRep_Builder.hxx>
#include <Standard_Failure.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Ax2.hxx>

#include <cmath>
#include <numbers>

namespace bendcore::assembly_v2::fasteners {

using kernel::ErrorCode;
using namespace detail;

namespace {

constexpr const char* kCyrA = "\xD0\x90";  // «А» — суффикс обозначений ГОСТ 27365

// ISO 355 / ГОСТ 27365-87: d, D, T, B, C, r_s min (r кольца и чашки одинаковы в модели).
struct TaperedRow {
    int code;  // две последние цифры: 04…12
    double D, T, B, C, r;
};

const std::vector<std::pair<int, std::vector<TaperedRow>>>& taperedCatalogue() {
    static const std::vector<std::pair<int, std::vector<TaperedRow>>> t{
        {302,
         {{4, 47, 15.25, 14, 12, 1},
          {5, 52, 16.25, 15, 13, 1},
          {6, 62, 17.25, 16, 14, 1},
          {7, 72, 18.25, 17, 15, 1.5},
          {8, 80, 19.75, 18, 16, 1.5},
          {9, 85, 20.75, 19, 16, 1.5},
          {10, 90, 21.75, 20, 17, 1.5},
          {11, 100, 22.75, 21, 18, 2},
          {12, 110, 23.75, 22, 19, 2}}},
        {303,
         {{4, 52, 16.25, 15, 13, 1.5},
          {5, 62, 18.25, 17, 15, 1.5},
          {6, 72, 20.75, 19, 16, 1.5},
          {7, 80, 22.75, 21, 18, 2},
          {8, 90, 25.25, 23, 20, 2},
          {9, 100, 27.25, 25, 22, 2},
          {10, 110, 29.25, 27, 23, 2.5},
          {11, 120, 31.5, 29, 25, 2.5},
          {12, 130, 33.5, 31, 26, 3}}},
        {322,
         {{4, 47, 19.25, 18, 15, 1},
          {5, 52, 19.25, 18, 16, 1},
          {6, 62, 21.25, 20, 17, 1},
          {7, 72, 24.25, 23, 19, 1.5},
          {8, 80, 24.75, 23, 19, 1.5},
          {9, 85, 24.75, 23, 19, 1.5},
          {10, 90, 24.75, 23, 19, 1.5},
          {11, 100, 26.75, 25, 21, 2},
          {12, 110, 29.75, 28, 24, 2}}},
    };
    return t;
}

constexpr int kFirstCode = 4, kLastCode = 12;  // d = 20…60

// Серия ГОСТ 27365 по серии ISO 355: 302 → 72, 303 → 73, 322 → 75.
int gostTaperedSeries(int iso) { return iso == 302 ? 72 : iso == 303 ? 73 : 75; }

std::string two(int code) {
    char buf[8];
    std::snprintf(buf, sizeof buf, "%02d", code);
    return buf;
}

// ГОСТ 3189: тип по конструкции (цифры перед серией) ↔ обозначение ISO.
struct CylCodes {
    const char* gost;
    const char* iso;
};
const CylCodes& cylindricalCodes(RollerBearingType type) {
    static const CylCodes n{"2", "N"}, nu{"32", "NU"}, nf{"12", "NF"}, nj{"42", "NJ"}, nup{"92", "NUP"};
    switch (type) {
        case RollerBearingType::CylindricalNU: return nu;
        case RollerBearingType::CylindricalNF: return nf;
        case RollerBearingType::CylindricalNJ: return nj;
        case RollerBearingType::CylindricalNUP: return nup;
        default: return n;
    }
}

// Борта: наружного кольца два у NU, NJ, NUP, один у NF; внутреннего два у N, NF, NUP, один у NJ.
bool outerTwoRibs(RollerBearingType t) {
    return t == RollerBearingType::CylindricalNU || t == RollerBearingType::CylindricalNJ || t == RollerBearingType::CylindricalNUP;
}
bool innerTwoRibs(RollerBearingType t) {
    return t == RollerBearingType::CylindricalN || t == RollerBearingType::CylindricalNF;
}

std::vector<RollerBearingRow> allRows() {
    std::vector<RollerBearingRow> out;
    using RT = RollerBearingType;
    for (RollerBearingType type : {RT::CylindricalN, RT::CylindricalNU, RT::CylindricalNF, RT::CylindricalNJ, RT::CylindricalNUP})
        for (int series : {2, 3})
            for (int code = kFirstCode; code <= kLastCode; ++code) {
                // Размеры ISO 15 серий 02/03 общие для радиальных подшипников (как 62xx/63xx).
                auto ball = ballBearingRow(series * 100 + code);
                if (!ball) continue;
                RollerBearingRow r;
                r.type = type;
                r.series = series;
                const std::string tail = std::to_string(series) + two(code);
                const auto& codes = cylindricalCodes(type);
                r.number = codes.gost + tail;
                r.iso = codes.iso + tail;
                r.d = ball.value().d;
                r.D = ball.value().D;
                r.B = r.C = r.T = ball.value().B;
                r.r = ball.value().r;
                out.push_back(r);
            }
    for (const auto& [series, rows] : taperedCatalogue())
        for (const TaperedRow& t : rows) {
            RollerBearingRow r;
            r.type = RollerBearingType::Tapered;
            r.series = series;
            r.number = std::to_string(gostTaperedSeries(series)) + two(t.code) + kCyrA;
            r.iso = std::to_string(series) + two(t.code);
            r.d = 5.0 * t.code;
            r.D = t.D;
            r.T = t.T;
            r.B = t.B;
            r.C = t.C;
            r.r = t.r;
            out.push_back(r);
        }
    return out;
}

std::string numbersText() {
    std::string s;
    for (const std::string& n : rollerBearingNumbers()) s += (s.empty() ? "" : ", ") + n;
    return s;
}

bool tapered(const RollerBearingRow& row) { return row.type == RollerBearingType::Tapered; }

const char* standardOf(const RollerBearingRow& row) { return tapered(row) ? "ГОСТ 27365-87" : "ГОСТ 8328-75"; }
const char* isoStandardOf(const RollerBearingRow& row) { return tapered(row) ? "ISO 355" : "ISO 15"; }
const char* typeOf(const RollerBearingRow& row) {
    switch (row.type) {
        case RollerBearingType::CylindricalN: return "cylindrical-roller-n";
        case RollerBearingType::CylindricalNU: return "cylindrical-roller-nu";
        case RollerBearingType::Tapered: return "tapered-roller";
        case RollerBearingType::CylindricalNF: return "cylindrical-roller-nf";
        case RollerBearingType::CylindricalNJ: return "cylindrical-roller-nj";
        case RollerBearingType::CylindricalNUP: return "cylindrical-roller-nup";
    }
    return "";
}

std::string designationOf(const RollerBearingRow& row) { return "Подшипник " + row.number + " " + standardOf(row); }

// Условные коэффициенты внутренней геометрии (не табличные).
constexpr double kCylRollerRatio = 0.25;   // Dw = 0,25·(D − d)
constexpr double kCylLengthRatio = 0.6;    // Lw = 0,6·B
constexpr double kCylSpacing = 1.25;       // шаг роликов по окружности Dpw — 1,25·Dw
constexpr double kCylRib = 0.25;           // борт до Dpw/2 ∓ 0,25·Dw
constexpr double kTapBeta = 12.0;          // наклон оси ролика, °
constexpr double kTapRollerRatio = 0.22;   // Dw = 0,22·(D − d)
constexpr double kTapLengthRatio = 0.7;    // Lw = 0,7·C
constexpr double kTapBigRib = 0.35;        // высота большого борта над дорожкой, ·Dw
constexpr double kTapSmallRib = 0.2;       // малого
constexpr double kTapSpacing = 1.1;        // зазор между большими торцами соседних роликов
constexpr double kClearance = 0.02;        // радиальный зазор, мм (сумма по двум дорожкам)
constexpr double kAxialGap = 0.05;         // зазор торец ролика — борт, мм
constexpr double kLooseRingGap = 0.01;     // зазор внутреннее кольцо — упорное кольцо NUP, мм

bool near(double a, double b) { return std::abs(a - b) <= 1e-6 * std::max(1.0, std::abs(b)); }

double polarAngle(const gp_Pnt& p) {
    double a = std::atan2(p.Y(), p.X());
    if (a < -1e-9) a += 2 * std::numbers::pi;
    return a;
}

// Наружное кольцо цилиндрического: r ∈ [дорожка (или борта), D/2], скругления наружных кромок.
// Два борта (NU, NJ, NUP), один борт у торца z = 0 (NF) или без бортов (N).
TopoDS_Shape cylOuterRing(const RollerBearingRow& R, const RollerBearingInternals& I) {
    const double A = R.D / 2, ro = I.outerRaceway / 2, B = R.B, r = R.r;
    const double z1 = B / 2 - I.Lw / 2 - I.axialGap, z2 = B / 2 + I.Lw / 2 + I.axialGap;
    if (R.type == RollerBearingType::CylindricalN)
        return revolveProfile({{ro, 0}, {A, 0, r}, {A, B, r}, {ro, B}}, "bearing outer ring");
    if (R.type == RollerBearingType::CylindricalNF) {
        const double rr = I.secondRibDiameter / 2;
        return revolveProfile({{rr, 0}, {A, 0, r}, {A, B, r}, {ro, B}, {ro, z1}, {rr, z1}}, "bearing outer ring");
    }
    const double rr = I.ribDiameter / 2;
    return revolveProfile({{rr, 0}, {A, 0, r}, {A, B, r}, {rr, B}, {rr, z2}, {ro, z2}, {ro, z1}, {rr, z1}}, "bearing outer ring");
}

// Внутреннее кольцо цилиндрического: r ∈ [d/2, дорожка (или борта)], скругления кромок отверстия.
// Два борта (N, NF), один борт у z = 0 (NJ), без бортов (NU); NUP — кольцо с одним бортом,
// укороченное до торца упорного кольца (cylLooseRing).
TopoDS_Shape cylInnerRing(const RollerBearingRow& R, const RollerBearingInternals& I) {
    const double a = R.d / 2, ri = I.innerRaceway / 2, B = R.B, r = R.r;
    const double z1 = B / 2 - I.Lw / 2 - I.axialGap, z2 = B / 2 + I.Lw / 2 + I.axialGap;
    if (R.type == RollerBearingType::CylindricalNU)
        return revolveProfile({{a, 0, r}, {ri, 0}, {ri, B}, {a, B, r}}, "bearing inner ring");
    if (R.type == RollerBearingType::CylindricalNJ) {
        const double rr = I.secondRibDiameter / 2;
        return revolveProfile({{a, 0, r}, {rr, 0}, {rr, z1}, {ri, z1}, {ri, B}, {a, B, r}}, "bearing inner ring");
    }
    if (R.type == RollerBearingType::CylindricalNUP) {
        const double rr = I.secondRibDiameter / 2, zs = z2 - I.looseRingGap;
        return revolveProfile({{a, 0, r}, {rr, 0}, {rr, z1}, {ri, z1}, {ri, zs}, {a, zs}}, "bearing inner ring");
    }
    const double rr = I.ribDiameter / 2;
    return revolveProfile({{a, 0, r}, {rr, 0}, {rr, z1}, {ri, z1}, {ri, z2}, {rr, z2}, {rr, B}, {a, B, r}}, "bearing inner ring");
}

// Приставное упорное кольцо NUP: z ∈ [z2, B].
TopoDS_Shape cylLooseRing(const RollerBearingRow& R, const RollerBearingInternals& I) {
    const double a = R.d / 2, rr = I.secondRibDiameter / 2, z2 = R.B / 2 + I.Lw / 2 + I.axialGap;
    return revolveProfile({{a, z2}, {rr, z2}, {rr, R.B}, {a, R.B, R.r}}, "bearing thrust collar");
}

// Радиус конуса с вершиной (0, apexZ) и половиной угла alpha на высоте z.
double coneRadius(const RollerBearingInternals& I, double alpha, double z) { return (I.apexZ - z) * std::tan(alpha); }

// Наружное кольцо конического: z ∈ [T − C, T], дорожка — конус αo, скругления наружных кромок.
TopoDS_Shape cupRing(const RollerBearingRow& R, const RollerBearingInternals& I) {
    const double A = R.D / 2, z0 = R.T - R.C, z1 = R.T;
    return revolveProfile({{coneRadius(I, I.cupAngle, z0), z0}, {A, z0, R.r}, {A, z1, R.r}, {coneRadius(I, I.cupAngle, z1), z1}},
                          "bearing cup");
}

// Внутреннее кольцо конического: z ∈ [0, B], большой борт у широкого торца z = 0, дорожка —
// конус αi между бортами, малый борт до z = B, скругления кромок отверстия.
TopoDS_Shape coneRing(const RollerBearingRow& R, const RollerBearingInternals& I) {
    const double a = R.d / 2, B = R.B, zb = I.zBigRib, zs = I.zSmallRib;
    const double rb = I.bigRibDiameter / 2, rs = I.smallRibDiameter / 2;
    return revolveProfile({{a, 0, R.r},
                           {rb, 0},
                           {rb, zb},
                           {coneRadius(I, I.coneAngle, zb), zb},
                           {coneRadius(I, I.coneAngle, zs), zs},
                           {rs, zs},
                           {rs, B},
                           {a, B, R.r}},
                          "bearing cone");
}

TopoDS_Shape cylRoller(const RollerBearingRow& R, const RollerBearingInternals& I, double phi) {
    const gp_Pnt base(I.Dpw / 2 * std::cos(phi), I.Dpw / 2 * std::sin(phi), R.B / 2 - I.Lw / 2);
    BRepPrimAPI_MakeCylinder c(gp_Ax2(base, gp::DZ()), I.Dw / 2, I.Lw);
    c.Build();
    if (!c.IsDone()) partFail(ErrorCode::OperationFailed, "bearing roller failed");
    return c.Shape();
}

TopoDS_Shape taperedRoller(const RollerBearingInternals& I, double phi) {
    const gp_Dir u(std::sin(I.beta) * std::cos(phi), std::sin(I.beta) * std::sin(phi), -std::cos(I.beta));
    const gp_Pnt apex(0, 0, I.apexZ);
    const gp_Pnt small = apex.Translated(gp_Vec(u) * I.l1);
    const double t = std::tan(I.rollerHalfAngle);
    BRepPrimAPI_MakeCone c(gp_Ax2(small, u), I.l1 * t, I.l2 * t, I.l2 - I.l1);
    c.Build();
    if (!c.IsDone()) partFail(ErrorCode::OperationFailed, "bearing roller failed");
    return c.Shape();
}

kernel::Result<RollerBearingInternals> thin(const RollerBearingRow& row) {
    return kernel::Result<RollerBearingInternals>::failure(ErrorCode::InvalidInput,
                                                           "bearing " + row.number + ": rings are too thin for the raceways");
}

}  // namespace

std::vector<std::string> rollerBearingNumbers() {
    std::vector<std::string> out;
    for (const RollerBearingRow& r : allRows()) out.push_back(r.number);
    return out;
}

kernel::Result<RollerBearingRow> rollerBearingRow(const std::string& designation) {
    std::string key = designation;
    // «7205A» латиницей — то же, что «7205А».
    if (!key.empty() && key.back() == 'A') key = key.substr(0, key.size() - 1) + kCyrA;
    // Сначала обозначения ГОСТ, затем ISO: ISO 322xx (конические) совпадает с ГОСТ 8328
    // 32204…32212 (NU) — приоритет у ГОСТ, конический 322xx — по ГОСТ 27365 «7504А…».
    const std::vector<RollerBearingRow> rows = allRows();
    for (const RollerBearingRow& r : rows)
        if (r.number == key) return r;
    for (const RollerBearingRow& r : rows)
        if (r.iso == designation) return r;
    return kernel::Result<RollerBearingRow>::failure(ErrorCode::Unsupported, "roller bearing " + designation +
                                                                                 " is not in the catalogue (GOST 8328, GOST 27365: " +
                                                                                 numbersText() + ")");
}

BearingTableInfo rollerBearingTableInfo(RollerBearingType type) {
    if (type == RollerBearingType::Tapered)
        return {"ГОСТ 27365-87 / ISO 355",
                "ISO 355 (серии 302, 303, 322; d, D, T, B, C, r_s min) по памяти; ГОСТ 27365-87 — те же размеры для 7200А, "
                "7300А, 7500А",
                "требует сверки с официальным изданием (T, B, C, r и соответствие серий 72/73/75 ↔ 302/303/322)", false};
    return {"ГОСТ 8328-75 / ISO 15",
            "ISO 15 (серии размеров 02, 03; d, D, B, r_s min — общие с шариковыми 62xx, 63xx) по памяти; обозначения "
            "ГОСТ 8328: 2000 — N, 32000 — NU",
            "требует сверки с официальным изданием (r и r1 колец без бортов, соответствие типов 2000/32000 ↔ N/NU)", false};
}

kernel::Result<RollerBearingInternals> rollerBearingInternals(const RollerBearingRow& row) {
    RollerBearingInternals I;
    I.Dpw = (row.d + row.D) / 2;
    I.clearance = kClearance;
    I.axialGap = kAxialGap;
    if (!tapered(row)) {
        I.Dw = kCylRollerRatio * (row.D - row.d);
        I.Lw = kCylLengthRatio * row.B;
        I.Z = static_cast<int>(std::floor(std::numbers::pi * I.Dpw / (kCylSpacing * I.Dw)));
        I.innerRaceway = I.Dpw - I.Dw - I.clearance;
        I.outerRaceway = I.Dpw + I.Dw + I.clearance;
        const double innerRib = I.Dpw - 2 * kCylRib * I.Dw, outerRib = I.Dpw + 2 * kCylRib * I.Dw;
        using RT = RollerBearingType;
        I.ribDiameter = innerTwoRibs(row.type) && row.type != RT::CylindricalNUP ? innerRib : outerRib;
        if (row.type == RT::CylindricalNF) I.secondRibDiameter = outerRib;
        if (row.type == RT::CylindricalNJ || row.type == RT::CylindricalNUP) I.secondRibDiameter = innerRib;
        if (row.type == RT::CylindricalNUP) I.looseRingGap = kLooseRingGap;
        const double rib = (row.B - I.Lw) / 2 - I.axialGap;  // ширина борта
        if (!(I.innerRaceway / 2 - row.d / 2 > row.r) || !(row.D / 2 - I.outerRaceway / 2 > row.r) || !(rib > 0.1 * row.B) || I.Z < 3)
            return thin(row);
        return I;
    }
    I.Dw = kTapRollerRatio * (row.D - row.d);
    I.Lw = kTapLengthRatio * row.C;
    I.beta = kTapBeta * std::numbers::pi / 180;
    const double Lm = I.Dpw / 2 / std::sin(I.beta);
    I.apexZ = row.T / 2 + I.Dpw / 2 / std::tan(I.beta);
    I.gamma = std::asin(I.Dw / 2 / Lm);
    I.cupAngle = I.beta + I.gamma;
    I.coneAngle = I.beta - I.gamma;
    I.l1 = Lm - I.Lw / 2;
    I.l2 = Lm + I.Lw / 2;
    I.rollerHalfAngle = I.gamma - std::asin(I.clearance / 2 / I.l1);
    // Торцы ролика: центры на оси ролика, z-протяжённость торца ±R·sin β.
    const double R1 = I.l1 * std::tan(I.rollerHalfAngle), R2 = I.l2 * std::tan(I.rollerHalfAngle);
    const double zc1 = I.apexZ - I.l1 * std::cos(I.beta), zc2 = I.apexZ - I.l2 * std::cos(I.beta);
    I.zBigRib = zc2 - R2 * std::sin(I.beta) - I.axialGap;
    I.zSmallRib = zc1 + R1 * std::sin(I.beta) + I.axialGap;
    I.bigRibDiameter = 2 * (coneRadius(I, I.coneAngle, I.zBigRib) + kTapBigRib * I.Dw);
    I.smallRibDiameter = 2 * (coneRadius(I, I.coneAngle, I.zSmallRib) + kTapSmallRib * I.Dw);
    // Шаг роликов: большие торцы соседних роликов не ближе kTapSpacing·R2.
    I.Z = static_cast<int>(std::floor(std::numbers::pi / std::asin(kTapSpacing * R2 / (I.l2 * std::sin(I.beta)))));
    const double z0 = row.T - row.C;
    const double cupThin = std::min(row.D / 2 - coneRadius(I, I.cupAngle, z0), row.D / 2 - coneRadius(I, I.cupAngle, row.T));
    const double coneThin = coneRadius(I, I.coneAngle, I.zSmallRib) - row.d / 2;
    if (!(cupThin > row.r) || !(coneThin > row.r) || !(I.zBigRib > 0.1 * row.B) || !(I.zSmallRib < 0.95 * row.B) ||
        !(I.bigRibDiameter / 2 < coneRadius(I, I.cupAngle, std::max(0.0, z0))) || I.Z < 3)
        return thin(row);
    return I;
}

std::optional<double> RollerBearing::dimension(const std::string& key) const { return findDimension(dimensions, key); }

kernel::Result<RollerBearing> makeRollerBearing(const std::string& designation) {
    auto row = rollerBearingRow(designation);
    if (!row) return row.error();
    auto in = rollerBearingInternals(row.value());
    if (!in) return in.error();
    try {
        RollerBearing b;
        b.row = row.value();
        b.internals = in.value();
        const RollerBearingRow& R = b.row;
        const RollerBearingInternals& I = b.internals;
        const bool tap = tapered(R);
        BRep_Builder builder;
        TopoDS_Compound c;
        builder.MakeCompound(c);
        builder.Add(c, tap ? cupRing(R, I) : cylOuterRing(R, I));
        builder.Add(c, tap ? coneRing(R, I) : cylInnerRing(R, I));
        const bool loose = R.type == RollerBearingType::CylindricalNUP;
        const int rings = loose ? 3 : 2;  // тела 0, 1 (и 2 — упорное кольцо NUP), далее ролики
        if (loose) builder.Add(c, cylLooseRing(R, I));
        for (int k = 0; k < I.Z; ++k) {
            const double phi = 2 * std::numbers::pi * k / I.Z;
            builder.Add(c, tap ? taperedRoller(I, phi) : cylRoller(R, I, phi));
        }
        b.shape = c;
        b.attributes.type = typeOf(R);
        b.attributes.standard = standardOf(R);
        b.attributes.designation = designationOf(R);
        b.attributes.number = R.number;
        b.attributes.iso = R.iso;
        b.attributes.d = R.d;
        b.attributes.D = R.D;
        b.attributes.B = R.B;
        b.attributes.r = R.r;
        b.attributes.Dw = I.Dw;
        b.attributes.Dpw = I.Dpw;
        b.attributes.Z = I.Z;
        b.attributes.T = R.T;
        b.attributes.C = R.C;
        b.attributes.Lw = I.Lw;
        if (tap) b.attributes.angle = I.cupAngle * 180 / std::numbers::pi;

        const double zFace1 = 0, zFace2 = R.B, zOuter1 = R.T - R.C, zOuter2 = R.T;
        std::vector<std::string> required{bearing_roles::kBore, bearing_roles::kOuter,         "InnerFace1",   "InnerFace2",
                                          "OuterFace1",         "OuterFace2",                  bearing_roles::kInnerRaceway,
                                          bearing_roles::kOuterRaceway, "BoreRound1", "BoreRound2", "OuterRound1",
                                          "OuterRound2",        "Roller1", "Roller" + std::to_string(I.Z)};
        using RT = RollerBearingType;
        const bool innerRib = tap || R.type != RT::CylindricalNU;
        const bool outerRib = !tap && R.type != RT::CylindricalN;
        if (innerRib) required.insert(required.end(), {"InnerShoulder1", "InnerRibFace1"});
        if (tap || innerTwoRibs(R.type) || loose) required.insert(required.end(), {"InnerShoulder2", "InnerRibFace2"});
        if (outerRib) required.insert(required.end(), {"OuterShoulder1", "OuterRibFace1"});
        if (outerRib && outerTwoRibs(R.type)) required.insert(required.end(), {"OuterShoulder2", "OuterRibFace2"});
        if (loose) required.push_back("LooseRibBore");
        const double zSplit = R.B / 2 + I.Lw / 2 + I.axialGap - I.looseRingGap;
        b.elementMap = namePartFaces(
            b.shape, bearing_roles::kFeature,
            [&](const PartFace& g) -> FaceRole {
                if (g.body >= rings) {  // ролики
                    if (g.type == GeomAbs_Cylinder || g.type == GeomAbs_Cone) return {bearing_roles::kRoller, true, polarAngle(g.centroid)};
                    return {};
                }
                const bool inner = g.body >= 1;
                switch (g.type) {
                    case GeomAbs_Plane: {
                        if (std::abs(g.normal.Z()) < 1 - 1e-9) return {};
                        const double z = g.centroid.Z();
                        if (inner && (near(z, zFace1) || near(z, zFace2))) return {bearing_roles::kInnerFace, true, z};
                        if (!inner && (near(z, zOuter1) || near(z, zOuter2))) return {bearing_roles::kOuterFace, true, z};
                        if (loose && g.body == 1 && near(z, zSplit)) return {};  // стык с упорным кольцом
                        return {inner ? bearing_roles::kInnerRibFace : bearing_roles::kOuterRibFace, true, z};
                    }
                    case GeomAbs_Cylinder:
                        if (near(g.radius, R.d / 2)) return {g.body == 2 ? "LooseRibBore" : bearing_roles::kBore};
                        if (near(g.radius, R.D / 2)) return {bearing_roles::kOuter};
                        if (!tap && near(g.radius, I.innerRaceway / 2)) return {bearing_roles::kInnerRaceway};
                        if (!tap && near(g.radius, I.outerRaceway / 2)) return {bearing_roles::kOuterRaceway};
                        return {inner ? bearing_roles::kInnerShoulder : bearing_roles::kOuterShoulder, true, g.centroid.Z()};
                    case GeomAbs_Cone: return {inner ? bearing_roles::kInnerRaceway : bearing_roles::kOuterRaceway};
                    case GeomAbs_Torus:
                        return {inner ? bearing_roles::kBoreRound : bearing_roles::kOuterRound, true, g.centroid.Z()};
                    default: return {};
                }
            },
            required, bearingAttributes(b.attributes));
        b.properties.name = "Подшипник";
        b.properties.designation = designationOf(R);
        b.properties.equivalentDesignation = "Подшипник " + R.iso + " " + isoStandardOf(R);
        b.properties.material = "Сталь ШХ15 ГОСТ 801-78";
        b.properties.density = kBearingSteelDensity;
        b.properties.volume = shapeVolume(b.shape);
        b.properties.mass = b.properties.volume * 1e-9 * b.properties.density;
        b.dimensions = {{"d", R.d},   {"D", R.D},   {"B", R.B},     {"C", R.C}, {"T", R.T},
                        {"r", R.r},   {"Dw", I.Dw}, {"Lw", I.Lw},   {"Dpw", I.Dpw}, {"Z", static_cast<double>(I.Z)}};
        if (tap) b.dimensions.emplace_back("alpha", I.cupAngle * 180 / std::numbers::pi);
        return b;
    } catch (const PartFailure& e) {
        return kernel::Result<RollerBearing>::failure(e.code, e.message);
    } catch (const Standard_Failure& e) {
        return kernel::Result<RollerBearing>::failure(ErrorCode::OperationFailed, std::string("OCCT failure while building bearing: ") +
                                                                                      (e.GetMessageString() ? e.GetMessageString() : ""));
    }
}

PartData toPartData(const RollerBearing& bearing) { return PartData{bearing.shape, bearing.elementMap}; }

PartProperties toPartProperties(const RollerBearing& bearing) {
    PartProperties p;
    p.name = bearing.properties.designation;
    p.material = bearing.properties.material;
    p.density = bearing.properties.density;
    p.sectionCut = true;
    return p;
}

kernel::Result<DefinitionId> addBearingPart(AssemblyDocument& document, const RollerBearing& bearing) {
    return document.addPart(bearing.properties.designation, toPartData(bearing), toPartProperties(bearing));
}

}  // namespace bendcore::assembly_v2::fasteners
