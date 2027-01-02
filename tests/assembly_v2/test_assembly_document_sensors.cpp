// Sensors of an assembly (docs/assembly/ANALYSIS.md, section 9): mass, clearance and distance with a
// threshold. The clearance of two spheres is d - r1 - r2 (the sensor alerts exactly when it is below the
// threshold); the masses are rho * V of boxes. Format v10 and the history of the sensors.

#include "assembly_document_helpers.hpp"

#include <bendcore/assembly_v2/history.hpp>
#include <bendcore/assembly_v2/sensors.hpp>

#include <BRepPrimAPI_MakeSphere.hxx>

#include <nlohmann/json.hpp>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;
using bendcore::kernel::ErrorCode;
namespace m = bendcore::modeling;

namespace {

struct Spheres {
    AssemblyDocument doc;
    OccurrenceId a{}, b{};
    double r1 = 5.0, r2 = 3.0;
    Spheres() {
        const DefinitionId s1 = doc.addPart("S1", {BRepPrimAPI_MakeSphere(gp_Pnt(0, 0, 0), r1).Shape(), nullptr}).value();
        const DefinitionId s2 = doc.addPart("S2", {BRepPrimAPI_MakeSphere(gp_Pnt(0, 0, 0), r2).Shape(), nullptr}).value();
        a = doc.addOccurrence(s1, Transform::identity(), "A").value();
        b = doc.addOccurrence(s2, Transform::fromTranslation(Vec3(12, 0, 0)), "B").value();
    }
    void centresAt(double d) { ASSERT_TRUE(doc.setPlacement(b, Transform::fromTranslation(Vec3(d, 0, 0))).ok()); }
    double gap(double d) const { return d - r1 - r2; }
};

AssemblySensor clearanceSensor(const Spheres& s, SensorCondition c, double threshold, double max = 0.0) {
    AssemblySensor x;
    x.kind = SensorKind::Clearance;
    x.condition = c;
    x.threshold = threshold;
    x.thresholdMax = max;
    x.a = {{s.a}};
    x.b = {{s.b}};
    return x;
}

SensorState only(const AssemblyDocument& d) {
    auto r = evaluateSensors(d);
    EXPECT_TRUE(r.ok());
    EXPECT_EQ(r.value().sensors.size(), 1u);
    return r.value().sensors.at(0);
}

}  // namespace

TEST(AssemblySensors, SphereClearanceAlertsExactlyBelowTheThreshold) {
    Spheres s;
    s.centresAt(12.0);  // gap 4
    ASSERT_NEAR(s.gap(12.0), 4.0, 1e-12);
    // Threshold just above the gap: alert; just below: no alert; equal: no alert (strict inequality).
    for (const auto& [threshold, alert] : std::vector<std::pair<double, bool>>{
             {4.0 + 1e-4, true}, {4.0 - 1e-4, false}, {10.0, true}, {1.0, false}}) {
        AssemblyDocument doc = s.doc;
        ASSERT_TRUE(doc.addSensor(clearanceSensor(s, SensorCondition::Less, threshold)).ok());
        const SensorState st = only(doc);
        EXPECT_NEAR(st.value, s.gap(12.0), 1e-6) << threshold;
        EXPECT_EQ(st.status, alert ? SensorStatus::Alert : SensorStatus::Ok) << threshold;
        EXPECT_EQ(st.unit, "mm");
    }
    // Greater and the range (alert outside [3, 5]).
    AssemblyDocument g = s.doc;
    ASSERT_TRUE(g.addSensor(clearanceSensor(s, SensorCondition::Greater, 3.9)).ok());
    EXPECT_EQ(only(g).status, SensorStatus::Alert);
    AssemblyDocument r = s.doc;
    ASSERT_TRUE(r.addSensor(clearanceSensor(s, SensorCondition::OutsideRange, 3.0, 5.0)).ok());
    EXPECT_EQ(only(r).status, SensorStatus::Ok);
    ASSERT_TRUE(r.setPlacement(s.b, Transform::fromTranslation(Vec3(14, 0, 0))).ok());  // gap 6
    EXPECT_EQ(only(r).status, SensorStatus::Alert);
    ASSERT_TRUE(r.setPlacement(s.b, Transform::fromTranslation(Vec3(10, 0, 0))).ok());  // gap 2
    EXPECT_EQ(only(r).status, SensorStatus::Alert);
}

