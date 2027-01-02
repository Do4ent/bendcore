// Pipelines (docs/assembly/PIPING.md). Expected values are computed here from the analytic formulas,
// not taken from the module.

#include <bendcore/assembly_v2/project.hpp>
#include <bendcore/assembly_v2/bom.hpp>
#include <bendcore/assembly_v2/history.hpp>
#include <bendcore/assembly_v2/piping.hpp>
#include <bendcore/kernel/mesh_formats.hpp>
#include <bendcore/modeling/part_document.hpp>
#include <bendcore/modeling/part_features.hpp>
#include <bendcore/tubegeom.hpp>

#include "gltf_test_util.hpp"
#if __has_include(<bendcore/drawing_v2/specification.hpp>)
#include <bendcore/drawing_v2/specification.hpp>
#endif

#include <BRepAlgoAPI_Common.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <GProp_GProps.hxx>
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
    // 143 degrees: the two elbows need 224 mm of each segment next to the corner.
    EXPECT_NE(planError(route({{0, 0, 0}, {500, 0, 0}, {340, 120, 0}})).find("next to the corner"), std::string::npos);
    EXPECT_NE(planError(route({{0, 0, 0}, {500, 0, 0}, {100, 0, 0}})).find("turns back"), std::string::npos);
    EXPECT_NE(planError(route({{0, 0, 0}, {50, 0, 0}, {50, 500, 0}})).find("do not fit"), std::string::npos);
    json bent = route({{0, 0, 0}, {100, 0, 0}, {100, 500, 0}}, "bent");
    bent["bendRadius"] = 150;
    EXPECT_NE(planError(bent).find("does not fit"), std::string::npos);
    json branch = route({{0, 0, 0}, {1000, 0, 0}});
    branch["branches"] = {{{"segment", 0}, {"at", 500}, {"direction", {1, 0, 0.3}}, {"length", 300}}};
    EXPECT_NE(planError(branch).find("at least 30 degrees"), std::string::npos);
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

// ---- F8: turns over 90 degrees, set-on branches, slope, supports, avoidance, automatic rebuilding

TEST(PipingRoute, TurnOver90IsTwoElbowsInOnePlane) {
    const double c = std::sqrt(0.5), R = 75;
    const p::RoutePlan out = plan(route({{0, 0, 0}, {1000, 0, 0}, {1000 - 600 * c, 600 * c, 0}}));
    const double T = R * std::tan(135.0 / 2 * kPi / 180);  // 2.41421 R
    EXPECT_NEAR(T, 2.41421356 * R, 1e-6);
    ASSERT_EQ(out.items.size(), 4u);
    EXPECT_NEAR(item(out, "Труба 1")->length, 1000 - T, 1e-9);
    EXPECT_NEAR(item(out, "Труба 2")->length, 600 - T, 1e-9);
    const p::RouteItem* a = item(out, "Отвод 1");
    const p::RouteItem* b = item(out, "Отвод 2");
    ASSERT_TRUE(a && b);
    EXPECT_EQ(a->name, "Отвод 90°-57×3,5 ГОСТ 17375-2001");
    EXPECT_EQ(b->name, "Отвод 45°-57×3,5 ГОСТ 17375-2001");
    EXPECT_NEAR(a->length + b->length, R * 3 * kPi / 4, 1e-9);
    EXPECT_NEAR(out.axisLength, 1600 - 2 * T + R * 3 * kPi / 4, 1e-9);
    // The second elbow starts where the first ends, and its end lies on the next segment.
    auto end = [&](const p::RouteItem& e) {
        const double q = e.angle * kPi / 180;
        return Vec3(e.origin + e.z * (R * std::sin(q)) + e.x * (R * (1 - std::cos(q))));
    };
    EXPECT_LT((end(*a) - b->origin).norm(), 1e-9);
    EXPECT_LT((end(*b) - (Vec3(1000, 0, 0) + Vec3(-c, c, 0) * T)).norm(), 1e-6);
    AssemblyDocument doc("T");
    ASSERT_TRUE(p::createRoute(doc, route({{0, 0, 0}, {1000, 0, 0}, {1000 - 600 * c, 600 * c, 0}}).dump()));
    EXPECT_NE(planError(route({{0, 0, 0}, {1000, 0, 0}, {0, 90, 0}})).find("next to the corner"), std::string::npos);
}

