// Pipelines (docs/assembly/PIPING.md). Expected values are computed here from the analytic formulas,
// not taken from the module.

#include <bendcore/assembly_v2/project.hpp>
#include <bendcore/assembly_v2/bom.hpp>
#include <bendcore/assembly_v2/piping.hpp>
#include <bendcore/modeling/part_document.hpp>
#include <bendcore/modeling/part_features.hpp>
#include <bendcore/tubegeom.hpp>
#if __has_include(<bendcore/drawing_v2/specification.hpp>)
#include <bendcore/drawing_v2/specification.hpp>
#endif

#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepAdaptor_Surface.hxx>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace {

using namespace bendcore::assembly_v2;
namespace p = bendcore::assembly_v2::piping;
namespace m = bendcore::modeling;
using json = nlohmann::json;

constexpr double kPi = std::numbers::pi;

double mass(double D, double s, double L) { return 7850.0 * kPi * (D * D - (D - 2 * s) * (D - 2 * s)) / 4 * L * 1e-9; }

json route(const std::vector<std::array<double, 3>>& points, const std::string& mode = "fittings") {
    return {{"mode", mode},
            {"pipe", {{"standard", "gost10704"}, {"size", "57x3.5"}}},
            {"source", {{"type", "points"}, {"points", points}}}};
}

const p::RouteItem* item(const p::RoutePlan& plan, const std::string& role) {
    for (const p::RouteItem& i : plan.items)
        if (i.role == role) return &i;
    return nullptr;
}

p::RoutePlan plan(const json& j) {
    const auto spec = p::parseRoute(j.dump());
    EXPECT_TRUE(spec) << (spec ? "" : spec.error().message);
    const auto out = p::planRoute(spec.value(), spec.value().points);
    EXPECT_TRUE(out) << (out ? "" : out.error().message);
    return out ? out.value() : p::RoutePlan{};
}

std::string planError(const json& j) {
    const auto spec = p::parseRoute(j.dump());
    if (!spec) return spec.error().message;
    const auto out = p::planRoute(spec.value(), spec.value().points);
    return out ? "" : out.error().message;
}

double bomMass(const AssemblyDocument& doc) {
    const auto bom = flatBom(doc);
    EXPECT_TRUE(bom) << (bom ? "" : bom.error().message);
    return bom && bom.value().totalMass ? *bom.value().totalMass : -1.0;
}

TEST(PipingTables, SizesAndMass) {
    for (const p::PipeStandard s : p::allPipeStandards())
        for (const p::PipeSize& size : p::pipeSizes(s)) {
            EXPECT_GT(size.s, 0.0);
            EXPECT_GT(size.D, 2 * size.s);
        }
    const auto size = p::findPipeSize(p::PipeStandard::Gost10704, "57x3.5");
    ASSERT_TRUE(size);
    EXPECT_NEAR(p::pipeMass(size->D, size->s, 1000.0), mass(57, 3.5, 1000), 1e-12);
    EXPECT_NEAR(p::pipeMass(57, 3.5, 1000.0), 4.618, 5e-3);  // handbook value of the metre
    for (const p::FlangeRow& f : p::flangeTable()) {
        EXPECT_LT(f.D1 + f.d, f.D + 1e-9);
        EXPECT_TRUE(p::flangeFor(f.dn, f.pn));
    }
}

TEST(PipingRoute, FittingsLengthsAreStraightsPlusArcs) {
    const json j = route({{0, 0, 0}, {1000, 0, 0}, {1000, 500, 0}, {1000, 500, 800}});
    const p::RoutePlan out = plan(j);
    // GOST 17375 elbow of 57: R = 75, the tangent of a 90 degree corner is R.
    ASSERT_EQ(out.items.size(), 5u);
    EXPECT_NEAR(item(out, "Труба 1")->length, 1000 - 75, 1e-9);
    EXPECT_NEAR(item(out, "Труба 2")->length, 500 - 150, 1e-9);
    EXPECT_NEAR(item(out, "Труба 3")->length, 800 - 75, 1e-9);
    EXPECT_NEAR(item(out, "Отвод 1")->length, 75 * kPi / 2, 1e-9);
    EXPECT_NEAR(out.axisLength, 925 + 350 + 725 + 2 * 75 * kPi / 2, 1e-9);
}

