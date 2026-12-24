// Dimension tables of the pipelines. Written from memory, WITHOUT the texts of the standards: every value
// requires a human check (docs/qa/STANDARD_TABLES_CHECKLIST.md, docs/STANDARDS_VERIFICATION.md).

#include <bendcore/assembly_v2/piping.hpp>

#include <cmath>
#include <cstdio>
#include <numbers>

namespace bendcore::assembly_v2::piping {
namespace {

constexpr double kMatch = 0.8;  // mm, tolerance of the diameter match

std::string number(double v) {
    char buf[24];
    std::snprintf(buf, sizeof buf, "%g", v);
    return buf;
}

PipeSize make(int dn, double D, double s, double keyFirst) {
    return {number(keyFirst) + "x" + number(s), D, s, dn};
}

// GOST 3262-75: nominal bore, outer diameter, walls light / ordinary / reinforced.
struct Water { int dn; double D, light, ordinary, strong; };
constexpr Water kWater[] = {
    {8, 13.5, 2.0, 2.2, 2.8},   {10, 17.0, 2.0, 2.2, 2.8},  {15, 21.3, 2.5, 2.8, 3.2},  {20, 26.8, 2.5, 2.8, 3.2},
    {25, 33.5, 2.8, 3.2, 4.0},  {32, 42.3, 2.8, 3.2, 4.0},  {40, 48.0, 3.0, 3.5, 4.0},  {50, 60.0, 3.0, 3.5, 4.5},
    {65, 75.5, 3.2, 4.0, 4.5},  {80, 88.5, 3.5, 4.0, 4.5},  {90, 101.3, 3.5, 4.0, 4.5}, {100, 114.0, 4.0, 4.5, 5.0},
    {125, 140.0, 4.0, 4.5, 5.5}, {150, 165.0, 4.0, 4.5, 5.5}};

struct Tube { int dn; double D, s; };
// GOST 8732-78 (seamless, hot formed), a selection of the sizes.
constexpr Tube kSeamless[] = {
    {32, 38, 3},    {40, 45, 3},    {50, 57, 3.5},  {50, 57, 4},    {50, 57, 5},    {65, 76, 3.5},  {65, 76, 4},
    {65, 76, 6},    {80, 89, 3.5},  {80, 89, 4},    {80, 89, 6},    {100, 108, 4},  {100, 108, 5},  {100, 108, 8},
    {125, 133, 4},  {125, 133, 6},  {150, 159, 4.5}, {150, 159, 6}, {150, 159, 8},  {200, 219, 6},  {200, 219, 8},
    {200, 219, 10}, {250, 273, 7},  {250, 273, 10}, {300, 325, 8},  {300, 325, 10}};
// GOST 10704-91 (electric welded, longitudinal seam), a selection of the sizes.
constexpr Tube kWelded[] = {
    {8, 10, 1},     {10, 16, 1.5},  {15, 20, 1.5},  {20, 25, 2},    {25, 32, 2},    {32, 38, 2},    {40, 45, 2.5},
    {50, 57, 3},    {50, 57, 3.5},  {65, 76, 3},    {65, 76, 3.5},  {80, 89, 3},    {80, 89, 3.5},  {100, 108, 4},
    {125, 133, 4},  {150, 159, 4.5}, {200, 219, 6}, {250, 273, 6},  {300, 325, 6}};

template <class Row>
std::optional<Row> byDiameter(const std::vector<Row>& table, double D) {
    std::optional<Row> best;
    double gap = kMatch;
    for (const Row& r : table)
        if (std::abs(r.D - D) <= gap) {
            gap = std::abs(r.D - D);
            best = r;
        }
    return best;
}

}  // namespace

const char* toString(PipeStandard s) noexcept {
    switch (s) {
        case PipeStandard::Gost3262: return "gost3262";
        case PipeStandard::Gost8732: return "gost8732";
        default: return "gost10704";
    }
}
const char* standardName(PipeStandard s) noexcept {
    switch (s) {
        case PipeStandard::Gost3262: return "ГОСТ 3262-75";
        case PipeStandard::Gost8732: return "ГОСТ 8732-78";
        default: return "ГОСТ 10704-91";
    }
}
std::optional<PipeStandard> pipeStandardFromString(std::string_view text) noexcept {
    for (const PipeStandard s : allPipeStandards())
        if (text == toString(s)) return s;
    return std::nullopt;
}
std::vector<PipeStandard> allPipeStandards() {
    return {PipeStandard::Gost3262, PipeStandard::Gost8732, PipeStandard::Gost10704};
}

std::vector<PipeSize> pipeSizes(PipeStandard standard) {
    std::vector<PipeSize> out;
    if (standard == PipeStandard::Gost3262) {
        for (const Water& w : kWater)
            for (const double s : {w.light, w.ordinary, w.strong}) {
                PipeSize size = make(w.dn, w.D, s, w.dn);
                if (out.empty() || out.back().key != size.key) out.push_back(std::move(size));
            }
    } else if (standard == PipeStandard::Gost8732) {
        for (const Tube& t : kSeamless) out.push_back(make(t.dn, t.D, t.s, t.D));
    } else {
        for (const Tube& t : kWelded) out.push_back(make(t.dn, t.D, t.s, t.D));
    }
    return out;
}

std::optional<PipeSize> findPipeSize(PipeStandard standard, std::string_view key) {
    for (const PipeSize& s : pipeSizes(standard))
        if (s.key == key) return s;
    return std::nullopt;
}

std::vector<ElbowRow> elbowTable() {
    return {{21.3, 28},  {26.8, 29},  {33.5, 38},  {38, 57},    {42.3, 48},  {45, 60},    {48, 57},   {57, 75},
            {60, 76},    {76, 100},   {88.9, 120}, {108, 150},  {114, 152},  {133, 190},  {159, 225}, {165, 229},
            {219, 300},  {273, 375},  {325, 450}};
}
std::vector<TeeRow> teeTable() {
    return {{21.3, 25, 25},  {26.8, 29, 29},   {33.5, 38, 38},   {38, 41, 41},     {42.3, 48, 48},   {45, 51, 51},
            {48, 57, 57},    {57, 64, 64},     {60, 64, 64},     {76, 76, 76},     {88.9, 86, 86},   {108, 105, 105},
            {114, 105, 105}, {133, 124, 124},  {159, 143, 143},  {165, 143, 143},  {219, 178, 178},  {273, 216, 216},
            {325, 254, 254}};
}
std::vector<ReducerRow> reducerTable() {
    return {{26.8, 38}, {33.5, 50}, {38, 50},   {42.3, 50}, {45, 64},   {48, 64},   {57, 75},   {60, 76},
            {76, 90},   {88.9, 90}, {108, 100}, {114, 100}, {133, 127}, {159, 140}, {165, 140}, {219, 152},
            {273, 178}, {325, 203}};
}
std::vector<CapRow> capTable() {
    return {{26.8, 25}, {33.5, 30}, {38, 30},   {42.3, 30}, {45, 30},   {48, 30},   {57, 30},  {60, 38},
            {76, 40},   {88.9, 45}, {108, 50},  {114, 64},  {133, 55},  {159, 65},  {165, 76}, {219, 80},
            {273, 100}, {325, 120}};
}
std::vector<FlangeRow> flangeTable() {
    std::vector<FlangeRow> out = {
        // dn, pn, D, D1, b, d, n
        {15, 16, 95, 65, 12, 14, 4},    {20, 16, 105, 75, 12, 14, 4},   {25, 16, 115, 85, 14, 14, 4},
        {32, 16, 135, 100, 16, 18, 4},  {40, 16, 145, 110, 16, 18, 4},  {50, 16, 160, 125, 16, 18, 4},
        {65, 16, 180, 145, 18, 18, 4},  {80, 16, 195, 160, 18, 18, 8},  {100, 16, 215, 180, 20, 18, 8},
        {125, 16, 245, 210, 22, 18, 8}, {150, 16, 280, 240, 24, 22, 8}, {200, 16, 335, 295, 26, 22, 12},
        {250, 16, 405, 355, 30, 26, 12}, {300, 16, 460, 410, 32, 26, 12}};
    const std::size_t count = out.size();
    for (std::size_t i = 0; i < count; ++i) {  // PN10: same up to DN150
        FlangeRow r = out[i];
        r.pn = 10;
        if (r.dn == 200) r.n = 8;
        if (r.dn == 250) r = {250, 10, 395, 350, 26, 22, 12};
        if (r.dn == 300) r = {300, 10, 445, 400, 28, 22, 12};
        out.push_back(r);
    }
    return out;
}

std::optional<ElbowRow> elbowFor(double D) { return byDiameter(elbowTable(), D); }
std::optional<TeeRow> teeFor(double D) { return byDiameter(teeTable(), D); }
std::optional<ReducerRow> reducerFor(double D) { return byDiameter(reducerTable(), D); }
std::optional<CapRow> capFor(double D) { return byDiameter(capTable(), D); }
std::optional<FlangeRow> flangeFor(int dn, int pn) {
    for (const FlangeRow& r : flangeTable())
        if (r.dn == dn && r.pn == pn) return r;
    return std::nullopt;
}

double pipeMass(double D, double s, double length, double density) {
    const double d = D - 2 * s;
    return density * std::numbers::pi * (D * D - d * d) / 4 * length * 1e-9;
}

}  // namespace bendcore::assembly_v2::piping
