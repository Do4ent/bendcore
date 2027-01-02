// Visualization of an assembly (docs/assembly/ANALYSIS.md, section 10): order and colours by mass
// (analytic masses of boxes: rho * a * b * c), material, quantity and a property. The references are
// formulas and counts given in the test.

#include "assembly_document_helpers.hpp"

#include <bendcore/assembly_v2/history.hpp>
#include <bendcore/assembly_v2/visualization.hpp>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;
using bendcore::kernel::ErrorCode;

namespace {

PartProperties props(const std::string& material, double density, const std::string& designation = {}) {
    PartProperties p;
    p.material = material;
    p.density = density;
    p.designation = designation;
    return p;
}

const VisualizedComponent* byName(const VisualizationReport& r, const std::string& name) {
    for (const VisualizedComponent& c : r.components)
        if (c.pathName == name) return &c;
    return nullptr;
}

VisualizationSettings mode(VisualizationMode m, bool descending = true, const std::string& property = "designation") {
    VisualizationSettings s;
    s.mode = m;
    s.descending = descending;
    s.property = property;
    return s;
}

}  // namespace

TEST(AssemblyVisualization, MassOrderAndColoursFollowTheAnalyticMasses) {
    AssemblyDocument doc;
    constexpr double rho = 7850.0;
    struct Brick {
        const char* name;
        double a, b, c;
    };
    const Brick bricks[] = {{"A", 10, 10, 10}, {"B", 10, 20, 30}, {"C", 5, 5, 5}, {"D", 20, 20, 20}};
    double mass[4];
    for (int i = 0; i < 4; ++i) {
        const Brick& k = bricks[i];
        const DefinitionId d = doc.addPart(k.name, {box(0, 0, 0, k.a, k.b, k.c), nullptr}, props("S235", rho)).value();
        ASSERT_TRUE(doc.addOccurrence(d, Transform::fromTranslation(Vec3(100.0 * i, 0, 0)), k.name).ok());
        mass[i] = rho * k.a * k.b * k.c * 1e-9;
    }
    auto r = visualizeAssembly(doc, mode(VisualizationMode::Mass));
    ASSERT_TRUE(r.ok());
    const VisualizationReport& rep = r.value();
    ASSERT_EQ(rep.order.size(), 4u);
    // Descending: D (8000), B (6000), A (1000), C (125).
    const char* expected[] = {"D", "B", "A", "C"};
    for (int i = 0; i < 4; ++i) EXPECT_EQ(rep.components[rep.order[i]].pathName, expected[i]);
    EXPECT_TRUE(rep.legend.numeric);
    EXPECT_EQ(rep.legend.unit, "kg");
    EXPECT_NEAR(rep.legend.minimum, mass[2], 1e-12);
    EXPECT_NEAR(rep.legend.maximum, mass[3], 1e-12);
    for (int i = 0; i < 4; ++i) {
        const VisualizedComponent* c = byName(rep, bricks[i].name);
        ASSERT_TRUE(c && c->value);
        EXPECT_NEAR(*c->value, mass[i], mass[i] * 1e-9);
        const double t = (mass[i] - mass[2]) / (mass[3] - mass[2]);
        const Rgb want = scaleColor(t);
        for (int k = 0; k < 3; ++k) EXPECT_NEAR(c->color[k], want[k], 1e-9);
    }
    // The ends of the scale: the lightest has the first stop colour, the heaviest the last.
    EXPECT_EQ(byName(rep, "C")->color, scaleColor(0.0));
    EXPECT_EQ(byName(rep, "D")->color, scaleColor(1.0));
    // Ascending reverses the list.
    auto up = visualizeAssembly(doc, mode(VisualizationMode::Mass, false));
    ASSERT_TRUE(up.ok());
    EXPECT_EQ(up.value().components[up.value().order.front()].pathName, "C");
    EXPECT_EQ(up.value().components[up.value().order.back()].pathName, "D");
    EXPECT_EQ(up.value().components[up.value().order[1]].rank, 1u);
}

