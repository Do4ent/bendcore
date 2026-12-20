// Time of the level-2 analysis on reference assemblies of 100 and 1000 occurrences (docs/qa/PERFORMANCE.md, section 9):
// a base frame and a grid of cols x rows cells; a cell has a 12x12x10 tile with a threaded hole D3.4,
// a cover tile of the same size on top and a pin (shank D4 x 10 through the cover, head D8 x 3) - three
// occurrences per cell, 3*cells + 1 occurrences; tiles of neighbouring cells touch with their faces. Positions are by construction.
// References are counts by construction: three gaps of 4 mm per pair of neighbouring cells, the thread ring
// pi*(2^2 - 1.7^2)*10 per pin, coaxial hole pairs of the tile and cover of one cell, the mass as a sum of formulas.
// Run: ctest -R assembly_document_analysis_performance (excluded from the regular run by name).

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
    // A pair of neighbouring cells gives three gaps of exactly 4 mm: head to head (12 - 2*4) and the shank of each pin
    // (r = 2) to the cover of the neighbouring cell (6 - 2).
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
    // The pin goes through the cover (shank from z = kT to 2kT): ring pi*(r^2 - r_h^2)*kT per pin.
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
