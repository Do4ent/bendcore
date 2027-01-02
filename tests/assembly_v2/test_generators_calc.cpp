// Calculations of the engineering generators against independent formulas.

#include <bendcore/assembly_v2/generators.hpp>
#include <bendcore/assembly_v2/keys.hpp>
#include <bendcore/assembly_v2/standard_data.hpp>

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

TEST(GeneratorsCalc, SpurPair) {
    const g::Report r = run(GeneratorKind::SpurGear, {{"module", 3}, {"z1", 20}, {"z2", 60}});
    EXPECT_NEAR(r.value("d1"), 60, 1e-9);
    EXPECT_NEAR(r.value("d2"), 180, 1e-9);
    EXPECT_NEAR(r.value("aw"), 120, 1e-9);
    EXPECT_NEAR(r.value("da1"), 66, 1e-9);
    EXPECT_NEAR(r.value("df1"), 52.5, 1e-9);
    // Contact ratio from the tip pressure angles (GOST 16532 form).
    const double alpha = 20 * kPi / 180;
    const double a1 = std::acos(60 * std::cos(alpha) / 66), a2 = std::acos(180 * std::cos(alpha) / 186);
    const double eps = (20 * (std::tan(a1) - std::tan(alpha)) + 60 * (std::tan(a2) - std::tan(alpha))) / (2 * kPi);
    EXPECT_NEAR(r.value("epsAlpha"), eps, 1e-9);
    EXPECT_NEAR(r.value("epsBeta"), 0, 1e-12);
    // Force and contact stress: sigmaH = ZE ZH Zeps sqrt(Ft KH (u + 1) / (b d1 u)).
    const double torque = 9550.0 * 5 / 960, ft = 2000 * torque / 60;
    EXPECT_NEAR(r.value("ft"), ft, 1e-6);
    const double zh = std::sqrt(2 / (std::sin(alpha) * std::cos(alpha))), ze = std::sqrt((4 - eps) / 3);
    const double sigma = 190 * zh * ze * std::sqrt(ft * 1.21 * 4 / (30 * 60 * 3));
    EXPECT_NEAR(r.value("sigmaH"), sigma, 1e-6);
    EXPECT_NEAR(r.value("SH1"), 1000 / sigma, 1e-9);
    EXPECT_NEAR(r.value("sigmaF1"), ft * 1.38 / (30 * 3) * (3.47 + 13.2 / 20), 1e-6);
}

TEST(GeneratorsCalc, HelicalAndShifted) {
    const g::Report r = run(GeneratorKind::SpurGear, {{"module", 2.5}, {"z1", 19}, {"z2", 47}, {"helix", 12}});
    const double cb = std::cos(12 * kPi / 180);
    EXPECT_NEAR(r.value("d1"), 2.5 * 19 / cb, 1e-9);
    EXPECT_NEAR(r.value("aw"), 2.5 * (19 + 47) / (2 * cb), 1e-9);
    EXPECT_NEAR(r.value("epsBeta"), 30 * std::sin(12 * kPi / 180) / (kPi * 2.5), 1e-9);
    const g::Report x = run(GeneratorKind::SpurGear, {{"module", 4}, {"z1", 14}, {"z2", 40}, {"x1", 0.4}, {"x2", 0.2}});
    const double alpha = 20 * kPi / 180, atw = x.value("alphaTw") * kPi / 180;
    const auto inv = [](double a) { return std::tan(a) - a; };
    EXPECT_NEAR(inv(atw), inv(alpha) + 2 * 0.6 * std::tan(alpha) / 54, 1e-12);
    EXPECT_NEAR(x.value("aw") * std::cos(atw), 108 * std::cos(alpha), 1e-9);
    EXPECT_NEAR(x.value("dw1") / x.value("dw2"), 14.0 / 40, 1e-12);
    // Radial clearance c = aw - (da1 + df2) / 2 = 0.25 m.
    EXPECT_NEAR(x.value("aw") - (x.value("da1") + x.value("df2")) / 2, 1.0, 1e-9);
    EXPECT_NE(refusal(GeneratorKind::SpurGear, {{"bore1", 58}}).find("bore"), std::string::npos);
}

TEST(GeneratorsCalc, BevelPair) {
    const g::Report r = run(GeneratorKind::BevelGear, {{"module", 4}, {"z1", 18}, {"z2", 36}});
    EXPECT_NEAR(std::tan(r.value("delta1") * kPi / 180), 0.5, 1e-12);
    EXPECT_NEAR(r.value("delta1") + r.value("delta2"), 90, 1e-9);
    EXPECT_NEAR(r.value("re"), 2 * std::sqrt(18.0 * 18 + 36.0 * 36), 1e-9);
    EXPECT_NEAR(r.value("dae1"), 72 + 2 * 4 * std::cos(std::atan(0.5)), 1e-9);
    // Clearance: the tip angle of one gear follows the root angle of the other.
    EXPECT_NEAR(r.value("deltaA1") - r.value("delta1"), r.value("delta2") - r.value("deltaF2"), 1e-9);
    EXPECT_NE(refusal(GeneratorKind::BevelGear, {{"width", 60}}).find("width"), std::string::npos);
}