TEST(AssemblyVisualization, PartWithoutMassHasNoValueAndComesLast) {
    AssemblyDocument doc;
    const DefinitionId a = doc.addPart("A", {box(0, 0, 0, 10, 10, 10), nullptr}, props("S235", 7850.0)).value();
    const DefinitionId n = doc.addPart("N", {box(0, 0, 0, 30, 30, 30), nullptr}).value();
    ASSERT_TRUE(doc.addOccurrence(n, Transform::identity(), "N").ok());
    ASSERT_TRUE(doc.addOccurrence(a, Transform::fromTranslation(Vec3(50, 0, 0)), "A").ok());
    auto r = visualizeAssembly(doc, mode(VisualizationMode::Mass));
    ASSERT_TRUE(r.ok());
    EXPECT_FALSE(byName(r.value(), "N")->value.has_value());
    EXPECT_EQ(byName(r.value(), "N")->color, r.value().legend.missingColor);
    EXPECT_EQ(r.value().components[r.value().order.back()].pathName, "N");
    // A single known value: the middle of the scale, minimum equals maximum.
    EXPECT_EQ(r.value().legend.minimum, r.value().legend.maximum);
    EXPECT_EQ(byName(r.value(), "A")->color, scaleColor(0.5));
}

TEST(AssemblyVisualization, MaterialAndPropertyCategories) {
    AssemblyDocument doc;
    const DefinitionId a = doc.addPart("A", {box(0, 0, 0, 10, 10, 10), nullptr}, props("Steel", 7850.0, "X-1")).value();
    const DefinitionId b = doc.addPart("B", {box(0, 0, 0, 10, 10, 20), nullptr}, props("Aluminium", 2700.0, "X-2")).value();
    const DefinitionId c = doc.addPart("C", {box(0, 0, 0, 10, 10, 30), nullptr}, props("Steel", 7850.0, "X-1")).value();
    const DefinitionId d = doc.addPart("D", {box(0, 0, 0, 10, 10, 40), nullptr}, props("", 1000.0)).value();
    const std::vector<std::pair<DefinitionId, std::string>> list = {{a, "a"}, {b, "b"}, {c, "c"}, {d, "d"}};
    for (const auto& [def, nm] : list) ASSERT_TRUE(doc.addOccurrence(def, Transform::identity(), nm).ok());
    auto r = visualizeAssembly(doc, mode(VisualizationMode::Material, false));
    ASSERT_TRUE(r.ok());
    const VisualizationLegend& lg = r.value().legend;
    EXPECT_FALSE(lg.numeric);
    ASSERT_EQ(lg.categories.size(), 3u);  // Aluminium, Steel, no value (last)
    EXPECT_EQ(lg.categories[0].label, "Aluminium");
    EXPECT_EQ(lg.categories[0].count, 1u);
    EXPECT_EQ(lg.categories[1].label, "Steel");
    EXPECT_EQ(lg.categories[1].count, 2u);
    EXPECT_EQ(lg.categories[2].label, "");
    EXPECT_EQ(byName(r.value(), "a")->color, byName(r.value(), "c")->color);
    EXPECT_NE(byName(r.value(), "a")->color, byName(r.value(), "b")->color);
    EXPECT_EQ(byName(r.value(), "d")->color, lg.missingColor);
    // Order: ascending by label, no value last.
    EXPECT_EQ(r.value().components[r.value().order.front()].pathName, "b");
    EXPECT_EQ(r.value().components[r.value().order.back()].pathName, "d");

    auto des = visualizeAssembly(doc, mode(VisualizationMode::Property, true, "designation"));
    ASSERT_TRUE(des.ok());
    EXPECT_EQ(des.value().legend.categories.size(), 3u);  // X-1, X-2, no value
    auto dens = visualizeAssembly(doc, mode(VisualizationMode::Property, true, "density"));
    ASSERT_TRUE(dens.ok());
    EXPECT_TRUE(dens.value().legend.numeric);
    EXPECT_EQ(dens.value().legend.unit, "kg/m^3");
    EXPECT_EQ(dens.value().legend.minimum, 1000.0);
    EXPECT_EQ(dens.value().legend.maximum, 7850.0);
    EXPECT_EQ(dens.value().components[dens.value().order.front()].pathName, "a");
    auto vol = visualizeAssembly(doc, mode(VisualizationMode::Property, true, "volume"));
    ASSERT_TRUE(vol.ok());
    EXPECT_NEAR(vol.value().legend.maximum, 4000.0, 1e-9);  // D: 10 x 10 x 40
    EXPECT_EQ(visualizeAssembly(doc, mode(VisualizationMode::Property, true, "nonsense")).error().code, ErrorCode::InvalidInput);
    EXPECT_EQ(visualizeAssembly(doc, mode(VisualizationMode::None)).error().code, ErrorCode::InvalidInput);
}

