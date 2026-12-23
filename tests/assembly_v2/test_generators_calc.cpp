// Calculations of the engineering generators against independent formulas.

#include <bendcore/assembly_v2/generators.hpp>

#include <nlohmann/json.hpp>

#include <gtest/gtest.h>

#include <cmath>

namespace g = bendcore::assembly_v2::generators;
using g::GeneratorKind;
using nlohmann::json;

namespace {

constexpr double kPi = 3.14159265358979323846;

g::Report run(GeneratorKind kind, const json& params) {
    auto r = g::calculate(kind, params.dump());
    EXPECT_TRUE(r.ok()) << (r.ok() ? "" : r.error().message);
    return r.ok() ? r.value() : g::Report{};
}

std::string refusal(GeneratorKind kind, const json& params) {
    auto r = g::calculate(kind, params.dump());
    EXPECT_FALSE(r.ok());
    return r.ok() ? std::string() : r.error().message;
}

}  // namespace

TEST(GeneratorsCalc, DefaultsOfEveryGeneratorCalculate) {
    for (const GeneratorKind k : g::allKinds()) {
        const g::Report r = run(k, json::object());
        EXPECT_FALSE(r.sections.empty()) << g::toString(k);
        EXPECT_FALSE(r.notes.empty()) << "methods need a human check";
        EXPECT_NE(g::reportText(r, true).find(r.titleRu), std::string::npos);
        EXPECT_EQ(g::reportCsv(r, false).rfind("Section;Key;Quantity;Value;Unit\n", 0), 0u);
    }
}

// Simply supported shaft of one diameter with one force: the handbook formulas.
TEST(GeneratorsCalc, ShaftDeflectionAndSlopeOfTheHandbook) {
    const double d = 40, L = 400, a = 150, b = L - a, F = 5000, E = 210000;
    const g::Report r = run(GeneratorKind::Shaft, {{"steps", "40x400"}, {"supports", "0;400"}, {"forces", "150,-5000,0"},
                                                   {"keyways", ""}, {"torque", 0}, {"chamfer", 0}});
    const double I = kPi * std::pow(d, 4) / 64;
    EXPECT_NEAR(r.value("RAy"), F * b / L, 1e-9);
    EXPECT_NEAR(r.value("RBy"), F * a / L, 1e-9);
    EXPECT_NEAR(r.value("momentMax"), F * a * b / L / 1000, 1e-9);
    EXPECT_NEAR(r.value("deflectionForce1"), F * a * a * b * b / (3 * E * I * L), 1e-12);
    EXPECT_NEAR(r.value("slopeA"), F * b * (L * L - b * b) / (6 * E * I * L), 1e-12);
    EXPECT_NEAR(r.value("slopeB"), F * a * (L * L - a * a) / (6 * E * I * L), 1e-12);
    // Both planes: the resultant.
    const g::Report r2 = run(GeneratorKind::Shaft, {{"steps", "40x400"}, {"supports", "0;400"}, {"forces", "150,-3000,4000"},
                                                    {"keyways", ""}, {"torque", 0}, {"chamfer", 0}});
    EXPECT_NEAR(r2.value("deflectionForce1"), r.value("deflectionForce1"), 1e-12);
    EXPECT_NEAR(r2.value("momentMax"), r.value("momentMax"), 1e-9);
}

// Stepped shaft, force at the middle of a symmetric shaft: the unit load integral computed here by
// the midpoint rule.
TEST(GeneratorsCalc, SteppedShaftAgainstNumericalIntegral) {
    const g::Report r = run(GeneratorKind::Shaft, {{"steps", "30x100;50x200;30x100"}, {"supports", "0;400"},
                                                   {"forces", "200,-8000,0"}, {"keyways", ""}, {"torque", 0}, {"chamfer", 0}});
    double sum = 0;
    const int n = 40000;
    for (int i = 0; i < n; ++i) {
        const double x = (i + 0.5) * 400.0 / n;
        const double d = x < 100 || x > 300 ? 30 : 50;
        const double m = x < 200 ? 0.5 * x : 0.5 * (400 - x);  // unit load at the middle
        sum += 8000 * m * m / (210000 * kPi * std::pow(d, 4) / 64) * (400.0 / n);
    }
    EXPECT_NEAR(r.value("deflectionForce1"), sum, sum * 1e-6);
}