TEST(PipingRoute, BentTubeLraMatchesTubeModule) {
    json j = route({{0, 0, 0}, {1000, 0, 0}, {1000, 500, 0}, {1000, 500, 800}}, "bent");
    j["bendRadius"] = 150;
    const p::RoutePlan out = plan(j);
    ASSERT_TRUE(out.lra);
    const auto& rows = out.lra->rows;
    ASSERT_EQ(rows.size(), 3u);
    EXPECT_NEAR(rows[0].L, 850, 1e-9);
    EXPECT_NEAR(rows[1].L, 200, 1e-9);
    EXPECT_NEAR(rows[2].L, 650, 1e-9);
    EXPECT_NEAR(rows[0].angle, 90, 1e-9);
    EXPECT_NEAR(rows[1].angle, 90, 1e-9);
    EXPECT_NEAR(std::abs(rows[1].rotation), 90, 1e-9);
    const double expected = 850 + 200 + 650 + 2 * 150 * kPi / 2;
    EXPECT_NEAR(out.lra->length, expected, 1e-9);
    EXPECT_NEAR(out.axisLength, expected, 1e-9);
    // The tube module traces the table back: the distance between the ends is that of the route.
    const auto traced = bendcore::trace(bendcore::output::path_from_lra(rows), 256);
    const auto a = traced.front(), b = traced.back();
    EXPECT_NEAR(std::hypot(b[0] - a[0], b[1] - a[1], b[2] - a[2]),
                std::sqrt(1000.0 * 1000 + 500.0 * 500 + 800.0 * 800), 1e-6);
    EXPECT_NE(p::lraCsv(*out.lra, true).find("850"), std::string::npos);
}

TEST(PipingRoute, EndsTeesAndReducers) {
    json j = route({{0, 0, 0}, {2000, 0, 0}});
    j["start"] = "flange";
    j["end"] = "cap";
    j["branches"] = {{{"segment", 0}, {"at", 600}, {"direction", {0, 0, 1}}, {"length", 400}, {"size", "38x2"}, {"end", "flange"}}};
    j["reducers"] = {{{"segment", 0}, {"at", 1200}, {"size", "38x2"}}};
    const p::RoutePlan out = plan(j);
    // Tee of 57: C = M = 64; reducer of 57: H = 75; cap of 38: H = 30.
    ASSERT_TRUE(item(out, "Тройник 1"));
    EXPECT_NEAR(item(out, "Труба 1")->length, 600 - 64, 1e-9);
    EXPECT_NEAR(item(out, "Труба 2")->length, 400 - 64, 1e-9);        // branch: flat flange overlaps the pipe
    EXPECT_NEAR(item(out, "Труба 3")->length, 1200 - 664, 1e-9);
    EXPECT_NEAR(item(out, "Труба 4")->length, 2000 - 1275 - 30, 1e-9);
    EXPECT_EQ(item(out, "Переход 1")->name, "Переход К-57×3,5-38×2 ГОСТ 17378-2001");
    EXPECT_EQ(item(out, "Заглушка 1")->name, "Заглушка 38×2 ГОСТ 17379-2001");
    EXPECT_EQ(item(out, "Фланец 1")->name, "Фланец 50-16-01-1 ГОСТ 33259-2015");
    EXPECT_NEAR(out.axisLength, 2400, 1e-9);
}