TEST(AssemblySensors, RebuildRaisesTheWarningOnce) {
    Spheres s;
    s.centresAt(20.0);  // gap 12
    ASSERT_TRUE(s.doc.addSensor(clearanceSensor(s, SensorCondition::Less, 2.0)).ok());
    EXPECT_EQ(only(s.doc).status, SensorStatus::Ok);
    // The spheres are brought together to the gap 1: the sensor alerts, and it is a new alert.
    s.centresAt(9.0);
    auto first = evaluateSensors(s.doc);
    ASSERT_TRUE(first.ok());
    EXPECT_EQ(first.value().alerts, 1u);
    EXPECT_EQ(first.value().newAlerts, 1u);
    EXPECT_TRUE(first.value().sensors[0].newlyAlerted);
    // The next evaluation without a change: still an alert, but not a new one.
    auto second = evaluateSensors(s.doc);
    EXPECT_EQ(second.value().alerts, 1u);
    EXPECT_EQ(second.value().newAlerts, 0u);
    // Moved apart, then together again: new alert again.
    s.centresAt(20.0);
    EXPECT_EQ(evaluateSensors(s.doc).value().alerts, 0u);
    s.centresAt(9.0);
    EXPECT_EQ(evaluateSensors(s.doc).value().newAlerts, 1u);
    // The closest points: on the surfaces along X.
    const SensorState st = only(s.doc);
    EXPECT_NEAR(st.pointA.x(), s.r1, 1e-6);
    EXPECT_NEAR(st.pointB.x(), 9.0 - s.r2, 1e-6);
}

TEST(AssemblySensors, MassOfTheAssemblyAndOfAGroup) {
    AssemblyDocument doc;
    PartProperties steel;
    steel.density = 7850.0;
    const DefinitionId a = doc.addPart("A", {box(0, 0, 0, 10, 20, 30), nullptr}, steel).value();
    const DefinitionId b = doc.addPart("B", {box(0, 0, 0, 40, 10, 10), nullptr}, steel).value();
    const OccurrenceId oa = doc.addOccurrence(a, Transform::identity(), "A").value();
    ASSERT_TRUE(doc.addOccurrence(b, Transform::fromTranslation(Vec3(100, 0, 0)), "B").ok());
    const double ma = 7850.0 * 10 * 20 * 30 * 1e-9;
    const double mb = 7850.0 * 40 * 10 * 10 * 1e-9;
    AssemblySensor total;
    total.kind = SensorKind::Mass;
    total.condition = SensorCondition::Greater;
    total.threshold = ma + mb - 1e-6;
    AssemblySensor group = total;
    group.a = {{oa}};
    group.threshold = ma + 1e-6;  // the mass of A alone does not exceed it
    ASSERT_TRUE(doc.addSensor(total).ok());
    ASSERT_TRUE(doc.addSensor(group).ok());
    auto r = evaluateSensors(doc);
    ASSERT_TRUE(r.ok());
    ASSERT_EQ(r.value().sensors.size(), 2u);
    EXPECT_NEAR(r.value().sensors[0].value, ma + mb, 1e-12);
    EXPECT_EQ(r.value().sensors[0].status, SensorStatus::Alert);
    EXPECT_NEAR(r.value().sensors[1].value, ma, 1e-12);
    EXPECT_EQ(r.value().sensors[1].status, SensorStatus::Ok);
    EXPECT_EQ(r.value().sensors[0].unit, "kg");
    // A part without a mass: the sensor cannot be computed.
    const DefinitionId c = doc.addPart("C", {box(0, 0, 0, 5, 5, 5), nullptr}).value();
    ASSERT_TRUE(doc.addOccurrence(c, Transform::fromTranslation(Vec3(0, 100, 0)), "C").ok());
    auto e = evaluateSensors(doc);
    EXPECT_EQ(e.value().sensors[0].status, SensorStatus::Error);
    EXPECT_EQ(e.value().sensors[1].status, SensorStatus::Ok);  // the group is only A
}

