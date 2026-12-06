// Private curve math of sketch2d (docs/modeling/SKETCH.md, "Эскиз уровня 2"): evaluation of a
// non-periodic (clamped) rational B-spline with its first and second derivatives, arc length by
// Gauss–Legendre quadrature, and a PlaneGCS constraint given by an error function whose gradient
// is taken by central differences.
#pragma once

#include <algorithm>
#include <cmath>
#include <functional>
#include <stdexcept>
#include <vector>

#include "Constraints.h"

namespace bendcore::sketch2d::detail {

struct Vec2 {
    double x = 0.0;
    double y = 0.0;
};

inline double cross(Vec2 a, Vec2 b) { return a.x * b.y - a.y * b.x; }
inline double dot(Vec2 a, Vec2 b) { return a.x * b.x + a.y * b.y; }
inline double norm(Vec2 a) { return std::hypot(a.x, a.y); }

// Knot data of a clamped B-spline: flattened knot vector, weights, degree, number of poles.
struct SplineBasis {
    int degree = 3;
    int n = 0;
    std::vector<double> flat;
    std::vector<double> weights;  // empty: all 1

    SplineBasis() = default;
    SplineBasis(int p, const std::vector<double>& knots, const std::vector<int>& mults, const std::vector<double>& w, int poles)
        : degree(p), n(poles), weights(w) {
        for (std::size_t i = 0; i < knots.size(); ++i) {
            for (int k = 0; k < mults[i]; ++k) flat.push_back(knots[i]);
        }
        if (static_cast<int>(flat.size()) != n + p + 1) throw std::invalid_argument("B-сплайн: узлы не согласованы с полюсами");
    }
    double first() const { return flat[static_cast<std::size_t>(degree)]; }
    double last() const { return flat[static_cast<std::size_t>(n)]; }
    double weight(int i) const { return weights.empty() ? 1.0 : weights[static_cast<std::size_t>(i)]; }

