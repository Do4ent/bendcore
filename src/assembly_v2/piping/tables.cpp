// Dimension tables of the pipelines: data/standards/pipe-*, elbow-*, tee-*, reducer-*, cap-*, flange-*
// (docs/assembly/STANDARD_DATA.md). Every value requires a human check (docs/qa/STANDARD_TABLES_CHECKLIST.md).

#include <bendcore/assembly_v2/piping.hpp>
#include <bendcore/assembly_v2/standard_data.hpp>

#include <cmath>
#include <cstdio>
#include <numbers>

namespace bendcore::assembly_v2::piping {
namespace {

constexpr double kMatch = 0.8;  // mm, tolerance of the diameter match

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
    for (const data::TableRow& r : data::table(std::string("pipe-") + toString(standard))->rows)
        out.push_back({r.designation, r.number("D"), r.number("s"), static_cast<int>(r.number("dn"))});
    return out;
}

std::optional<PipeSize> findPipeSize(PipeStandard standard, std::string_view key) {
    for (const PipeSize& s : pipeSizes(standard))
        if (s.key == key) return s;
    return std::nullopt;
}

std::vector<ElbowRow> elbowTable() {
    std::vector<ElbowRow> out;
    for (const data::TableRow& r : data::table("elbow-gost17375")->rows) out.push_back({r.number("D"), r.number("R")});
    return out;
}
std::vector<TeeRow> teeTable() {
    std::vector<TeeRow> out;
    for (const data::TableRow& r : data::table("tee-gost17376")->rows) out.push_back({r.number("D"), r.number("C"), r.number("M")});
    return out;
}
std::vector<ReducerRow> reducerTable() {
    std::vector<ReducerRow> out;
    for (const data::TableRow& r : data::table("reducer-gost17378")->rows) out.push_back({r.number("D"), r.number("H")});
    return out;
}
std::vector<CapRow> capTable() {
    std::vector<CapRow> out;
    for (const data::TableRow& r : data::table("cap-gost17379")->rows) out.push_back({r.number("D"), r.number("H")});
    return out;
}
std::vector<FlangeRow> flangeTable() {
    std::vector<FlangeRow> out;
    for (const data::TableRow& r : data::table("flange-gost33259")->rows)
        out.push_back({static_cast<int>(r.number("dn")), static_cast<int>(r.number("pn")), r.number("D"), r.number("D1"),
                       r.number("b"), r.number("d"), static_cast<int>(r.number("n"))});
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