TEST(AssemblySensors, DistanceSensorFollowsTheMeasurement) {
    AssemblyDocument doc;
    const TopoDS_Shape shape = box(0, 0, 0, 10, 10, 10);
    const DefinitionId d = doc.addPart("Cube", {shape, nullptr}).value();
    const OccurrenceId a = doc.addOccurrence(d, Transform::identity(), "A").value();
    const OccurrenceId b = doc.addOccurrence(d, Transform::fromTranslation(Vec3(0, 0, 15)), "B").value();
    auto id = doc.addMeasurement(m::MeasurementType::Distance, faceRef(a, horizontalFace(shape, 10.0, 1.0)),
                                 faceRef(b, horizontalFace(shape, 0.0, -1.0)), "Gap");
    ASSERT_TRUE(id.ok()) << id.error().message;
    AssemblySensor s;
    s.kind = SensorKind::Distance;
    s.condition = SensorCondition::Less;
    s.threshold = 5.5;
    s.measurement = id.value();
    ASSERT_TRUE(doc.addSensor(s).ok());
    SensorState st = only(doc);
    EXPECT_NEAR(st.value, 5.0, 1e-9);  // 15 - 10
    EXPECT_EQ(st.status, SensorStatus::Alert);
    ASSERT_TRUE(doc.setPlacement(b, Transform::fromTranslation(Vec3(0, 0, 16))).ok());
    st = only(doc);
    EXPECT_NEAR(st.value, 6.0, 1e-9);
    EXPECT_EQ(st.status, SensorStatus::Ok);
    // The measurement is deleted: the sensor is dangling.
    ASSERT_TRUE(doc.removeMeasurement(id.value()).ok());
    EXPECT_EQ(only(doc).status, SensorStatus::Dangling);
    // An unknown measurement and a measurement of another type are refused.
    AssemblySensor bad = s;
    bad.measurement = "Measure999";
    EXPECT_EQ(doc.addSensor(bad).error().code, ErrorCode::InvalidInput);
    auto area = doc.addMeasurement(m::MeasurementType::Area, faceRef(a, horizontalFace(shape, 10.0, 1.0)));
    ASSERT_TRUE(area.ok());
    bad.measurement = area.value();
    EXPECT_EQ(doc.addSensor(bad).error().code, ErrorCode::InvalidInput);
}