    int span(double u) const {
        int s = degree;
        while (s < n - 1 && flat[static_cast<std::size_t>(s + 1)] <= u) ++s;
        return s;
    }
    // Basis functions N_{s-p..s} and their derivatives up to order 2 (The NURBS Book, A2.3).
    void ders(int s, double u, double out[3][16]) const {
        const int p = degree;
        double ndu[16][16], left[16], right[16], a[2][16];
        ndu[0][0] = 1.0;
        for (int j = 1; j <= p; ++j) {
            left[j] = u - flat[static_cast<std::size_t>(s + 1 - j)];
            right[j] = flat[static_cast<std::size_t>(s + j)] - u;
            double saved = 0.0;
            for (int r = 0; r < j; ++r) {
                ndu[j][r] = right[r + 1] + left[j - r];
                const double t = ndu[r][j - 1] / ndu[j][r];
                ndu[r][j] = saved + right[r + 1] * t;
                saved = left[j - r] * t;
            }
            ndu[j][j] = saved;
        }
        for (int j = 0; j <= p; ++j) out[0][j] = ndu[j][p];
        for (int k = 1; k <= 2; ++k) {
            for (int j = 0; j <= p; ++j) out[k][j] = 0.0;
        }
        for (int r = 0; r <= p; ++r) {
            int s1 = 0, s2 = 1;
            a[0][0] = 1.0;
            for (int k = 1; k <= std::min(2, p); ++k) {
                double d = 0.0;
                const int rk = r - k, pk = p - k;
                if (r >= k) {
                    a[s2][0] = a[s1][0] / ndu[pk + 1][rk];
                    d = a[s2][0] * ndu[rk][pk];
                }
                const int j1 = rk >= -1 ? 1 : -rk;
                const int j2 = (r - 1 <= pk) ? k - 1 : p - r;
                for (int j = j1; j <= j2; ++j) {
                    a[s2][j] = (a[s1][j] - a[s1][j - 1]) / ndu[pk + 1][rk + j];
                    d += a[s2][j] * ndu[rk + j][pk];
                }
                if (r <= pk) {
                    a[s2][k] = -a[s1][k - 1] / ndu[pk + 1][r];
                    d += a[s2][k] * ndu[r][pk];
                }
                out[k][r] = d;
                std::swap(s1, s2);
            }
        }
        double f = p;
        for (int k = 1; k <= 2; ++k) {
            for (int j = 0; j <= p; ++j) out[k][j] *= f;
            f *= (p - k);
        }
    }
};

// Point and derivatives of the spline with poles xy = {x0, y0, x1, y1, ...}.
struct CurveDers {
    Vec2 c, d1, d2;
};

inline CurveDers evalSpline(const SplineBasis& b, const double* xy, double u) {
    if (b.degree > 15) throw std::invalid_argument("B-сплайн: степень больше 15 не поддерживается");
    const int s = b.span(u);
    double N[3][16];
    b.ders(s, u, N);
    double A[3][2] = {{0, 0}, {0, 0}, {0, 0}}, W[3] = {0, 0, 0};
    for (int j = 0; j <= b.degree; ++j) {
        const int i = s - b.degree + j;
        const double w = b.weight(i);
        for (int k = 0; k < 3; ++k) {
            A[k][0] += N[k][j] * w * xy[2 * i];
            A[k][1] += N[k][j] * w * xy[2 * i + 1];
            W[k] += N[k][j] * w;
        }
    }
    CurveDers out;
    out.c = {A[0][0] / W[0], A[0][1] / W[0]};
    out.d1 = {(A[1][0] - W[1] * out.c.x) / W[0], (A[1][1] - W[1] * out.c.y) / W[0]};
    out.d2 = {(A[2][0] - 2 * W[1] * out.d1.x - W[2] * out.c.x) / W[0], (A[2][1] - 2 * W[1] * out.d1.y - W[2] * out.c.y) / W[0]};
    return out;
}

// ∫ |f(t)| dt over [a, b] by 8-point Gauss–Legendre on `pieces` equal sub-intervals.
inline double gaussLength(const std::function<double(double)>& speed, double a, double b, int pieces) {
    static const double x[4] = {0.1834346424956498, 0.5255324099163290, 0.7966664774136267, 0.9602898564975363};
    static const double w[4] = {0.3626837833783620, 0.3137066458778873, 0.2223810344533745, 0.1012285362903763};
    double sum = 0.0;
    const double h = (b - a) / pieces;
    for (int k = 0; k < pieces; ++k) {
        const double m = a + (k + 0.5) * h, r = 0.5 * h;
        for (int i = 0; i < 4; ++i) sum += w[i] * r * (speed(m - r * x[i]) + speed(m + r * x[i]));
    }
    return sum;
}

// Length of the spline piece [u0, u1], integrating span by span.
inline double splineLength(const SplineBasis& b, const double* xy, double u0, double u1) {
    if (u1 < u0) return -splineLength(b, xy, u1, u0);
    double sum = 0.0;
    auto speed = [&](double u) { return norm(evalSpline(b, xy, u).d1); };
    double a = u0;
    for (std::size_t k = 0; k < b.flat.size() && a < u1; ++k) {
        const double knot = b.flat[k];
        if (knot <= a) continue;
        const double e = std::min(knot, u1);
        sum += gaussLength(speed, a, e, 4);
        a = e;
    }
    if (a < u1) sum += gaussLength(speed, a, u1, 4);
    return sum;
}

// Constraint e(x) = 0 where x are the values of the solver parameters `params`; the gradient
// is the central difference with step 1e-6·max(1, |x|).
class ConstraintFunction final : public GCS::Constraint {
public:
    using Fn = std::function<double(const std::vector<double>&)>;
    ConstraintFunction(std::vector<double*> params, Fn fn) : fn_(std::move(fn)) {
        pvec = std::move(params);
        origpvec = pvec;
        rescale();
    }
    void errorgrad(double* err, double* grad, double* param) override {
        if (err) *err = eval();
        if (grad) {
            *grad = 0.0;
            if (findParamInPvec(param) < 0) return;
            const double v = *param, h = 1e-6 * std::max(1.0, std::abs(v));
            *param = v + h;
            const double e1 = eval();
            *param = v - h;
            const double e2 = eval();
            *param = v;
            *grad = (e1 - e2) / (2 * h);
        }
    }

private:
    double eval() {
        x_.resize(pvec.size());
        for (std::size_t i = 0; i < pvec.size(); ++i) x_[i] = *pvec[i];
        return fn_(x_);
    }
    Fn fn_;
    std::vector<double> x_;
};

}  // namespace bendcore::sketch2d::detail
