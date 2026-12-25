// Toothed gear pairs (stage D2b): geometry of a cylindrical pair (GOST 16532) with contact and bending
// strength (after GOST 21354), of an orthogonal straight bevel pair (GOST 19624) and of a worm drive
// (GOST 19650). Formulas and factors are written from memory and require a human check.

#include "internal.hpp"

#include <algorithm>

namespace bendcore::assembly_v2::generators::detail {

namespace {

constexpr double kAlpha = 20.0 * kPi / 180.0;  // basic rack GOST 13755: alpha = 20, ha* = 1, c* = 0.25

double involute(double a) { return std::tan(a) - a; }

// Angle with involute(a) = value, value > 0 (Newton).
double involuteAngle(double value) {
    double a = std::cbrt(3 * value);
    for (int i = 0; i < 50; ++i) {
        const double t = std::tan(a), f = t - a - value;
        const double step = f / (t * t);
        a -= step;
        if (std::abs(step) < 1e-15) break;
    }
    return a;
}

double inRange(double v, double lo, double hi, const char* what) {
    if (!(v >= lo && v <= hi))
        throw InputError("generator parameter '" + std::string(what) + "' must be in [" + formatNumber(lo) + ", " + formatNumber(hi) + "]");
    return v;
}

}  // namespace

// ---------------------------------------------------------------- cylindrical pair

SpurResult calculateSpur(const Params& p) {
    SpurResult out;
    SpurPair& g = out.pair;
    g.module = inRange(p.num("module"), 0.3, 50, "module");
    g.z1 = p.integer("z1", 6, 400);
    g.z2 = p.integer("z2", 6, 400);
    const double betaDeg = inRange(p.num("helix"), 0, 45, "helix");
    g.helix = betaDeg * kPi / 180.0;
    g.rightHand = p.str("hand") == "right";
    g.x1 = inRange(p.num("x1"), -1.5, 1.5, "x1");
    g.x2 = inRange(p.num("x2"), -1.5, 1.5, "x2");
    g.width = p.positive("width");
    g.bore1 = p.positive("bore1");
    g.bore2 = p.positive("bore2");

    const double m = g.module, beta = g.helix, mt = m / std::cos(beta);
    const double alphaT = std::atan(std::tan(kAlpha) / std::cos(beta));
    const double a = 0.5 * (g.z1 + g.z2) * mt;
    const double xSum = g.x1 + g.x2;
    const double invTw = 2 * xSum * std::tan(kAlpha) / (g.z1 + g.z2) + involute(alphaT);
    if (!(invTw > 0)) throw InputError("the sum of the profile shifts is too small for this pair");
    const double alphaTw = std::abs(xSum) < 1e-12 ? alphaT : involuteAngle(invTw);
    g.aw = a * std::cos(alphaT) / std::cos(alphaTw);
    const double y = (g.aw - a) / m, dy = xSum - y;

    const double d1 = g.z1 * mt, d2 = g.z2 * mt;
    const double dw1 = 2 * g.aw * g.z1 / (g.z1 + g.z2), dw2 = 2 * g.aw * g.z2 / (g.z1 + g.z2);
    const double db1 = d1 * std::cos(alphaT), db2 = d2 * std::cos(alphaT);
    g.da1 = d1 + 2 * (1 + g.x1 - dy) * m;
    g.da2 = d2 + 2 * (1 + g.x2 - dy) * m;
    g.df1 = d1 - 2 * (1.25 - g.x1) * m;
    g.df2 = d2 - 2 * (1.25 - g.x2) * m;
    if (g.da1 <= db1 || g.da2 <= db2) throw InputError("the tip diameter is below the base diameter");
    for (const auto& [bore, df] : {std::pair{g.bore1, g.df1}, std::pair{g.bore2, g.df2}})
        if (bore > df - 2 * m) throw InputError("the gear bore is too large for the root diameter");

    const double pbt = kPi * mt * std::cos(alphaT);
    const auto rootPart = [](double da, double db) { return 0.5 * std::sqrt(da * da - db * db); };
    const double epsAlpha = (rootPart(g.da1, db1) + rootPart(g.da2, db2) - g.aw * std::sin(alphaTw)) / pbt;
    const double epsBeta = g.width * std::sin(beta) / (kPi * m);
    const double epsGamma = epsAlpha + epsBeta;
    if (!(epsGamma >= 1.0)) throw InputError("the contact ratio is below one: the teeth lose contact");

    Builder b;
    b.report.titleRu = "Расчёт цилиндрической зубчатой передачи";
    b.report.titleEn = "Cylindrical gear pair calculation";
    b.section("geometry", "Геометрия (ГОСТ 16532)", "Geometry (GOST 16532)");
    b.row("ratio", "Передаточное число u", "Gear ratio u", static_cast<double>(g.z2) / g.z1);
    b.row("mt", "Торцовый модуль", "Transverse module", mt, "mm");
    b.row("alphaTw", "Угол зацепления αtw", "Working pressure angle", alphaTw * 180 / kPi, "deg");
    b.row("a", "Делительное межосевое расстояние a", "Reference center distance", a, "mm");
    b.row("aw", "Межосевое расстояние aw", "Center distance aw", g.aw, "mm");
    b.row("y", "Коэффициент воспринимаемого смещения y", "Center distance modification y", y);
    b.row("dy", "Коэффициент уравнительного смещения Δy", "Tip shortening coefficient", dy);
    b.row("d1", "Делительный диаметр d1", "Reference diameter d1", d1, "mm");
    b.row("d2", "Делительный диаметр d2", "Reference diameter d2", d2, "mm");
    b.row("dw1", "Начальный диаметр dw1", "Working pitch diameter dw1", dw1, "mm");
    b.row("dw2", "Начальный диаметр dw2", "Working pitch diameter dw2", dw2, "mm");
    b.row("db1", "Основной диаметр db1", "Base diameter db1", db1, "mm");
    b.row("db2", "Основной диаметр db2", "Base diameter db2", db2, "mm");
    b.row("da1", "Диаметр вершин da1", "Tip diameter da1", g.da1, "mm");
    b.row("da2", "Диаметр вершин da2", "Tip diameter da2", g.da2, "mm");
    b.row("df1", "Диаметр впадин df1", "Root diameter df1", g.df1, "mm");
    b.row("df2", "Диаметр впадин df2", "Root diameter df2", g.df2, "mm");
    b.row("epsAlpha", "Коэффициент торцового перекрытия εα", "Transverse contact ratio", epsAlpha);
    b.row("epsBeta", "Коэффициент осевого перекрытия εβ", "Overlap ratio", epsBeta);
    b.row("epsGamma", "Суммарный коэффициент перекрытия εγ", "Total contact ratio", epsGamma);

    // ---- strength
    const double power = p.positive("power"), speed = p.positive("speed");
    const double torque = 9550.0 * power / speed;  // N*m at the pinion
    const double ft = 2000.0 * torque / d1;
    const double u = static_cast<double>(g.z2) / g.z1;
    const double kh = p.positive("KA") * p.positive("KHv") * p.positive("KHbeta") * p.positive("KHalpha");
    const double kf = p.positive("KA") * p.positive("KFv") * p.positive("KFbeta") * p.positive("KFalpha");
    const double betaB = std::asin(std::sin(beta) * std::cos(kAlpha));
    const double zE = 190.0;  // steel on steel, MPa^0.5
    const double zH = std::sqrt(2 * std::cos(betaB) / std::tan(alphaTw)) / std::cos(alphaT);
    const double eb = std::min(epsBeta, 1.0);
    const double zEps = std::sqrt(std::max(0.0, (4 - epsAlpha) * (1 - eb) / 3 + eb / epsAlpha));
    const double sigmaH = zE * zH * zEps * std::sqrt(ft * kh * (u + 1) / (g.width * d1 * u));
    const double yEps = 1.0 - eb + eb / epsAlpha;
    const double yBeta = std::max(0.7, 1.0 - eb * betaDeg / 120.0);
    const auto yFs = [&](int z, double x) {
        const double zv = z / std::pow(std::cos(beta), 3);
        return 3.47 + 13.2 / zv - 27.9 * x / zv + 0.092 * x * x;
    };
    const double sigmaF1 = ft * kf / (g.width * m) * yFs(g.z1, g.x1) * yBeta * yEps;
    const double sigmaF2 = ft * kf / (g.width * m) * yFs(g.z2, g.x2) * yBeta * yEps;
    const double sh1 = p.positive("sigmaHlim1") / sigmaH, sh2 = p.positive("sigmaHlim2") / sigmaH;
    const double sf1 = p.positive("sigmaFlim1") / sigmaF1, sf2 = p.positive("sigmaFlim2") / sigmaF2;
    const double shMin = p.positive("SHmin"), sfMin = p.positive("SFmin");

    b.section("forces", "Силы в зацеплении", "Mesh forces");
    b.row("torque1", "Момент на шестерне T1", "Pinion torque T1", torque, "N·m");
    b.row("ft", "Окружная сила Ft", "Tangential force Ft", ft, "N");
    b.row("fr", "Радиальная сила Fr", "Radial force Fr", ft * std::tan(alphaT), "N");
    b.row("fa", "Осевая сила Fa", "Axial force Fa", ft * std::tan(beta), "N");
    b.section("contact", "Контактная прочность (по ГОСТ 21354)", "Contact strength (after GOST 21354)");
    b.row("KH", "Коэффициент нагрузки KH", "Load factor KH", kh);
    b.row("ZE", "Коэффициент материалов ZE", "Elasticity factor ZE", zE, "MPa^0.5");
    b.row("ZH", "Коэффициент формы поверхностей ZH", "Zone factor ZH", zH);
    b.row("Zeps", "Коэффициент суммарной длины контактных линий Zε", "Contact ratio factor", zEps);
    b.row("sigmaH", "Контактное напряжение σH", "Contact stress", sigmaH, "MPa");
    b.row("SH1", "Запас SH шестерни", "Contact safety, pinion", sh1);
    b.row("SH2", "Запас SH колеса", "Contact safety, wheel", sh2);
    b.section("bending", "Прочность на изгиб (по ГОСТ 21354)", "Bending strength (after GOST 21354)");
    b.row("KF", "Коэффициент нагрузки KF", "Load factor KF", kf);
    b.row("YFS1", "Коэффициент формы зуба YFS1", "Tooth form factor YFS1", yFs(g.z1, g.x1));
    b.row("YFS2", "Коэффициент формы зуба YFS2", "Tooth form factor YFS2", yFs(g.z2, g.x2));
    b.row("Ybeta", "Коэффициент наклона зуба Yβ", "Helix factor", yBeta);
    b.row("Yeps", "Коэффициент перекрытия Yε", "Bending contact ratio factor", yEps);
    b.row("sigmaF1", "Напряжение изгиба σF1", "Bending stress, pinion", sigmaF1, "MPa");
    b.row("sigmaF2", "Напряжение изгиба σF2", "Bending stress, wheel", sigmaF2, "MPa");
    b.row("SF1", "Запас SF шестерни", "Bending safety, pinion", sf1);
    b.row("SF2", "Запас SF колеса", "Bending safety, wheel", sf2);

    if (std::min(sh1, sh2) < shMin) b.warn("Запас контактной прочности меньше требуемого", "The contact safety is below the required one");
    if (std::min(sf1, sf2) < sfMin) b.warn("Запас прочности на изгиб меньше требуемого", "The bending safety is below the required one");
    const double sa2 = std::sin(alphaT) * std::sin(alphaT);
    if (g.z1 < 2 * (1 - g.x1) * std::cos(beta) / sa2 || g.z2 < 2 * (1 - g.x2) * std::cos(beta) / sa2)
        b.warn("Подрезание зубьев: увеличьте смещение или число зубьев", "Undercut teeth: increase the shift or the tooth number");
    if (epsAlpha < 1.2) b.warn("Коэффициент торцового перекрытия меньше 1,2", "The transverse contact ratio is below 1.2");
    b.review("Коэффициенты нагрузки, пределы выносливости и приближения ZE, YFS взяты по умолчанию и по памяти; расчёт по ГОСТ 21354 без ZN, ZR, Zv, YN и масштабных коэффициентов (приняты 1) — требует человека",
             "Load factors, endurance limits and the approximations of ZE and YFS are defaults written from memory; GOST 21354 factors ZN, ZR, Zv, YN and size factors are taken as 1: needs a human check");
    b.review("Диаметры вершин учитывают уравнительное смещение; переходная кривая и фаски по ГОСТ 16532 требуют проверки",
             "Tip diameters include the shortening coefficient; the fillet and chamfers need a check against GOST 16532");
    out.report = std::move(b.report);
    return out;
}

// ---------------------------------------------------------------- bevel pair

BevelResult calculateBevel(const Params& p) {
    BevelResult out;
    BevelPair& g = out.pair;
    g.module = inRange(p.num("module"), 0.3, 50, "module");
    g.w1.z = p.integer("z1", 10, 200);
    g.w2.z = p.integer("z2", 10, 200);
    g.w1.x = inRange(p.num("x1"), -0.8, 0.8, "x1");
    g.w2.x = -g.w1.x;
    g.width = p.positive("width");
    g.w1.bore = p.positive("bore1");
    g.w2.bore = p.positive("bore2");
    g.shaftAngle = inRange(p.num("shaftAngle"), 20, 160, "shaftAngle") * kPi / 180;
    g.beta = inRange(p.num("helix"), 0, 45, "helix") * kPi / 180;
    g.rightHand = p.str("hand") == "right";
    const double m = g.module, cStar = 0.2;  // basic rack of bevel gears GOST 13754
    // tan(delta1) = sin(sigma) / (u + cos(sigma)), delta2 = sigma - delta1 (the law of sines of the cone triangle).
    const double u = static_cast<double>(g.w2.z) / g.w1.z;
    g.w1.delta = std::atan2(std::sin(g.shaftAngle), u + std::cos(g.shaftAngle));
    g.w2.delta = g.shaftAngle - g.w1.delta;
    if (g.w1.delta > 85 * kPi / 180 || g.w2.delta > 85 * kPi / 180)
        throw InputError("the pitch cone angle must stay below 85 degrees: a crown or an internal wheel is not modelled");
    g.re = m * g.w1.z / (2 * std::sin(g.w1.delta));
    if (g.width > g.re / 3 + 1e-9) throw InputError("the face width must not exceed one third of the outer cone distance");
    for (BevelWheel* w : {&g.w1, &g.w2}) {
        w->ha = (1 + w->x) * m;
        w->hf = (1 + cStar - w->x) * m;
        w->thetaA = 0;
        w->deltaF = w->delta - std::atan(w->hf / g.re);
    }
    // Equal radial clearance along the tooth: the tip cone angle of one gear follows the root of the other.
    g.w1.thetaA = std::atan(g.w2.hf / g.re);
    g.w2.thetaA = std::atan(g.w1.hf / g.re);
    for (BevelWheel* w : {&g.w1, &g.w2}) {
        w->deltaA = w->delta + w->thetaA;
        w->dae = m * w->z + 2 * w->ha * std::cos(w->delta);
        const double inner = (g.re - g.width) * std::sin(w->delta) - w->hf * std::cos(w->delta) * (g.re - g.width) / g.re;
        if (w->bore / 2 > inner - 1.0) throw InputError("the bevel gear bore is too large for the inner root diameter");
    }

    // The tooth line is a straight line of the developed pitch cone tangent to the circle rho = Rm sin(beta_m).
    const double rm = g.re - g.width / 2, rho = rm * std::sin(g.beta);
    if (g.beta > 0 && g.re - g.width - 3 * m <= rho)
        throw InputError("the spiral angle is too large for this face width: the tooth line leaves the pitch cone");

    Builder b;
    b.report.titleRu = "Расчёт конической передачи";
    b.report.titleEn = "Bevel gear pair calculation";
    b.section("geometry", "Геометрия (ГОСТ 19624)", "Geometry (GOST 19624)");
    b.row("ratio", "Передаточное число u", "Gear ratio u", u);
    b.row("sigma", "Угол между осями Σ", "Shaft angle Sigma", g.shaftAngle * 180 / kPi, "deg");
    b.row("betaM", "Средний угол наклона зуба βm", "Mean spiral angle", g.beta * 180 / kPi, "deg");
    b.row("rho", "Радиус окружности касания линии зуба ρ = Rm·sin βm", "Tangent circle of the tooth line rho = Rm sin(beta_m)", rho, "mm");
    b.row("re", "Внешнее конусное расстояние Re", "Outer cone distance Re", g.re, "mm");
    b.row("rm", "Среднее конусное расстояние Rm", "Mean cone distance Rm", g.re - g.width / 2, "mm");
    b.row("mm", "Средний окружной модуль mm", "Mean transverse module", m * (g.re - g.width / 2) / g.re, "mm");
    int index = 1;
    for (const BevelWheel* w : {&g.w1, &g.w2}) {
        const std::string i = std::to_string(index++);
        const double deg = 180 / kPi;
        const double de = m * w->z;
        b.row("delta" + i, "Угол делительного конуса δ" + i, "Reference cone angle " + i, w->delta * deg, "deg");
        b.row("deltaA" + i, "Угол конуса вершин δa" + i, "Tip cone angle " + i, w->deltaA * deg, "deg");
        b.row("deltaF" + i, "Угол конуса впадин δf" + i, "Root cone angle " + i, w->deltaF * deg, "deg");
        b.row("de" + i, "Внешний делительный диаметр de" + i, "Outer reference diameter " + i, de, "mm");
        b.row("dae" + i, "Внешний диаметр вершин dae" + i, "Outer tip diameter " + i, w->dae, "mm");
        b.row("dfe" + i, "Внешний диаметр впадин dfe" + i, "Outer root diameter " + i, de - 2 * w->hf * std::cos(w->delta), "mm");
        b.row("B" + i, "Расстояние до внешней окружности вершин B" + i, "Apex to outer tip circle " + i,
              g.re * std::cos(w->delta) - w->ha * std::sin(w->delta), "mm");
        b.row("zv" + i, "Эквивалентное число зубьев zv" + i, "Virtual tooth number " + i, w->z / std::cos(w->delta));
    }
    const double zv1 = g.w1.z / std::cos(g.w1.delta), zv2 = g.w2.z / std::cos(g.w2.delta);
    const auto part = [&](double zv, double x) {
        const double ra = m * (zv / 2 + 1 + x), rb = m * zv / 2 * std::cos(kAlpha);
        return std::sqrt(ra * ra - rb * rb);
    };
    const double eps = (part(zv1, g.w1.x) + part(zv2, g.w2.x) - m * (zv1 + zv2) / 2 * std::sin(kAlpha)) / (kPi * m * std::cos(kAlpha));
    b.row("epsAlpha", "Коэффициент перекрытия εvα (эквивалентная передача)", "Contact ratio of the virtual pair", eps);
    for (const BevelWheel* w : {&g.w1, &g.w2})
        if (w->z / std::cos(w->delta) < 2 * (1 - w->x) / (std::sin(kAlpha) * std::sin(kAlpha)))
            b.warn("Подрезание зубьев: увеличьте число зубьев или смещение", "Undercut teeth: increase the tooth number or the shift");
    if (g.width > 10 * m) b.warn("Ширина венца больше 10 модулей", "The face width exceeds 10 modules");
    b.review("Зуб прямой или тангенциальный (линия зуба — прямая развёртки делительного конуса, касательная к окружности ρ = Rm·sin βm; для βm > 0 в поперечном сечении профиль как у прямого зуба); профиль — приближение Тредголда на дополнительном конусе; расчёт прочности не выполняется; направление зуба «правое» (линия зуба поворачивается против часовой стрелки при удалении от вершины конуса) и формулы требуют сверки с ГОСТ 19624 и ГОСТ 21354",
             "The tooth is straight or tangential (the tooth line is a straight line of the developed pitch cone tangent to the circle rho = Rm sin(beta_m); for beta_m > 0 the transverse section keeps the profile of the straight tooth); the profile is the Tredgold approximation on the back cone; no strength calculation; the 'right' hand (the tooth line turns counterclockwise going away from the cone apex) and the formulas need a check against GOST 19624 and GOST 21354");
    out.report = std::move(b.report);
    return out;
}

// ---------------------------------------------------------------- worm drive

WormResult calculateWorm(const Params& p) {
    WormResult out;
    WormPair& g = out.pair;
    g.module = inRange(p.num("module"), 0.5, 25, "module");
    g.q = inRange(p.num("q"), 6, 25, "q");
    g.z1 = std::stoi(p.str("z1"));
    g.z2 = p.integer("z2", 17, 200);
    g.x = inRange(p.num("x"), -1, 1, "x");
    g.rightHand = p.str("hand") == "right";
    g.bore1 = p.nonNegative("bore1");
    g.bore2 = p.positive("bore2");
    const double m = g.module;
    g.gamma = std::atan(g.z1 / g.q);
    if (g.gamma > 30 * kPi / 180) throw InputError("the lead angle is above 30 degrees: increase q");
    g.d1 = g.q * m;
    g.da1 = g.d1 + 2 * m;
    g.df1 = g.d1 - 2.4 * m;
    g.d2 = g.z2 * m;
    g.da2 = g.d2 + 2 * (1 + g.x) * m;
    g.df2 = g.d2 - 2 * (1.2 - g.x) * m;
    g.daM2 = g.da2 + 6 * m / (g.z1 + 2);
    g.aw = 0.5 * m * (g.q + g.z2 + 2 * g.x);
    const double b2max = (g.z1 == 4 ? 0.67 : 0.75) * g.da1;
    const double b1min = (g.z1 == 4 ? 12.5 + 0.09 * g.z2 : 11 + 0.06 * g.z2) * m;
    const double width = p.nonNegative("width"), length = p.nonNegative("length");
    g.width = width > 0 ? width : std::floor(b2max);
    g.length = length > 0 ? length : std::ceil(b1min);
    if (g.length < 4 * m || g.length > 40 * m) throw InputError("the worm thread length must be between 4 and 40 modules");
    if (g.bore1 > 0 && g.bore1 > g.df1 - 2 * m) throw InputError("the worm bore is too large for the root diameter");
    if (g.bore2 > g.df2 - 2 * m) throw InputError("the gear bore is too large for the root diameter");

    Builder b;
    b.report.titleRu = "Расчёт червячной передачи";
    b.report.titleEn = "Worm gear drive calculation";
    b.section("geometry", "Геометрия (ГОСТ 19650)", "Geometry (GOST 19650)");
    b.row("ratio", "Передаточное число u", "Gear ratio u", static_cast<double>(g.z2) / g.z1);
    b.row("aw", "Межосевое расстояние aw", "Center distance aw", g.aw, "mm");
    b.row("gamma", "Делительный угол подъёма γ", "Lead angle", g.gamma * 180 / kPi, "deg");
    b.row("pitch", "Расчётный шаг p = πm", "Axial pitch", kPi * m, "mm");
    b.row("lead", "Ход витка pz", "Lead", kPi * m * g.z1, "mm");
    b.row("d1", "Делительный диаметр червяка d1", "Worm reference diameter", g.d1, "mm");
    b.row("dw1", "Начальный диаметр червяка dw1", "Worm working diameter", (g.q + 2 * g.x) * m, "mm");
    b.row("da1", "Диаметр вершин червяка da1", "Worm tip diameter", g.da1, "mm");
    b.row("df1", "Диаметр впадин червяка df1", "Worm root diameter", g.df1, "mm");
    b.row("b1", "Длина нарезанной части b1", "Thread length", g.length, "mm");
    b.row("d2", "Делительный диаметр колеса d2", "Wheel reference diameter", g.d2, "mm");
    b.row("da2", "Диаметр вершин колеса da2", "Wheel tip diameter", g.da2, "mm");
    b.row("df2", "Диаметр впадин колеса df2", "Wheel root diameter", g.df2, "mm");
    b.row("daM2", "Наибольший диаметр колеса daM2", "Wheel outside diameter", g.daM2, "mm");
    b.row("throat", "Радиус выемки вершин колеса", "Wheel throat radius", 0.5 * g.d1 - m, "mm");
    b.row("b2", "Ширина венца колеса b2", "Wheel face width", g.width, "mm");

    if (g.width > b2max + 1e-9) b.warn("Ширина венца колеса больше рекомендуемой", "The wheel face width is above the recommended one");
    if (g.length < b1min - 1e-9) b.warn("Длина нарезки червяка меньше рекомендуемой", "The worm thread is shorter than recommended");
    if (g.z2 < 28) b.warn("Меньше 28 зубьев колеса: возможно подрезание", "Fewer than 28 wheel teeth: possible undercut");
    b.review("Колесо модели — цилиндрическое косозубое без выемки вершин (глобоидного охвата нет), червяк — архимедов (ZA); расчёт прочности не выполняется; формулы требуют сверки с ГОСТ 19650",
             "The model wheel is a cylindrical helical gear without the throat; the worm is Archimedean (ZA); no strength calculation; formulas need a check against GOST 19650");
    out.report = std::move(b.report);
    return out;
}

}  // namespace bendcore::assembly_v2::generators::detail