TEST(GeneratorsCalc, ShaftFatigueSectionOfPureTorsionAndErrors) {
    // Smooth shoulder under torque only: tau_a = T / (2 Wp).
    const g::Report r = run(GeneratorKind::Shaft, {{"steps", "30x50;40x50"}, {"supports", "0;100"}, {"forces", ""},
                                                   {"keyways", ""}, {"torque", 200}, {"torqueFrom", 0}, {"torqueTo", 100},
                                                   {"chamfer", 0}, {"sigmaB", 800}});
    const double tauA = 200e3 / (2 * kPi * 27000 / 16), tau1 = 0.58 * 0.43 * 800;
    const double et = 0.77, kt = 1.4, beta = 0.95;
    EXPECT_NEAR(r.value("safetyMin"), tau1 / (kt / (et * beta) * tauA + 0.05 * tauA), 1e-9);
    EXPECT_NE(refusal(GeneratorKind::Shaft, {{"supports", "20;20"}}).find("supports"), std::string::npos);
    EXPECT_NE(refusal(GeneratorKind::Shaft, {{"steps", "30x"}}).find("steps"), std::string::npos);
    EXPECT_NE(refusal(GeneratorKind::Shaft, {{"keyways", "70,41"}}).find("GOST 23360"), std::string::npos);
    EXPECT_NE(refusal(GeneratorKind::Shaft, {{"nonsense", 1}}).find("unknown generator parameter"), std::string::npos);
}

TEST(GeneratorsCalc, BeltLengthAndCenterDistance) {
    const g::Report r = run(GeneratorKind::VBelt, {{"d1", 125}, {"d2", 250}, {"centerDistance", 400}});
    const double a = 400, d1 = 125, d2 = 250;
    const double L = 2 * a + kPi * (d1 + d2) / 2 + (d2 - d1) * (d2 - d1) / (4 * a);
    EXPECT_NEAR(r.value("lengthRequired"), L, 1e-9);
    EXPECT_EQ(r.value("length"), 1400);  // nearest of the row
    const double am = r.value("centerDistance");
    EXPECT_NEAR(2 * am + kPi * (d1 + d2) / 2 + (d2 - d1) * (d2 - d1) / (4 * am), 1400, 1e-9);
    EXPECT_NEAR(r.value("speed"), kPi * 125 * 1450 / 60000, 1e-12);
    const double p0 = r.value("powerPerBelt"), k = r.value("cAlpha") * r.value("cLength") * r.value("cBelts");
    EXPECT_GE(r.value("belts") * p0 * k, 4 * 1.2);
    const g::Report manual = run(GeneratorKind::VBelt, {{"power", 10}, {"powerPerBelt", 2.5}, {"serviceFactor", 1}});
    const double z = manual.value("belts");
    EXPECT_GE(z * 2.5 * manual.value("cAlpha") * manual.value("cLength") * manual.value("cBelts"), 10);
    EXPECT_NE(refusal(GeneratorKind::VBelt, {{"d1", 20}}).find("diameter"), std::string::npos);
}

