// Bolted joint of two plates after the linear method of VDI 2230 (simplified, needs a human check):
// resiliences of bolt and clamped parts, load factor, preload losses, tightening scatter, torque,
// stresses and the choice of the strength class.

#include "internal.hpp"

#include <bendcore/assembly_v2/fasteners.hpp>

#include <algorithm>
#include <map>

namespace bendcore::assembly_v2::generators::detail {

namespace {

double yieldStrength(const std::string& cls, int d) {
    if (cls == "4.6") return 240;
    if (cls == "4.8") return 340;
    if (cls == "5.6") return 300;
    if (cls == "5.8") return 420;
    if (cls == "6.8") return 480;
    if (cls == "8.8") return d > 16 ? 660 : 640;
    if (cls == "9.8") return 720;
    if (cls == "10.9") return 940;
    if (cls == "12.9") return 1100;
    throw InputError("unknown strength class '" + cls + "'");
}

}  // namespace

BoltResult calculateBolt(const Params& p) {
    namespace f = fasteners;
    BoltResult out;
    BoltJoint& j = out.joint;
    j.gost = p.str("standard") == "gost";
    j.d = std::stoi(p.str("size"));
    const f::FastenerStandard boltStandard = j.gost ? f::FastenerStandard::Gost7798 : f::FastenerStandard::Iso4014;
    const auto bolt = f::hexBoltRow(boltStandard, j.d);
    const auto washer = f::washerRow(j.gost ? f::FastenerStandard::Gost11371 : f::FastenerStandard::Iso7089, j.d);
    const auto nut = f::hexNutRow(j.gost ? f::FastenerStandard::Gost5915 : f::FastenerStandard::Iso4032, j.d);
    if (!bolt || !washer || !nut) throw InputError("no fasteners of this size in the tables");
    const double pitch = bolt.value().pitch;
    const double d = j.d;
    j.t1 = p.positive("t1");
    j.t2 = p.positive("t2");
    j.washer = washer.value().h;
    j.nut = nut.value().m;
    // ISO 273, medium series.
    const std::map<int, double> holes = {{6, 6.6}, {8, 9}, {10, 11}, {12, 13.5}, {16, 17.5}, {20, 22}, {24, 26}};
    j.hole = holes.at(j.d);
    j.plateSize = p.positive("plateSize");
    const double da = j.plateSize;
    const double dw = bolt.value().s;  // bearing diameter under the head
    if (da < washer.value().d2 + 2) throw InputError("the plates are narrower than the washer");
    const double clamp = j.t1 + j.t2 + 2 * j.washer;
    j.length = std::ceil((clamp + j.nut + 2 * pitch) / 5.0) * 5.0;
    if (j.length > 300) throw InputError("the clamped parts are too thick");

    const double fa = p.nonNegative("axial"), fq = p.nonNegative("transverse");
    const double muJ = p.positive("muJoint"), muG = p.positive("muThread"), muK = p.positive("muHead");
    const double alpha = p.num("tightening");
    if (alpha < 1) throw InputError("the tightening factor must be >= 1");
    const double fz = p.nonNegative("embedding") / 1000.0;
    const double n = p.num("loadFactor");
    if (n < 0 || n > 1) throw InputError("the load introduction factor must be from 0 to 1");
    const double required = p.positive("safety"), pressureLimit = p.positive("bearingPressure");

    const double d2 = d - 0.649519 * pitch, d3 = d - 1.226869 * pitch;
    const double as = kPi / 4 * std::pow((d2 + d3) / 2, 2);
    const double e = 205000.0;
    const double an = kPi * d * d / 4, ad3 = kPi * d3 * d3 / 4;
    // Bolt: head and nut replacement lengths, the free threaded length is the clamped length.
    const double deltaS = (0.4 * d / an + clamp / as + 0.5 * d / ad3 + 0.4 * d / an) / e;
    // Clamped parts: deformation cone of a through bolt (VDI 2230), sleeve part omitted when the
    // plates are wide enough.
    const double dh = j.hole;
    const double betaL = clamp / dw, y = da / dw;
    const double tanPhi = 0.362 + 0.032 * std::log(betaL / 2) + 0.153 * std::log(y);
    const double limit = dw + clamp * tanPhi;
    double deltaP;
    if (da >= limit) {
        deltaP = 2 * std::log((dw + dh) * (dw + clamp * tanPhi - dh) / ((dw - dh) * (dw + clamp * tanPhi + dh))) / (e * dh * kPi * tanPhi);
    } else {
        const double cone = (da - dw) / tanPhi;  // two cones up to the diameter da, then a sleeve
        const double coneDelta = 2 * std::log((dw + dh) * (da - dh) / ((dw - dh) * (da + dh))) / (e * dh * kPi * tanPhi);
        deltaP = coneDelta + std::max(0.0, clamp - cone) / (e * kPi / 4 * (da * da - dh * dh));
    }
    const double phi = n * deltaP / (deltaP + deltaS);
    const double lossFz = fz / (deltaS + deltaP);
    const double clampRequired = fq / muJ;
    const double fMin = clampRequired + (1 - phi) * fa + lossFz;
    const double fMax = alpha * fMin;

    const double ds = (d2 + d3) / 2;
    const double thread = 1.5 * d2 / ds * (pitch / (kPi * d2) + 1.155 * muG);
    auto preload90 = [&](double re) { return as * 0.9 * re / std::sqrt(1 + 3 * thread * thread); };
    const double dkm = 0.5 * (dw + dh);
    auto torqueOf = [&](double fm) { return fm * (0.16 * pitch + 0.58 * d2 * muG + dkm / 2 * muK) / 1000.0; };
    const double areaP = kPi / 4 * (dw * dw - dh * dh);

    struct Check { double re, permitted, sigmaRed, safety, pressure; bool ok; };
    auto check = [&](const std::string& cls) {
        Check c{};
        c.re = yieldStrength(cls, j.d);
        c.permitted = preload90(c.re);
        const double maxForce = c.permitted + phi * fa;
        const double sigma = maxForce / as;
        const double torsionMoment = c.permitted * (0.16 * pitch + 0.58 * d2 * muG);
        const double tau = 0.5 * torsionMoment / (kPi * ds * ds * ds / 16);
        c.sigmaRed = std::sqrt(sigma * sigma + 3 * tau * tau);
        c.safety = c.re / c.sigmaRed;
        c.pressure = maxForce / areaP;
        c.ok = c.permitted >= fMax && c.safety >= required;
        return c;
    };
    const std::vector<std::string> classes = f::strengthClasses(boltStandard, j.d);
    std::string chosen = p.str("strengthClass");
    bool passes = true;
    if (chosen == "auto") {
        passes = false;
        std::vector<std::string> ordered = classes;
        std::sort(ordered.begin(), ordered.end(), [&](const std::string& a, const std::string& c) {
            return yieldStrength(a, j.d) < yieldStrength(c, j.d);
        });
        for (const std::string& c : ordered) {
            chosen = c;
            if (check(c).ok) {
                passes = true;
                break;
            }
        }
        if (ordered.empty()) throw InputError("no strength classes for this bolt");
    } else if (std::find(classes.begin(), classes.end(), chosen) == classes.end()) {
        throw InputError("this bolt has no strength class '" + chosen + "'");
    }
    const Check c = check(chosen);
    j.strengthClass = chosen;

    Builder b;
    b.report.titleRu = "Расчёт болтового соединения";
    b.report.titleEn = "Bolted joint calculation";
    b.section("geometry", "Геометрия", "Geometry");
    b.text("thread", "Резьба", "Thread", "M" + std::to_string(j.d));
    b.row("pitch", "Шаг резьбы", "Pitch", pitch, "mm");
    b.row("stressArea", "Расчётная площадь As", "Stress area", as, "mm²");
    b.row("clampLength", "Длина зажима lK", "Clamp length", clamp, "mm");
    b.row("boltLength", "Длина болта", "Bolt length", j.length, "mm");
    b.row("hole", "Отверстие в деталях", "Hole diameter", j.hole, "mm");
    b.section("stiffness", "Податливости", "Resiliences");
    b.row("deltaS", "Податливость болта δS", "Bolt resilience", deltaS, "mm/N");
    b.row("deltaP", "Податливость деталей δP", "Parts resilience", deltaP, "mm/N");
    b.row("phi", "Коэффициент нагрузки Φ", "Load factor", phi);
    b.section("preload", "Затяжка", "Tightening");
    b.row("clampRequired", "Остаточное сжатие стыка", "Required residual clamp", clampRequired, "N");
    b.row("lossFz", "Потеря затяжки от обмятия FZ", "Preload loss by embedding", lossFz, "N");
    b.row("fmMin", "Наименьшая сила затяжки FMmin", "Smallest assembly preload", fMin, "N");
    b.row("fmMax", "Наибольшая сила затяжки FMmax", "Largest assembly preload", fMax, "N");
    b.text("strengthClass", "Класс прочности", "Strength class", chosen);
    b.row("fmPermitted", "Допускаемая сила затяжки (90% Re)", "Permitted preload (90% yield)", c.permitted, "N");
    b.row("torque", "Момент затяжки (при FMmax)", "Tightening torque (at FMmax)", torqueOf(std::min(fMax, c.permitted)), "N·m");
    b.section("strength", "Прочность", "Strength");
    b.row("sigmaRed", "Приведённое напряжение", "Equivalent stress", c.sigmaRed, "MPa");
    b.row("safety", "Запас по текучести", "Safety against yield", c.safety);
    b.row("pressure", "Давление под головкой", "Bearing pressure", c.pressure, "MPa");
    const double sigmaA = phi * fa / 2 / as;
    const double endurance = 0.85 * (150 / d + 45);
    b.row("sigmaA", "Амплитуда напряжений", "Stress amplitude", sigmaA, "MPa");
    b.row("fatigueSafety", "Запас по выносливости", "Fatigue safety", sigmaA > 0 ? endurance / sigmaA : 0.0);

    if (!passes) b.warn("Ни один класс прочности не удовлетворяет условиям: увеличьте диаметр", "No strength class satisfies the conditions: use a larger thread");
    else if (!c.ok) b.warn("Выбранный класс прочности не обеспечивает затяжку или запас", "The strength class does not give the preload or the safety required");
    if (c.pressure > pressureLimit) b.warn("Давление под головкой больше допускаемого: нужны шайбы или твёрдый материал", "The bearing pressure exceeds the permissible one");
    if (sigmaA > endurance) b.warn("Амплитуда напряжений больше предела выносливости", "The stress amplitude exceeds the endurance limit");
    b.review("Упрощённый метод по образцу VDI 2230: центрально нагруженное сквозное соединение, E = 205 ГПа, конус деформации; проверить человеком",
             "Simplified method after VDI 2230: concentrically loaded through-bolt joint, E = 205 GPa, deformation cone; a human must check it");
    out.report = std::move(b.report);
    return out;
}

}  // namespace bendcore::assembly_v2::generators::detail
