// База стандартов мастера отверстий: сквозные отверстия под крепёж, опорные поверхности,
// отверстия под штифт (docs/modeling/HOLES.md). Источники и статус сверки каждой таблицы -
// docs/STANDARDS_VERIFICATION.md. Все значения набраны вручную: verified = false.

#include <bendcore/modeling/hole_standards.hpp>
#include <bendcore/modeling/thread_standards.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace bendcore::modeling {

namespace {

std::string number(double v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.10g", v);
    return buf;
}

bool near(double a, double b) { return std::abs(a - b) <= 1e-9 * std::max(1.0, std::abs(b)); }

template <class Row>
std::string listOf(const std::vector<Row>& rows, double (*key)(const Row&), const char* prefix) {
    std::string s;
    for (const Row& r : rows) {
        if (!s.empty()) s += ", ";
        s += prefix + number(key(r));
    }
    return s;
}

// Сквозные отверстия под крепёж: номинал резьбы; ряд 1, ряд 2, ряд 3 (ГОСТ 11284 / ISO 273 fine,
// medium, coarse).
struct ClearanceRow {
    double thread;
    double d[3];
};

// ГОСТ 11284-75, таблица 1, ряды 1-3. Значения набраны по памяти и сверены с таблицей
// clearance_hole_sizes.csv репозитория bd_warehouse (Close / Normal / Loose; Apache-2.0).
const std::vector<ClearanceRow>& gost11284() {
    static const std::vector<ClearanceRow> t = {
        {1.0, {1.1, 1.2, 1.3}},      {1.2, {1.3, 1.4, 1.5}},      {1.4, {1.5, 1.6, 1.8}},
        {1.6, {1.7, 1.8, 2.0}},      {1.8, {2.0, 2.1, 2.2}},      {2.0, {2.2, 2.4, 2.6}},
        {2.5, {2.7, 2.9, 3.1}},      {3.0, {3.2, 3.4, 3.6}},      {3.5, {3.7, 3.9, 4.2}},
        {4.0, {4.3, 4.5, 4.8}},      {5.0, {5.3, 5.5, 5.8}},      {6.0, {6.4, 6.6, 7.0}},
        {8.0, {8.4, 9.0, 10.0}},     {10.0, {10.5, 11.0, 12.0}},  {12.0, {13.0, 14.0, 15.0}},
        {14.0, {15.0, 16.0, 17.0}},  {16.0, {17.0, 18.0, 19.0}},  {18.0, {19.0, 20.0, 21.0}},
        {20.0, {21.0, 22.0, 24.0}},  {22.0, {23.0, 24.0, 26.0}},  {24.0, {25.0, 26.0, 28.0}},
        {27.0, {28.0, 30.0, 32.0}},  {30.0, {31.0, 33.0, 35.0}},  {33.0, {34.0, 36.0, 38.0}},
        {36.0, {37.0, 39.0, 42.0}},  {39.0, {40.0, 42.0, 45.0}},  {42.0, {43.0, 45.0, 48.0}},
        {45.0, {46.0, 48.0, 52.0}},  {48.0, {50.0, 52.0, 56.0}},
    };
    return t;
}

// ISO 273:1979, таблица 1 (fine, medium, coarse). Значения набраны по памяти. Отличие от
// bd_warehouse: у M12, M14, M16 в ISO 273 по памяти medium 13,5 / 15,5 / 17,5 и coarse
// 14,5 / 16,5 / 18,5 (bd_warehouse даёт значения ГОСТ 11284); расхождение - на сверку человеку.
const std::vector<ClearanceRow>& iso273() {
    static const std::vector<ClearanceRow> t = [] {
        std::vector<ClearanceRow> v = gost11284();
        for (ClearanceRow& r : v) {
            if (near(r.thread, 12.0)) r.d[1] = 13.5, r.d[2] = 14.5;
            if (near(r.thread, 14.0)) r.d[1] = 15.5, r.d[2] = 16.5;
            if (near(r.thread, 16.0)) r.d[1] = 17.5, r.d[2] = 18.5;
        }
        return v;
    }();
    return t;
}

const std::vector<ClearanceRow>* clearanceTable(const std::string& standard) {
    if (standard == "GOST 11284") return &gost11284();
    if (standard == "ISO 273") return &iso273();
    return nullptr;
}

Error unknownStandard(const std::string& standard, const char* options) {
    return Error{ErrorCode::Unsupported, "standard '" + standard + "' is not in the base; available: " + options};
}

struct BoreRow {
    double thread;
    double diameter;
    double depth;
};

// Цековка под винты с цилиндрической головкой ГОСТ 11738 / ISO 4762 (ГОСТ 12876). Значения
// набраны по памяти (совпадают с DIN 974-1); независимая проверка: диаметр не меньше наибольшего
// диаметра головки dk, глубина не меньше высоты головки k (bd_warehouse, socket_head_cap).
const std::vector<BoreRow>& counterbores() {
    static const std::vector<BoreRow> t = {
        {3.0, 6.0, 3.4},   {4.0, 8.0, 4.6},   {5.0, 10.0, 5.7},  {6.0, 11.0, 6.8},  {8.0, 15.0, 9.0},
        {10.0, 18.0, 11.0}, {12.0, 20.0, 13.0}, {16.0, 26.0, 17.5}, {20.0, 33.0, 21.5}, {24.0, 40.0, 25.5},
    };
    return t;
}

struct SinkRow {
    double thread;
    double diameter;
};

// Зенковка 90° под потайную головку ГОСТ 17475 / ISO 7046 (ГОСТ 12876): диаметр на опорной грани
// принят равным наибольшему диаметру головки dk по ISO 7046 (bd_warehouse, countersunk_head_parameters:
// M3 5,5; M4 8,4; M5 9,3; M6 11,3; M8 15,8; M10 18,3). Таблицу диаметров ГОСТ 12876 человек подставляет
// после сверки: это минимальный диаметр, при котором головка садится в зенковку.
const std::vector<SinkRow>& countersinks() {
    static const std::vector<SinkRow> t = {{3.0, 5.5}, {4.0, 8.4}, {5.0, 9.3}, {6.0, 11.3}, {8.0, 15.8}, {10.0, 18.3}};
    return t;
}

// Штифты цилиндрические: номинальные диаметры d, мм.
const std::vector<double>& pinsGost3128() {
    static const std::vector<double> t = {1, 1.2, 1.5, 2, 2.5, 3, 4, 5, 6, 8, 10, 12, 16, 20, 25, 30, 40, 50};
    return t;
}
const std::vector<double>& pinsIso2338() {
    static const std::vector<double> t = {0.6, 0.8, 1, 1.2, 1.5, 2, 2.5, 3, 4, 5, 6, 8, 10, 12, 16, 20, 25, 30, 40, 50};
    return t;
}

const std::vector<double>* pinTable(const std::string& standard) {
    if (standard == "GOST 3128") return &pinsGost3128();
    if (standard == "ISO 2338") return &pinsIso2338();
    return nullptr;
}

}  // namespace