double volume(const TopoDS_Shape& s) {
    GProp_GProps props;
    BRepGProp::VolumeProperties(s, props);
    return props.Mass();
}

TEST(PipingDocument, SetOnBranches) {
    for (const double degrees : {60.0, 45.0})
        for (const std::string size : {"38x2", "57x3.5"}) {
            const double q = degrees * kPi / 180, R = 28.5;
            json j = route({{0, 0, 0}, {2000, 0, 0}});
            j["branches"] = {{{"segment", 0}, {"at", 1000}, {"direction", {std::cos(q), 0, std::sin(q)}}, {"length", 500}, {"size", size}}};
            const p::RoutePlan out = plan(j);
            ASSERT_EQ(out.items.size(), 2u);
            const p::RouteItem* branch = nullptr;
            const p::RouteItem* run = nullptr;
            for (const p::RouteItem& i : out.items) (i.runD > 0 ? branch : run) = &i;
            ASSERT_TRUE(branch && run);
            EXPECT_NEAR(branch->length, 500 - R / std::sin(q), 1e-9);
            // The axis leaves the outer surface of the run: distance R from its axis.
            EXPECT_NEAR(std::hypot(branch->origin.y(), branch->origin.z()), R, 1e-9);
            EXPECT_NEAR((branch->origin - Vec3(1000, 0, 0)).norm(), R / std::sin(q), 1e-9);
            EXPECT_NEAR(out.axisLength, 2500 - R / std::sin(q), 1e-9);
            EXPECT_EQ(run->holes.size(), 1u);
            EXPECT_NEAR(run->length, 2000, 1e-9);

            AssemblyDocument doc("T");
            const auto id = p::createRoute(doc, j.dump());
            ASSERT_TRUE(id) << id.error().message;
            const auto parts = doc.placedParts();
            ASSERT_TRUE(parts);
            ASSERT_EQ(parts.value().size(), 2u);
            const TopoDS_Shape a = parts.value()[0].shape, b = parts.value()[1].shape;
            BRepAlgoAPI_Common common(a, b);
            EXPECT_LT(volume(common.Shape()), 1.0);  // mm3
            BRepExtrema_DistShapeShape gap(a, b);
            ASSERT_TRUE(gap.IsDone());
            EXPECT_LT(gap.Value(), 1e-3);  // the saddle sits on the run
            const auto report = p::routeReport(doc, id.value());
            ASSERT_TRUE(report);
            EXPECT_LT(report.value().specification.rows.front().mass, mass(57, 3.5, 2000));  // the hole
            EXPECT_TRUE(std::any_of(report.value().specification.rows.begin(), report.value().specification.rows.end(),
                                    [](const p::SpecRow& r) { return r.name.find("Врезка") == 0 && r.quantity == 1; }));
            // The two integrations of the saddle surface differ by less than a gram.
            EXPECT_NEAR(bomMass(doc), report.value().specification.mass, 1e-3);
        }
}

