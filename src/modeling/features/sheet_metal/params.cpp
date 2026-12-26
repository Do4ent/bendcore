// Параметры листа: K-фактор (значение или DIN 6935), длина зоны гиба, вычет на гиб,
// минимальные радиусы, сортамент толщин, атрибуты «sheet.*» (docs/modeling/SHEET_METAL.md).

#include <bendcore/modeling/sheet_metal.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>

namespace bendcore::modeling {

namespace {

std::string number(double v) {
    char buf[40];
    std::snprintf(buf, sizeof buf, "%.17g", v);
    return buf;
}

bool parseNumber(const std::string& text, double& out) {
    if (text.empty()) return false;
    char* end = nullptr;
    out = std::strtod(text.c_str(), &end);
    return end && *end == '\0' && std::isfinite(out);
}

const char* reliefName(BendReliefType t) {
    switch (t) {
        case BendReliefType::Rectangular: return "rectangular";
        case BendReliefType::Obround: return "obround";
        case BendReliefType::Tear: return "tear";
    }
    return "rectangular";
}

}  // namespace

Result<std::monostate> validateSheetParams(const SheetParams& p) {
    using R = Result<std::monostate>;
    if (!(std::isfinite(p.thickness) && p.thickness > 0.0)) return R::failure(ErrorCode::InvalidInput, "sheet thickness must be > 0");
    if (!(std::isfinite(p.radius) && p.radius >= 0.0)) return R::failure(ErrorCode::InvalidInput, "bend radius must be >= 0");
    if (p.kSource == KFactorSource::Value && !(p.kFactor > 0.0 && p.kFactor < 1.0))
        return R::failure(ErrorCode::InvalidInput, "K-factor must be in (0, 1)");
    if (!(std::isfinite(p.reliefWidth) && p.reliefWidth >= 0.0)) return R::failure(ErrorCode::InvalidInput, "relief width must be >= 0");
    if (!(std::isfinite(p.reliefDepth) && p.reliefDepth >= 0.0)) return R::failure(ErrorCode::InvalidInput, "relief depth must be >= 0");
    return std::monostate{};
}

double kFactorDin6935(double radius, double thickness) {
    if (!(thickness > 0.0)) return 0.5;
    const double ratio = radius / thickness;
    if (ratio > 5.0) return 0.5;
    if (ratio <= 0.0) return 0.0;
    const double k = 0.65 + 0.5 * std::log10(ratio);
    return std::clamp(k / 2.0, 0.0, 0.5);
}

double effectiveKFactor(const SheetParams& params, double radius) {
    return params.kSource == KFactorSource::Din6935 ? kFactorDin6935(radius, params.thickness) : params.kFactor;
}

double bendAllowance(double radius, double kFactor, double thickness, double angle) {
    return (radius + kFactor * thickness) * angle;
}

double bendDeduction(double radius, double kFactor, double thickness, double angle) {
    if (!(angle > 0.0) || angle > M_PI + 1e-12) return 0.0;
    if (std::abs(angle - M_PI) < 1e-12) return 2.0 * (radius + thickness) - bendAllowance(radius, kFactor, thickness, angle);
    return 2.0 * (radius + thickness) * std::tan(angle / 2.0) - bendAllowance(radius, kFactor, thickness, angle);
}

std::optional<double> minimumBendRadius(const std::string& material, double thickness) {
    static const std::map<std::string, double> ratio{
        {"steel", 0.5}, {"stainless", 1.0}, {"aluminium", 1.0}, {"aluminum", 1.0}, {"copper", 0.25}, {"brass", 0.5}};
    auto it = ratio.find(material);
    if (it == ratio.end()) return std::nullopt;
    return it->second * thickness;
}

GaugeMatch nearestSheetGauge(double thickness) {
    // ГОСТ 19904-90 (холоднокатаный, 0,35…5 мм) и ГОСТ 19903-2015 (горячекатаный, 0,4…160 мм):
    // объединённый ряд номинальных толщин, docs/STANDARDS_VERIFICATION.md.
    static const std::array<double, 92> gauges{
        0.35, 0.4, 0.45, 0.5, 0.55, 0.6, 0.63, 0.65, 0.7, 0.75, 0.8, 0.9, 1.0, 1.1, 1.2, 1.3, 1.4, 1.5, 1.6, 1.7,
        1.8, 1.9, 2.0, 2.2, 2.5, 2.8, 3.0, 3.2, 3.5, 3.8, 3.9, 4.0, 4.2, 4.5, 4.8, 5.0, 5.5, 6.0, 6.5, 7.0,
        7.5, 8.0, 8.5, 9.0, 9.5, 10.0, 10.5, 11.0, 11.5, 12.0, 12.5, 13.0, 13.5, 14.0, 14.5, 15.0, 15.5, 16.0, 16.5, 17.0,
        17.5, 18.0, 18.5, 19.0, 19.5, 20.0, 20.5, 21.0, 21.5, 22.0, 22.5, 23.0, 23.5, 24.0, 24.5, 25.0, 25.5, 26.0, 27.0, 28.0,
        29.0, 30.0, 31.0, 32.0, 34.0, 36.0, 38.0, 40.0, 42.0, 45.0, 48.0, 50.0};
    GaugeMatch m;
    double best = 1e300;
    for (double g : gauges) {
        if (std::abs(g - thickness) < best) {
            best = std::abs(g - thickness);
            m.nearest = g;
        }
    }
    m.standard = best <= 1e-6;
    return m;
}

std::vector<std::pair<std::string, std::string>> sheetAttributes(const SheetParams& p) {
    return {
        {"sheet.thickness", number(p.thickness)},
        {"sheet.radius", number(p.radius)},
        {"sheet.kFactor", number(p.kFactor)},
        {"sheet.kSource", p.kSource == KFactorSource::Din6935 ? "din6935" : "value"},
        {"sheet.relief", reliefName(p.relief)},
        {"sheet.reliefWidth", number(p.reliefWidth)},
        {"sheet.reliefDepth", number(p.reliefDepth)},
        {"sheet.material", p.material},
    };
}

Result<SheetParams> sheetFromAttributes(const std::vector<std::pair<std::string, std::string>>& attributes) {
    std::map<std::string, std::string> a;
    for (const auto& [k, v] : attributes)
        if (!a.count(k)) a[k] = v;
    if (!a.count("sheet.thickness")) return Error{ErrorCode::InvalidInput, "the element carries no sheet metal parameters"};
    SheetParams p;
    struct NumKey {
        const char* key;
        double* value;
    };
    for (NumKey k : {NumKey{"sheet.thickness", &p.thickness}, NumKey{"sheet.radius", &p.radius},
                     NumKey{"sheet.kFactor", &p.kFactor}, NumKey{"sheet.reliefWidth", &p.reliefWidth},
                     NumKey{"sheet.reliefDepth", &p.reliefDepth}}) {
        auto it = a.find(k.key);
        if (it == a.end()) return Error{ErrorCode::InvalidInput, std::string("sheet attribute '") + k.key + "' is missing"};
        if (!parseNumber(it->second, *k.value))
            return Error{ErrorCode::InvalidInput, std::string(k.key) + " is not a number: '" + it->second + "'"};
    }
    const std::string ks = a["sheet.kSource"], rel = a["sheet.relief"];
    if (ks != "value" && ks != "din6935") return Error{ErrorCode::InvalidInput, "sheet.kSource must be value or din6935"};
    p.kSource = ks == "din6935" ? KFactorSource::Din6935 : KFactorSource::Value;
    if (rel == "rectangular") p.relief = BendReliefType::Rectangular;
    else if (rel == "obround") p.relief = BendReliefType::Obround;
    else if (rel == "tear") p.relief = BendReliefType::Tear;
    else return Error{ErrorCode::InvalidInput, "sheet.relief must be rectangular, obround or tear"};
    p.material = a["sheet.material"];
    auto ok = validateSheetParams(p);
    if (!ok) return ok.error();
    return p;
}

}  // namespace bendcore::modeling