std::vector<StandardTableInfo> holeStandardTables() {
    std::vector<StandardTableInfo> out = {
        {"GOST 11284", "Сквозные отверстия под крепёж, ряды 1-3, d 1-48 мм",
         "по памяти; сверено с bd_warehouse clearance_hole_sizes.csv (Apache-2.0)", false},
        {"ISO 273", "Сквозные отверстия под крепёж fine / medium / coarse, M1-M48",
         "по памяти; совпадает с ГОСТ 11284, кроме M12-M16 (medium, coarse) - расхождение с bd_warehouse", false},
        {"GOST 12876 counterbore", "Цековки под цилиндрические головки (ГОСТ 11738, ISO 4762), M3-M24",
         "по памяти (значения совпадают с DIN 974-1); проверено на dk и k по bd_warehouse socket_head_cap", false},
        {"GOST 12876 countersink", "Зенковки 90° под потайные головки (ГОСТ 17475, ISO 7046), M3-M10",
         "диаметр = dk головки ISO 7046 (bd_warehouse countersunk_head); таблица ГОСТ 12876 не воспроизведена", false},
        {"GOST 3128", "Цилиндрические штифты, d 1-50 мм", "по памяти", false},
        {"ISO 2338", "Цилиндрические штифты, d 0,6-50 мм", "по памяти", false},
    };
    for (const StandardTableInfo& t : threadStandardTables()) out.push_back(t);
    return out;
}