TEST(PipingRoute, Slope) {
    json j = route({{0, 0, 0}, {1000, 0, 0}, {1000, 500, 0}});
    j["slope"] = 10;
    p::RoutePlan out = plan(j);
    EXPECT_NEAR(out.trace.back().z(), -0.01 * 1500, 1e-9);
    EXPECT_NEAR(out.trace[1].z(), -10, 1e-9);
    ASSERT_TRUE(item(out, "Отвод 1"));
    EXPECT_EQ(item(out, "Отвод 1")->name, "Отвод 90°-57×3,5 ГОСТ 17375-2001");
    EXPECT_NE(item(out, "Отвод 1")->angle, 90.0);
    j["branches"] = {{{"segment", 0}, {"at", 500}, {"direction", {0, 0, 1}}, {"length", 300}}};
    EXPECT_TRUE(item(plan(j), "Тройник 1"));  // still normal to the sloped run
    AssemblyDocument doc("T");
    const auto id = p::createRoute(doc, j.dump());
    ASSERT_TRUE(id) << id.error().message;

    // Ports are fixed: the vertical segment takes the fall (horizontal run 1000, fall 10).
    json ports = route({});
    ports["source"] = {{"type", "ports"},
                       {"from", {{"point", {0, 0, 0}}, {"direction", {1, 0, 0}}}},
                       {"to", {{"point", {1000, 0, 500}}, {"direction", {-1, 0, 0}}}},
                       {"lead", 100}};
    ports["slope"] = 10;
    const auto a = p::createRoute(doc, ports.dump());
    ASSERT_TRUE(a) << a.error().message;
    const auto report = p::routeReport(doc, a.value());
    ASSERT_TRUE(report) << report.error().message;
    const auto& t = report.value().plan.trace;
    EXPECT_LT((t.front() - Vec3(0, 0, 0)).norm(), 1e-9);
    EXPECT_LT((t.back() - Vec3(1000, 0, 500)).norm(), 1e-9);
    ASSERT_EQ(t.size(), 4u);
    EXPECT_NEAR(t[2].z() - t[1].z(), 500 + 0.01 * 1000, 1e-9);
    ports["source"]["to"]["point"] = {1000, 0, 0};
    const auto flat = p::createRoute(doc, ports.dump());
    ASSERT_FALSE(flat);
    EXPECT_NE(flat.error().message.find("vertical segment"), std::string::npos);
}

TEST(PipingDocument, Supports) {
    json j = route({{0, 0, 0}, {10000, 0, 0}});
    j["supports"] = {{"spacing", 3000}, {"endOffset", 200}};
    const p::RoutePlan out = plan(j);
    EXPECT_EQ(out.supports, 5);
    std::vector<double> at;
    for (const p::RouteItem& i : out.items)
        if (i.kind == p::ItemKind::Support) at.push_back(i.origin.x());
    ASSERT_EQ(at.size(), 5u);
    for (int i = 0; i < 5; ++i) EXPECT_NEAR(at[i], 200 + 2400 * i, 1e-9);
    AssemblyDocument doc("T");
    const auto id = p::createRoute(doc, j.dump());
    ASSERT_TRUE(id) << id.error().message;
    const auto report = p::routeReport(doc, id.value());
    ASSERT_TRUE(report);
    const auto& rows = report.value().specification.rows;
    ASSERT_EQ(rows.size(), 2u);
    EXPECT_EQ(rows[1].quantity, 5);
    EXPECT_NEAR(bomMass(doc), mass(57, 3.5, 10000) + rows[1].mass, 1e-6);
    j["supports"]["endOffset"] = 5;
    EXPECT_NE(planError(j).find("end offset"), std::string::npos);
    json bent = route({{0, 0, 0}, {1000, 0, 0}, {1000, 1000, 0}}, "bent");
    bent["bendRadius"] = 150;
    bent["supports"] = {{"spacing", 1000}, {"endOffset", 100}};
    EXPECT_EQ(plan(bent).supports, 4);  // two straight parts of 850
}

PartData box(const Vec3& lo, const Vec3& hi) {
    PartData d;
    d.shape = BRepPrimAPI_MakeBox(gp_Pnt(lo.x(), lo.y(), lo.z()), gp_Pnt(hi.x(), hi.y(), hi.z())).Shape();
    return d;
}

json avoidRoute(double clearance = 20) {
    json j = route({});
    j["source"] = {{"type", "ports"},
                   {"from", {{"point", {0, 0, 0}}, {"direction", {1, 0, 0}}}},
                   {"to", {{"point", {2000, 0, 0}}, {"direction", {-1, 0, 0}}}},
                   {"lead", 100},
                   {"avoid", {{"clearance", clearance}, {"step", 50}}}};
    return j;
}

double length(const std::vector<Vec3>& t) {
    double out = 0;
    for (std::size_t i = 1; i < t.size(); ++i) out += (t[i] - t[i - 1]).norm();
    return out;
}

