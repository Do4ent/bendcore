// Таблицы резьб мастера отверстий: трубная цилиндрическая ГОСТ 6357 (ISO 228-1), трубная
// коническая ГОСТ 6211 (ISO 7-1), коническая дюймовая ГОСТ 6111 (NPT), метрическая коническая
// ГОСТ 25229; метрическая ISO 261 берётся из thread.cpp (docs/modeling/HOLES.md). Источники и
// статус сверки - docs/STANDARDS_VERIFICATION.md. Все значения набраны вручную: verified = false.

#include <bendcore/modeling/thread_standards.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace bendcore::modeling {

namespace {

constexpr double kInch = 25.4;
constexpr double kTaper = 1.0 / 16.0;
// D1 = D − 5√3/8·P: внутренний диаметр метрического профиля (ISO 68-1), в том числе у ГОСТ 25229.
constexpr double kMetricMinorFactor = 5.0 * 1.7320508075688772 / 8.0;

std::string number(double v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.10g", v);
    return buf;
}

bool nearly(double a, double b) { return std::abs(a - b) <= 1e-9 * std::max(1.0, std::abs(b)); }

// ГОСТ 6357 / ISO 228-1: размер, число ниток на дюйм, d, d1 (мм).
struct PipeRow {
    const char* label;
    double tpi;
    double major;
    double minor;
};

const std::vector<PipeRow>& pipeParallel() {
    static const std::vector<PipeRow> t = {
        {"1/16", 28, 7.723, 6.561},   {"1/8", 28, 9.728, 8.566},     {"1/4", 19, 13.157, 11.445},
        {"3/8", 19, 16.662, 14.950},  {"1/2", 14, 20.955, 18.631},   {"5/8", 14, 22.911, 20.587},
        {"3/4", 14, 26.441, 24.117},  {"7/8", 14, 30.201, 27.877},   {"1", 11, 33.249, 30.291},
        {"1 1/8", 11, 37.897, 34.939}, {"1 1/4", 11, 41.910, 38.952}, {"1 1/2", 11, 47.803, 44.845},
        {"1 3/4", 11, 53.746, 50.788}, {"2", 11, 59.614, 56.656},     {"2 1/4", 11, 65.710, 62.752},
        {"2 1/2", 11, 75.184, 72.226}, {"2 3/4", 11, 81.534, 78.576}, {"3", 11, 87.884, 84.926},
        {"3 1/2", 11, 100.330, 97.372}, {"4", 11, 113.030, 110.072},  {"4 1/2", 11, 125.730, 122.772},
        {"5", 11, 138.430, 135.472},  {"5 1/2", 11, 151.130, 148.172}, {"6", 11, 163.830, 160.872},
    };
    return t;
}

// ГОСТ 6211 / ISO 7-1: размер, число ниток на дюйм, диаметр в основной плоскости d, d1, базорасстояние (мм).
struct PipeTaperRow {
    const char* label;
    double tpi;
    double major;
    double minor;
    double gauge;
};

const std::vector<PipeTaperRow>& pipeTaper() {
    static const std::vector<PipeTaperRow> t = {
        {"1/16", 28, 7.723, 6.561, 4.0},     {"1/8", 28, 9.728, 8.566, 4.0},      {"1/4", 19, 13.157, 11.445, 6.0},
        {"3/8", 19, 16.662, 14.950, 6.4},    {"1/2", 14, 20.955, 18.631, 8.2},    {"3/4", 14, 26.441, 24.117, 9.5},
        {"1", 11, 33.249, 30.291, 10.4},     {"1 1/4", 11, 41.910, 38.952, 12.7}, {"1 1/2", 11, 47.803, 44.845, 12.7},
        {"2", 11, 59.614, 56.656, 15.9},     {"2 1/2", 11, 75.184, 72.226, 17.5}, {"3", 11, 87.884, 84.926, 20.6},
        {"4", 11, 113.030, 110.072, 25.4},   {"5", 11, 138.430, 135.472, 28.6},   {"6", 11, 163.830, 160.872, 28.6},
    };
    return t;
}

// ГОСТ 6111 (NPT, ASME B1.20.1): размер, наружный диаметр трубы D (дюймы), ниток на дюйм,
// длина ручного свинчивания L1 (дюймы).
struct InchRow {
    const char* label;
    double outer;
    double tpi;
    double l1;
};

const std::vector<InchRow>& inchTaper() {
    static const std::vector<InchRow> t = {
        {"1/16", 0.3125, 27, 0.160},  {"1/8", 0.405, 27, 0.1615}, {"1/4", 0.540, 18, 0.2278},
        {"3/8", 0.675, 18, 0.240},    {"1/2", 0.840, 14, 0.320},  {"3/4", 1.050, 14, 0.339},
        {"1", 1.315, 11.5, 0.400},    {"1 1/4", 1.660, 11.5, 0.420}, {"1 1/2", 1.900, 11.5, 0.420},
        {"2", 2.375, 11.5, 0.436},
    };
    return t;
}

// ГОСТ 25229 (DIN 158): номинальный диаметр в основной плоскости d, шаг P (мм).
struct MetricTaperRow {
    double nominal;
    double pitch;
};

const std::vector<MetricTaperRow>& metricTaper() {
    static const std::vector<MetricTaperRow> t = {{6, 1.0},  {8, 1.0},  {10, 1.0}, {12, 1.5}, {16, 1.5}, {20, 1.5},
                                                  {24, 1.5}, {30, 1.5}, {36, 1.5}, {42, 1.5}, {48, 1.5}, {60, 2.0}};
    return t;
}

template <class Row>
std::vector<std::string> labelsOf(const std::vector<Row>& rows) {
    std::vector<std::string> out;
    for (const Row& r : rows) out.push_back(r.label);
    return out;
}

std::string joined(const std::vector<std::string>& v) {
    std::string s;
    for (const std::string& x : v) s += (s.empty() ? "" : ", ") + x;
    return s;
}

Error unsupportedSize(ThreadFamily family, const std::string& label) {
    return Error{ErrorCode::Unsupported, std::string("thread size '") + label + "' is not in " + threadStandardName(family) +
                                             " (available: " + joined(threadSizeLabels(family)) + ")"};
}

}  // namespace

