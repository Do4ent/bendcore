// Время анализа уровня 2 на эталонных сборках из 100 и 1000 вхождений (docs/qa/PERFORMANCE.md, раздел 9):
// плита 12·cols × 12·rows × 10 с сеткой резьбовых отверстий ⌀3,4 и штифтами (стержень ⌀4 × 10, головка
// ⌀8 × 3), поставленными без сопряжений (положения по построению), и вторая такая же плита сверху.
// Эталоны — счёт по построению: пары соседних головок с зазором 4 мм, кольцо резьбового
// пересечения π(2² − 1,7²)·10 на штифт, соосные пары отверстий двух плит.
// Запуск: ctest -R assembly_document_analysis_performance; число штифтов — BENDCORE_ANALYSIS_PINS
// (100 и 1000 по умолчанию подряд).

#include "assembly_document_helpers.hpp"

#include <bendcore/assembly_v2/analysis.hpp>
#include <bendcore/assembly_v2/interference.hpp>

#include <BRep_Builder.hxx>
#include <TopoDS_Compound.hxx>

#include <chrono>
#include <cstdio>
#include <cstdlib>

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
    const int pins = cols * rows;
    const double len = kPitch * cols, wid = kPitch * rows;
    BRep_Builder bb;
    TopoDS_Compound tools;
    bb.MakeCompound(tools);
    for (int n = 0; n < pins; ++n)
        bb.Add(tools, cylinder(kPitch * (n % cols + 0.5), kPitch * (n / cols + 0.5), -1, kHoleR, kT + 2));
    TopoDS_Shape plate;
    const double tPlate = seconds([&] { plate = cut(box(0, 0, 0, len, wid, kT), tools); });

    AssemblyDocument doc("Analysis" + std::to_string(pins));
    PartProperties steel;
    steel.density = 7850.0;
    const DefinitionId plateDef = doc.addPart("Plate", {plate, nullptr}, steel).value();
    const DefinitionId pinDef = doc.addPart("Pin", {bolt(kShaftR, kT, 4.0, 3.0), nullptr}, steel).value();
    ASSERT_TRUE(doc.addOccurrence(plateDef, Transform::identity(), "Plate").ok());
    ASSERT_TRUE(doc.addOccurrence(plateDef, Transform::fromTranslation(Vec3(0, 0, kT)), "Cover").ok());
    for (int n = 0; n < pins; ++n)
        ASSERT_TRUE(doc.addOccurrence(pinDef,
                                      Transform::fromTranslation(Vec3(kPitch * (n % cols + 0.5), kPitch * (n / cols + 0.5), 2 * kT)),
                                      "Pin" + std::to_string(n))
                        .ok());
    const std::size_t occurrences = doc.topLevel().size();
    std::printf("[perf] %zu occurrences (%d pins): plate with %d holes built in %.2f s\n", occurrences, pins, pins, tPlate);

    AssemblyMassReport mass;
    const double tMass = seconds([&] {
        auto r = computeAssemblyMass(doc);
        ASSERT_TRUE(r.ok()) << r.error().message;
        mass = std::move(r).value();
    });
    EXPECT_EQ(mass.parts, occurrences);
    std::printf("[perf] %zu occurrences: mass %.3f s\n", occurrences, tMass);

    ClearanceReport clearance;
    ClearanceOptions co;
    co.threshold = 5.0;
    const double tClear = seconds([&] {
        auto r = checkClearance(doc, co);
        ASSERT_TRUE(r.ok()) << r.error().message;
        clearance = std::move(r).value();
    });
    // Соседние головки штифтов: зазор 4 мм по строкам и столбцам; плита и крышка касаются (в списке нет),
    // штифт в отверстии крышки: головка лежит на крышке (z = 2·kT), касание.
    const std::size_t neighbours = static_cast<std::size_t>((cols - 1) * rows + (rows - 1) * cols);
    std::size_t headGaps = 0;
    for (const ClearancePair& p : clearance.pairs)
        if (std::abs(p.distance - 4.0) < 1e-6) ++headGaps;
    EXPECT_EQ(headGaps, neighbours);
    EXPECT_EQ(clearance.violations, neighbours);
    std::printf("[perf] %zu occurrences: clearance %.3f s (%zu of %zu pairs by boxes, %zu violations)\n", occurrences,
                tClear, clearance.candidatePairs, clearance.totalPairs, clearance.violations);

    CoaxialityReport coax;
    const double tCoax = seconds([&] {
        auto r = checkCoaxiality(doc);
        ASSERT_TRUE(r.ok()) << r.error().message;
        coax = std::move(r).value();
    });
    EXPECT_EQ(coax.holes.size(), static_cast<std::size_t>(2 * pins));
    EXPECT_EQ(coax.pairs.size(), static_cast<std::size_t>(pins));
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
    // Пин проходит крышку (стержень от z = kT до 2kT): кольцо π(r² − r_h²)·kT на штифт.
    const double ring = kPi * (kShaftR * kShaftR - kHoleR * kHoleR) * kT;
    EXPECT_NEAR(report.fastenerVolume, pins * ring, 1e-6 * pins * ring);
    EXPECT_NEAR(report.totalVolume, 0.0, 1e-6);
    std::printf("[perf] %zu occurrences: interference %.3f s (%zu pairs of %zu, %zu candidates)\n", occurrences, tInter,
                report.pairs.size(), report.totalPairs, report.candidatePairs);
}

}  // namespace

TEST(AssemblyAnalysisPerformance, HundredOccurrences) { runCase(10, 10); }

TEST(AssemblyAnalysisPerformance, ThousandOccurrences) {
    const char* env = std::getenv("BENDCORE_ANALYSIS_PINS");
    if (env && std::atoi(env) > 0 && std::atoi(env) != 1000) GTEST_SKIP() << "BENDCORE_ANALYSIS_PINS set";
    runCase(40, 25);
}