// Shaft angle and spiral: the cone triangle (law of sines), the apex distance and the tangent circle of the tooth line.
TEST(GeneratorsCalc, BevelPairWithShaftAngleAndSpiral) {
    // Sigma = 60, equal tooth numbers: both pitch cones have 30 degrees; Re = m z / (2 sin 30) = m z.
    const g::Report equal = run(GeneratorKind::BevelGear, {{"module", 4}, {"z1", 18}, {"z2", 18}, {"shaftAngle", 60}});
    EXPECT_NEAR(equal.value("delta1"), 30, 1e-9);
    EXPECT_NEAR(equal.value("delta2"), 30, 1e-9);
    EXPECT_NEAR(equal.value("re"), 4 * 18, 1e-9);
    EXPECT_NEAR(equal.value("sigma"), 60, 1e-12);
    // Sigma = 90, u = 2 (the regression of the orthogonal pair): delta1 = atan(0.5).
    const g::Report orthogonal = run(GeneratorKind::BevelGear, {{"module", 4}, {"z1", 18}, {"z2", 36}});
    EXPECT_NEAR(orthogonal.value("delta1"), std::atan(0.5) * 180 / kPi, 1e-9);
    EXPECT_NEAR(orthogonal.value("delta2"), 90 - std::atan(0.5) * 180 / kPi, 1e-9);
    // Sigma = 120, u = 4/3: tan(delta1) = sin(sigma) / (u + cos(sigma)); the cone distance is the same from both gears.
    const g::Report obtuse = run(GeneratorKind::BevelGear, {{"module", 3}, {"z1", 18}, {"z2", 24}, {"shaftAngle", 120}, {"width", 12}});
    const double s = 120 * kPi / 180, d1 = std::atan(std::sin(s) / (24.0 / 18 + std::cos(s)));
    EXPECT_NEAR(obtuse.value("delta1"), d1 * 180 / kPi, 1e-9);
    EXPECT_NEAR(obtuse.value("delta1") + obtuse.value("delta2"), 120, 1e-9);
    EXPECT_NEAR(obtuse.value("re"), 3 * 18 / (2 * std::sin(d1)), 1e-9);
    EXPECT_NEAR(obtuse.value("re"), 3 * 24 / (2 * std::sin((s - d1))), 1e-9);
    // Spiral: rho = Rm sin(beta_m), Rm = Re - b / 2.
    const g::Report spiral = run(GeneratorKind::BevelGear, {{"module", 4}, {"z1", 18}, {"z2", 36}, {"helix", 35}});
    const double re = 2 * std::sqrt(18.0 * 18 + 36.0 * 36);
    EXPECT_NEAR(spiral.value("rho"), (re - 12) * std::sin(35 * kPi / 180), 1e-9);
    EXPECT_NEAR(spiral.value("betaM"), 35, 1e-12);
    // A crown wheel (delta2 = 90) and a spiral that leaves the cone are refused.
    EXPECT_NE(refusal(GeneratorKind::BevelGear, {{"z1", 18}, {"z2", 36}, {"shaftAngle", 120}}).find("85 degrees"), std::string::npos);
    EXPECT_NE(refusal(GeneratorKind::BevelGear, {{"shaftAngle", 10}}).find("shaftAngle"), std::string::npos);
    EXPECT_NE(refusal(GeneratorKind::BevelGear, {{"helix", 60}}).find("helix"), std::string::npos);
}

TEST(GeneratorsCalc, WormDrive) {
    const g::Report r = run(GeneratorKind::WormGear, {{"module", 4}, {"q", 10}, {"z1", "2"}, {"z2", 30}});
    EXPECT_NEAR(r.value("aw"), 0.5 * 4 * (10 + 30), 1e-9);
    EXPECT_NEAR(std::tan(r.value("gamma") * kPi / 180), 0.2, 1e-12);
    EXPECT_NEAR(r.value("d1"), 40, 1e-9);
    EXPECT_NEAR(r.value("d2"), 120, 1e-9);
    EXPECT_NEAR(r.value("da2"), 128, 1e-9);
    EXPECT_NEAR(r.value("lead"), 2 * kPi * 4, 1e-9);
    EXPECT_NEAR(r.value("ratio"), 15, 1e-12);
    EXPECT_NE(refusal(GeneratorKind::WormGear, {{"q", 6}, {"z1", "4"}}).find("lead angle"), std::string::npos);
}

