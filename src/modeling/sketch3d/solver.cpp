// Решатель связей 3D-эскиза: Левенберг — Марквардт на Eigen с точными производными
// (docs/modeling/SKETCH3D.md). Схема итераций и диагностики — по образцу решателя сопряжений сборки
// (src/assembly_v2/solver.cpp); код сторонних решателей не используется.

#include <bendcore/modeling/sketch3d_solver.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numbers>
#include <set>

namespace bendcore::modeling::sketch3d {

const char* toString(GeometryType type) noexcept {
    switch (type) {
        case GeometryType::Line: return "line";
        case GeometryType::Arc3: return "arc3";
        case GeometryType::ArcCenter: return "arcCenter";
        case GeometryType::Spline: return "spline";
    }
    return "?";
}

const char* toString(ConstraintType type) noexcept {
    switch (type) {
        case ConstraintType::Coincident: return "coincident";
        case ConstraintType::Fix: return "fix";
        case ConstraintType::ParallelAxis: return "parallelAxis";
        case ConstraintType::Parallel: return "parallel";
        case ConstraintType::Perpendicular: return "perpendicular";
        case ConstraintType::PointOnCurve: return "pointOnCurve";
        case ConstraintType::Tangent: return "tangent";
        case ConstraintType::EqualLength: return "equalLength";
        case ConstraintType::Distance: return "distance";
        case ConstraintType::Length: return "length";
        case ConstraintType::Angle: return "angle";
        case ConstraintType::Radius: return "radius";
        case ConstraintType::ArcEnd: return "arcEnd";
        case ConstraintType::External: return "external";
    }
    return "?";
}

const char* toString(Status status) noexcept {
    switch (status) {
        case Status::Solved: return "solved";
        case Status::Conflicting: return "conflicting";
        case Status::NotConverged: return "notConverged";
        case Status::Invalid: return "invalid";
    }
    return "?";
}

namespace {

constexpr double kPi = std::numbers::pi;

// ---------------------------------------------------------------------------------------------
// Двойные числа: значение и градиент по локальным неизвестным ограничения. Пустой градиент — нуль.

struct Dual {
    double v = 0.0;
    Eigen::VectorXd g;
    Dual() = default;
    Dual(double x) : v(x) {}  // NOLINT: константы входят в выражения неявно
};

Eigen::VectorXd lin(double a, const Eigen::VectorXd& x, double b, const Eigen::VectorXd& y) {
    if (x.size() == 0 && y.size() == 0) return {};
    if (x.size() == 0) return b * y;
    if (y.size() == 0) return a * x;
    return a * x + b * y;
}

Dual operator+(const Dual& a, const Dual& b) {
    Dual r;
    r.v = a.v + b.v;
    r.g = lin(1, a.g, 1, b.g);
    return r;
}
Dual operator-(const Dual& a, const Dual& b) {
    Dual r;
    r.v = a.v - b.v;
    r.g = lin(1, a.g, -1, b.g);
    return r;
}
Dual operator-(const Dual& a) {
    Dual r;
    r.v = -a.v;
    r.g = lin(-1, a.g, 0, {});
    return r;
}
Dual operator*(const Dual& a, const Dual& b) {
    Dual r;
    r.v = a.v * b.v;
    r.g = lin(b.v, a.g, a.v, b.g);
    return r;
}
Dual operator/(const Dual& a, const Dual& b) {
    Dual r;
    r.v = a.v / b.v;
    r.g = lin(1.0 / b.v, a.g, -a.v / (b.v * b.v), b.g);
    return r;
}
Dual sqrtD(const Dual& a) {
    Dual r;
    r.v = std::sqrt(a.v);
    const double k = r.v > 1e-300 ? 0.5 / r.v : 0.0;
    r.g = lin(k, a.g, 0, {});
    return r;
}
Dual atan2D(const Dual& y, const Dual& x) {
    Dual r;
    r.v = std::atan2(y.v, x.v);
    const double den = x.v * x.v + y.v * y.v;
    r.g = den > 0 ? lin(x.v / den, y.g, -y.v / den, x.g) : Eigen::VectorXd();
    return r;
}

struct V {
    Dual x, y, z;
};
V operator+(const V& a, const V& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V operator-(const V& a, const V& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V operator*(const V& a, const Dual& k) { return {a.x * k, a.y * k, a.z * k}; }
V operator/(const V& a, const Dual& k) { return {a.x / k, a.y / k, a.z / k}; }
Dual dot(const V& a, const V& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V cross(const V& a, const V& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
Dual norm(const V& a) { return sqrtD(dot(a, a)); }
V unit(const V& a) { return a / norm(a); }
V constant(const Vec3& p) { return {Dual(p.x()), Dual(p.y()), Dual(p.z())}; }
Vec3 value(const V& a) { return {a.x.v, a.y.v, a.z.v}; }

// ---------------------------------------------------------------------------------------------
// Сплайн: естественный кубический, параметр — длина хорды. Шаблон по скаляру (double и Dual).

template <class S>
struct Vec {
    S x, y, z;
};

double dnorm(const Vec3& v) { return v.norm(); }

// Моменты (вторые производные) в точках. Нулевая длина хорды — ложь.
bool splineMoments(const std::vector<V>& P, std::vector<Dual>& h, std::vector<V>& M) {
    const std::size_t n = P.size();
    h.assign(n - 1, Dual());
    for (std::size_t i = 0; i + 1 < n; ++i) {
        h[i] = norm(P[i + 1] - P[i]);
        if (!(h[i].v > 1e-12)) return false;
    }
    M.assign(n, V{Dual(0.0), Dual(0.0), Dual(0.0)});
    if (n < 3) return true;
    const std::size_t m = n - 2;
    std::vector<Dual> cp(m);
    std::vector<V> dp(m, V{Dual(0.0), Dual(0.0), Dual(0.0)});
    for (std::size_t k = 0; k < m; ++k) {
        const std::size_t i = k + 1;
        const Dual a = h[i - 1], b = Dual(2.0) * (h[i - 1] + h[i]), c = h[i];
        const V rhs = ((P[i + 1] - P[i]) / h[i] - (P[i] - P[i - 1]) / h[i - 1]) * Dual(6.0);
        if (k == 0) {
            cp[k] = c / b;
            dp[k] = rhs / b;
        } else {
            const Dual den = b - a * cp[k - 1];
            cp[k] = c / den;
            dp[k] = (rhs - dp[k - 1] * a) / den;
        }
    }
    M[m] = dp[m - 1];  // M[n-2]
    for (std::size_t k = m - 1; k-- > 0;) M[k + 1] = dp[k] - M[k + 2] * cp[k];
    return true;
}

V splineAt(const std::vector<V>& P, const std::vector<Dual>& h, const std::vector<V>& M, std::size_t i, const Dual& u) {
    const Dual hi = h[i];
    const Dual w = hi - u;
    const V a = M[i] * (w * w * w / (Dual(6.0) * hi)) + M[i + 1] * (u * u * u / (Dual(6.0) * hi));
    const V b = (P[i] / hi - M[i] * (hi / Dual(6.0))) * w + (P[i + 1] / hi - M[i + 1] * (hi / Dual(6.0))) * u;
    return a + b;
}

V splineEnd(const std::vector<V>& P, const std::vector<Dual>& h, const std::vector<V>& M, bool atEnd) {
    const std::size_t n = P.size();
    if (!atEnd) return (P[1] - P[0]) / h[0] - (M[0] * Dual(2.0) + M[1]) * (h[0] / Dual(6.0));
    return (P[n - 1] - P[n - 2]) / h[n - 2] + (M[n - 2] + M[n - 1] * Dual(2.0)) * (h[n - 2] / Dual(6.0));
}

// Производная сплайна по параметру на звене i в точке u (только значения).
Vec3 splineDerivativeValue(const std::vector<V>& P, const std::vector<Dual>& h, const std::vector<V>& M, std::size_t i,
                           double u) {
    const double hi = h[i].v, w = hi - u;
    const Vec3 m0 = value(M[i]), m1 = value(M[i + 1]), p0 = value(P[i]), p1 = value(P[i + 1]);
    return -m0 * (w * w / (2 * hi)) + m1 * (u * u / (2 * hi)) - (p0 / hi - m0 * (hi / 6)) + (p1 / hi - m1 * (hi / 6));
}

Vec3 splineValue(const std::vector<V>& P, const std::vector<Dual>& h, const std::vector<V>& M, std::size_t i, double u) {
    return value(splineAt(P, h, M, i, Dual(u)));
}

// Ближайшая точка сплайна к p: звено и параметр на нём (значения).
void splineNearest(const std::vector<V>& P, const std::vector<Dual>& h, const std::vector<V>& M, const Vec3& p,
                   std::size_t& seg, double& u) {
    double best = std::numeric_limits<double>::infinity();
    const std::size_t n = P.size();
    for (std::size_t i = 0; i + 1 < n; ++i) {
        const double hi = h[i].v;
        constexpr int kSamples = 16;
        for (int s = 0; s <= kSamples; ++s) {
            const double us = hi * s / kSamples;
            const double d = (splineValue(P, h, M, i, us) - p).squaredNorm();
            if (d < best) {
                best = d;
                seg = i;
                u = us;
            }
        }
    }
    // Ньютон по расстоянию на выбранном звене.
    for (int it = 0; it < 30; ++it) {
        const double hi = h[seg].v;
        const Vec3 c = splineValue(P, h, M, seg, u);
        const Vec3 d1 = splineDerivativeValue(P, h, M, seg, u);
        const double eps = 1e-6 * hi;
        const Vec3 d2 = (splineDerivativeValue(P, h, M, seg, std::min(hi, u + eps)) -
                         splineDerivativeValue(P, h, M, seg, std::max(0.0, u - eps))) /
                        (std::min(hi, u + eps) - std::max(0.0, u - eps));
        const double g = (c - p).dot(d1);
        const double H = d1.dot(d1) + (c - p).dot(d2);
        if (!(H > 1e-14)) break;
        const double next = std::clamp(u - g / H, 0.0, hi);
        if (std::abs(next - u) < 1e-14 * (1 + hi)) {
            u = next;
            break;
        }
        u = next;
    }
}

// ---------------------------------------------------------------------------------------------
// Дуга

struct ArcD {
    V center, normal;
    Dual radius;
    Dual sweep;
    bool ok = false;
};

// P — точки дуги (в порядке Geometry::points).
ArcD arcOf(const Geometry& g, const std::vector<V>& P) {
    ArcD a;
    if (g.type == GeometryType::Arc3) {
        const V ab = P[1] - P[0], ac = P[2] - P[0];
        const V w = cross(ab, ac);
        const Dual ww = dot(w, w);
        if (!(ww.v > 1e-18)) return a;
        a.center = P[0] + cross(ac * dot(ab, ab) - ab * dot(ac, ac), w) / (Dual(2.0) * ww);
        a.normal = w / sqrtD(ww);
        const V s = P[0] - a.center, e = P[2] - a.center, m = P[1] - a.center;
        a.radius = norm(s);
        const Dual theta = atan2D(norm(cross(s, e)), dot(s, e));
        const bool minor = dot(m, s + e).v > 0.0;
        a.sweep = minor ? theta : Dual(2.0 * kPi) - theta;
        a.ok = a.radius.v > 1e-12;
    } else {  // ArcCenter: centre, start, end
        const V s = P[1] - P[0], e = P[2] - P[0];
        const V w = cross(s, e);
        const Dual ww = dot(w, w);
        if (!(ww.v > 1e-18)) return a;
        a.center = P[0];
        a.normal = w / sqrtD(ww);
        a.radius = norm(s);
        const Dual theta = atan2D(norm(w), dot(s, e));
        a.sweep = g.large ? Dual(2.0 * kPi) - theta : theta;
        a.ok = a.radius.v > 1e-12;
    }
    return a;
}

bool isArc(GeometryType t) { return t == GeometryType::Arc3 || t == GeometryType::ArcCenter; }

// Номера точек начала и конца кривой (индексы в Geometry::points).
std::pair<int, int> endSlots(const Geometry& g) {
    switch (g.type) {
        case GeometryType::Line: return {0, 1};
        case GeometryType::Arc3: return {0, 2};
        case GeometryType::ArcCenter: return {1, 2};
        case GeometryType::Spline: return {0, static_cast<int>(g.points.size()) - 1};
    }
    return {0, 1};
}

int minPoints(GeometryType t) {
    switch (t) {
        case GeometryType::Line: return 2;
        case GeometryType::Arc3:
        case GeometryType::ArcCenter: return 3;
        case GeometryType::Spline: return 2;
    }
    return 2;
}

// ---------------------------------------------------------------------------------------------
// Подготовка задачи

struct TangentEnds {
    int pa = -1;  // концы: true — конец кривой
    bool endA = false;
    bool endB = false;
};

struct Prepared {
    std::vector<int> pts;     // точки, от которых зависит ограничение (по возрастанию)
    int row = 0;              // первая строка невязки
    int rows = 0;
    TangentEnds tangent;
    bool active = true;       // не справочное
};

std::string label(const Problem& p, std::size_t k) {
    const Constraint& c = p.constraints[k];
    return c.name.empty() ? std::string(toString(c.type)) + " #" + std::to_string(k + 1) : c.name;
}

}  // namespace

int equationCount(const Problem& problem, const Constraint& c) {
    switch (c.type) {
        case ConstraintType::Coincident:
        case ConstraintType::Fix:
        case ConstraintType::Parallel:
        case ConstraintType::Tangent: return 3;
        case ConstraintType::ParallelAxis: return 2;
        case ConstraintType::Perpendicular:
        case ConstraintType::EqualLength:
        case ConstraintType::Distance:
        case ConstraintType::Length:
        case ConstraintType::Angle:
        case ConstraintType::Radius:
        case ConstraintType::ArcEnd: return 1;
        case ConstraintType::PointOnCurve: {
            if (c.b < 0 || static_cast<std::size_t>(c.b) >= problem.geometry.size()) return 3;
            return isArc(problem.geometry[static_cast<std::size_t>(c.b)].type) ? 2 : 3;
        }
        case ConstraintType::External: return c.externalRows;
    }
    return 0;
}

namespace {

// Проверка индексов и подготовка списка точек ограничения.
bool prepare(const Problem& pr, std::size_t k, Prepared& out, std::string& why) {
    const Constraint& c = pr.constraints[k];
    const int np = static_cast<int>(pr.points.size());
    const int ng = static_cast<int>(pr.geometry.size());
    auto isPoint = [&](int i) { return i >= 0 && i < np; };
    auto isGeo = [&](int i) { return i >= 0 && i < ng; };
    std::set<int> pts;
    auto addGeo = [&](int e) {
        for (int p : pr.geometry[static_cast<std::size_t>(e)].points) pts.insert(p);
    };
    auto isLine = [&](int e) { return pr.geometry[static_cast<std::size_t>(e)].type == GeometryType::Line; };
    const std::string name = label(pr, k);
    switch (c.type) {
        case ConstraintType::Coincident:
        case ConstraintType::Distance:
            if (!isPoint(c.a) || !isPoint(c.b)) {
                why = name + ": point index out of range";
                return false;
            }
            if (c.a == c.b) {
                why = name + ": the two points are the same point";
                return false;
            }
            pts = {c.a, c.b};
            break;
        case ConstraintType::Fix:
        case ConstraintType::External:
            if (!isPoint(c.a)) {
                why = name + ": point index out of range";
                return false;
            }
            if (c.type == ConstraintType::External && (c.externalRows <= 0 || !c.external)) {
                why = name + ": the external constraint has no residual";
                return false;
            }
            pts = {c.a};
            break;
        case ConstraintType::ParallelAxis:
            if (!isGeo(c.a) || !isLine(c.a) || c.b < 0 || c.b > 2) {
                why = name + ": needs a line and an axis 0 (X), 1 (Y) or 2 (Z)";
                return false;
            }
            addGeo(c.a);
            break;
        case ConstraintType::Parallel:
        case ConstraintType::Perpendicular:
        case ConstraintType::Angle:
            if (!isGeo(c.a) || !isGeo(c.b) || !isLine(c.a) || !isLine(c.b) || c.a == c.b) {
                why = name + ": needs two different lines";
                return false;
            }
            addGeo(c.a);
            addGeo(c.b);
            break;
        case ConstraintType::PointOnCurve:
            if (!isPoint(c.a) || !isGeo(c.b)) {
                why = name + ": needs a point and a curve";
                return false;
            }
            pts.insert(c.a);
            addGeo(c.b);
            break;
        case ConstraintType::EqualLength: {
            if (!isGeo(c.a) || !isGeo(c.b) || c.a == c.b) {
                why = name + ": needs two different curves";
                return false;
            }
            const bool la = isLine(c.a), lb = isLine(c.b);
            const bool aa = isArc(pr.geometry[static_cast<std::size_t>(c.a)].type);
            const bool ab = isArc(pr.geometry[static_cast<std::size_t>(c.b)].type);
            if (!((la && lb) || (aa && ab))) {
                why = name + ": equal length needs two lines or two arcs (equal radii)";
                return false;
            }
            addGeo(c.a);
            addGeo(c.b);
            break;
        }
        case ConstraintType::Length:
            if (!isGeo(c.a) || !(isLine(c.a) || isArc(pr.geometry[static_cast<std::size_t>(c.a)].type))) {
                why = name + ": length needs a line or an arc";
                return false;
            }
            addGeo(c.a);
            break;
        case ConstraintType::ArcEnd:
        case ConstraintType::Radius:
            if (!isGeo(c.a) || !isArc(pr.geometry[static_cast<std::size_t>(c.a)].type)) {
                why = name + ": radius needs an arc";
                return false;
            }
            addGeo(c.a);
            break;
        case ConstraintType::Tangent: {
            if (!isGeo(c.a) || !isGeo(c.b) || c.a == c.b) {
                why = name + ": needs two different curves";
                return false;
            }
            const Geometry& ga = pr.geometry[static_cast<std::size_t>(c.a)];
            const Geometry& gb = pr.geometry[static_cast<std::size_t>(c.b)];
            const auto ea = endSlots(ga), eb = endSlots(gb);
            const int ia[2] = {ga.points[static_cast<std::size_t>(ea.first)], ga.points[static_cast<std::size_t>(ea.second)]};
            const int ib[2] = {gb.points[static_cast<std::size_t>(eb.first)], gb.points[static_cast<std::size_t>(eb.second)]};
            bool found = false;
            auto coincident = [&](int p, int q) {
                if (p == q) return true;
                for (const Constraint& o : pr.constraints) {
                    if (o.type == ConstraintType::Coincident && !o.driven &&
                        ((o.a == p && o.b == q) || (o.a == q && o.b == p)))
                        return true;
                }
                return false;
            };
            for (int sa = 0; sa < 2 && !found; ++sa)
                for (int sb = 0; sb < 2 && !found; ++sb) {
                    if (coincident(ia[sa], ib[sb])) {
                        out.tangent.endA = sa == 1;
                        out.tangent.endB = sb == 1;
                        found = true;
                    }
                }
            if (!found) {
                why = name + ": tangent curves must share an end point (or have a coincident constraint between end points)";
                return false;
            }
            addGeo(c.a);
            addGeo(c.b);
            break;
        }
    }
    out.pts.assign(pts.begin(), pts.end());
    out.rows = equationCount(pr, c);
    return true;
}

// Локальные точки ограничения как двойные числа с градиентом по их координатам.
struct Local {
    std::vector<int> pts;
    std::vector<V> P;
    int slot(int global) const {
        for (std::size_t i = 0; i < pts.size(); ++i)
            if (pts[i] == global) return static_cast<int>(i);
        return -1;
    }
    const V& at(int global) const { return P[static_cast<std::size_t>(slot(global))]; }
};

Local makeLocal(const std::vector<int>& pts, const std::vector<Vec3>& x) {
    Local l;
    l.pts = pts;
    const int n = 3 * static_cast<int>(pts.size());
    for (std::size_t i = 0; i < pts.size(); ++i) {
        V v;
        Dual* c[3] = {&v.x, &v.y, &v.z};
        for (int k = 0; k < 3; ++k) {
            c[k]->v = x[static_cast<std::size_t>(pts[i])][k];
            c[k]->g = Eigen::VectorXd::Zero(n);
            c[k]->g[3 * static_cast<int>(i) + k] = 1.0;
        }
        l.P.push_back(v);
    }
    return l;
}

std::vector<V> geoPoints(const Local& l, const Geometry& g) {
    std::vector<V> p;
    for (int i : g.points) p.push_back(l.at(i));
    return p;
}

// Касательное направление кривой в её конце (точки — локальные).
bool tangentD(const Geometry& g, const std::vector<V>& P, bool atEnd, V& out) {
    switch (g.type) {
        case GeometryType::Line: out = P[1] - P[0]; return true;
        case GeometryType::Arc3:
        case GeometryType::ArcCenter: {
            const ArcD a = arcOf(g, P);
            if (!a.ok) return false;
            const auto es = endSlots(g);
            const V pe = P[static_cast<std::size_t>(atEnd ? es.second : es.first)] - a.center;
            out = cross(a.normal, pe);
            return true;
        }
        case GeometryType::Spline: {
            std::vector<Dual> h;
            std::vector<V> M;
            if (!splineMoments(P, h, M)) return false;
            out = splineEnd(P, h, M, atEnd);
            return true;
        }
    }
    return false;
}

// Невязка ограничения. false — вырожденная геометрия.
bool residualOf(const Problem& pr, const Constraint& c, const Prepared& pre, const Local& l, std::vector<Dual>& r) {
    r.clear();
    auto line = [&](int e, V& d) {
        const auto p = geoPoints(l, pr.geometry[static_cast<std::size_t>(e)]);
        d = p[1] - p[0];
        return d.x.v * d.x.v + d.y.v * d.y.v + d.z.v * d.z.v > 1e-24;
    };
    switch (c.type) {
        case ConstraintType::Coincident: {
            const V d = l.at(c.a) - l.at(c.b);
            r = {d.x, d.y, d.z};
            return true;
        }
        case ConstraintType::Fix: {
            const V d = l.at(c.a) - constant(c.target);
            r = {d.x, d.y, d.z};
            return true;
        }
        case ConstraintType::Distance: {
            r = {norm(l.at(c.b) - l.at(c.a)) - Dual(c.value)};
            return true;
        }
        case ConstraintType::ParallelAxis: {
            V d;
            if (!line(c.a, d)) return false;
            const V u = unit(d);
            if (c.b == 0) r = {u.y, u.z};
            if (c.b == 1) r = {u.x, u.z};
            if (c.b == 2) r = {u.x, u.y};
            return true;
        }
        case ConstraintType::Parallel: {
            V d1, d2;
            if (!line(c.a, d1) || !line(c.b, d2)) return false;
            const V w = cross(unit(d1), unit(d2));
            r = {w.x, w.y, w.z};
            return true;
        }
        case ConstraintType::Perpendicular: {
            V d1, d2;
            if (!line(c.a, d1) || !line(c.b, d2)) return false;
            r = {dot(unit(d1), unit(d2))};
            return true;
        }
        case ConstraintType::Angle: {
            V d1, d2;
            if (!line(c.a, d1) || !line(c.b, d2)) return false;
            r = {dot(unit(d1), unit(d2)) - Dual(std::cos(c.value * kPi / 180.0))};
            return true;
        }
        case ConstraintType::EqualLength: {
            const Geometry& ga = pr.geometry[static_cast<std::size_t>(c.a)];
            if (ga.type == GeometryType::Line) {
                V d1, d2;
                if (!line(c.a, d1) || !line(c.b, d2)) return false;
                r = {norm(d1) - norm(d2)};
            } else {
                const ArcD a1 = arcOf(ga, geoPoints(l, ga));
                const Geometry& gb = pr.geometry[static_cast<std::size_t>(c.b)];
                const ArcD a2 = arcOf(gb, geoPoints(l, gb));
                if (!a1.ok || !a2.ok) return false;
                r = {a1.radius - a2.radius};
            }
            return true;
        }
        case ConstraintType::Length: {
            const Geometry& g = pr.geometry[static_cast<std::size_t>(c.a)];
            if (g.type == GeometryType::Line) {
                V d;
                if (!line(c.a, d)) return false;
                r = {norm(d) - Dual(c.value)};
            } else {
                const ArcD a = arcOf(g, geoPoints(l, g));
                if (!a.ok) return false;
                r = {a.radius * a.sweep - Dual(c.value)};
            }
            return true;
        }
        case ConstraintType::Radius: {
            const Geometry& g = pr.geometry[static_cast<std::size_t>(c.a)];
            const ArcD a = arcOf(g, geoPoints(l, g));
            if (!a.ok) return false;
            r = {a.radius - Dual(c.value)};
            return true;
        }
        case ConstraintType::ArcEnd: {
            const auto p = geoPoints(l, pr.geometry[static_cast<std::size_t>(c.a)]);
            r = {norm(p[2] - p[0]) - norm(p[1] - p[0])};
            return true;
        }
        case ConstraintType::PointOnCurve: {
            const Geometry& g = pr.geometry[static_cast<std::size_t>(c.b)];
            const V p = l.at(c.a);
            if (g.type == GeometryType::Line) {
                V d;
                if (!line(c.b, d)) return false;
                const auto lp = geoPoints(l, g);
                const V w = cross(p - lp[0], unit(d));
                r = {w.x, w.y, w.z};
            } else if (isArc(g.type)) {
                const ArcD a = arcOf(g, geoPoints(l, g));
                if (!a.ok) return false;
                const V q = p - a.center;
                r = {dot(q, a.normal), norm(q) - a.radius};
            } else {
                const auto lp = geoPoints(l, g);
                std::vector<Dual> h;
                std::vector<V> M;
                if (!splineMoments(lp, h, M)) return false;
                std::size_t seg = 0;
                double u = 0.0;
                splineNearest(lp, h, M, value(p), seg, u);
                const V s = splineAt(lp, h, M, seg, Dual(u));
                const Vec3 t = splineDerivativeValue(lp, h, M, seg, u);
                const double tn = t.norm();
                const V d = p - s;
                if (tn < 1e-14) {
                    r = {d.x, d.y, d.z};
                } else {
                    const Vec3 tu = t / tn;
                    const V tv = constant(tu);
                    const V e = d - tv * dot(d, tv);
                    r = {e.x, e.y, e.z};
                }
            }
            return true;
        }
        case ConstraintType::Tangent: {
            const Geometry& ga = pr.geometry[static_cast<std::size_t>(c.a)];
            const Geometry& gb = pr.geometry[static_cast<std::size_t>(c.b)];
            V ta, tb;
            if (!tangentD(ga, geoPoints(l, ga), pre.tangent.endA, ta) ||
                !tangentD(gb, geoPoints(l, gb), pre.tangent.endB, tb))
                return false;
            if (dot(ta, ta).v < 1e-24 || dot(tb, tb).v < 1e-24) return false;
            const V w = cross(unit(ta), unit(tb));
            r = {w.x, w.y, w.z};
            return true;
        }
        case ConstraintType::External: {
            const V& p = l.at(c.a);
            Eigen::VectorXd rv;
            Eigen::MatrixXd J;
            if (!c.external(value(p), rv, J) || rv.size() != c.externalRows || J.rows() != c.externalRows || J.cols() != 3)
                return false;
            const int n = 3 * static_cast<int>(l.pts.size());
            const int s = 3 * l.slot(c.a);
            for (int i = 0; i < c.externalRows; ++i) {
                Dual d;
                d.v = rv[i];
                d.g = Eigen::VectorXd::Zero(n);
                for (int k = 0; k < 3; ++k) d.g[s + k] = J(i, k);
                r.push_back(d);
            }
            return true;
        }
    }
    return false;
}

// Значение размера в решении (мм; градусы для угла).
double measure(const Problem& pr, const Constraint& c, const std::vector<Vec3>& x) {
    std::vector<int> pts;
    {
        std::set<int> s;
        auto addGeo = [&](int e) {
            for (int p : pr.geometry[static_cast<std::size_t>(e)].points) s.insert(p);
        };
        if (c.type == ConstraintType::Distance) {
            s = {c.a, c.b};
        } else if (c.type == ConstraintType::Angle) {
            addGeo(c.a);
            addGeo(c.b);
        } else {
            addGeo(c.a);
        }
        pts.assign(s.begin(), s.end());
    }
    const Local l = makeLocal(pts, x);
    auto dir = [&](int e) {
        const auto p = geoPoints(l, pr.geometry[static_cast<std::size_t>(e)]);
        return value(p[1] - p[0]);
    };
    switch (c.type) {
        case ConstraintType::Distance: return (x[static_cast<std::size_t>(c.b)] - x[static_cast<std::size_t>(c.a)]).norm();
        case ConstraintType::Angle: {
            const Vec3 a = dir(c.a), b = dir(c.b);
            const double na = a.norm(), nb = b.norm();
            if (na == 0 || nb == 0) return 0.0;
            return std::acos(std::clamp(a.dot(b) / (na * nb), -1.0, 1.0)) * 180.0 / kPi;
        }
        case ConstraintType::Length: {
            const Geometry& g = pr.geometry[static_cast<std::size_t>(c.a)];
            if (g.type == GeometryType::Line) return dir(c.a).norm();
            const ArcD a = arcOf(g, geoPoints(l, g));
            return a.ok ? a.radius.v * a.sweep.v : 0.0;
        }
        case ConstraintType::Radius: {
            const Geometry& g = pr.geometry[static_cast<std::size_t>(c.a)];
            const ArcD a = arcOf(g, geoPoints(l, g));
            return a.ok ? a.radius.v : 0.0;
        }
        default: return 0.0;
    }
}

bool isDimension(ConstraintType t) {
    return t == ConstraintType::Distance || t == ConstraintType::Length || t == ConstraintType::Angle ||
           t == ConstraintType::Radius;
}

// ---------------------------------------------------------------------------------------------
// Система уравнений

struct System {
    const Problem* pr = nullptr;
    std::vector<Prepared> prep;
    int rows = 0;
    int vars = 0;
    int bad = -1;  // ограничение с вырожденной геометрией
};

bool evaluate(System& sys, const std::vector<Vec3>& x, Eigen::VectorXd& r, Eigen::MatrixXd* J) {
    const Problem& pr = *sys.pr;
    r.resize(sys.rows);
    if (J) J->setZero(sys.rows, sys.vars);
    std::vector<Dual> res;
    for (std::size_t k = 0; k < pr.constraints.size(); ++k) {
        const Prepared& pre = sys.prep[k];
        if (!pre.active) continue;
        const Local l = makeLocal(pre.pts, x);
        if (!residualOf(pr, pr.constraints[k], pre, l, res) || static_cast<int>(res.size()) != pre.rows) {
            sys.bad = static_cast<int>(k);
            return false;
        }
        for (int i = 0; i < pre.rows; ++i) {
            const Dual& d = res[static_cast<std::size_t>(i)];
            if (!std::isfinite(d.v)) {
                sys.bad = static_cast<int>(k);
                return false;
            }
            r[pre.row + i] = d.v;
            if (J && d.g.size() > 0) {
                for (std::size_t q = 0; q < pre.pts.size(); ++q) {
                    for (int a = 0; a < 3; ++a) {
                        const double gv = d.g[3 * static_cast<int>(q) + a];
                        if (!std::isfinite(gv)) {
                            sys.bad = static_cast<int>(k);
                            return false;
                        }
                        (*J)(pre.row + i, 3 * pre.pts[q] + a) = gv;
                    }
                }
            }
        }
    }
    return true;
}

std::vector<Vec3> stepped(const std::vector<Vec3>& x, const Eigen::VectorXd& h) {
    std::vector<Vec3> out = x;
    for (std::size_t i = 0; i < x.size(); ++i) out[i] += h.segment<3>(3 * static_cast<Eigen::Index>(i));
    return out;
}

double maxAbs(const Eigen::VectorXd& v) { return v.size() == 0 ? 0.0 : v.cwiseAbs().maxCoeff(); }

double stationarity(const Eigen::MatrixXd& J, const Eigen::VectorXd& r, const Eigen::VectorXd& g) {
    const double rn = r.norm();
    if (rn == 0.0) return 0.0;
    double worst = 0.0;
    for (Eigen::Index j = 0; j < J.cols(); ++j) {
        const double cn = J.col(j).norm();
        if (cn > 0.0) worst = std::max(worst, std::abs(g(j)) / (cn * rn));
    }
    return worst;
}

struct LmOutcome {
    int iterations = 0;
    bool converged = false;
    bool stationary = false;
};

LmOutcome levenbergMarquardt(System& sys, std::vector<Vec3>& x, const Options& opt) {
    LmOutcome out;
    const int n = sys.vars;
    Eigen::VectorXd r, rNew;
    Eigen::MatrixXd J, JNew;
    if (!evaluate(sys, x, r, &J)) return out;
    if (maxAbs(r) <= opt.residualTolerance) {
        out.converged = true;
        return out;
    }
    Eigen::MatrixXd A = J.transpose() * J;
    Eigen::VectorXd g = J.transpose() * r;
    double F = 0.5 * r.squaredNorm();
    const double maxDiag = A.diagonal().maxCoeff();
    if (!(maxDiag > 0.0)) {
        out.stationary = true;
        return out;
    }
    double mu = opt.initialDamping * maxDiag;
    double nu = 2.0;
    Eigen::LDLT<Eigen::MatrixXd> ldlt(n);
    while (out.iterations < opt.maxIterations) {
        if (stationarity(J, r, g) <= opt.gradientTolerance) {
            out.stationary = true;
            break;
        }
        Eigen::MatrixXd M = A;
        M.diagonal().array() += mu;
        ldlt.compute(M);
        Eigen::VectorXd h = ldlt.solve(-g);
        ++out.iterations;
        if (!h.allFinite()) {
            mu *= nu;
            nu *= 2.0;
            continue;
        }
        double scale = 1.0;
        for (const Vec3& p : x) scale += p.norm();
        if (h.norm() <= opt.stepTolerance * scale) {
            out.stationary = true;
            break;
        }
        const std::vector<Vec3> trial = stepped(x, h);
        const bool ok = evaluate(sys, trial, rNew, &JNew);
        const double FNew = ok ? 0.5 * rNew.squaredNorm() : std::numeric_limits<double>::infinity();
        const double predicted = -g.dot(h) - 0.5 * h.dot(A * h);
        const double rho = predicted > 0.0 ? (F - FNew) / predicted : -1.0;
        if (ok && rho > 0.0 && std::isfinite(FNew)) {
            x = trial;
            r.swap(rNew);
            J.swap(JNew);
            A.noalias() = J.transpose() * J;
            g.noalias() = J.transpose() * r;
            F = FNew;
            const double t = 2.0 * rho - 1.0;
            mu *= std::max(1.0 / 3.0, 1.0 - t * t * t);
            nu = 2.0;
            if (maxAbs(r) <= opt.residualTolerance) {
                out.converged = true;
                break;
            }
        } else {
            mu *= nu;
            nu *= 2.0;
            if (mu > 1e30 * (1.0 + maxDiag)) {
                out.stationary = true;
                break;
            }
        }
    }
    if (!out.converged && maxAbs(r) <= opt.residualTolerance) out.converged = true;
    return out;
}

}  // namespace

// ---------------------------------------------------------------------------------------------
// Публичные функции геометрии

namespace {
std::vector<V> constants(const std::vector<Vec3>& pts) {
    std::vector<V> p;
    for (const Vec3& q : pts) p.push_back(constant(q));
    return p;
}
}  // namespace

Vec3 endTangent(const Geometry& g, const std::vector<Vec3>& points, bool atEnd) {
    std::vector<Vec3> own;
    for (int i : g.points) own.push_back(points[static_cast<std::size_t>(i)]);
    V t;
    if (!tangentD(g, constants(own), atEnd, t)) return Vec3::Zero();
    return value(t);
}

bool arcCircle(const Geometry& g, const std::vector<Vec3>& points, Vec3& center, double& radius, Vec3& normal) {
    if (!isArc(g.type)) return false;
    std::vector<Vec3> own;
    for (int i : g.points) own.push_back(points[static_cast<std::size_t>(i)]);
    const ArcD a = arcOf(g, constants(own));
    if (!a.ok) return false;
    center = value(a.center);
    normal = value(a.normal);
    radius = a.radius.v;
    return true;
}

double splineParameterLength(const std::vector<Vec3>& through) {
    double s = 0;
    for (std::size_t i = 0; i + 1 < through.size(); ++i) s += (through[i + 1] - through[i]).norm();
    return s;
}

Vec3 splinePoint(const std::vector<Vec3>& through, double u) {
    const auto P = constants(through);
    std::vector<Dual> h;
    std::vector<V> M;
    if (through.size() < 2 || !splineMoments(P, h, M)) return through.empty() ? Vec3::Zero() : through.front();
    double acc = 0;
    for (std::size_t i = 0; i + 1 < through.size(); ++i) {
        if (u <= acc + h[i].v || i + 2 == through.size()) return splineValue(P, h, M, i, std::clamp(u - acc, 0.0, h[i].v));
        acc += h[i].v;
    }
    return through.back();
}

void splineEndDerivatives(const std::vector<Vec3>& through, Vec3& start, Vec3& end) {
    const auto P = constants(through);
    std::vector<Dual> h;
    std::vector<V> M;
    start = end = Vec3::Zero();
    if (through.size() < 2 || !splineMoments(P, h, M)) return;
    start = value(splineEnd(P, h, M, false));
    end = value(splineEnd(P, h, M, true));
}

// ---------------------------------------------------------------------------------------------
// solve

Report solve(const Problem& problem, const Options& options) {
    Report rep;
    rep.points = problem.points;
    rep.pointDefined.assign(problem.points.size(), false);
    rep.geometryDefined.assign(problem.geometry.size(), false);
    rep.constraints.assign(problem.constraints.size() + problem.geometry.size(), ConstraintReport{});
    rep.variables = 3 * static_cast<int>(problem.points.size());
    auto invalid = [&](std::string why) {
        rep.status = Status::Invalid;
        rep.message = std::move(why);
        rep.definition = "over-defined";
        return rep;
    };
    for (const Vec3& p : problem.points)
        if (!p.allFinite()) return invalid("a point has a coordinate that is not a finite number");
    for (std::size_t g = 0; g < problem.geometry.size(); ++g) {
        const Geometry& geo = problem.geometry[g];
        if (static_cast<int>(geo.points.size()) < minPoints(geo.type) ||
            (geo.type != GeometryType::Spline && static_cast<int>(geo.points.size()) != minPoints(geo.type)))
            return invalid(std::string(toString(geo.type)) + " #" + std::to_string(g + 1) + ": wrong number of points");
        for (int p : geo.points)
            if (p < 0 || p >= static_cast<int>(problem.points.size()))
                return invalid(std::string(toString(geo.type)) + " #" + std::to_string(g + 1) + ": point index out of range");
        std::set<int> distinct(geo.points.begin(), geo.points.end());
        if (distinct.size() != geo.points.size())
            return invalid(std::string(toString(geo.type)) + " #" + std::to_string(g + 1) + ": the same point is used twice");
    }

    System sys;
    sys.pr = &problem;
    sys.vars = rep.variables;
    // Дуга по центру: конец на радиусе начала — внутренняя связь, добавляется к копии задачи.
    Problem work = problem;
    for (std::size_t g = 0; g < problem.geometry.size(); ++g) {
        if (problem.geometry[g].type != GeometryType::ArcCenter) continue;
        Constraint c;
        c.type = ConstraintType::ArcEnd;
        c.a = static_cast<int>(g);
        c.name = "arc #" + std::to_string(g + 1) + " end radius";
        work.constraints.push_back(c);
    }
    sys.pr = &work;

    // Подготовка ограничений.
    sys.prep.resize(work.constraints.size());
    int row = 0;
    for (std::size_t k = 0; k < work.constraints.size(); ++k) {
        Prepared& pre = sys.prep[k];
        std::string why;
        if (!prepare(work, k, pre, why)) return invalid(why);
        const Constraint& c = work.constraints[k];
        if (c.driven && !isDimension(c.type)) return invalid(label(work, k) + ": only a dimension can be a reference");
        if (isDimension(c.type) && !c.driven && c.type != ConstraintType::Angle && !(c.value > 0.0) )
            return invalid(label(work, k) + ": the value must be greater than 0");
        if (c.type == ConstraintType::Angle && !c.driven && !(c.value >= 0.0 && c.value <= 180.0))
            return invalid(label(work, k) + ": the angle must be between 0 and 180 degrees");
        pre.active = !c.driven;
        pre.row = row;
        if (pre.active) row += pre.rows;
    }
    sys.rows = row;

    std::vector<Vec3> x = work.points;
    Eigen::VectorXd r0;
    if (!evaluate(sys, x, r0, nullptr)) {
        return invalid("degenerate geometry in " + label(work, static_cast<std::size_t>(std::max(0, sys.bad))) +
                       " (coincident points, collinear arc points or zero length)");
    }
    const LmOutcome lm = sys.vars > 0 ? levenbergMarquardt(sys, x, options) : LmOutcome{0, true, false};
    rep.iterations = lm.iterations;
    rep.points = x;
    rep.status = lm.converged ? Status::Solved : lm.stationary ? Status::Conflicting : Status::NotConverged;

    // Якобиан и невязка в решении.
    Eigen::VectorXd r;
    Eigen::MatrixXd J;
    if (!evaluate(sys, x, r, &J)) {
        rep.status = Status::NotConverged;
        r = Eigen::VectorXd::Zero(sys.rows);
        J = Eigen::MatrixXd::Zero(sys.rows, sys.vars);
    }
    rep.residualNorm = r.norm();

    // Масштаб строк: единичная норма.
    Eigen::MatrixXd Js = J;
    for (Eigen::Index i = 0; i < Js.rows(); ++i) {
        const double nrm = Js.row(i).norm();
        if (nrm > 1e-12) Js.row(i) /= nrm; else Js.row(i).setZero();
    }
    const int n = sys.vars;
    Eigen::MatrixXd nullBasis = Eigen::MatrixXd::Identity(n, n);
    if (n > 0 && Js.rows() > 0) {
        Eigen::JacobiSVD<Eigen::MatrixXd> svd(Js, Eigen::ComputeFullV);
        const Eigen::VectorXd sv = svd.singularValues();
        int rank = 0;
        const double top = sv.size() > 0 ? sv(0) : 0.0;
        for (Eigen::Index i = 0; i < sv.size(); ++i)
            if (sv(i) > options.rankTolerance * std::max(top, 1.0)) ++rank;
        rep.rank = rank;
        nullBasis = svd.matrixV().rightCols(n - rank);
    } else {
        rep.rank = 0;
    }
    rep.dof = n - rep.rank;
    for (std::size_t p = 0; p < problem.points.size(); ++p) {
        double m = 0.0;
        if (nullBasis.cols() > 0) m = nullBasis.middleRows(3 * static_cast<Eigen::Index>(p), 3).cwiseAbs().maxCoeff();
        rep.pointDefined[p] = m < 1e-6;
    }
    for (std::size_t g = 0; g < problem.geometry.size(); ++g) {
        bool all = true;
        for (int p : problem.geometry[g].points) all = all && rep.pointDefined[static_cast<std::size_t>(p)];
        rep.geometryDefined[g] = all;
    }

    // Вклад каждой связи по порядку добавления (двойная ортогонализация Грама — Шмидта).
    Eigen::MatrixXd basis(n, n);
    int basisSize = 0;
    double maxRes = 0.0;
    for (std::size_t k = 0; k < work.constraints.size(); ++k) {
        const Prepared& pre = sys.prep[k];
        ConstraintReport& cr = rep.constraints[k];
        cr.equations = pre.active ? pre.rows : 0;
        const Constraint& c = work.constraints[k];
        if (isDimension(c.type)) cr.measured = measure(work, c, x);
        if (!pre.active) continue;
        cr.residual = r.segment(pre.row, pre.rows).norm();
        maxRes = std::max(maxRes, cr.residual);
        Eigen::MatrixXd own = Js.middleRows(pre.row, pre.rows);
        if (n > 0) {
            Eigen::FullPivLU<Eigen::MatrixXd> lu(own);
            lu.setThreshold(options.rankTolerance);
            cr.rank = static_cast<int>(lu.rank());
            for (int i = 0; i < pre.rows && basisSize < n; ++i) {
                Eigen::VectorXd v = own.row(i).transpose();
                if (v.norm() < 0.5) continue;
                for (int pass = 0; pass < 2; ++pass)
                    if (basisSize > 0) {
                        const auto Q = basis.leftCols(basisSize);
                        v -= Q * (Q.transpose() * v);
                    }
                const double vn = v.norm();
                if (vn > 1e-6) {
                    basis.col(basisSize++) = v / vn;
                    ++cr.independent;
                }
            }
        }
    }
    const double threshold = std::max(options.conflictAbsolute, options.conflictRelative * maxRes);
    for (std::size_t k = 0; k < work.constraints.size(); ++k) {
        if (!sys.prep[k].active) continue;
        const ConstraintReport& cr = rep.constraints[k];
        if (rep.status != Status::Solved && cr.residual > threshold) {
            rep.conflicting.push_back(static_cast<int>(k));
        } else if (cr.independent == 0 && cr.residual <= threshold) {
            rep.redundant.push_back(static_cast<int>(k));
        }
    }
    if (rep.status != Status::Solved && rep.conflicting.empty()) {
        // Минимум найден с невязкой, но ни одна связь не выделяется: сообщаем все ненулевые.
        for (std::size_t k = 0; k < work.constraints.size(); ++k)
            if (sys.prep[k].active && rep.constraints[k].residual > options.conflictAbsolute)
                rep.conflicting.push_back(static_cast<int>(k));
    }
    rep.constraints.resize(problem.constraints.size());
    const int nUser = static_cast<int>(problem.constraints.size());
    auto internalOut = [&](int k) { return k >= nUser; };
    // Внутренние связи в списки не входят: ошибка дуги видна как конфликт её пользовательских связей.
    rep.conflicting.erase(std::remove_if(rep.conflicting.begin(), rep.conflicting.end(), internalOut), rep.conflicting.end());
    rep.redundant.erase(std::remove_if(rep.redundant.begin(), rep.redundant.end(), internalOut), rep.redundant.end());
    rep.definition = !rep.conflicting.empty() || rep.status != Status::Solved ? "over-defined"
                     : rep.dof == 0                                          ? "fully-defined"
                                                                             : "under-defined";
    return rep;
}

}  // namespace bendcore::modeling::sketch3d