TEST(GeneratorsCalc, ChainLinksAndCenterDistance) {
    const g::Report r = run(GeneratorKind::Chain, {{"z1", 19}, {"z2", 57}, {"centerDistance", 500}, {"power", 3}, {"speed", 400}});
    const double t = 12.7, a = 500, z1 = 19, z2 = 57;
    const double X = 2 * a / t + (z1 + z2) / 2 + std::pow((z2 - z1) / (2 * kPi), 2) * t / a;
    EXPECT_NEAR(r.value("linksExact"), X, 1e-9);
    const double links = r.value("links");
    EXPECT_EQ(static_cast<int>(links) % 2, 0);
    EXPECT_NEAR(links, X, 1.0);
    const double am = r.value("centerDistance");
    EXPECT_NEAR(2 * am / t + (z1 + z2) / 2 + std::pow((z2 - z1) / (2 * kPi), 2) * t / am, links, 1e-9);
    EXPECT_NEAR(r.value("d1"), t / std::sin(kPi / z1), 1e-12);
    EXPECT_NEAR(r.value("speed"), z1 * 400 * t / 60000, 1e-12);
    EXPECT_NEAR(r.value("force"), 3000 / r.value("speed"), 1e-9);
}

TEST(GeneratorsCalc, SpringForceOfTheFormula) {
    const g::Report r = run(GeneratorKind::Spring, {{"wire", 4}, {"mean", 32}, {"coils", 8}, {"working", 30}, {"preload", 10}});
    const double G = 78500, d = 4, D = 32, n = 8;
    EXPECT_NEAR(r.value("f2"), G * std::pow(d, 4) * 30 / (8 * std::pow(D, 3) * n), 1e-9);
    EXPECT_NEAR(r.value("f1"), r.value("f2") / 3, 1e-9);
    const double c = D / d, k = (4 * c - 1) / (4 * c - 4) + 0.615 / c;
    EXPECT_NEAR(r.value("tau2"), k * 8 * r.value("f2") * D / (kPi * d * d * d), 1e-9);
    EXPECT_NEAR(r.value("h3"), (8 + 2 - 0.5) * 4, 1e-12);
    EXPECT_NEAR(r.value("h2"), 60, 1e-12);
    EXPECT_NE(refusal(GeneratorKind::Spring, {{"working", 80}}).find("coils"), std::string::npos);
}

TEST(GeneratorsCalc, BoltedJoint) {
    const g::Report r = run(GeneratorKind::BoltedJoint, {{"axial", 10000}, {"transverse", 2000}});
    // Stress area of M12x1.75 (ISO 898-1 gives 84.3 mm2).
    EXPECT_NEAR(r.value("stressArea"), 84.3, 0.1);
    EXPECT_NEAR(r.value("clampRequired"), 2000 / 0.15, 1e-9);
    const double phi = r.value("phi");
    EXPECT_GT(phi, 0.0);
    EXPECT_LT(phi, 0.3);
    EXPECT_NEAR(r.value("phi"), 0.5 * r.value("deltaP") / (r.value("deltaP") + r.value("deltaS")), 1e-12);
    EXPECT_NEAR(r.value("fmMin"), r.value("clampRequired") + (1 - phi) * 10000 + r.value("lossFz"), 1e-6);
    EXPECT_NEAR(r.value("fmMax"), 1.6 * r.value("fmMin"), 1e-6);
    // Permitted preload at 90 % of the yield strength (VDI 2230, muG = 0.12).
    const double P = 1.75, d2 = 12 - 0.649519 * P, d3 = 12 - 1.226869 * P, d0 = (d2 + d3) / 2;
    const double re = r.find("strengthClass")->text == "8.8" ? 640 : r.find("strengthClass")->text == "10.9" ? 940 : 1100;
    const double q = 1.5 * d2 / d0 * (P / (kPi * d2) + 1.155 * 0.12);
    EXPECT_NEAR(r.value("fmPermitted"), r.value("stressArea") * 0.9 * re / std::sqrt(1 + 3 * q * q), 1e-6);
    EXPECT_GE(r.value("fmPermitted"), r.value("fmMax"));
    // A larger load needs a higher class or is refused with a warning.
    const g::Report heavy = run(GeneratorKind::BoltedJoint, {{"axial", 80000}, {"transverse", 20000}});
    EXPECT_TRUE(heavy.hasWarnings());
}
