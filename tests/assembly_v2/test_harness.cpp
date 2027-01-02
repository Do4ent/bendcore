// Harnesses (docs/assembly/HARNESS.md). Expected values are computed here from the analytic formulas
// (straights + R * alpha, k sqrt(sum d^2)), not taken from the module.

#include <bendcore/assembly_v2/harness.hpp>
#if __has_include(<bendcore/dxf_reader.hpp>)
#include <bendcore/dxf_reader.hpp>
#endif

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <numbers>

namespace {

using namespace bendcore::assembly_v2;
namespace h = bendcore::assembly_v2::harness;
using json = nlohmann::json;

constexpr double kPi = std::numbers::pi;

json wire(const std::string& name, const std::string& from, const std::string& to, double section = 1.0) {
    return {{"name", name}, {"section", section}, {"color", "red"}, {"from", from}, {"to", to}};
}

void connector(AssemblyDocument& doc, const std::string& type, const Vec3& position, const Vec3& direction) {
    const auto id = h::insertConnector(doc, json{{"type", type}, {"position", {position.x(), position.y(), position.z()}},
                                                {"direction", {direction.x(), direction.y(), direction.z()}}}
                                                .dump());
    ASSERT_TRUE(id) << (id ? "" : id.error().message);
}

// X1 at the origin heading +X, X2 at (500, 300, 0) heading -Y: the route has one right-angle corner.
AssemblyDocument corner() {
    AssemblyDocument doc("T");
    connector(doc, "rect-1x4", {0, 0, 0}, {1, 0, 0});
    connector(doc, "rect-1x4", {500, 300, 0}, {0, -1, 0});
    return doc;
}

json cornerHarness(double radius) {
    return {{"wires", {wire("1", "X1:1", "X2:1"), wire("2", "X1:2", "X2:2"), wire("3", "X1:3", "X2:4")}},
            {"branches", {{{"from", "X1"}, {"to", "X2"}, {"via", {{500, 0, 0}}}}}},
            {"bendRadius", radius}};
}

h::HarnessPlan report(const AssemblyDocument& doc, HarnessId id) {
    const auto plan = h::harnessReport(doc, id);
    EXPECT_TRUE(plan) << (plan ? "" : plan.error().message);
    return plan ? plan.value() : h::HarnessPlan{};
}

TEST(Harness, LengthDiameterAndConnectionTable) {
    AssemblyDocument doc = corner();
    const auto id = h::createHarness(doc, cornerHarness(50).dump());
    ASSERT_TRUE(id) << (id ? "" : id.error().message);
    const h::HarnessPlan plan = report(doc, id.value());
    const double length = (500 - 50) + 50 * kPi / 2 + (300 - 50);
    ASSERT_EQ(plan.wires.size(), 3u);
    for (const h::WirePlan& w : plan.wires) {
        EXPECT_NEAR(w.length, length, 1e-9);
        EXPECT_NEAR(w.cut, length * 1.05 + 60, 1e-9);
    }
    // Three wires of 1 mm2 (outer 2.7 mm): k d sqrt(3).
    EXPECT_NEAR(plan.branches.at(0).diameter, 1.2 * 2.7 * std::sqrt(3.0), 1e-9);
    EXPECT_TRUE(plan.notes.empty());
    const std::string csv = h::connectionCsv(plan, true);
    EXPECT_NE(csv.find("1;;1;красный;X1:1;X2:1;778.5;877.5"), std::string::npos) << csv;
    EXPECT_NE(h::connectionCsv(plan, false).find("3;;1;red;X1:3;X2:4"), std::string::npos);
}

TEST(Harness, SingleWireAndCable) {
    EXPECT_DOUBLE_EQ(h::bundleDiameter({2.7}, 1.2), 2.7);
    AssemblyDocument doc = corner();
    json j = cornerHarness(0);
    j["cables"] = {{{"name", "W1"}, {"jacket", 1.0}}};
    j["wires"][0]["cable"] = "W1";
    j["wires"][1]["cable"] = "W1";
    const auto id = h::createHarness(doc, j.dump());
    ASSERT_TRUE(id) << id.error().message;
    const h::HarnessPlan plan = report(doc, id.value());
    const double cable = 1.2 * std::sqrt(2 * 2.7 * 2.7) + 2.0;
    const double D = 1.2 * std::sqrt(cable * cable + 2.7 * 2.7);
    EXPECT_NEAR(plan.branches.at(0).diameter, D, 1e-9);
    EXPECT_NEAR(plan.branches.at(0).radius, 6 * D, 1e-9);
    EXPECT_NEAR(plan.wires.at(0).length, 800 - 12 * D + 6 * D * kPi / 2, 1e-9);
}

TEST(Harness, BendRadiusWarnings) {
    AssemblyDocument doc = corner();
    const auto id = h::createHarness(doc, cornerHarness(10).dump());
    ASSERT_TRUE(id);
    EXPECT_EQ(report(doc, id.value()).notes.size(), 1u);
    // A radius that does not fit the 300 mm straight shrinks to it; below the minimum - a warning.
    json j = cornerHarness(400);
    j["minBendFactor"] = 60;
    ASSERT_TRUE(h::updateHarness(doc, id.value(), j.dump()));
    const h::HarnessPlan plan = report(doc, id.value());
    EXPECT_NEAR(plan.branches.at(0).trace.corners.at(1).radius, 300, 1e-9);
    EXPECT_EQ(plan.notes.size(), 1u);
}

// X1 - J - X2 and J - X3: the trunk and a side branch.
AssemblyDocument tee(json& spec) {
    AssemblyDocument doc("T");
    connector(doc, "rect-2x3", {0, 0, 0}, {1, 0, 0});
    connector(doc, "rect-1x4", {600, 0, 0}, {-1, 0, 0});
    connector(doc, "round-4", {300, 250, 0}, {0, -1, 0});
    spec = {{"wires", {wire("1", "X1:1", "X2:1"), wire("2", "X1:2", "X3:1", 0.5), wire("3", "X2:2", "X3:2", 2.5)}},
            {"nodes", {{{"name", "J"}, {"point", {300, 0, 0}}}}},
            {"branches", {{{"from", "X1"}, {"to", "J"}}, {{"from", "J"}, {"to", "X2"}}, {{"from", "J"}, {"to", "X3"}}}}};
    return doc;
}

TEST(Harness, TreeAndFlatDevelopment) {
    json spec;
    AssemblyDocument doc = tee(spec);
    const auto id = h::createHarness(doc, spec.dump());
    ASSERT_TRUE(id) << id.error().message;
    const h::HarnessPlan plan = report(doc, id.value());
    EXPECT_NEAR(plan.wires.at(0).length, 600, 1e-9);
    EXPECT_NEAR(plan.wires.at(1).length, 550, 1e-9);
    EXPECT_NEAR(plan.wires.at(2).length, 550, 1e-9);
    EXPECT_NEAR(plan.branches.at(2).diameter, 1.2 * std::sqrt(2.1 * 2.1 + 3.7 * 3.7), 1e-9);

    const h::FlatLayout flat = h::flatten(plan);
    ASSERT_EQ(flat.branches.size(), 3u);
    for (const h::FlatBranch& b : flat.branches) {
        const double d = std::hypot(flat.nodes[b.a].x - flat.nodes[b.b].x, flat.nodes[b.a].y - flat.nodes[b.b].y);
        EXPECT_NEAR(d, plan.branches[b.branch].trace.length, 1e-9);
        EXPECT_NEAR(b.length, d, 1e-9);
    }
    const auto drawing = h::flatDrawing(plan, "Жгут 1");
    ASSERT_TRUE(drawing) << drawing.error().message;
    EXPECT_NE(drawing.value().svg.find("<svg"), std::string::npos);
    EXPECT_EQ(drawing.value().format, "А1");  // 600 x 250 mm at 1:1
    EXPECT_DOUBLE_EQ(drawing.value().scale, 1.0);
#if __has_include(<bendcore/dxf_reader.hpp>)
    EXPECT_TRUE(bendcore::dxf::parseDxf(drawing.value().dxf));
#endif
}

TEST(Harness, RefusesWrongWiringAndKeepsTheDocument) {
    json spec;
    AssemblyDocument doc = tee(spec);
    const std::string before = doc.toJson().value();
    auto error = [&](json j) {
        const auto r = h::createHarness(doc, j.dump());
        EXPECT_FALSE(r);
        return r ? std::string() : r.error().message;
    };
    json j = spec;
    j["wires"][1]["from"] = "X1:1";
    EXPECT_NE(error(j).find("used twice"), std::string::npos);
    j = spec;
    j["wires"][0]["to"] = "X2:9";
    EXPECT_NE(error(j).find("no contact"), std::string::npos);
    j = spec;
    j["branches"].push_back({{"from", "X2"}, {"to", "X3"}});
    EXPECT_NE(error(j).find("loop"), std::string::npos);
    j = spec;
    j["branches"].erase(2);
    j["wires"] = {wire("1", "X1:1", "X2:1")};
    EXPECT_NE(error(j).find("three branches"), std::string::npos);
    j = spec;
    j["wires"][0]["section"] = 3.0;
    EXPECT_NE(error(j).find("wire table"), std::string::npos);
    EXPECT_EQ(doc.toJson().value(), before);
}

TEST(Harness, DocumentFormatAndRebuild) {
    AssemblyDocument doc = corner();
    ASSERT_EQ(h::connectorsOf(doc).size(), 2u);
    EXPECT_EQ(h::connectorsOf(doc)[0].contacts.size(), 4u);
    EXPECT_NEAR(h::connectorsOf(doc)[0].contacts[0].position.x(), -20, 1e-9);  // mating face 20 mm behind the entry
    json j = cornerHarness(50);
    j["branches"][0]["via"] = {{250, 0, 0}, {500, 0, 0}};
    const auto id = h::createHarness(doc, j.dump());
    ASSERT_TRUE(id) << id.error().message;
    const auto text = doc.toJson();
    ASSERT_TRUE(text);
    EXPECT_GE(json::parse(text.value()).at("version").get<int>(), 29);
    auto loaded = AssemblyDocument::fromJson(text.value(), {});
    ASSERT_TRUE(loaded) << loaded.error().message;
    AssemblyDocument& again = loaded.value().document;
    EXPECT_EQ(again.connectors().size(), 2u);
    ASSERT_EQ(again.harnesses().size(), 1u);
    EXPECT_NEAR(report(again, id.value()).wires.at(0).length, 450 + 250 + 25 * kPi, 1e-9);
    // One bundle and two clamps.
    const Occurrence* o = doc.findOccurrence(doc.harnesses()[0].occurrence);
    ASSERT_TRUE(o);
    EXPECT_EQ(doc.definition(o->definition).occurrences.size(), 3u);
    // Moving a connector and rebuilding changes the lengths.
    const OccurrenceId x1 = doc.connectors()[0].occurrence;
    ASSERT_TRUE(doc.setFixed(x1, false));
    ASSERT_TRUE(doc.setPlacement(x1, {Vec3(-100, 0, 0), doc.findOccurrence(x1)->placement.rotation}));
    ASSERT_TRUE(h::updateHarness(doc, id.value()));
    const std::size_t definitions = doc.definitions().size();
    ASSERT_TRUE(h::updateHarness(doc, id.value()));
    EXPECT_EQ(doc.definitions().size(), definitions);  // rebuilding does not pile up definitions
    EXPECT_NEAR(report(doc, id.value()).wires.at(0).length, 550 + 250 + 25 * kPi, 1e-9);
    json old = json::parse(text.value());
    old["version"] = 28;
    EXPECT_FALSE(AssemblyDocument::fromJson(old.dump(), {}));
    json newer = json::parse(text.value());
    newer["version"] = AssemblyDocument::kFormatVersion + 1;
    EXPECT_FALSE(AssemblyDocument::fromJson(newer.dump(), {}));
}

}  // namespace