TEST(PipingDocument, AvoidsABeam) {
    AssemblyDocument doc("T");
    const auto part = doc.addPart("Брус", box({900, -500, -100}, {1100, 500, 100}));
    ASSERT_TRUE(part);
    const auto beam = doc.addOccurrence(part.value(), Transform::identity());
    ASSERT_TRUE(beam);
    const auto id = p::createRoute(doc, avoidRoute().dump());
    ASSERT_TRUE(id) << id.error().message;
    const auto report = p::routeReport(doc, id.value());
    ASSERT_TRUE(report) << report.error().message;
    const auto& out = report.value().plan;
    // Half height 100 + D/2 + clearance = 148.5, rounded up to the grid: 150 down or up.
    EXPECT_NEAR(length(out.trace), 2000 + 2 * 150, 1e-6);
    // The distance of the axis from the box, computed here from the items (straights and arcs).
    double nearest = 1e9;
    auto measure = [&](const Vec3& q) {
        const Vec3 lo(900, -500, -100), hi(1100, 500, 100);
        nearest = std::min(nearest, (lo - q).cwiseMax(q - hi).cwiseMax(Vec3::Zero()).norm());
    };
    for (const p::RouteItem& i : out.items)
        for (int k = 0; k <= 200; ++k) {
            const double u = k / 200.0;
            if (i.kind == p::ItemKind::Pipe) measure(i.origin + i.z * (i.length * u));
            else {
                const double q = i.angle * kPi / 180 * u;
                measure(i.origin + i.z * (i.R * std::sin(q)) + i.x * (i.R * (1 - std::cos(q))));
            }
        }
    EXPECT_GE(nearest, 28.5 + 20 - 1e-6);

    // The same input gives the same path.
    AssemblyDocument again = doc;
    ASSERT_TRUE(p::updateRoute(again, id.value()));
    const auto second = p::routeReport(again, id.value());
    ASSERT_TRUE(second);
    EXPECT_EQ(second.value().plan.axisLength, out.axisLength);

    // A moved obstacle does not change the built route until it is rebuilt.
    ASSERT_TRUE(doc.setPlacement(beam.value(), Transform::fromTranslation(Vec3(0, 0, 500))));
    EXPECT_NEAR(p::routeReport(doc, id.value()).value().plan.axisLength, out.axisLength, 1e-9);
    EXPECT_FALSE(p::routeStatus(doc, id.value()).stale);
    ASSERT_TRUE(p::updateRoute(doc, id.value()));
    EXPECT_NEAR(p::routeReport(doc, id.value()).value().plan.axisLength, 2000, 1e-9);

    // A wall around the port straight leaves no way.
    ASSERT_TRUE(doc.setPlacement(beam.value(), Transform::fromTranslation(Vec3(-900, 0, 0))));
    const auto refused = p::updateRoute(doc, id.value());
    ASSERT_FALSE(refused);
    EXPECT_NE(refused.error().message.find("clearance zone"), std::string::npos);
}