TEST(AssemblySensors, DisabledDanglingAndValidation) {
    Spheres s;
    AssemblySensor x = clearanceSensor(s, SensorCondition::Less, 100.0);
    x.enabled = false;
    auto id = s.doc.addSensor(x);
    ASSERT_TRUE(id.ok());
    EXPECT_EQ(id.value(), "Sensor001");
    EXPECT_EQ(only(s.doc).status, SensorStatus::Disabled);
    AssemblySensor on = x;
    on.enabled = true;
    ASSERT_TRUE(s.doc.editSensor(id.value(), on).ok());
    EXPECT_EQ(only(s.doc).status, SensorStatus::Alert);
    // The component is removed: dangling, not an error of the call.
    ASSERT_TRUE(s.doc.removeOccurrence(s.b).ok());
    const SensorState st = only(s.doc);
    EXPECT_EQ(st.status, SensorStatus::Dangling);
    EXPECT_FALSE(st.reason.empty());
    // A suppressed component too.
    Spheres t;
    ASSERT_TRUE(t.doc.addSensor(clearanceSensor(t, SensorCondition::Less, 100.0)).ok());
    ASSERT_TRUE(t.doc.setOccurrenceSuppressed(t.a, true).ok());
    EXPECT_EQ(only(t.doc).status, SensorStatus::Dangling);

    // Validation.
    Spheres v;
    AssemblySensor bad = clearanceSensor(v, SensorCondition::Less, std::nan(""));
    EXPECT_EQ(v.doc.addSensor(bad).error().code, ErrorCode::InvalidInput);
    bad = clearanceSensor(v, SensorCondition::OutsideRange, 5.0, 3.0);
    EXPECT_EQ(v.doc.addSensor(bad).error().code, ErrorCode::InvalidInput);
    bad = clearanceSensor(v, SensorCondition::Less, 1.0);
    bad.b = bad.a;  // the same part in both groups
    EXPECT_EQ(v.doc.addSensor(bad).error().code, ErrorCode::InvalidInput);
    bad = clearanceSensor(v, SensorCondition::Less, 1.0);
    bad.b.clear();
    EXPECT_EQ(v.doc.addSensor(bad).error().code, ErrorCode::InvalidInput);
    bad = clearanceSensor(v, SensorCondition::Less, 1.0);
    bad.a = {{9999}};
    EXPECT_EQ(v.doc.addSensor(bad).error().code, ErrorCode::InvalidInput);
    AssemblySensor ok = clearanceSensor(v, SensorCondition::Less, 1.0);
    ok.id = "Mine";
    ASSERT_TRUE(v.doc.addSensor(ok).ok());
    EXPECT_EQ(v.doc.addSensor(ok).error().code, ErrorCode::InvalidInput);  // duplicate id
    EXPECT_EQ(v.doc.removeSensor("none").error().code, ErrorCode::InvalidInput);
    EXPECT_EQ(v.doc.editSensor("none", ok).error().code, ErrorCode::InvalidInput);
    ASSERT_TRUE(v.doc.removeSensor("Mine").ok());
    EXPECT_TRUE(v.doc.sensors().empty());
    EXPECT_TRUE(evaluateSensors(v.doc).value().sensors.empty());
}