// P0 from a table of the user (the built-in table is empty): the node values, linear interpolation
// between them, the estimate outside; z = ceil(P Cp / (P0 Ca CL Cz)). The numbers are test data,
// not values of GOST 1284.3.
TEST(GeneratorsCalc, BeltPowerFromALoadedTable) {
    namespace data = bendcore::assembly_v2::data;
    ASSERT_NE(data::table("belt-power-gost1284"), nullptr);
    EXPECT_TRUE(data::table("belt-power-gost1284")->rows.empty()) << "the values are entered by a person";
    const json defaults = json::object();
    const g::Report estimate = run(GeneratorKind::VBelt, defaults);
    EXPECT_EQ(estimate.find("p0Source")->text, "estimate");

    auto row = [](double d1, double n, double p0) {
        return json{{"designation", "A-" + std::to_string(static_cast<int>(d1)) + "-" + std::to_string(static_cast<int>(n))},
                    {"series", "A"}, {"values", {{"d1", d1}, {"n", n}, {"p0", p0}}},
                    {"verification", {{"verified", false}, {"verifiedBy", nullptr}, {"verifiedAt", nullptr}, {"clause", nullptr}}}};
    };
    const json table = {{"format", "bendcore-standard-table"}, {"formatVersion", 1}, {"tableId", "belt-power-gost1284"},
                        {"family", "belt-power"}, {"kind", "beltPower"},
                        {"standards", json::array({{{"designation", "test"}, {"edition", nullptr}}})},
                        {"units", {{"length", "mm"}}}, {"tableVersion", 1}, {"source", "test"},
                        {"verification", {{"verified", false}, {"verifiedBy", nullptr}, {"verifiedAt", nullptr}, {"clause", nullptr}}},
                        {"rows", json::array({row(100, 1000, 1.0), row(100, 2000, 1.8), row(140, 1000, 1.6), row(140, 2000, 2.8)})}};
    const data::LoadReport loaded = data::loadTable(data::DataLevel::User, table.dump());
    ASSERT_TRUE(loaded.ok) << (loaded.errors.empty() ? "" : loaded.errors.front());

    auto p0 = [](double d1, double d2, double speed) {
        return run(GeneratorKind::VBelt, {{"d1", d1}, {"d2", d2}, {"speed", speed}, {"power", 4}});
    };
    EXPECT_DOUBLE_EQ(p0(100, 200, 1000).value("powerPerBelt"), 1.0);                                  // a node
    EXPECT_NEAR(p0(100, 200, 1500).value("powerPerBelt"), 1.4, 1e-12);                               // between speeds
    EXPECT_NEAR(p0(125, 250, 1500).value("powerPerBelt"), 1.4 + (2.2 - 1.4) * 25.0 / 40.0, 1e-12);   // between diameters
    // The small pulley decides: driven by the large one the small pulley turns faster.
    EXPECT_NEAR(p0(200, 100, 750).value("powerPerBelt"), 1.4, 1e-12);
    const g::Report r = p0(125, 250, 1500);
    EXPECT_EQ(r.find("p0Source")->text, "user");
    const double each = r.value("powerPerBelt") * r.value("cAlpha") * r.value("cLength");
    int z = 1;
    while (z * each * (z == 1 ? 1.0 : z <= 3 ? 0.95 : z <= 6 ? 0.9 : 0.85) < 4 * 1.2) ++z;
    EXPECT_EQ(static_cast<int>(r.value("belts")), z);
    EXPECT_EQ(p0(125, 250, 2500).find("p0Source")->text, "estimate") << "outside the table";
    EXPECT_EQ(p0(180, 250, 1500).find("p0Source")->text, "estimate") << "outside the table";
    const g::Report manual = run(GeneratorKind::VBelt, {{"powerPerBelt", 2.0}});
    EXPECT_EQ(manual.find("p0Source")->text, "input");
    EXPECT_DOUBLE_EQ(manual.value("powerPerBelt"), 2.0);
    data::clearLevel(data::DataLevel::User);
    EXPECT_EQ(run(GeneratorKind::VBelt, defaults).find("p0Source")->text, "estimate");
}

// Keyways of wheel hubs: GOST 23360 sizes and the area of the slot outside the bore.
TEST(GeneratorsCalc, HubKeywayDimensions) {
    const g::Report r = run(GeneratorKind::VBelt, {{"d1", 125}, {"d2", 250}, {"bore1", 28}, {"bore2", 35}, {"keyway1", "key"},
                                                   {"keyway2", "key"}, {"hubDiameter1", 60}, {"hubLength1", 30}});
    EXPECT_EQ(r.value("keyWidth1"), 8);
    EXPECT_EQ(r.value("keyDepth1"), 3.3);
    EXPECT_EQ(r.value("keyWidth2"), 10);
    EXPECT_EQ(r.value("keyDepth2"), 3.3);
    // Rectangle from the axis to r + t2 less the part of the disc: integrated numerically.
    double area = 0;
    const int n = 20000;
    for (int i = 0; i < n; ++i) {
        const double y = -4 + 8.0 * (i + 0.5) / n;
        area += (14 + 3.3 - std::sqrt(14 * 14 - y * y)) * 8.0 / n;
    }
    EXPECT_NEAR(r.value("keyArea1"), area, 1e-6);
    EXPECT_NE(refusal(GeneratorKind::VBelt, {{"hubDiameter1", 60}}).find("hub"), std::string::npos);
    EXPECT_NE(refusal(GeneratorKind::VBelt, {{"hubDiameter1", 30}, {"hubLength1", 20}}).find("hub"), std::string::npos);
}