TEST(PipingDocument, FollowsItsPortsInOneUndoStep) {
    AssemblyDocument doc("T");
    std::uint32_t top = 0;
    const auto part = doc.addPart("Штуцер", cylinder(top));
    ASSERT_TRUE(part);
    const auto a = doc.addOccurrence(part.value(), Transform::identity());
    const auto down = [](double z) { return Transform::fromAxisAngle(Vec3::UnitX(), kPi, Vec3(0, 0, z)); };
    const auto b = doc.addOccurrence(part.value(), down(1000));
    ASSERT_TRUE(a && b);
    json j = route({});
    j["source"] = {{"type", "ports"},
                   {"from", {{"component", {a.value()}}, {"face", top}}},
                   {"to", {{"component", {b.value()}}, {"face", top}}},
                   {"lead", 200}};
    const auto id = p::createRoute(doc, j.dump());
    ASSERT_TRUE(id) << id.error().message;
    EXPECT_EQ(json::parse(doc.pipeRoutes().front().params).at("autoUpdate"), true);
    auto pipe = [&](const AssemblyDocument& d) { return p::routeReport(d, id.value()).value().specification.pipeLength; };
    EXPECT_NEAR(pipe(doc), 900, 1e-6);

    HistoryOptions options;
    options.afterEdit = [](AssemblyDocument& d) { return p::refreshStaleRoutes(d); };
    AssemblyHistory history(doc, options);
    ASSERT_TRUE(history.moveComponent(b.value(), down(1200)));
    EXPECT_NEAR(pipe(history.document()), 1100, 1e-6);
    const auto record = history.document().pipeRoutes().front();
    const auto sub = history.document().findOccurrence(record.occurrence)->definition;
    ASSERT_EQ(history.document().definition(sub).occurrences.size(), 1u);
    const auto built = history.document().placedParts();
    ASSERT_TRUE(built);
    double pipeVolume = 0;
    for (const auto& part3 : built.value())
        if (part3.path.front() == record.occurrence) pipeVolume += volume(part3.shape);
    EXPECT_NEAR(pipeVolume * 7850e-9, mass(57, 3.5, 1100), 1e-6);
    ASSERT_TRUE(history.undo());
    EXPECT_NEAR(pipe(history.document()), 900, 1e-6);
    EXPECT_NEAR(history.document().findOccurrence(b.value())->placement.position.z(), 1000, 1e-6);
    EXPECT_FALSE(history.canUndo());
    ASSERT_TRUE(history.redo());

    // A move that cannot be followed keeps the edit and the geometry and marks the route.
    ASSERT_TRUE(history.moveComponent(b.value(), down(-500)));
    auto status = p::routeStatus(history.document(), id.value());
    EXPECT_TRUE(status.stale);
    EXPECT_FALSE(status.error.empty());
    EXPECT_NEAR(pipe(history.document()), 1100, 1e-6);
    ASSERT_TRUE(history.moveComponent(b.value(), down(1000)));
    status = p::routeStatus(history.document(), id.value());
    EXPECT_FALSE(status.stale);
    EXPECT_TRUE(status.error.empty()) << status.error;

    // The port component moved to another level.
    FormSubassemblySpec group;
    group.components = {{b.value()}};
    group.name = "Узел";
    const auto formed = history.formSubassembly(group);
    ASSERT_TRUE(formed) << formed.error().message;
    // The reference of the port follows the component into the subassembly (F2), the route stays built.
    status = p::routeStatus(history.document(), id.value());
    EXPECT_FALSE(status.stale) << status.error;
    const json stored = json::parse(history.document().pipeRoutes().front().params);
    const OccurrencePath nested{formed.value().occurrence, b.value()};
    EXPECT_TRUE(stored.dump().find("\"component\":" + json(nested).dump()) != std::string::npos)
        << stored.dump();
    EXPECT_NEAR(pipe(history.document()), 900, 1e-6);

    // Routes stored without the key, and routes with it off, stay as built.
    for (const bool keyless : {true, false}) {
        AssemblyDocument old = doc;
        PipeRouteRecord r = old.pipeRoutes().front();
        json params = json::parse(r.params);
        if (keyless) params.erase("autoUpdate");
        else params["autoUpdate"] = false;
        r.params = params.dump();
        ASSERT_TRUE(old.setPipeRoute(r));
        ASSERT_TRUE(old.setPlacement(b.value(), down(1200)));
        EXPECT_FALSE(p::refreshStaleRoutes(old));
        EXPECT_NEAR(pipe(old), 900, 1e-6);
        EXPECT_TRUE(p::routeStatus(old, id.value()).stale);
    }
}


// ---------------------------------------------------------------------------- glTF of a pipeline

double volumeOfShape(const TopoDS_Shape& shape) {
    GProp_GProps props;
    BRepGProp::VolumeProperties(shape, props);
    return props.Mass();
}