TEST(PipingRoute, Errors) {
    EXPECT_EQ(planError(route({{0, 0, 0}, {100, 0, 0}, {100, 100, 0}})), "");  // two 75 mm tangents fit into 100 mm
    EXPECT_NE(planError(route({{0, 0, 0}, {500, 0, 0}, {100, 300, 0}})).find("more than one elbow"), std::string::npos);
    EXPECT_NE(planError(route({{0, 0, 0}, {500, 0, 0}, {100, 0, 0}})).find("turns back"), std::string::npos);
    EXPECT_NE(planError(route({{0, 0, 0}, {50, 0, 0}, {50, 500, 0}})).find("do not fit"), std::string::npos);
    json bent = route({{0, 0, 0}, {100, 0, 0}, {100, 500, 0}}, "bent");
    bent["bendRadius"] = 150;
    EXPECT_NE(planError(bent).find("does not fit"), std::string::npos);
    json branch = route({{0, 0, 0}, {1000, 0, 0}});
    branch["branches"] = {{{"segment", 0}, {"at", 500}, {"direction", {1, 0, 1}}, {"length", 300}}};
    EXPECT_NE(planError(branch).find("perpendicular"), std::string::npos);
    json unknown = route({{0, 0, 0}, {1000, 0, 0}});
    unknown["colour"] = 1;
    EXPECT_NE(planError(unknown).find("unknown key"), std::string::npos);
    json size = route({{0, 0, 0}, {1000, 0, 0}});
    size["pipe"]["size"] = "58x3";
    EXPECT_NE(planError(size).find("no size"), std::string::npos);
}

// Stage D3: the subassembly of a pipeline lives inside the assembly file, so pack and go keeps it,
// and the STEP file set and glTF carry its tubes and fittings (docs/assembly/EXCHANGE.md).
TEST(PipingDocument, PackAndExchangeKeepThePipeline) {
    namespace pr = bendcore::assembly_v2::project;
    AssemblyDocument doc("T");
    const auto id = p::createRoute(doc, route({{0, 0, 0}, {1000, 0, 0}, {1000, 500, 0}, {1000, 500, 800}}).dump());
    ASSERT_TRUE(id) << id.error().message;
    const double expected = mass(57, 3.5, 2000) + 2 * mass(57, 3.5, 75 * kPi / 2);
    const auto text = doc.toJson();
    ASSERT_TRUE(text) << text.error().message;
    const auto archive = pr::pack({{"main.bcasm.json", text.value()}}, "main.bcasm.json", {"N_", "_b"});
    ASSERT_TRUE(archive) << archive.error().message;
    const auto package = pr::unpack(archive.value());
    ASSERT_TRUE(package) << package.error().message;
    ASSERT_EQ(package.value().files.size(), 1u);
    auto again = AssemblyDocument::fromJson(package.value().files.front().data, LoadOptions{});
    ASSERT_TRUE(again) << again.error().message;
    AssemblyDocument& opened = again.value().document;
    EXPECT_EQ(opened.pipeRoutes().size(), 1u);
    EXPECT_NEAR(bomMass(opened), expected, 1e-6);

    const auto set = doc.exportStepSet("line");
    ASSERT_TRUE(set) << set.error().message;
    const auto back = AssemblyDocument::importStepSet(set.value(), "line.stp");
    ASSERT_TRUE(back) << back.error().message;
    const auto before = doc.placedParts();
    const auto after = back.value().placedParts();
    ASSERT_TRUE(before && after);
    EXPECT_EQ(after.value().size(), 5u);
    ASSERT_EQ(before.value().size(), after.value().size());
}

