// Arithmetic of a dimension chain: maximum-minimum and probabilistic methods (GOST 16320).

#include <bendcore/assembly_v2/tolerance_chains.hpp>

#include <cmath>

namespace bendcore::assembly_v2 {

ChainCalculation calculateChain(const std::vector<ChainTerm>& terms, double risk) {
    ChainCalculation out;
    double upper = 0.0, lower = 0.0, mean = 0.0, squares = 0.0, sumT = 0.0;
    for (const ChainTerm& k : terms) {
        const double t = k.upper - k.lower;
        const double xi = (k.direction > 0 ? 1.0 : -1.0) * k.coefficient;
        upper += xi * (xi > 0.0 ? k.upper : k.lower);
        lower += xi * (xi > 0.0 ? k.lower : k.upper);
        mean += xi * ((k.upper + k.lower) / 2.0 + k.alpha * t / 2.0);
        squares += k.lambda * xi * xi * t * t;
        sumT += std::abs(xi) * t;
    }
    out.maxMin = {upper, lower, upper - lower, (upper + lower) / 2.0};
    const double tp = risk * std::sqrt(squares);
    out.probabilistic = {mean + tp / 2.0, mean - tp / 2.0, tp, mean};
    out.sigma = std::sqrt(squares) / 2.0;  // lambda = (2 sigma / T)^2
    for (const ChainTerm& k : terms) {
        const double t = k.upper - k.lower;
        const double xi = k.coefficient;
        out.shareMaxMin.push_back(sumT > 0.0 ? 100.0 * std::abs(xi) * t / sumT : 0.0);
        out.shareProbabilistic.push_back(squares > 0.0 ? 100.0 * k.lambda * xi * xi * t * t / squares : 0.0);
    }
    return out;
}

double outOfTolerancePercent(double mean, double sigma, double lower, double upper) {
    if (sigma <= 0.0) return (mean < lower - 1e-12 || mean > upper + 1e-12) ? 100.0 : 0.0;
    const double k = 1.0 / (sigma * std::sqrt(2.0));
    // erfc keeps the small tails accurate.
    return 50.0 * (std::erfc((mean - lower) * k) + std::erfc((upper - mean) * k));
}

}  // namespace bendcore::assembly_v2