// The pipeline written as glTF (docs/assembly/EXCHANGE.md, section 2): one node with a mesh per
// component (tubes, elbows and supports), the origins in metres with Y up, the declared bounds of the
// tubes equal to their outer diameter and length, and the volumes of the solids are the analytic ones.
TEST(PipingDocument, GltfCarriesEveryComponentInMetresWithTheRightSize) {
    namespace t = bendcore::assembly_v2::testing;
    json j = route({{0, 0, 0}, {1000, 0, 0}, {1000, 500, 0}, {1000, 500, 800}});
    j["supports"] = {{"spacing", 1000}, {"endOffset", 100}};
    AssemblyDocument doc("T");
    ASSERT_TRUE(p::createRoute(doc, j.dump()));
    const auto placed = doc.placedParts();
    ASSERT_TRUE(placed) << placed.error().message;
    // 3 tubes and 2 elbows (checked below by name) and the supports.
    ASSERT_GT(placed.value().size(), 5u);

    const auto x = doc.toXcaf();
    ASSERT_TRUE(x) << x.error().message;
    bendcore::kernel::GltfExportOptions options;
    options.binary = false;
    options.hierarchy = true;
    const auto text = bendcore::kernel::exportGltf(x.value(), options);
    ASSERT_TRUE(text) << text.error().message;
    const json g = json::parse(text.value());
    const auto nodes = t::gltfMeshNodes(g);
    ASSERT_EQ(nodes.size(), placed.value().size());  // supports included

    // The origin of every node is the origin of a component: millimetres -> metres, Z up -> Y up.
    for (const PlacedOccurrence& part : placed.value()) {
        const auto want = t::toGltf(part.world.position.x(), part.world.position.y(), part.world.position.z());
        const bool found = std::any_of(nodes.begin(), nodes.end(), [&](const t::GltfMeshNode& n) {
            const auto o = n.origin();
            return std::abs(o[0] - want[0]) + std::abs(o[1] - want[1]) + std::abs(o[2] - want[2]) < 1e-9;
        });
        EXPECT_TRUE(found) << part.pathName;
    }

    // Solids: a straight part is pi/4 (D^2 - d^2) L, an elbow is the same section swept by Pappus
    // through R theta (centroid of the ring section on the axis: the path of the centroid is R theta).
    const double D = 57, d = 50, R = 75, section = kPi / 4 * (D * D - d * d);
    std::vector<double> straight, elbow;
    for (const PlacedOccurrence& part : placed.value()) {
        const std::string name = doc.definition(part.definition).name;
        if (name.find("Труба") != std::string::npos) straight.push_back(volumeOfShape(part.shape));
        if (name.find("Отвод") != std::string::npos) elbow.push_back(volumeOfShape(part.shape));
    }
    std::sort(straight.begin(), straight.end());
    ASSERT_EQ(straight.size(), 3u);
    ASSERT_EQ(elbow.size(), 2u);
    EXPECT_NEAR(straight[0], section * 350, 1e-6 * section * 350);
    EXPECT_NEAR(straight[1], section * 725, 1e-6 * section * 725);
    EXPECT_NEAR(straight[2], section * 925, 1e-6 * section * 925);
    for (double v : elbow) EXPECT_NEAR(v, section * R * kPi / 2, 1e-6 * section * R * kPi / 2);

    // The bounds the file declares for a straight part: D by D across, L along, in metres.
    for (const double length : {350.0, 725.0, 925.0}) {
        int matches = 0;
        for (const t::GltfMeshNode& node : nodes) {
            const t::GltfBounds b = t::gltfMeshBounds(g, node.mesh);
            std::array<double, 3> e{b.extent(0), b.extent(1), b.extent(2)};
            std::sort(e.begin(), e.end());
            // Along the axis the bounds are exact; across them the mesh of the cylinder is a polygon inscribed
            // in the circle, so the declared width is within the sag of the tessellation (0.1 %) below D.
            if (std::abs(e[2] - length / 1000) < 1e-6 * length / 1000 && e[0] <= D / 1000 + 1e-9 && e[0] > 0.999 * D / 1000 &&
                e[1] <= D / 1000 + 1e-9 && e[1] > 0.999 * D / 1000)
                ++matches;
        }
        EXPECT_EQ(matches, 1) << "straight part of " << length << " mm";
    }
}

}  // namespace