TEST(PipingDocument, MassSpecificationUpdateAndFile) {
    AssemblyDocument doc("T");
    const json j = route({{0, 0, 0}, {1000, 0, 0}, {1000, 500, 0}, {1000, 500, 800}});
    const auto id = p::createRoute(doc, j.dump());
    ASSERT_TRUE(id) << id.error().message;
    const auto report = p::routeReport(doc, id.value());
    ASSERT_TRUE(report) << report.error().message;
    EXPECT_NEAR(report.value().specification.pipeLength, 2000, 1e-9);
    // Elbow mass: Pappus, ring area times the arc of the axis.
    const double elbows = 2 * mass(57, 3.5, 75 * kPi / 2);
    EXPECT_NEAR(report.value().specification.mass, mass(57, 3.5, 2000) + elbows, 1e-6);
    EXPECT_NEAR(bomMass(doc), mass(57, 3.5, 2000) + elbows, 1e-6);
    const PipeRouteRecord record = doc.pipeRoutes().front();
    const DefinitionId def = doc.findOccurrence(record.occurrence)->definition;
    ASSERT_EQ(doc.definition(def).occurrences.size(), 5u);
    const OccurrenceId first = doc.definition(def).occurrences.front().id;
    const std::string firstName = doc.definition(def).occurrences.front().name;

#if __has_include(<bendcore/drawing_v2/specification.hpp>)
    {
        const auto sub = doc.subassemblyDocument(def);
        ASSERT_TRUE(sub);
        bendcore::drawing_v2::annotations::SpecificationOptions options;
        options.addAssemblyDrawing = false;  // the pipeline has no designation of its own
        const auto spec = bendcore::drawing_v2::annotations::buildSpecification(sub.value(), options);
        ASSERT_TRUE(spec) << spec.error().message;
        const auto* section = spec.value().section(bendcore::drawing_v2::annotations::SpecSection::StandardProducts);
        ASSERT_TRUE(section);
        int elbowsInSpec = 0;
        for (const auto& row : section->items)
            if (row.name.find("Отвод") == 0) elbowsInSpec += row.quantity.value_or(0);
        EXPECT_EQ(elbowsInSpec, 2);
    }
#endif

    json longer = j;
    longer["source"]["points"][1] = {1200, 0, 0};
    longer["source"]["points"][2] = {1200, 500, 0};
    longer["source"]["points"][3] = {1200, 500, 800};
    const auto updated = p::updateRoute(doc, id.value(), longer.dump());
    ASSERT_TRUE(updated) << updated.error().message;
    const auto& after = doc.definition(doc.findOccurrence(record.occurrence)->definition).occurrences;
    ASSERT_EQ(after.size(), 5u);
    EXPECT_TRUE(std::any_of(after.begin(), after.end(),
                            [&](const Occurrence& o) { return o.id == first && o.name == firstName; }));
    EXPECT_NEAR(bomMass(doc), mass(57, 3.5, 2200) + elbows, 1e-6);

    // A rejected update leaves the document as it was.
    json wrong = j;
    wrong["source"]["points"][1] = {50, 0, 0};
    wrong["source"]["points"][2] = {50, 500, 0};
    wrong["source"]["points"][3] = {50, 500, 800};
    EXPECT_FALSE(p::updateRoute(doc, id.value(), wrong.dump()));
    EXPECT_NEAR(bomMass(doc), mass(57, 3.5, 2200) + elbows, 1e-6);

    const auto text = doc.toJson();
    ASSERT_TRUE(text) << text.error().message;
    json file = json::parse(text.value());
    EXPECT_GE(file.at("version").get<int>(), 28);
    ASSERT_EQ(file.at("pipeRoutes").size(), 1u);
    auto loaded = AssemblyDocument::fromJson(text.value(), {});
    ASSERT_TRUE(loaded) << loaded.error().message;
    ASSERT_EQ(loaded.value().document.pipeRoutes().size(), 1u);
    EXPECT_TRUE(p::routeReport(loaded.value().document, id.value()));
    file["version"] = 27;
    EXPECT_FALSE(AssemblyDocument::fromJson(file.dump(), {}));
}

TEST(PipingDocument, BentTubeModelMass) {
    AssemblyDocument doc("T");
    json j = route({{0, 0, 0}, {1000, 0, 0}, {1000, 500, 0}, {1000, 500, 800}}, "bent");
    j["bendRadius"] = 150;
    const auto id = p::createRoute(doc, j.dump());
    ASSERT_TRUE(id) << id.error().message;
    EXPECT_NEAR(bomMass(doc), mass(57, 3.5, 1700 + 150 * kPi), 1e-3);
}

TEST(PipingDocument, EveryFittingBuilds) {
    AssemblyDocument doc("T");
    json j = route({{0, 0, 0}, {1500, 0, 0}, {1500, 800, 0}});
    j["start"] = "flange";
    j["end"] = "cap";
    j["branches"] = {{{"segment", 0}, {"at", 500}, {"direction", {0, 0, 1}}, {"length", 300}, {"end", "cap"}}};
    j["reducers"] = {{{"segment", 0}, {"at", 900}, {"size", "38x2"}}};
    const auto id = p::createRoute(doc, j.dump());
    ASSERT_TRUE(id) << id.error().message;
    const auto report = p::routeReport(doc, id.value());
    ASSERT_TRUE(report);
    EXPECT_NEAR(bomMass(doc), report.value().specification.mass, 1e-6);
}

