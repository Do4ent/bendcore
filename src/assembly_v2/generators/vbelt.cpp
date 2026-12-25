// V-belt drive after GOST 1284.1-1284.3 (sections and length row) and GOST 20898 (groove profile).
// The tables are written from memory and need a human check; the power per belt is an estimate
// unless the user enters the value of GOST 1284.3.

#include "internal.hpp"

#include <bendcore/assembly_v2/standard_data.hpp>

#include <algorithm>
#include <map>

namespace bendcore::assembly_v2::generators::detail {

namespace {

// name, bp, W, T, pitch line below top, groove b, groove h, e, f, min d, L range, estimate constants (force, bending, kg/m).
const BeltSection kSections[] = {
    {"Z", 8.5, 10, 6, 2.1, 2.5, 7.0, 12, 8, 63, 400, 2500, 110, 2100, 0.06},
    {"A", 11, 13, 8, 2.8, 3.3, 8.7, 15, 10, 90, 560, 4000, 210, 5600, 0.105},
    {"B", 14, 17, 11, 4.0, 4.2, 10.8, 19, 12.5, 125, 800, 6300, 370, 14500, 0.18},
    {"C", 19, 22, 14, 4.8, 5.7, 14.3, 25.5, 17, 200, 1800, 10600, 680, 42000, 0.3},
    {"D", 27, 32, 19, 6.9, 8.1, 19.9, 37, 24, 315, 3150, 15000, 1350, 135000, 0.62},
    {"E", 32, 38, 23.5, 8.1, 9.6, 23.4, 44.5, 29, 500, 4500, 18000, 1900, 300000, 0.9},
};

double grooveAngle(const std::string& section, double d) {
    struct Limit { const char* s; double to34, to36, to38; };
    static const Limit limits[] = {{"Z", 71, 100, 160},   {"A", 112, 160, 400}, {"B", 160, 224, 500},
                                   {"C", 0, 315, 630},    {"D", 0, 450, 900},   {"E", 0, 560, 1120}};
    for (const Limit& l : limits)
        if (section == l.s) return d <= l.to34 ? 34 : d <= l.to36 ? 36 : d <= l.to38 ? 38 : 40;
    return 38;
}

double wrapFactor(double degrees) {
    static const std::pair<double, double> t[] = {{70, 0.56}, {90, 0.68}, {120, 0.82}, {140, 0.89}, {160, 0.95}, {180, 1.0}};
    if (degrees <= t[0].first) return t[0].second;
    for (std::size_t i = 1; i < std::size(t); ++i)
        if (degrees <= t[i].first)
            return t[i - 1].second + (t[i].second - t[i - 1].second) * (degrees - t[i - 1].first) / (t[i].first - t[i - 1].first);
    return 1.0;
}

// Power per belt from the table "belt-power-gost1284" (project over user over built-in; the built-in
// table is empty): linear in the speed n of the small pulley for each diameter of the table, then
// linear in the diameter. Nothing outside the entered range.
struct TablePower {
    double p0 = 0;
    data::DataLevel level = data::DataLevel::BuiltIn;
};

std::optional<TablePower> tablePower(const std::string& section, double d1, double n) {
    const auto table = data::table("belt-power-gost1284");
    if (!table) return std::nullopt;
    std::map<double, std::map<double, TablePower>> grid;  // d1 -> n -> P0
    for (const data::TableRow& r : table->rows)
        if (r.series == section) grid[r.number("d1")][r.number("n")] = {r.number("p0"), r.level};
    // Value of a map at x, linear between the neighbours.
    auto at = [](const auto& points, double x, auto&& value) -> std::optional<TablePower> {
        auto hi = points.lower_bound(x - 1e-9);
        if (hi == points.end()) return std::nullopt;
        if (std::abs(hi->first - x) <= 1e-9) return value(hi->second);
        if (hi == points.begin()) return std::nullopt;
        const auto lo = std::prev(hi);
        const std::optional<TablePower> a = value(lo->second), b = value(hi->second);
        if (!a || !b) return std::nullopt;
        const double k = (x - lo->first) / (hi->first - lo->first);
        return TablePower{a->p0 + k * (b->p0 - a->p0), std::max(a->level, b->level)};
    };
    return at(grid, d1, [&](const std::map<double, TablePower>& column) {
        return at(column, n, [](const TablePower& v) { return std::optional<TablePower>(v); });
    });
}

}  // namespace

const std::vector<double>& beltLengthRow() {
    static const std::vector<double> row = {400,  450,  500,  560,  630,  710,   800,   900,   1000,  1120,  1250,  1400,
                                            1600, 1800, 2000, 2240, 2500, 2800,  3150,  3550,  4000,  4500,  5000,  5600,
                                            6300, 7100, 8000, 9000, 10000, 11200, 12500, 14000, 16000, 18000};
    return row;
}

VBeltResult calculateVBelt(const Params& p) {
    VBeltResult out;
    VBelt& v = out.drive;
    const std::string name = p.str("section");
    for (const BeltSection& s : kSections)
        if (name == s.name) v.section = &s;
    const BeltSection& s = *v.section;
    v.d1 = p.positive("d1");
    v.d2 = p.positive("d2");
    v.bore1 = p.positive("bore1");
    v.bore2 = p.positive("bore2");
    for (const auto& [d, bore] : {std::pair{v.d1, v.bore1}, std::pair{v.d2, v.bore2}}) {
        if (d < 2 * s.grooveH + 10 || d > 3000) throw InputError("the pulley diameter is out of range for this belt section");
        if (bore >= d - 2 * s.grooveH - 4) throw InputError("the pulley bore is too large for the pulley");
    }
    const double desired = p.positive("centerDistance");
    const double power = p.positive("power"), speed = p.positive("speed"), cp = p.positive("serviceFactor");
    const double manualP0 = p.nonNegative("powerPerBelt");

    const double wrapped = kPi * (v.d1 + v.d2) / 2, delta = v.d2 - v.d1;
    const double required = 2 * desired + wrapped + delta * delta / (4 * desired);
    // The nearest row length of the section that leaves the pulleys clear of each other.
    const double clear = (v.d1 + v.d2) / 2 + 2 * s.grooveB;
    double best = 0, bestA = 0;
    for (const double l : beltLengthRow()) {
        if (l < s.minL || l > s.maxL) continue;
        const double lambda = l - wrapped, disc = lambda * lambda - 2 * delta * delta;
        if (lambda <= 0 || disc < 0) continue;
        const double a = (lambda + std::sqrt(disc)) / 4;
        if (a <= clear + 1.0) continue;
        if (best == 0 || std::abs(l - required) < std::abs(best - required)) best = l, bestA = a;
    }
    if (best == 0) throw InputError("no belt length of the row fits these pulleys");
    v.length = best;
    v.a = bestA;
    v.angle1 = grooveAngle(name, v.d1);
    v.angle2 = grooveAngle(name, v.d2);

    const double speedV = kPi * v.d1 * speed / 60000.0;
    const double gamma = std::asin(std::min(1.0, std::abs(delta) / (2 * v.a)));
    const double wrapDegrees = 180.0 - 2 * gamma * 180 / kPi;
    const double dmin = std::min(v.d1, v.d2);
    // P0: the value of the parameter, else the loaded table of GOST 1284.3, else the estimate.
    const double smallSpeed = speed * v.d1 / dmin;
    std::optional<TablePower> tabulated;
    if (manualP0 == 0) tabulated = tablePower(name, dmin, smallSpeed);
    double p0 = tabulated ? tabulated->p0 : manualP0;
    // Estimate: useful force = permissible force - bending part - centrifugal part (q v^2).
    if (p0 == 0) p0 = speedV * (s.p0Force - s.p0Bend / dmin - s.massPerMetre * speedV * speedV) / 1000.0;
    if (!(p0 > 0)) throw InputError("the belt cannot transmit power at this speed and diameter");
    const double ca = wrapFactor(wrapDegrees);
    const double baseLength = std::sqrt(s.minL * s.maxL);
    const double cl = std::pow(v.length / baseLength, 1.0 / 6.0);
    double cz = 1.0;
    int z = 1;
    for (;; ++z) {
        cz = z == 1 ? 1.0 : z <= 3 ? 0.95 : z <= 6 ? 0.9 : 0.85;
        if (z * p0 * ca * cl * cz >= power * cp - 1e-12) break;
        if (z >= 12) throw InputError("more than 12 belts are needed: choose a larger section or larger pulleys");
    }
    v.belts = z;
    v.hub1 = readHub(p, "1", v.bore1, v.d1 - 2 * s.grooveH);
    v.hub2 = readHub(p, "2", v.bore2, v.d2 - 2 * s.grooveH);

    Builder b;
    b.report.titleRu = "Расчёт клиноремённой передачи";
    b.report.titleEn = "V-belt drive calculation";
    b.section("geometry", "Геометрия", "Geometry");
    b.text("section", "Сечение ремня", "Belt section", name);
    b.row("d1", "Диаметр шкива 1", "Pulley 1 diameter", v.d1, "mm");
    b.row("d2", "Диаметр шкива 2", "Pulley 2 diameter", v.d2, "mm");
    b.row("ratio", "Передаточное отношение", "Ratio", v.d2 / v.d1);
    b.row("lengthRequired", "Расчётная длина ремня", "Required belt length", required, "mm");
    b.row("length", "Длина ремня по ряду", "Belt length of the row", v.length, "mm");
    b.row("centerDistance", "Межосевое расстояние", "Center distance", v.a, "mm");
    b.row("wrap", "Угол обхвата малого шкива", "Wrap angle of the small pulley", wrapDegrees, "°");
    b.row("width", "Ширина шкива", "Pulley width", v.width(), "mm");
    hubRows(b, v.hub1, v.bore1, "1");
    hubRows(b, v.hub2, v.bore2, "2");
    b.section("load", "Нагрузка", "Load");
    b.row("speed", "Скорость ремня", "Belt speed", speedV, "m/s");
    b.row("force", "Окружная сила", "Peripheral force", power * 1000 / speedV, "N");
    b.row("powerPerBelt", "Мощность на один ремень P0", "Power per belt", p0, "kW");
    if (manualP0 > 0)
        b.text("p0Source", "Источник P0: значение из параметра", "Source of P0: the value of the parameter", "input");
    else if (tabulated)
        b.text("p0Source", "Источник P0: таблица belt-power-gost1284 (уровень)", "Source of P0: table belt-power-gost1284 (level)",
               data::toString(tabulated->level));
    else
        b.text("p0Source", "Источник P0: приближённая оценка", "Source of P0: approximate estimate", "estimate");
    b.row("cAlpha", "Коэффициент угла обхвата Cα", "Wrap factor", ca);
    b.row("cLength", "Коэффициент длины CL", "Length factor", cl);
    b.row("cBelts", "Коэффициент числа ремней Cz", "Belt number factor", cz);
    b.row("beltsExact", "Расчётное число ремней", "Calculated number of belts", power * cp / (p0 * ca * cl * cz));
    b.row("belts", "Число ремней", "Number of belts", z);
    b.row("runsPerSecond", "Число пробегов ремня", "Belt runs per second", speedV * 1000 / v.length, "1/s");

    if (dmin < s.minD) b.warn("Диаметр малого шкива меньше наименьшего для сечения", "The small pulley is below the smallest diameter of the section");
    if (speedV > 30) b.warn("Скорость ремня больше 30 м/с", "The belt speed exceeds 30 m/s");
    if (wrapDegrees < 120) b.warn("Угол обхвата меньше 120°", "The wrap angle is below 120°");
    if (v.a < 0.7 * (v.d1 + v.d2) || v.a > 2 * (v.d1 + v.d2))
        b.warn("Межосевое расстояние вне диапазона 0,7…2 суммы диаметров", "The center distance is outside 0.7 to 2 times the sum of the diameters");
    if (speedV * 1000 / v.length > 20) b.warn("Число пробегов ремня больше 20 в секунду", "More than 20 belt runs per second");
    if (manualP0 == 0 && !tabulated)
        b.review("P0 — приближённая оценка, не таблица ГОСТ 1284.3; задайте значение из стандарта или загрузите таблицу belt-power-gost1284",
                 "P0 is an approximate estimate, not the GOST 1284.3 table; enter the value of the standard or load the table belt-power-gost1284");
    b.review("Ряды сечений, длин, профиль канавок и коэффициенты требуют сверки с ГОСТ 1284.1–1284.3 и ГОСТ 20898",
             "Sections, lengths, groove profile and factors need a check against GOST 1284.1-1284.3 and GOST 20898");
    out.report = std::move(b.report);
    return out;
}

}  // namespace bendcore::assembly_v2::generators::detail