TEST(AssemblyVisualization, QuantityCountsOccurrencesOfTheDefinitionInNestedAssemblies) {
    AssemblyDocument doc;
    const DefinitionId bolt = doc.addPart("Bolt", {cylinder(0, 0, 0, 3, 20), nullptr}).value();
    const DefinitionId plate = doc.addPart("Plate", {box(0, 0, 0, 50, 50, 5), nullptr}).value();
    const DefinitionId unit = doc.addSubassembly("Unit").value();
    ASSERT_TRUE(doc.addOccurrence(bolt, Transform::fromTranslation(Vec3(0, 0, 0)), "b1", unit).ok());
    ASSERT_TRUE(doc.addOccurrence(bolt, Transform::fromTranslation(Vec3(10, 0, 0)), "b2", unit).ok());
    ASSERT_TRUE(doc.addOccurrence(unit, Transform::fromTranslation(Vec3(0, 0, 0)), "U1").ok());
    ASSERT_TRUE(doc.addOccurrence(unit, Transform::fromTranslation(Vec3(100, 0, 0)), "U2").ok());
    ASSERT_TRUE(doc.addOccurrence(plate, Transform::fromTranslation(Vec3(0, 100, 0)), "Plate").ok());
    auto r = visualizeAssembly(doc, mode(VisualizationMode::Count));
    ASSERT_TRUE(r.ok());
    EXPECT_EQ(r.value().components.size(), 5u);
    EXPECT_EQ(*byName(r.value(), "U1/b1")->value, 4.0);  // two units x two bolts
    EXPECT_EQ(*byName(r.value(), "Plate")->value, 1.0);
    EXPECT_EQ(r.value().legend.unit, "pcs");
    EXPECT_EQ(r.value().legend.maximum, 4.0);
    EXPECT_EQ(r.value().legend.minimum, 1.0);
    EXPECT_EQ(r.value().components[r.value().order.back()].pathName, "Plate");
    // A suppressed occurrence does not count.
    const OccurrenceId u2 = doc.definition(doc.root()).occurrences[1].id;
    ASSERT_TRUE(doc.setOccurrenceSuppressed(u2, true).ok());
    auto s = visualizeAssembly(doc, mode(VisualizationMode::Count));
    EXPECT_EQ(*byName(s.value(), "U1/b1")->value, 2.0);
    EXPECT_EQ(s.value().components.size(), 3u);
}

TEST(AssemblyVisualization, SettingsAreStoredAndUndone) {
    AssemblyDocument doc;
    EXPECT_EQ(doc.visualization(), VisualizationSettings{});
    VisualizationSettings bad;
    bad.mode = VisualizationMode::Property;
    bad.property.clear();
    EXPECT_EQ(doc.setVisualization(bad).error().code, ErrorCode::InvalidInput);
    AssemblyHistory history(std::move(doc));
    VisualizationSettings s = mode(VisualizationMode::Count, false);
    ASSERT_TRUE(history.apply("Visualization", [&](AssemblyDocument& d) { return d.setVisualization(s); }).ok());
    EXPECT_EQ(history.document().visualization(), s);
    ASSERT_TRUE(history.undo().ok());
    EXPECT_EQ(history.document().visualization(), VisualizationSettings{});
    ASSERT_TRUE(history.redo().ok());
    EXPECT_EQ(history.document().visualization(), s);
}