const char* toString(ThreadFamily family) noexcept {
    switch (family) {
        case ThreadFamily::Metric: return "metric";
        case ThreadFamily::PipeParallel: return "pipeG";
        case ThreadFamily::PipeTaper: return "pipeTaper";
        case ThreadFamily::InchTaper: return "inchTaper";
        case ThreadFamily::MetricTaper: return "metricTaper";
    }
    return "metric";
}

std::optional<ThreadFamily> threadFamilyFromString(const std::string& text) noexcept {
    for (ThreadFamily f : {ThreadFamily::Metric, ThreadFamily::PipeParallel, ThreadFamily::PipeTaper, ThreadFamily::InchTaper,
                           ThreadFamily::MetricTaper})
        if (text == toString(f)) return f;
    return std::nullopt;
}

const char* threadStandardName(ThreadFamily family) noexcept {
    switch (family) {
        case ThreadFamily::Metric: return "ISO 261";
        case ThreadFamily::PipeParallel: return "GOST 6357";
        case ThreadFamily::PipeTaper: return "GOST 6211";
        case ThreadFamily::InchTaper: return "GOST 6111";
        case ThreadFamily::MetricTaper: return "GOST 25229";
    }
    return "ISO 261";
}

std::vector<StandardTableInfo> threadStandardTables() {
    return {
        {"ISO 261 / GOST 24705", "Метрическая резьба, шаги ряда ISO 261, M1-M48 (thread.cpp)",
         "по памяти (до этапа A4)", false},
        {"GOST 6357", "Трубная цилиндрическая резьба G, 1/16-6",
         "по памяти; сверено построчно с iso_228_1.csv репозитория bd_warehouse (d, d1, число ниток)", false},
        {"GOST 6211", "Трубная коническая резьба R/Rc, конусность 1:16, 1/16-6",
         "d, d1, шаг - как у ISO 228-1 (сверено с bd_warehouse); базорасстояния по памяти", false},
        {"GOST 6111", "Коническая дюймовая резьба K (NPT), конусность 1:16, 1/16-2",
         "по памяти: D, ниток на дюйм, L1; E0 = D - (0,05D + 1,1)/n, E1 = E0 + L1/16 (ASME B1.20.1)", false},
        {"GOST 25229", "Метрическая коническая резьба MK, конусность 1:16, d 6-60",
         "по памяти (DIN 158): d и шаг", false},
    };
}

