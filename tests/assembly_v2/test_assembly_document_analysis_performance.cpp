// Время анализа уровня 2 на эталонных сборках из 100 и 1000 вхождений (docs/qa/PERFORMANCE.md, раздел 9):
// рама-основание и сетка ячеек cols × rows; в ячейке плитка 12×12×10 с резьбовым отверстием ⌀3,4,
// крышка такой же плитки сверху и штифт (стержень ⌀4 × 10 через крышку, головка ⌀8 × 3) — три вхождения
// на ячейку, 3·cells + 1 вхождений; плитки соседних ячеек касаются гранями. Положения — по построению.
// Эталоны — счёт по построению: три зазора 4 мм на пару соседних ячеек, кольцо резьбового пересечения
// π(2² − 1,7²)·10 на штифт, соосные пары отверстий плитки и крышки одной ячейки, масса — сумма по формулам.
// Запуск: ctest -R assembly_document_analysis_performance (исключён из обычного прогона по имени).

#include "assembly_document_helpers.hpp"

#include <bendcore/assembly_v2/analysis.hpp>
#include <bendcore/assembly_v2/interference.hpp>

#include <chrono>
#include <cstdio>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;

namespace {

constexpr double kPitch = 12.0, kT = 10.0, kHoleR = 1.7, kShaftR = 2.0;

template <typename Fn>
double seconds(Fn&& fn) {
    const auto t0 = std::chrono::steady_clock::now();
    fn();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}

void runCase(int cols, int rows) {
    const int cells = cols * rows;
    AssemblyDocument doc("Analysis" + std::to_string(3 * cells + 1));
    PartProperties steel;
    steel.density = 7850.0;
    const TopoDS_Shape tile = cut(box(0, 0, 0, kPitch, kPitch, kT), cylinder(kPitch / 2, kPitch / 2, -1, kHoleR, kT + 2));
    const DefinitionId tileDef = doc.addPart("Tile", {tile, nullptr}, steel).value();
    const DefinitionId pinDef = doc.addPart("Pin", {bolt(kShaftR, kT, 4.0, 3.0), nullptr}, steel).value();
    const DefinitionId frameDef = doc.addPart("Frame", {box(0, 0, -5, kPitch * cols, kPitch * rows, 5), nullptr}, steel).value();
    ASSERT_TRUE(doc.addOccurrence(frameDef, Transform::identity(), "Frame").ok());
    for (int n = 0; n < cells; ++n) {
        const double x = kPitch * (n % cols), y = kPitch * (n / cols);
        const std::string id = std::to_string(n);
        ASSERT_TRUE(doc.addOccurrence(tileDef, Transform::fromTranslation(Vec3(x, y, 0)), "Tile" + id).ok());
        ASSERT_TRUE(doc.addOccurrence(tileDef, Transform::fromTranslation(Vec3(x, y, kT)), "Cover" + id).ok());
        ASSERT_TRUE(doc.addOccurrence(pinDef, Transform::fromTranslation(Vec3(x + kPitch / 2, y + kPitch / 2, 2 * kT)), "Pin" + id).ok());
    }
    const std::size_t occurrences = doc.topLevel().size();
    ASSERT_EQ(occurrences, static_cast<std::size_t>(3 * cells + 1));

    AssemblyMassReport mass;
    const double tMass = seconds([&] {
        auto r = computeAssemblyMass(doc);
        ASSERT_TRUE(r.ok()) << r.error().message;
        mass = std::move(r).value();
    });
    EXPECT_EQ(mass.parts, occurrences);
    const double tileV = kPitch * kPitch * kT - kPi * kHoleR * kHoleR * kT;
    const double pinV = kPi * kShaftR * kShaftR * kT + kPi * 16.0 * 3.0;
    const double frameV = kPitch * cols * kPitch * rows * 5.0;
    EXPECT_NEAR(mass.total->mass, (2 * cells * tileV + cells * pinV + frameV) * 1e-9 * 7850.0, 1e-9);
    std::printf("[perf] %zu occurrences: mass %.3f s\n", occurrences, tMass);

    ClearanceReport clearance;
    ClearanceOptions co;
    co.threshold = 5.0;
    const double tClear = seconds([&] {
        auto r = checkClearance(doc, co);
        ASSERT_TRUE(r.ok()) << r.error().message;
        clearance = std::move(r).value();
    });
    // Пара соседних ячеек даёт три зазора ровно 4 мм: головка–головка (12 − 2·4) и стержень каждого штифта
    // (r = 2) от крышки соседней ячейки (6 − 2).
    const std::size_t neighbours = static_cast<std::size_t>((cols - 1) * rows + (rows - 1) * cols);
    std::size_t headGaps = 0;
    for (const ClearancePair& p : clearance.pairs)
        if (std::abs(p.distance - 4.0) < 1e-6) ++headGaps;
    EXPECT_EQ(headGaps, 3 * neighbours);
    std::printf("[perf] %zu occurrences: clearance %.3f s (%zu of %zu pairs by boxes, %zu violations, %zu contacts)\n",
                occurrences, tClear, clearance.candidatePairs, clearance.totalPairs, clearance.violations, clearance.contacts);

    CoaxialityReport coax;
    const double tCoax = seconds([&] {
        auto r = checkCoaxiality(doc);
        ASSERT_TRUE(r.ok()) << r.error().message;
        coax = std::move(r).value();
    });
    EXPECT_EQ(coax.holes.size(), static_cast<std::size_t>(2 * cells));
    EXPECT_EQ(coax.pairs.size(), static_cast<std::size_t>(cells));
    EXPECT_EQ(coax.deviations, 0u);
    std::printf("[perf] %zu occurrences: coaxiality %.3f s (%zu holes, %zu pairs)\n", occurrences, tCoax, coax.holes.size(),
                coax.pairs.size());

    InterferenceOptions io;
    io.fastenerFilter = true;
    io.fastenerDefinitions = {pinDef};
    io.separateCoincidentFaces = true;
    io.sortByVolume = true;
    InterferenceReport report;
    const double tInter = seconds([&] {
        auto r = checkInterference(doc, io);
        ASSERT_TRUE(r.ok()) << r.error().message;
        report = std::move(r).value();
    });
    // Штифт проходит крышку (стержень от z = kT до 2kT): кольцо π(r² − r_h²)·kT на штифт.
    const double ring = kPi * (kShaftR * kShaftR - kHoleR * kHoleR) * kT;
    EXPECT_NEAR(report.fastenerVolume, cells * ring, 1e-6 * cells * ring);
    EXPECT_NEAR(report.totalVolume, 0.0, 1e-6);
    std::size_t coincident = 0;
    for (const InterferencePair& p : report.pairs)
        if (p.kind == ContactKind::CoincidentFaces) ++coincident;
    std::printf("[perf] %zu occurrences: interference %.3f s (%zu pairs of %zu, %zu candidates, %zu coincident faces)\n",
                occurrences, tInter, report.pairs.size(), report.totalPairs, report.candidatePairs, coincident);
}

}  // namespace

TEST(AssemblyAnalysisPerformance, HundredOccurrences) { runCase(11, 3); }

TEST(AssemblyAnalysisPerformance, ThousandOccurrences) { runCase(37, 9); }
