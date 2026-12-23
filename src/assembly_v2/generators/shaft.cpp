// Stepped shaft on two supports: reactions, moment diagrams, exact integration of the elastic line
// for a piecewise constant section, fatigue safety factors (reference method, needs a human check).

#include "internal.hpp"

#include <bendcore/assembly_v2/keys.hpp>

#include <algorithm>
#include <functional>
#include <limits>

namespace bendcore::assembly_v2::generators::detail {

double Shaft::diameterAt(double x) const {
    double start = 0.0;
    for (const ShaftStep& s : steps) {
        if (x < start + s.length) return s.d;
        start += s.length;
    }
    return steps.back().d;
}

namespace {

// Linear interpolation over a table sorted by the first column, clamped at the ends.
double table(const std::vector<std::pair<double, double>>& t, double x) {
    if (x <= t.front().first) return t.front().second;
    for (std::size_t i = 1; i < t.size(); ++i)
        if (x <= t[i].first)
            return t[i - 1].second + (t[i].second - t[i - 1].second) * (x - t[i - 1].first) / (t[i].first - t[i - 1].first);
    return t.back().second;
}

struct PointLoad { double x, fy, fz; };

// Bending moment (N·mm) of the plane `pick` just to the left or right does not matter: M is continuous.
double momentAt(const std::vector<PointLoad>& loads, double x, bool y) {
    double m = 0.0;
    for (const PointLoad& f : loads)
        if (f.x < x) m += (y ? f.fy : f.fz) * (x - f.x);
    return m;
}

struct Elastic {
    std::vector<double> x, y, slope;  // at the breakpoints (dense)
};

// EI y'' = M, y(a) = y(b) = 0. M is linear and EI constant on every interval, so the integration is exact.
Elastic elastic(const std::vector<double>& xs, const std::function<double(double)>& stiffness,
                const std::function<double(double)>& moment, double a, double b) {
    Elastic e;
    e.x = xs;
    e.y.assign(xs.size(), 0.0);
    e.slope.assign(xs.size(), 0.0);
    for (std::size_t i = 1; i < xs.size(); ++i) {
        const double h = xs[i] - xs[i - 1];
        const double ei = stiffness(0.5 * (xs[i] + xs[i - 1]));
        const double m0 = moment(xs[i - 1]), m1 = (moment(xs[i]) - m0) / h;
        e.slope[i] = e.slope[i - 1] + (m0 * h + m1 * h * h / 2) / ei;
        e.y[i] = e.y[i - 1] + e.slope[i - 1] * h + (m0 * h * h / 2 + m1 * h * h * h / 6) / ei;
    }
    auto at = [&](double x) {
        const auto it = std::min_element(xs.begin(), xs.end(), [&](double p, double q) { return std::abs(p - x) < std::abs(q - x); });
        return e.y[static_cast<std::size_t>(it - xs.begin())];
    };
    const double c1 = -(at(b) - at(a)) / (b - a);
    const double c0 = -at(a) - c1 * a;
    for (std::size_t i = 0; i < xs.size(); ++i) {
        e.y[i] += c0 + c1 * xs[i];
        e.slope[i] += c1;
    }
    return e;
}

}  // namespace

ShaftResult calculateShaft(const Params& p) {
    ShaftResult out;
    Shaft& s = out.shaft;
    for (const auto& row : parseRows(p.str("steps"), "the list of steps", 2, 2)) {
        if (!(row[0] > 0.0 && row[1] > 0.0)) throw InputError("a shaft step needs a diameter and a length > 0");
        s.steps.push_back({row[0], row[1]});
        s.length += row[1];
    }
    if (s.steps.empty() || s.steps.size() > 20) throw InputError("the shaft needs from 1 to 20 steps");
    s.chamfer = p.nonNegative("chamfer");
    if (s.chamfer >= 0.25 * std::min(s.steps.front().d, s.steps.back().d) ||
        s.chamfer >= 0.5 * std::min(s.steps.front().length, s.steps.back().length))
        throw InputError("the end chamfer is too large");
    const auto supports = parseRows(p.str("supports"), "the supports", 1, 2);
    std::vector<double> sup;
    for (const auto& r : supports) sup.insert(sup.end(), r.begin(), r.end());
    if (sup.size() != 2) throw InputError("the shaft needs exactly two supports");
    s.supportA = std::min(sup[0], sup[1]);
    s.supportB = std::max(sup[0], sup[1]);
    if (s.supportA < 0 || s.supportB > s.length || s.supportB - s.supportA < 1e-3) throw InputError("the supports must be two different points of the shaft");

    for (const auto& r : parseRows(p.str("grooves"), "the list of grooves", 3, 3)) {
        const ShaftGroove g{r[0], r[1], r[2]};
        if (!(g.width > 0 && g.depth > 0) || g.x <= s.chamfer || g.x + g.width >= s.length - s.chamfer)
            throw InputError("a groove must lie inside the shaft");
        double start = 0.0;
        bool inside = false;
        for (const ShaftStep& st : s.steps) {
            if (g.x > start && g.x + g.width < start + st.length) inside = 2 * g.depth < st.d;
            start += st.length;
        }
        if (!inside) throw InputError("a groove must lie within one step and be shallower than its radius");
        s.grooves.push_back(g);
    }
    std::sort(s.grooves.begin(), s.grooves.end(), [](const ShaftGroove& a, const ShaftGroove& b) { return a.x < b.x; });
    for (std::size_t i = 1; i < s.grooves.size(); ++i)
        if (s.grooves[i].x <= s.grooves[i - 1].x + s.grooves[i - 1].width) throw InputError("grooves overlap");

    for (const auto& r : parseRows(p.str("keyways"), "the list of keyways", 2, 2)) {
        ShaftKeyway k;
        k.x = r[0];
        k.length = r[1];
        double start = 0.0, d = 0.0;
        for (const ShaftStep& st : s.steps) {
            if (k.x >= start && k.x + k.length <= start + st.length) d = st.d;
            start += st.length;
        }
        if (d == 0.0) throw InputError("a keyway must lie within one step");
        const auto row = fasteners::keyRowForShaft(d);
        if (!row) throw InputError("no parallel key for a shaft diameter outside 6 to 110 mm");
        k.b = row.value().b;
        k.h = row.value().h;
        k.t1 = row.value().t1;
        const auto& series = fasteners::keyLengthSeries();
        if (std::find(series.begin(), series.end(), k.length) == series.end() || k.length < row.value().lMin ||
            k.length > row.value().lMax)
            throw InputError("the keyway length must be a key length of GOST 23360 for this diameter");
        s.keyways.push_back(k);
    }
    for (std::size_t i = 0; i < s.keyways.size(); ++i)
        for (std::size_t j = 0; j < i; ++j)
            if (s.keyways[i].x < s.keyways[j].x + s.keyways[j].length && s.keyways[j].x < s.keyways[i].x + s.keyways[i].length)
                throw InputError("keyways overlap");

    const double e = p.positive("elasticity");
    const double sigmaB = p.positive("sigmaB");
    const double required = p.positive("safety");
    const double torque = p.num("torque");
    const double t1 = std::min(p.num("torqueFrom"), p.num("torqueTo"));
    const double t2 = std::max(p.num("torqueFrom"), p.num("torqueTo"));
    if (torque != 0.0 && (t1 < 0 || t2 > s.length)) throw InputError("the torque section must lie on the shaft");

    std::vector<PointLoad> loads;
    double sumY = 0, sumZ = 0, mY = 0, mZ = 0;
    const double span = s.supportB - s.supportA;
    for (const auto& r : parseRows(p.str("forces"), "the list of forces", 2, 3)) {
        const PointLoad f{r[0], r[1], r.size() > 2 ? r[2] : 0.0};
        if (f.x < 0 || f.x > s.length) throw InputError("a force must act on the shaft");
        loads.push_back(f);
        sumY += f.fy;
        sumZ += f.fz;
        mY += f.fy * (f.x - s.supportA);
        mZ += f.fz * (f.x - s.supportA);
    }
    const double rby = -mY / span, rbz = -mZ / span;
    const double ray = -sumY - rby, raz = -sumZ - rbz;
    std::vector<PointLoad> all = loads;
    all.push_back({s.supportA, ray, raz});
    all.push_back({s.supportB, rby, rbz});

    // Breakpoints: ends, supports, loads, section changes; then subdivided for the diagrams.
    std::vector<double> marks = {0.0, s.length, s.supportA, s.supportB, t1, t2};
    double at = 0.0;
    for (const ShaftStep& st : s.steps) marks.push_back(at += st.length);
    for (const PointLoad& f : loads) marks.push_back(f.x);
    for (const ShaftGroove& g : s.grooves) {
        marks.push_back(g.x);
        marks.push_back(g.x + g.width);
    }
    std::sort(marks.begin(), marks.end());
    std::vector<double> xs{0.0};
    for (const double m : marks) {
        if (m <= xs.back() + 1e-9 || m > s.length + 1e-9) continue;
        const double from = xs.back();
        const int n = std::max(1, static_cast<int>(std::ceil((m - from) / (s.length / 200.0))));
        for (int i = 1; i <= n; ++i) xs.push_back(i == n ? m : from + (m - from) * i / n);
    }
    auto diameter = [&](double x) {
        for (const ShaftGroove& g : s.grooves)
            if (x > g.x && x < g.x + g.width) return s.diameterAt(x) - 2 * g.depth;
        return s.diameterAt(x);
    };
    auto stiffness = [&](double x) { return e * kPi * std::pow(diameter(x), 4) / 64.0; };
    const Elastic ey = elastic(xs, stiffness, [&](double x) { return momentAt(all, x, true); }, s.supportA, s.supportB);
    const Elastic ez = elastic(xs, stiffness, [&](double x) { return momentAt(all, x, false); }, s.supportA, s.supportB);
    auto indexOf = [&](double x) {
        return static_cast<std::size_t>(std::min_element(xs.begin(), xs.end(), [&](double a, double b) {
                                            return std::abs(a - x) < std::abs(b - x);
                                        }) - xs.begin());
    };

    Builder b;
    b.report.titleRu = "Расчёт вала";
    b.report.titleEn = "Shaft calculation";
    b.section("supports", "Реакции опор", "Support reactions");
    b.row("RAy", "Опора A, Ry", "Support A, Ry", ray, "N");
    b.row("RAz", "Опора A, Rz", "Support A, Rz", raz, "N");
    b.row("RBy", "Опора B, Ry", "Support B, Ry", rby, "N");
    b.row("RBz", "Опора B, Rz", "Support B, Rz", rbz, "N");

    Diagram my{"momentY", "Изгибающий момент в плоскости Y", "Bending moment, plane Y", "N·m", {}, {}};
    Diagram mz{"momentZ", "Изгибающий момент в плоскости Z", "Bending moment, plane Z", "N·m", {}, {}};
    Diagram m{"moment", "Суммарный изгибающий момент", "Resultant bending moment", "N·m", {}, {}};
    Diagram tq{"torque", "Крутящий момент", "Torque", "N·m", {}, {}};
    Diagram def{"deflection", "Прогиб", "Deflection", "mm", {}, {}};
    double maxM = 0, maxF = 0;
    for (std::size_t i = 0; i < xs.size(); ++i) {
        const double a = momentAt(all, xs[i], true) / 1000, c = momentAt(all, xs[i], false) / 1000;
        const double res = std::hypot(a, c), f = std::hypot(ey.y[i], ez.y[i]);
        maxM = std::max(maxM, res);
        maxF = std::max(maxF, f);
        for (Diagram* d : {&my, &mz, &m, &tq, &def}) d->x.push_back(xs[i]);
        my.y.push_back(a);
        mz.y.push_back(c);
        m.y.push_back(res);
        tq.y.push_back(xs[i] >= t1 && xs[i] <= t2 ? torque : 0.0);
        def.y.push_back(f);
    }
    b.report.diagrams = {my, mz, m, tq, def};

    b.section("stiffness", "Жёсткость", "Stiffness");
    b.row("momentMax", "Наибольший изгибающий момент", "Largest bending moment", maxM, "N·m");
    b.row("deflectionMax", "Наибольший прогиб", "Largest deflection", maxF, "mm");
    for (std::size_t k = 0; k < loads.size(); ++k) {
        const std::size_t i = indexOf(loads[k].x);
        const std::string n = std::to_string(k + 1);
        b.row("deflectionForce" + n, "Прогиб под силой " + n, "Deflection under force " + n, std::hypot(ey.y[i], ez.y[i]), "mm");
    }
    const std::size_t ia = indexOf(s.supportA), ib = indexOf(s.supportB);
    const double slopeA = std::hypot(ey.slope[ia], ez.slope[ia]), slopeB = std::hypot(ey.slope[ib], ez.slope[ib]);
    b.row("slopeA", "Угол поворота в опоре A", "Slope at support A", slopeA, "rad");
    b.row("slopeB", "Угол поворота в опоре B", "Slope at support B", slopeB, "rad");
    if (std::max(slopeA, slopeB) > 0.005)
        b.warn("Угол поворота в опоре больше 0,005 рад (предел для шариковых подшипников)",
               "The slope at a support exceeds 0.005 rad (limit for ball bearings)");
    if (maxF > 0.0003 * span)
        b.warn("Прогиб больше 0,0003 расстояния между опорами", "The deflection exceeds 0.0003 of the span");

    // Fatigue: reversing bending (rotating shaft), pulsating torsion.
    struct Section { double x, d; int kind; };  // 0 shoulder, 1 groove, 2 keyway, 3 load
    std::vector<Section> sections;
    double start = 0.0;
    for (std::size_t i = 0; i + 1 < s.steps.size(); ++i) {
        start += s.steps[i].length;
        if (s.steps[i].d != s.steps[i + 1].d) sections.push_back({start, std::min(s.steps[i].d, s.steps[i + 1].d), 0});
    }
    for (const ShaftGroove& g : s.grooves) {
        const double d = s.diameterAt(g.x) - 2 * g.depth;
        const double left = std::hypot(momentAt(all, g.x, true), momentAt(all, g.x, false));
        const double right = std::hypot(momentAt(all, g.x + g.width, true), momentAt(all, g.x + g.width, false));
        sections.push_back({left > right ? g.x : g.x + g.width, d, 1});
    }
    for (const ShaftKeyway& k : s.keyways) {
        double best = k.x, bm = -1;
        for (const double x : xs) {
            if (x < k.x || x > k.x + k.length) continue;
            const double v = std::hypot(momentAt(all, x, true), momentAt(all, x, false));
            if (v > bm) bm = v, best = x;
        }
        sections.push_back({best, s.diameterAt(best), 2});
    }
    for (const PointLoad& f : loads) sections.push_back({f.x, diameter(f.x), 3});

    const double s1 = 0.43 * sigmaB, tau1 = 0.58 * s1;
    const double psiT = 0.05, beta = 0.95;  // the mean bending stress of a rotating shaft is zero
    b.section("fatigue", "Усталостная прочность", "Fatigue strength");
    b.row("sigmaMinus1", "Предел выносливости σ-1", "Endurance limit in bending", s1, "MPa");
    double minSafety = std::numeric_limits<double>::infinity();
    int number = 0;
    std::sort(sections.begin(), sections.end(), [](const Section& a, const Section& c) { return a.x < c.x; });
    for (const Section& sec : sections) {
        const double mm = std::hypot(momentAt(all, sec.x, true), momentAt(all, sec.x, false));
        const double tt = (sec.x >= t1 - 1e-9 && sec.x <= t2 + 1e-9) ? std::abs(torque) * 1000 : 0.0;
        if (mm < 1e-6 && tt < 1e-6) continue;
        const double d = sec.d;
        double w = kPi * d * d * d / 32, wp = 2 * w;
        const ShaftKeyway* key = nullptr;
        for (const ShaftKeyway& k : s.keyways)
            if (sec.x >= k.x - 1e-9 && sec.x <= k.x + k.length + 1e-9) key = &k;
        if (key) {
            const double cut = key->b * key->t1 * std::pow(d - key->t1, 2) / (2 * d);
            w -= cut;
            wp -= cut;
        }
        double ks = 1.0, kt = 1.0;
        if (sec.kind == 0) ks = 1.8, kt = 1.4;
        if (sec.kind == 1) ks = 2.0, kt = 1.6;
        if (key) ks = std::max(ks, 2.0), kt = std::max(kt, 1.7);
        const double es = table({{15, 0.95}, {20, 0.92}, {30, 0.88}, {40, 0.85}, {50, 0.81}, {70, 0.76}, {100, 0.70}}, d);
        const double et = table({{15, 0.89}, {20, 0.83}, {30, 0.77}, {40, 0.73}, {50, 0.70}, {70, 0.67}, {100, 0.59}}, d);
        const double sigmaA = mm / w, tauA = tt / (2 * wp);
        const double sSigma = sigmaA > 0 ? s1 / (ks / (es * beta) * sigmaA) : std::numeric_limits<double>::infinity();
        const double sTau = tauA > 0 ? tau1 / (kt / (et * beta) * tauA + psiT * tauA) : std::numeric_limits<double>::infinity();
        const double total = 1.0 / std::sqrt(1.0 / (sSigma * sSigma) + 1.0 / (sTau * sTau));
        minSafety = std::min(minSafety, total);
        const std::string n = std::to_string(++number);
        const char* ru[] = {"галтель", "канавка", "шпоночный паз", "под силой"};
        const char* en[] = {"shoulder", "groove", "keyway", "under a force"};
        b.row("safety" + n, "Сечение x = " + formatNumber(sec.x) + " (" + ru[sec.kind] + "), запас S",
              "Section x = " + formatNumber(sec.x) + " (" + en[sec.kind] + "), safety S", total);
    }
    b.row("safetyMin", "Наименьший запас прочности", "Smallest safety factor", minSafety);
    b.row("safetyRequired", "Требуемый запас", "Required safety factor", required);
    if (minSafety < required) b.warn("Запас прочности меньше требуемого", "The safety factor is below the required one");
    b.review("Коэффициенты концентрации, масштабный и поверхности и предел выносливости — справочные (σ-1 = 0,43σв); требуется проверка человеком",
             "Stress concentration, size and surface factors and the endurance limit are handbook approximations; a human must check them");
    b.review("Масса вала, осевые силы и податливость опор не учитываются; сечение паза в прогибе не учтено",
             "Own weight, axial forces and support compliance are ignored; keyways do not reduce the stiffness");
    out.report = std::move(b.report);
    return out;
}

}  // namespace bendcore::assembly_v2::generators::detail