TEST(AssemblySensors, FormatV10RoundTripMigrationAndHistory) {
    EXPECT_GE(AssemblyDocument::kFormatVersion, 10);
    Spheres s;
    AssemblySensor c = clearanceSensor(s, SensorCondition::OutsideRange, 3.0, 9.0);
    c.name = "Gap A-B";
    ASSERT_TRUE(s.doc.addSensor(c).ok());
    AssemblySensor mass;
    mass.kind = SensorKind::Mass;
    mass.condition = SensorCondition::Greater;
    mass.threshold = 12.5;
    mass.a = {{s.a}};
    ASSERT_TRUE(s.doc.addSensor(mass).ok());
    VisualizationSettings vs;
    vs.mode = VisualizationMode::Property;
    vs.property = "material";
    vs.descending = false;
    ASSERT_TRUE(s.doc.setVisualization(vs).ok());

    auto text = s.doc.toJson();
    ASSERT_TRUE(text.ok());
    const nlohmann::json j = nlohmann::json::parse(text.value());
    EXPECT_GE(j.at("version").get<int>(), 10);
    ASSERT_EQ(j.at("sensors").size(), 2u);
    EXPECT_EQ(j.at("sensors")[0].at("kind"), "clearance");
    EXPECT_EQ(j.at("sensors")[0].at("condition"), "outside");
    EXPECT_EQ(j.at("visualization").at("mode"), "property");

    auto back = AssemblyDocument::fromJson(text.value(), LoadOptions{});
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value().document.sensors(), s.doc.sensors());
    EXPECT_EQ(back.value().document.visualization(), vs);
    auto ev = evaluateSensors(back.value().document);
    ASSERT_TRUE(ev.ok());
    ASSERT_EQ(ev.value().sensors.size(), 2u);
    EXPECT_NEAR(ev.value().sensors[0].value, s.gap(12.0), 1e-6);
    EXPECT_EQ(ev.value().sensors[0].status, SensorStatus::Ok);  // 4 is inside [3, 9]

    // A file of an older version has neither sensors nor visualization settings.
    nlohmann::json old = j;
    old.erase("sensors");
    old.erase("visualization");
    old["version"] = 7;
    auto migrated = AssemblyDocument::fromJson(old.dump(), LoadOptions{});
    ASSERT_TRUE(migrated.ok()) << migrated.error().message;
    EXPECT_TRUE(migrated.value().report.migrated);
    EXPECT_EQ(migrated.value().report.fileVersion, 7);
    EXPECT_TRUE(migrated.value().document.sensors().empty());
    EXPECT_EQ(migrated.value().document.visualization(), VisualizationSettings{});
    // Without sensors and settings the file has neither field.
    Spheres plain;
    EXPECT_FALSE(nlohmann::json::parse(plain.doc.toJson().value()).contains("sensors"));
    EXPECT_FALSE(nlohmann::json::parse(plain.doc.toJson().value()).contains("visualization"));
    // Corrupted fields are ParseError.
    nlohmann::json broken = j;
    broken["sensors"][0]["kind"] = "volume";
    EXPECT_EQ(AssemblyDocument::fromJson(broken.dump(), LoadOptions{}).error().code, ErrorCode::ParseError);
    broken = j;
    broken["sensors"][0]["threshold"] = nullptr;
    EXPECT_EQ(AssemblyDocument::fromJson(broken.dump(), LoadOptions{}).error().code, ErrorCode::ParseError);
    broken = j;
    broken["visualization"]["mode"] = "sparkle";
    EXPECT_EQ(AssemblyDocument::fromJson(broken.dump(), LoadOptions{}).error().code, ErrorCode::ParseError);
    // A newer file is Unsupported.
    broken = j;
    broken["version"] = AssemblyDocument::kFormatVersion + 1;
    EXPECT_EQ(AssemblyDocument::fromJson(broken.dump(), LoadOptions{}).error().code, ErrorCode::Unsupported);

    // A sensor whose component was removed survives a save as a dangling one.
    ASSERT_TRUE(s.doc.removeOccurrence(s.b).ok());
    auto dangling = AssemblyDocument::fromJson(s.doc.toJson().value(), LoadOptions{});
    ASSERT_TRUE(dangling.ok()) << dangling.error().message;
    EXPECT_EQ(evaluateSensors(dangling.value().document).value().sensors[0].status, SensorStatus::Dangling);
}

TEST(AssemblySensors, HistoryUndoesAndRedoesSensorEdits) {
    Spheres s;
    AssemblyHistory history(std::move(s.doc));
    AssemblySensor x = clearanceSensor(s, SensorCondition::Less, 2.0);
    ASSERT_TRUE(history.apply("Add sensor", [&](AssemblyDocument& d) {
                    auto r = d.addSensor(x);
                    return r.ok() ? Status(std::monostate{}) : Status(r.error());
                }).ok());
    ASSERT_EQ(history.document().sensors().size(), 1u);
    ASSERT_TRUE(history.apply("Remove sensor", [&](AssemblyDocument& d) { return d.removeSensor("Sensor001"); }).ok());
    EXPECT_TRUE(history.document().sensors().empty());
    ASSERT_TRUE(history.undo().ok());
    ASSERT_EQ(history.document().sensors().size(), 1u);
    EXPECT_EQ(history.document().sensors()[0].threshold, 2.0);
    ASSERT_TRUE(history.undo().ok());
    EXPECT_TRUE(history.document().sensors().empty());
    ASSERT_TRUE(history.redo().ok());
    EXPECT_EQ(history.document().sensors().size(), 1u);
}