Result<std::vector<double>> clearanceThreadSizes(const std::string& standard) {
    const auto* t = clearanceTable(standard);
    if (!t) return unknownStandard(standard, "GOST 11284, ISO 273");
    std::vector<double> out;
    for (const ClearanceRow& r : *t) out.push_back(r.thread);
    return out;
}

Result<double> clearanceDiameter(const std::string& standard, double thread, int row) {
    const auto* t = clearanceTable(standard);
    if (!t) return unknownStandard(standard, "GOST 11284, ISO 273");
    if (row < 1 || row > 3) return Error{ErrorCode::InvalidInput, "clearance row must be 1, 2 or 3"};
    for (const ClearanceRow& r : *t)
        if (near(r.thread, thread)) return r.d[row - 1];
    return Error{ErrorCode::Unsupported, "thread " + number(thread) + " is not in " + standard + " (available: " +
                                             listOf<ClearanceRow>(*t, [](const ClearanceRow& r) { return r.thread; }, "M") + ")"};
}

Result<CounterboreSize> counterboreSize(double thread) {
    for (const BoreRow& r : counterbores())
        if (near(r.thread, thread)) return CounterboreSize{r.thread, r.diameter, r.depth};
    return Error{ErrorCode::Unsupported, "no counterbore for M" + number(thread) + " in GOST 12876 (available: " +
                                             listOf<BoreRow>(counterbores(), [](const BoreRow& r) { return r.thread; }, "M") + ")"};
}

std::vector<double> counterboreThreadSizes() {
    std::vector<double> out;
    for (const BoreRow& r : counterbores()) out.push_back(r.thread);
    return out;
}

Result<CountersinkSize> countersinkSize(double thread) {
    for (const SinkRow& r : countersinks())
        if (near(r.thread, thread)) return CountersinkSize{r.thread, r.diameter, M_PI / 2};
    return Error{ErrorCode::Unsupported, "no countersink for M" + number(thread) + " in GOST 12876 (available: " +
                                             listOf<SinkRow>(countersinks(), [](const SinkRow& r) { return r.thread; }, "M") + ")"};
}

std::vector<double> countersinkThreadSizes() {
    std::vector<double> out;
    for (const SinkRow& r : countersinks()) out.push_back(r.thread);
    return out;
}

Result<std::vector<double>> pinNominalDiameters(const std::string& standard) {
    const auto* t = pinTable(standard);
    if (!t) return unknownStandard(standard, "GOST 3128, ISO 2338");
    return *t;
}

Result<double> pinHoleDiameter(const std::string& standard, double nominal) {
    const auto* t = pinTable(standard);
    if (!t) return unknownStandard(standard, "GOST 3128, ISO 2338");
    for (double d : *t)
        if (near(d, nominal)) return d;
    std::string list;
    for (double d : *t) list += (list.empty() ? "" : ", ") + number(d);
    return Error{ErrorCode::Unsupported, "pin diameter " + number(nominal) + " is not in " + standard + " (available: " + list + ")"};
}

Result<std::string> pinHoleFit(const std::string& standard) {
    if (!pinTable(standard)) return unknownStandard(standard, "GOST 3128, ISO 2338");
    return std::string("H7");
}

}  // namespace bendcore::modeling