std::vector<std::string> threadSizeLabels(ThreadFamily family) {
    switch (family) {
        case ThreadFamily::Metric: {
            std::vector<std::string> out;
            for (double d : metricNominals()) out.push_back(number(d));
            return out;
        }
        case ThreadFamily::PipeParallel: return labelsOf(pipeParallel());
        case ThreadFamily::PipeTaper: return labelsOf(pipeTaper());
        case ThreadFamily::InchTaper: return labelsOf(inchTaper());
        case ThreadFamily::MetricTaper: {
            std::vector<std::string> out;
            for (const MetricTaperRow& r : metricTaper()) out.push_back(number(r.nominal));
            return out;
        }
    }
    return {};
}

Result<ThreadSize> threadSize(ThreadFamily family, const std::string& label, double pitch) {
    ThreadSize s;
    s.family = family;
    s.standard = threadStandardName(family);
    s.label = label;
    switch (family) {
        case ThreadFamily::Metric: {
            char* end = nullptr;
            const double nominal = std::strtod(label.c_str(), &end);
            if (label.empty() || end == nullptr || *end != '\0') return unsupportedSize(family, label);
            auto t = pitch == 0.0 ? metricCoarse(nominal) : metricThread(nominal, pitch);
            if (!t) return Error{ErrorCode::Unsupported, t.error().message};
            s.nominal = t.value().nominal;
            s.pitch = t.value().pitch;
            s.minor = minorDiameter(t.value());
            s.drill = tapDrillDiameter(t.value());
            return s;
        }
        case ThreadFamily::PipeParallel:
            for (const PipeRow& r : pipeParallel()) {
                if (label != r.label) continue;
                s.nominal = r.major;
                s.pitch = kInch / r.tpi;
                s.minor = r.minor;
                s.drill = r.minor;  // отверстие под G: по внутреннему диаметру d1
                return s;
            }
            return unsupportedSize(family, label);
        case ThreadFamily::PipeTaper:
            for (const PipeTaperRow& r : pipeTaper()) {
                if (label != r.label) continue;
                s.nominal = r.major;
                s.pitch = kInch / r.tpi;
                s.minor = r.minor;
                s.drill = r.minor;  // диаметр отверстия в основной плоскости (у входа)
                s.taper = kTaper;
                s.gaugeLength = r.gauge;
                return s;
            }
            return unsupportedSize(family, label);
        case ThreadFamily::InchTaper:
            for (const InchRow& r : inchTaper()) {
                if (label != r.label) continue;
                const double p = 1.0 / r.tpi;                        // шаг, дюймы
                const double e0 = r.outer - (0.05 * r.outer + 1.1) * p;  // средний диаметр на торце трубы
                const double e1 = e0 + kTaper * r.l1;                // в плоскости ручного свинчивания
                const double h = 0.8 * p;                            // рабочая высота профиля
                s.pitch = p * kInch;
                s.nominal = (e1 + h) * kInch;
                s.minor = (e1 - h) * kInch;
                s.drill = s.minor;
                s.taper = kTaper;
                return s;
            }
            return unsupportedSize(family, label);
        case ThreadFamily::MetricTaper:
            for (const MetricTaperRow& r : metricTaper()) {
                if (label != number(r.nominal)) continue;
                s.nominal = r.nominal;
                s.pitch = r.pitch;
                s.minor = r.nominal - kMetricMinorFactor * r.pitch;
                s.drill = s.minor;
                s.taper = kTaper;
                return s;
            }
            return unsupportedSize(family, label);
    }
    return unsupportedSize(family, label);
}

std::string threadSizeDesignation(const ThreadSize& size, ThreadHand hand, bool internal) {
    std::string s;
    switch (size.family) {
        case ThreadFamily::Metric: {
            const double nominal = size.nominal;
            s = "M" + number(nominal);
            auto coarse = metricCoarse(nominal);
            if (!coarse || !nearly(coarse.value().pitch, size.pitch)) s += "x" + number(size.pitch);
            break;
        }
        case ThreadFamily::PipeParallel: s = "G" + size.label; break;
        case ThreadFamily::PipeTaper: s = std::string(internal ? "Rc" : "R") + size.label; break;
        case ThreadFamily::InchTaper: s = "K" + size.label; break;
        case ThreadFamily::MetricTaper: s = "MK" + number(size.nominal) + "x" + number(size.pitch); break;
    }
    if (hand == ThreadHand::Left) s += "LH";
    return s;
}

}  // namespace bendcore::modeling