// Cylinder along +Z; returns the index of the planar face with the outward normal +Z.
PartData cylinder(std::uint32_t& top) {
    PartData d;
    d.shape = BRepPrimAPI_MakeCylinder(30, 50).Shape();
    const auto built = bendcore::kernel::TopologyIndex::build(bendcore::kernel::Shape(d.shape));
    EXPECT_TRUE(built);
    const auto& topology = built.value();
    for (std::uint32_t i = 0; i < topology.faces().size(); ++i) {
        const BRepAdaptor_Surface s(topology.faces()[i].face);
        if (s.GetType() == GeomAbs_Plane && std::abs(s.Plane().Location().Z() - 50) < 1e-9) top = i;
    }
    return d;
}

TEST(PipingDocument, RouteBetweenPortsOfComponents) {
    AssemblyDocument doc("T");
    std::uint32_t top = 0;
    const auto part = doc.addPart("Штуцер", cylinder(top));
    ASSERT_TRUE(part);
    const auto a = doc.addOccurrence(part.value(), Transform::identity());
    // The second nozzle looks towards -X: rotation of +Z about +Y by -90 degrees.
    const auto b = doc.addOccurrence(part.value(), Transform::fromAxisAngle(Vec3::UnitY(), -kPi / 2, Vec3(1000, 400, 600)));
    ASSERT_TRUE(a);
    ASSERT_TRUE(b);
    json j = route({});
    j["source"] = {{"type", "ports"},
                   {"from", {{"component", {a.value()}}, {"face", top}}},
                   {"to", {{"component", {b.value()}}, {"face", top}}},
                   {"lead", 200}};
    const auto id = p::createRoute(doc, j.dump());
    ASSERT_TRUE(id) << id.error().message;
    const auto report = p::routeReport(doc, id.value());
    ASSERT_TRUE(report) << report.error().message;
    const auto& trace = report.value().plan.trace;
    EXPECT_LT((trace.front() - Vec3(0, 0, 50)).norm(), 1e-6);
    EXPECT_LT((trace.back() - Vec3(950, 400, 600)).norm(), 1e-6);
    // Both ports are left along their directions.
    EXPECT_LT(((trace[1] - trace[0]).normalized() - Vec3::UnitZ()).norm(), 1e-9);
    EXPECT_LT(((trace[trace.size() - 2] - trace.back()).normalized() + Vec3::UnitX()).norm(), 1e-9);
}

TEST(PipingDocument, RouteAlongSketch3D) {
    m::PartDocument sketched(m::partRegistry());
    m::Sketch3DData data;
    auto point = [](const std::string& x, const std::string& y, const std::string& z) {
        m::Sketch3DPointDef q;
        q.x = x;
        q.y = y;
        q.z = z;
        return q;
    };
    data.points = {point("0", "0", "0"), point("800", "0", "0"), point("800", "600", "0")};
    for (int i = 0; i < 2; ++i) {
        m::Sketch3DGeometryDef g;
        g.points = {i, i + 1};
        data.geometry.push_back(g);
    }
    m::FeatureSpec spec;
    spec.type = "Sketch3D";
    spec.sketch3d = data;
    const auto feature = sketched.addFeature(spec);
    ASSERT_TRUE(feature) << feature.error().message;
    PartData d;
    d.shape = BRepPrimAPI_MakeCylinder(5, 5).Shape();
    d.document = std::make_shared<const std::string>(sketched.toJson().value());
    AssemblyDocument doc("T");
    const auto part = doc.addPart("Эскиз", d);
    ASSERT_TRUE(part);
    const auto o = doc.addOccurrence(part.value(), Transform::fromTranslation(Vec3(0, 0, 100)));
    ASSERT_TRUE(o);
    json j = route({});
    j["source"] = {{"type", "sketch3d"}, {"component", {o.value()}}, {"feature", feature.value()}};
    const auto id = p::createRoute(doc, j.dump());
    ASSERT_TRUE(id) << id.error().message;
    const auto report = p::routeReport(doc, id.value());
    ASSERT_TRUE(report) << report.error().message;
    EXPECT_NEAR(report.value().plan.axisLength, (800 - 75) + (600 - 75) + 75 * kPi / 2, 1e-6);
    EXPECT_NEAR(report.value().plan.trace.front().z(), 100, 1e-9);
}

}  // namespace
