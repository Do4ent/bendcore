// Общие допуски ГОСТ 30893.1 / 30893.2 (ISO 2768-1/-2) для технических требований.
// Документация — docs/drawing/ANNOTATIONS.md, раздел «Общие допуски».

#include <bendcore/drawing_v2/general_tolerances.hpp>

#include <bendcore/drawing_v2/annotation_style.hpp>

#include <array>
#include <cmath>

namespace bendcore::drawing_v2::annotations {

namespace {

// ГОСТ 30893.1-2002, табл. 1: предельные отклонения ± для интервалов 0,5…3; >3…6; >6…30; >30…120;
// >120…400; >400…1000; >1000…2000; >2000…4000. Ноль — значение в таблице не задано (прочерк).
constexpr std::array<double, 8> kUpper = {3.0, 6.0, 30.0, 120.0, 400.0, 1000.0, 2000.0, 4000.0};
constexpr std::array<std::array<double, 8>, 4> kDeviation = {{
    {0.05, 0.05, 0.1, 0.15, 0.2, 0.3, 0.5, 0.0},   // f
    {0.1, 0.1, 0.2, 0.3, 0.5, 0.8, 1.2, 2.0},      // m
    {0.2, 0.3, 0.5, 0.8, 1.2, 2.0, 3.0, 4.0},      // c
    {0.0, 0.5, 1.0, 1.5, 2.5, 4.0, 6.0, 8.0},      // v
}};

}  // namespace

char classLetter(LinearToleranceClass c) noexcept {
    switch (c) {
        case LinearToleranceClass::F: return 'f';
        case LinearToleranceClass::M: return 'm';
        case LinearToleranceClass::C: return 'c';
        case LinearToleranceClass::V: return 'v';
    }
    return 'm';
}

char classLetter(GeometricToleranceClass c) noexcept {
    switch (c) {
        case GeometricToleranceClass::H: return 'H';
        case GeometricToleranceClass::K: return 'K';
        case GeometricToleranceClass::L: return 'L';
    }
    return 'K';
}

Result<double> linearDeviation(LinearToleranceClass cls, double nominal) {
    using R = Result<double>;
    if (!std::isfinite(nominal) || nominal < 0.5 || nominal > 4000.0) {
        return R::failure(ErrorCode::InvalidInput, "general tolerances: nominal size must be within 0.5...4000 mm");
    }
    std::size_t i = 0;
    while (nominal > kUpper[i]) ++i;
    const double d = kDeviation[static_cast<std::size_t>(cls)][i];
    if (d == 0.0) {
        return R::failure(ErrorCode::InvalidInput, "general tolerances: the table gives no deviation for this class and size");
    }
    return d;
}

std::string generalTolerancesLine(const GeneralTolerances& t) {
    std::string s;
    if (t.withGeometric) {
        s = std::string("Общие допуски по ГОСТ 30893.2-") + classLetter(t.linear) + classLetter(t.geometric);
    } else {
        s = std::string("Общие допуски по ГОСТ 30893.1-") + classLetter(t.linear);
    }
    if (t.includeIt14Line) s += ". Неуказанные предельные отклонения размеров: отверстий по H14, валов по h14, остальных ±IT14/2";
    return s;
}

}  // namespace bendcore::drawing_v2::annotations
