// Helical compression spring: force, stresses and lengths after GOST 13765 (needs a human check).

#include "internal.hpp"

namespace bendcore::assembly_v2::generators::detail {

SpringResult calculateSpring(const Params& p) {
    SpringResult out;
    Spring& s = out.spring;
    s.wire = p.positive("wire");
    s.mean = p.positive("mean");
    s.coils = p.positive("coils");
    const double support = p.nonNegative("supportCoils");
    const double h0 = p.positive("freeLength");
    const double s1 = p.nonNegative("preload"), s2 = p.positive("working");
    const double g = p.positive("shearModulus"), rm = p.positive("sigmaB");
    p.positive("washer");
    const double index = s.mean / s.wire;
    if (index < 3 || index > 20) throw InputError("the spring index D/d must be from 3 to 20");
    if (s.coils < 2 || s.coils > 60) throw InputError("the number of working coils must be from 2 to 60");
    if (s1 > s2) throw InputError("the preload deflection exceeds the working one");
    const double total = s.coils + support;
    const double solid = (total - 0.5) * s.wire;  // GOST 13765: H3 = (n1 + 1 - n3) d, n3 = 1.5 ground coils
    if (h0 <= solid) throw InputError("the free length is not larger than the solid length");
    const double s3 = h0 - solid;
    if (s2 >= s3) throw InputError("the working deflection closes the coils: increase the free length");

    const double rate = g * std::pow(s.wire, 4) / (8 * std::pow(s.mean, 3) * s.coils);
    const double wahl = (4 * index - 1) / (4 * index - 4) + 0.615 / index;
    auto stress = [&](double f) { return wahl * 8 * f * s.mean / (kPi * std::pow(s.wire, 3)); };
    const std::string cls = p.str("springClass");
    const double allowed = (cls == "I" ? 0.3 : cls == "II" ? 0.5 : 0.6) * rm;
    const double pitch = s.wire + s3 / s.coils;

    const std::string state = p.str("state");
    s.modelLength = state == "free" ? h0 : state == "preload" ? h0 - s1 : h0 - s2;
    s.support = support;
    if (support < 1 || support > 4) throw InputError("the number of end coils must be from 1 to 4");
    if ((s.modelLength - (support - 0.5) * s.wire) / s.coils <= 1.002 * s.wire)
        throw InputError("the coils of the model would touch: choose a smaller deflection");

    Builder b;
    b.report.titleRu = "Расчёт пружины сжатия";
    b.report.titleEn = "Compression spring calculation";
    b.section("geometry", "Геометрия", "Geometry");
    b.row("index", "Индекс пружины c = D/d", "Spring index", index);
    b.row("outerDiameter", "Наружный диаметр", "Outer diameter", s.mean + s.wire, "mm");
    b.row("innerDiameter", "Внутренний диаметр", "Inner diameter", s.mean - s.wire, "mm");
    b.row("totalCoils", "Полное число витков", "Total coils", total);
    b.row("pitch", "Шаг в свободном состоянии", "Free pitch", pitch, "mm");
    b.row("h0", "Длина свободная H0", "Free length", h0, "mm");
    b.row("h1", "Длина при предварительной деформации H1", "Length at preload", h0 - s1, "mm");
    b.row("h2", "Длина при рабочей деформации H2", "Length at working load", h0 - s2, "mm");
    b.row("h3", "Длина при соприкосновении витков H3", "Solid length", solid, "mm");
    b.row("wireLength", "Длина проволоки", "Wire length",
          total * std::hypot(kPi * s.mean, pitch), "mm");
    b.section("load", "Силы и напряжения", "Forces and stresses");
    b.row("rate", "Жёсткость", "Spring rate", rate, "N/mm");
    b.row("f1", "Сила F1", "Force F1", rate * s1, "N");
    b.row("f2", "Сила F2", "Force F2", rate * s2, "N");
    b.row("f3", "Сила F3 (витки сомкнуты)", "Force F3 (coils closed)", rate * s3, "N");
    b.row("wahl", "Коэффициент Валя k", "Wahl factor", wahl);
    b.row("tau2", "Напряжение при F2", "Stress at F2", stress(rate * s2), "MPa");
    b.row("tau3", "Напряжение при F3", "Stress at F3", stress(rate * s3), "MPa");
    b.row("tauAllowed", "Допускаемое напряжение [τ3]", "Permissible stress", allowed, "MPa");
    b.row("energy", "Энергия при F2", "Energy at F2", rate * s2 * s2 / 2 / 1000, "J");
    const double gap = 1 - s2 / s3;
    b.row("gap", "Относительный инерционный зазор δ", "Relative gap", gap);

    if (stress(rate * s3) > allowed) b.warn("Напряжение при сомкнутых витках больше допускаемого", "The stress with closed coils exceeds the permissible one");
    if (index < 4 || index > 12) b.warn("Индекс пружины вне 4…12", "The spring index is outside 4 to 12");
    if (gap < 0.05 || gap > 0.25) b.warn("Инерционный зазор вне 0,05…0,25", "The relative gap is outside 0.05 to 0.25");
    if (h0 / s.mean > 3) b.warn("H0/D > 3: проверьте устойчивость пружины", "H0/D > 3: check the spring against buckling");
    b.review("Допускаемые напряжения по классу и Rm — приближение ГОСТ 13764; сверить с ГОСТ 13764–13776; модель — пружина библиотеки с поджатыми шлифованными опорными витками",
             "Permissible stresses by class and Rm approximate GOST 13764; check against GOST 13764-13776; the model is the library spring with closed ground end coils");
    out.report = std::move(b.report);
    return out;
}

}  // namespace bendcore::assembly_v2::generators::detail
