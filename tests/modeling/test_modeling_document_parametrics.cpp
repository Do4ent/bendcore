// Parametrization level 2 (docs/modeling/EXPRESSIONS.md): conditions in feature parameters,
// measure variables (mass against rho * V of an analytic solid, distance, cycles with the chain
// of the cycle), rules (assert), project variables shared by two parts, files of v12 and old
// files with expressions.

#include "modeling_document_test_util.hpp"

#include <nlohmann/json.hpp>

#include <cstdio>
#include <filesystem>

using namespace bendcore::modeling;
using namespace bendcore::modeling::testutil;
using nlohmann::json;

namespace {

constexpr double kL = 40, kW = 30, kH = 20;  // mm
constexpr double kSteel = 7850.0;            // kg/m^3

// Box 40 x 30 x 20 with variables L, W, H; steel density.
PartDocument boxDocument() {
    PartDocument doc(partRegistry());
    setVar(doc, "L", kL);
    setVar(doc, "W", kW);
    setVar(doc, "H", kH);
    add(doc, {"Box", "Box", "", {{"length", "L"}, {"width", "W"}, {"height", "H"}}, {}, {}, false});
    DocumentProperties p;
    p.density = kSteel;
    EXPECT_TRUE(doc.setProperties(p).ok());
    EXPECT_TRUE(doc.rebuild().failed.empty());
    return doc;
}

// Fillet of the top-front edge (along X at y = 0, z = H) with radius expression `radius`.
std::string addFillet(PartDocument& doc, const std::string& radius, double h = kH) {
    const NamedShape s = doc.finalShape();
    TopoReference edge = refTo(s, singleLine(s.shape(), 0, 0, h));
    return add(doc, {"Fillet", "Fillet", "", {{"radius", radius}}, {{"edges", {edge}}}, {}, false});
}

double value(const PartDocument& doc, const std::string& name) {
    auto v = doc.variableValue(name);
    EXPECT_TRUE(v.ok()) << name << ": " << (v.ok() ? "" : v.error().message);
    return v.ok() ? v.value() : std::nan("");
}

MeasureVariable measure(const std::string& name, MeasureQuantity q, const std::string& after = "") {
    MeasureVariable m;
    m.name = name;
    m.quantity = q;
    m.after = after;
    return m;
}

}  // namespace

// ---------------------------------------------------------------- conditions in parameters

TEST(Parametrics, ConditionalParameterSelectsRadius) {
    PartDocument doc = boxDocument();
    ASSERT_TRUE(doc.setVariable("t", "if(W > 25 and H >= 20, 3, 1)").ok());
    addFillet(doc, "t");
    ASSERT_TRUE(doc.rebuild().failed.empty());
    EXPECT_NEAR(volume(doc.finalShape().shape()), kL * kW * kH - filletLoss(3, kL), 1e-6);
    setVar(doc, "H", 18);  // condition false: radius 1
    ASSERT_TRUE(doc.rebuild().failed.empty());
    EXPECT_NEAR(volume(doc.finalShape().shape()), kL * kW * 18 - filletLoss(1, kL), 1e-6);
}

// ---------------------------------------------------------------- measure variables

TEST(Parametrics, MassVolumeAreaAgainstAnalyticBox) {
    PartDocument doc = boxDocument();
    ASSERT_TRUE(doc.setMeasureVariable(measure("mass", MeasureQuantity::Mass)).ok());
    ASSERT_TRUE(doc.setMeasureVariable(measure("vol", MeasureQuantity::Volume)).ok());
    ASSERT_TRUE(doc.setMeasureVariable(measure("area", MeasureQuantity::Area)).ok());
    ASSERT_TRUE(doc.rebuild().rulesOk());
    const double volumeMm3 = kL * kW * kH;                     // 24000
    const double rho = kSteel * 1e-9;                          // kg/mm^3
    EXPECT_NEAR(value(doc, "vol"), volumeMm3, 1e-6);
    EXPECT_NEAR(value(doc, "mass"), rho * volumeMm3, 1e-9);    // 0.1884 kg
    EXPECT_NEAR(value(doc, "mass"), 0.1884, 1e-9);
    EXPECT_NEAR(value(doc, "area"), 2 * (kL * kW + kL * kH + kW * kH), 1e-6);
    const auto list = doc.measureVariables();
    ASSERT_EQ(list.size(), 3u);
    EXPECT_EQ(list[0].unit, "kg");
    EXPECT_EQ(list[0].measuredAfter, "Box");
    // Mass follows the dimensions and the density.
    setVar(doc, "W", 50);
    DocumentProperties p = doc.properties();
    p.density = 2700.0;
    ASSERT_TRUE(doc.setProperties(p).ok());
    doc.rebuild();
    EXPECT_NEAR(value(doc, "mass"), 2700.0 * 1e-9 * kL * 50 * kH, 1e-9);
}

TEST(Parametrics, MassWithoutDensityIsDiagnosed) {
    PartDocument doc(partRegistry());
    add(doc, {"Box", "Box", "", {{"length", "10"}, {"width", "10"}, {"height", "10"}}, {}, {}, false});
    ASSERT_TRUE(doc.setMeasureVariable(measure("mass", MeasureQuantity::Mass)).ok());
    doc.rebuild();
    auto v = doc.variableValue("mass");
    ASSERT_FALSE(v.ok());
    EXPECT_NE(v.error().message.find("density"), std::string::npos) << v.error().message;
    // Library material brings its density.
    DocumentProperties p;
    p.material = "steel_s235";
    ASSERT_TRUE(doc.setProperties(p).ok());
    doc.rebuild();
    EXPECT_GT(value(doc, "mass"), 0.0);
}

TEST(Parametrics, MeasureDrivesLaterFeature) {
    PartDocument doc = boxDocument();
    ASSERT_TRUE(doc.setMeasureVariable(measure("m0", MeasureQuantity::Mass, "Box")).ok());
    ASSERT_TRUE(doc.setVariable("r", "if(m0 > 0.2, 3, 1)").ok());
    addFillet(doc, "r");
    RebuildReport rep = doc.rebuild();
    EXPECT_TRUE(rep.failed.empty()) << (rep.failed.empty() ? "" : messages(info(doc, rep.failed[0])));
    // 0.1884 kg is below 0.2: radius 1.
    EXPECT_NEAR(value(doc, "r"), 1.0, 1e-12);
    EXPECT_NEAR(volume(doc.finalShape().shape()), kL * kW * kH - filletLoss(1, kL), 1e-6);
    // Denser material: 10000 kg/m^3 gives 0.24 kg, radius 3.
    DocumentProperties p = doc.properties();
    p.density = 10000.0;
    ASSERT_TRUE(doc.setProperties(p).ok());
    rep = doc.rebuild();
    EXPECT_TRUE(rep.failed.empty());
    EXPECT_NEAR(value(doc, "m0"), 0.24, 1e-12);
    EXPECT_NEAR(volume(doc.finalShape().shape()), kL * kW * kH - filletLoss(3, kL), 1e-6);
}

TEST(Parametrics, DistanceBetweenNamedFaces) {
    PartDocument doc = boxDocument();
    const NamedShape s = doc.finalShape();
    MeasureVariable m = measure("gap", MeasureQuantity::Distance, "Box");
    m.a = refTo(s, planarFace(s.shape(), gp_Dir(0, -1, 0), 0));
    m.b = refTo(s, planarFace(s.shape(), gp_Dir(0, 1, 0), kW));
    ASSERT_TRUE(doc.setMeasureVariable(m).ok());
    doc.rebuild();
    EXPECT_NEAR(value(doc, "gap"), kW, 1e-9);
    setVar(doc, "W", 45);
    doc.rebuild();
    EXPECT_NEAR(value(doc, "gap"), 45.0, 1e-9) << "the references follow the faces";
    // Used by a later feature: the length of the second box follows the gap.
    add(doc, {"Box", "Box2", "", {{"length", "gap"}, {"width", "5"}, {"height", "5"}}, {}, {}, false});
    doc.rebuild();
    const FeatureInfo box2 = info(doc, "Box2");
    ASSERT_TRUE(box2.values.count("length")) << messages(box2);
    EXPECT_NEAR(box2.values.at("length"), 45.0, 1e-9) << "the parameter reads the measured distance";
}

TEST(Parametrics, MeasureErrors) {
    PartDocument doc = boxDocument();
    EXPECT_FALSE(doc.setMeasureVariable(measure("1x", MeasureQuantity::Mass)).ok());
    EXPECT_FALSE(doc.setMeasureVariable(measure("and", MeasureQuantity::Mass)).ok());
    EXPECT_FALSE(doc.setMeasureVariable(measure("L", MeasureQuantity::Mass)).ok()) << "name of a variable";
    EXPECT_FALSE(doc.setMeasureVariable(measure("m", MeasureQuantity::Mass, "NoSuchFeature")).ok());
    EXPECT_FALSE(doc.setMeasureVariable(measure("d", MeasureQuantity::Distance, "Box")).ok()) << "needs two elements";
    ASSERT_TRUE(doc.setMeasureVariable(measure("m", MeasureQuantity::Mass)).ok());
    auto st = doc.setVariable("m", "1");
    ASSERT_FALSE(st.ok());
    EXPECT_NE(st.error().message.find("measure variable"), std::string::npos);
    EXPECT_FALSE(doc.removeMeasureVariable("zzz").ok());
    ASSERT_TRUE(doc.removeMeasureVariable("m").ok());
    EXPECT_TRUE(doc.measureVariables().empty());
}

// A measure that depends on the operation it drives is a cycle: diagnosed with the chain.
TEST(Parametrics, MeasureCycleIsDiagnosedWithChain) {
    PartDocument doc = boxDocument();
    // The box measures itself: height = mass of the box.
    ASSERT_TRUE(doc.setMeasureVariable(measure("selfMass", MeasureQuantity::Mass, "Box")).ok());
    ASSERT_TRUE(doc.setParameter("Box", "height", "selfMass * 100").ok());
    RebuildReport rep = doc.rebuild();
    ASSERT_EQ(rep.failed.size(), 1u);
    EXPECT_EQ(rep.failed[0], "Box");
    const std::string msg = messages(info(doc, "Box"));
    EXPECT_NE(msg.find("cyclic dependency"), std::string::npos) << msg;
    EXPECT_NE(msg.find("feature 'Box' -> measurement 'selfMass'"), std::string::npos) << msg;
    EXPECT_NE(msg.find("-> feature 'Box'"), std::string::npos) << msg;
    ASSERT_TRUE(doc.setParameter("Box", "height", "H").ok());
    EXPECT_TRUE(doc.rebuild().failed.empty());
}

TEST(Parametrics, CycleThroughVariableAndLaterMeasure) {
    PartDocument doc = boxDocument();
    // The fillet is measured on the final shape and also takes its radius from that measure.
    ASSERT_TRUE(doc.setMeasureVariable(measure("finalMass", MeasureQuantity::Mass)).ok());
    ASSERT_TRUE(doc.setVariable("k", "finalMass * 10 + 1").ok());
    addFillet(doc, "k");
    RebuildReport rep = doc.rebuild();
    ASSERT_EQ(rep.failed.size(), 1u);
    EXPECT_EQ(rep.failed[0], "Fillet");
    const std::string msg = messages(info(doc, "Fillet"));
    EXPECT_NE(msg.find("cyclic dependency feature 'Fillet' -> variable 'k' -> measurement 'finalMass'"), std::string::npos) << msg;
    EXPECT_NE(msg.find("-> feature 'Fillet'"), std::string::npos) << msg;
    // Other variables of the document still evaluate.
    EXPECT_NEAR(value(doc, "W"), kW, 0);
    // A measure placed before the fillet breaks the cycle.
    ASSERT_TRUE(doc.setMeasureVariable(measure("finalMass", MeasureQuantity::Mass, "Box")).ok());
    EXPECT_TRUE(doc.rebuild().failed.empty());
    EXPECT_NEAR(value(doc, "k"), 0.1884 * 10 + 1, 1e-9);
}

TEST(Parametrics, MeasureDanglingAfterFeatureRemoved) {
    PartDocument doc = boxDocument();
    ASSERT_TRUE(doc.setMeasureVariable(measure("m0", MeasureQuantity::Volume, "Box")).ok());
    addFillet(doc, "1");
    ASSERT_TRUE(doc.removeFeature("Fillet").ok());
    doc.rebuild();
    EXPECT_NEAR(value(doc, "m0"), kL * kW * kH, 1e-6);
    // Rollback before the measured feature.
    ASSERT_TRUE(doc.setRollback(0).ok());
    doc.rebuild();
    auto v = doc.variableValue("m0");
    ASSERT_FALSE(v.ok());
    EXPECT_NE(v.error().message.find("rolled back"), std::string::npos) << v.error().message;
}

// ---------------------------------------------------------------- rules

TEST(Parametrics, RuleViolationRefusesRebuild) {
    PartDocument doc = boxDocument();
    ParameterRule r;
    r.id = "MinHeight";
    r.condition = "H >= 15 and W <= 100";
    r.message = "Высота не менее 15 мм";
    r.messageEn = "Height must be at least 15 mm";
    ASSERT_TRUE(doc.setRule(r).ok());
    RebuildReport rep = doc.rebuild();
    EXPECT_TRUE(rep.rulesOk());
    EXPECT_TRUE(rep.violations.empty());
    EXPECT_TRUE(doc.rulesSatisfied());
    ASSERT_EQ(doc.rules().size(), 1u);
    EXPECT_TRUE(doc.rules()[0].satisfied);

    setVar(doc, "H", 12);
    rep = doc.rebuild();
    EXPECT_FALSE(rep.rulesOk());
    ASSERT_EQ(rep.violations.size(), 1u);
    const RuleViolation& v = rep.violations[0];
    EXPECT_EQ(v.id, "MinHeight");
    EXPECT_EQ(v.message, "Высота не менее 15 мм");
    EXPECT_EQ(v.messageEn, "Height must be at least 15 mm");
    EXPECT_NE(v.detail.find("H = 12"), std::string::npos) << v.detail;
    EXPECT_NE(v.text.find("rule 'MinHeight' violated: Height must be at least 15 mm"), std::string::npos) << v.text;
    EXPECT_FALSE(doc.rulesSatisfied());
    EXPECT_FALSE(doc.rules()[0].satisfied);
    // The model stays built; undo of the edit restores a satisfied document.
    EXPECT_FALSE(doc.finalShape().isNull());
    ASSERT_TRUE(doc.undo().ok());
    EXPECT_TRUE(doc.rulesSatisfied());
    ASSERT_TRUE(doc.redo().ok());
    EXPECT_FALSE(doc.rulesSatisfied());
}

TEST(Parametrics, RuleOnMeasureAndWarningSeverity) {
    PartDocument doc = boxDocument();
    ASSERT_TRUE(doc.setMeasureVariable(measure("mass", MeasureQuantity::Mass)).ok());
    ParameterRule limit;
    limit.id = "MassLimit";
    limit.condition = "mass < 0.15";  // the box is 0.1884 kg
    limit.message = "Масса больше 0,15 кг";
    limit.messageEn = "Mass above 0.15 kg";
    ASSERT_TRUE(doc.setRule(limit).ok());
    ParameterRule soft = limit;
    soft.id = "MassSoft";
    soft.condition = "mass < 0.3";
    ASSERT_TRUE(doc.setRule(soft).ok());
    ParameterRule note = limit;
    note.id = "MassNote";
    note.condition = "mass < 0.1";
    note.severity = RuleSeverity::Warning;
    ASSERT_TRUE(doc.setRule(note).ok());
    RebuildReport rep = doc.rebuild();
    EXPECT_FALSE(rep.rulesOk());
    ASSERT_EQ(rep.violations.size(), 2u);
    EXPECT_EQ(rep.violations[0].id, "MassLimit");
    EXPECT_EQ(rep.violations[0].severity, RuleSeverity::Error);
    EXPECT_NE(rep.violations[0].detail.find("mass = 0.1884"), std::string::npos) << rep.violations[0].detail;
    EXPECT_EQ(rep.violations[1].id, "MassNote");
    EXPECT_EQ(rep.violations[1].severity, RuleSeverity::Warning);
    // Only the warning left: the rebuild is accepted.
    ASSERT_TRUE(doc.removeRule("MassLimit").ok());
    rep = doc.rebuild();
    EXPECT_TRUE(rep.rulesOk());
    EXPECT_EQ(rep.violations.size(), 1u);
    EXPECT_TRUE(doc.rulesSatisfied());
}

TEST(Parametrics, RuleWithBrokenConditionIsAViolation) {
    PartDocument doc = boxDocument();
    ParameterRule r;
    r.id = "Bad";
    r.condition = "nosuch > 1";
    ASSERT_TRUE(doc.setRule(r).ok()) << "unknown names are found at the rebuild";
    RebuildReport rep = doc.rebuild();
    ASSERT_EQ(rep.violations.size(), 1u);
    EXPECT_NE(rep.violations[0].detail.find("unknown variable 'nosuch'"), std::string::npos) << rep.violations[0].detail;
    // Syntax errors are refused at once.
    ParameterRule syn;
    syn.id = "Syn";
    syn.condition = "1 < 2 < 3";
    EXPECT_FALSE(doc.setRule(syn).ok());
    syn.condition = "if(1, 2)";
    EXPECT_FALSE(doc.setRule(syn).ok());
    syn.id = "";
    syn.condition = "1";
    EXPECT_FALSE(doc.setRule(syn).ok());
    EXPECT_FALSE(doc.removeRule("none").ok());
}

TEST(Parametrics, ConfigurationCheckReportsRules) {
    PartDocument doc = boxDocument();
    ParameterRule r;
    r.id = "Thin";
    r.condition = "H >= 15";
    r.message = "Слишком низкая";
    r.messageEn = "Too low";
    ASSERT_TRUE(doc.setRule(r).ok());
    ConfigurationTable t;
    t.columns = {{ConfigurationColumnKind::Variable, "H"}};
    t.rows = {{"-01", "Low", {"10"}}, {"-02", "High", {"25"}}};
    ASSERT_TRUE(doc.setConfigurationTable(t).ok());
    const auto checks = doc.checkConfigurations();
    ASSERT_EQ(checks.size(), 2u);
    EXPECT_FALSE(checks[0].ok);
    ASSERT_FALSE(checks[0].problems.empty());
    EXPECT_NE(checks[0].problems[0].find("rule 'Thin' violated"), std::string::npos) << checks[0].problems[0];
    EXPECT_TRUE(checks[1].ok);
}

// ---------------------------------------------------------------- project variables

namespace {

ProjectVariablesFile standardSet() {
    ProjectVariablesFile f;
    f.name = "Standard";
    EXPECT_TRUE(f.set("T", "3", "wall thickness").ok());
    EXPECT_TRUE(f.set("Hh", "T * 2 + if(T > 4, 1, 0)").ok());
    return f;
}

PartDocument partOnProject(double length) {
    PartDocument doc(partRegistry());
    add(doc, {"Box", "Box", "", {{"length", num(length)}, {"width", "T"}, {"height", "Hh"}}, {}, {}, false});
    return doc;
}

}  // namespace

TEST(Parametrics, ProjectVariablesAreSharedAndUpdated) {
    ProjectVariablesRegistry registry;
    auto rev = registry.publish(standardSet());
    ASSERT_TRUE(rev.ok()) << rev.error().message;
    EXPECT_EQ(rev.value(), 1u);

    PartDocument a = partOnProject(40), b = partOnProject(25);
    ASSERT_TRUE(a.attachProjectVariables(*registry.find("Standard"), "Standard").ok());
    ASSERT_TRUE(b.attachProjectVariables(*registry.find("Standard"), "Standard").ok());
    EXPECT_TRUE(a.rebuild().failed.empty());
    EXPECT_TRUE(b.rebuild().failed.empty());
    EXPECT_NEAR(volume(a.finalShape().shape()), 40 * 3 * 6, 1e-6);  // T = 3, Hh = 6
    EXPECT_NEAR(volume(b.finalShape().shape()), 25 * 3 * 6, 1e-6);
    EXPECT_NEAR(value(a, "Hh"), 6, 0);
    const auto states = a.projectVariableValues();
    ASSERT_EQ(states.size(), 2u);
    EXPECT_EQ(states[0].entry.variable.comment, "wall thickness");
    EXPECT_NEAR(*states[1].entry.value, 6, 0);

    // The set changes: both parts follow after sync.
    ProjectVariablesFile changed = *registry.find("Standard");
    ASSERT_TRUE(changed.set("T", "5").ok());
    rev = registry.publish(changed);
    ASSERT_TRUE(rev.ok());
    EXPECT_EQ(rev.value(), 2u);
    // Publishing the same content again keeps the revision.
    EXPECT_EQ(registry.publish(changed).value(), 2u);
    for (PartDocument* d : {&a, &b}) {
        auto sync = registry.sync(*d);
        ASSERT_TRUE(sync.ok()) << sync.error().message;
        EXPECT_TRUE(sync.value());
        EXPECT_TRUE(d->rebuild().failed.empty());
        EXPECT_FALSE(registry.sync(*d).value()) << "second sync changes nothing";
    }
    EXPECT_NEAR(volume(a.finalShape().shape()), 40 * 5 * 11, 1e-6);  // T = 5, Hh = 10 + 1
    EXPECT_NEAR(volume(b.finalShape().shape()), 25 * 5 * 11, 1e-6);
    // The update is one undo entry.
    ASSERT_TRUE(a.undo().ok());
    EXPECT_NEAR(volume(a.finalShape().shape()), 40 * 3 * 6, 1e-6);
}

TEST(Parametrics, LocalVariableOverridesProjectVariable) {
    PartDocument doc = partOnProject(40);
    ASSERT_TRUE(doc.attachProjectVariables(standardSet(), "Standard").ok());
    ASSERT_TRUE(doc.setVariable("T", "4").ok());
    ASSERT_TRUE(doc.rebuild().failed.empty());
    EXPECT_NEAR(value(doc, "T"), 4, 0);
    EXPECT_NEAR(value(doc, "Hh"), 8, 0) << "the project expression sees the local T";
    const auto states = doc.projectVariableValues();
    ASSERT_EQ(states.size(), 2u);
    EXPECT_TRUE(states[0].overridden);
    EXPECT_FALSE(states[1].overridden);
}

TEST(Parametrics, ProjectVariablesErrors) {
    ProjectVariablesFile cyc;
    cyc.name = "Cyc";
    ASSERT_TRUE(cyc.set("a", "b + 1").ok());
    ASSERT_TRUE(cyc.set("b", "a + 1").ok());
    EXPECT_FALSE(cyc.validate().ok());
    ProjectVariablesRegistry registry;
    auto pub = registry.publish(cyc);
    ASSERT_FALSE(pub.ok());
    EXPECT_NE(pub.error().message.find("cyclic dependency"), std::string::npos) << pub.error().message;
    PartDocument doc = partOnProject(10);
    EXPECT_FALSE(doc.attachProjectVariables(cyc, "Cyc").ok());
    ProjectVariablesFile unknown;
    unknown.name = "U";
    ASSERT_TRUE(unknown.set("a", "zzz * 2").ok());
    EXPECT_FALSE(unknown.validate().ok());
    EXPECT_FALSE(unknown.set("1bad", "1").ok());
    EXPECT_FALSE(unknown.set("or", "1").ok());
    EXPECT_FALSE(unknown.set("ok", "1 +").ok());
    // A name used by a measure variable is refused.
    ASSERT_TRUE(doc.setMeasureVariable(measure("T", MeasureQuantity::Volume)).ok());
    EXPECT_FALSE(doc.attachProjectVariables(standardSet(), "Standard").ok());
    EXPECT_FALSE(doc.detachProjectVariables().ok());
    EXPECT_FALSE(doc.syncProjectVariables(standardSet()).ok());
}

TEST(Parametrics, ProjectVariablesFileOnDisk) {
    const auto path = (std::filesystem::temp_directory_path() / "bendcore_parametrics_vars.json").string();
    ProjectVariablesFile f = standardSet();
    f.revision = 7;
    ASSERT_TRUE(writeProjectVariablesFile(path, f).ok());
    auto back = readProjectVariablesFile(path);
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_TRUE(back.value().sameContent(f));
    EXPECT_EQ(back.value().revision, 7u);
    EXPECT_EQ(back.value().name, "Standard");
    std::filesystem::remove(path);
    EXPECT_EQ(readProjectVariablesFile(path).error().code, bendcore::kernel::ErrorCode::IoError);
    EXPECT_EQ(ProjectVariablesFile::fromJson("{").error().code, bendcore::kernel::ErrorCode::ParseError);
    EXPECT_EQ(ProjectVariablesFile::fromJson("{\"format\":\"other\"}").error().code, bendcore::kernel::ErrorCode::ParseError);
    json newer = json::parse(f.toJson());
    newer["version"] = ProjectVariablesFile::kFormatVersion + 1;
    EXPECT_EQ(ProjectVariablesFile::fromJson(newer.dump()).error().code, bendcore::kernel::ErrorCode::Unsupported);
    json dup = json::parse(f.toJson());
    dup["variables"].push_back(dup["variables"][0]);
    EXPECT_EQ(ProjectVariablesFile::fromJson(dup.dump()).error().code, bendcore::kernel::ErrorCode::InvalidInput);
}

TEST(Parametrics, ConfigurationColumnOnProjectVariable) {
    PartDocument doc = partOnProject(40);
    ASSERT_TRUE(doc.attachProjectVariables(standardSet(), "Standard").ok());
    ConfigurationTable t;
    t.columns = {{ConfigurationColumnKind::Variable, "T"}};
    t.rows = {{"-01", "Thick", {"4"}}};
    ASSERT_TRUE(doc.setConfigurationTable(t).ok());
    ASSERT_TRUE(doc.activateConfiguration("-01").ok());
    ASSERT_TRUE(doc.rebuild().failed.empty());
    EXPECT_NEAR(volume(doc.finalShape().shape()), 40 * 4 * 8, 1e-6);
    // Detaching removes the column of a variable that no longer exists.
    ASSERT_TRUE(doc.activateConfiguration("").ok());
    ASSERT_TRUE(doc.detachProjectVariables().ok());
    EXPECT_TRUE(doc.configurationTable().columns.empty());
}

// ---------------------------------------------------------------- files

TEST(Parametrics, FileRoundTripV10) {
    PartDocument doc = boxDocument();
    ASSERT_TRUE(doc.setMeasureVariable(measure("mass", MeasureQuantity::Mass, "Box")).ok());
    const NamedShape s = doc.finalShape();
    MeasureVariable gap = measure("gap", MeasureQuantity::Distance, "Box");
    gap.a = refTo(s, planarFace(s.shape(), gp_Dir(0, -1, 0), 0));
    gap.b = refTo(s, planarFace(s.shape(), gp_Dir(0, 1, 0), kW));
    ASSERT_TRUE(doc.setMeasureVariable(gap).ok());
    ParameterRule r;
    r.id = "Light";
    r.condition = "mass < 0.1";
    r.message = "Тяжёлая";
    r.messageEn = "Heavy";
    ASSERT_TRUE(doc.setRule(r).ok());
    ASSERT_TRUE(doc.attachProjectVariables(standardSet(), "Standard").ok());
    ASSERT_TRUE(doc.setVariable("local", "Hh + gap").ok());
    const RebuildReport before = doc.rebuild();
    ASSERT_EQ(before.violations.size(), 1u);

    auto text = doc.toJson();
    ASSERT_TRUE(text.ok()) << text.error().message;
    EXPECT_EQ(json::parse(text.value()).at("version").get<int>(), 12);
    RebuildReport report;
    auto back = PartDocument::fromJson(text.value(), partRegistry(), &report);
    ASSERT_TRUE(back.ok()) << back.error().message;
    PartDocument& d = back.value();
    EXPECT_EQ(report.violations.size(), 1u);
    EXPECT_EQ(report.violations[0].id, "Light");
    EXPECT_EQ(report.violations[0].message, "Тяжёлая");
    EXPECT_NEAR(volume(d.finalShape().shape()), kL * kW * kH, 1e-6);
    EXPECT_NEAR(value(d, "mass"), 0.1884, 1e-9);
    EXPECT_NEAR(value(d, "gap"), kW, 1e-9);
    EXPECT_NEAR(value(d, "local"), 6 + kW, 1e-9);
    ASSERT_TRUE(d.projectVariables().has_value());
    EXPECT_EQ(d.projectVariables()->source, "Standard");
    EXPECT_EQ(d.projectVariables()->file.variables.size(), 2u);
    ASSERT_EQ(d.measureVariables().size(), 2u);
    EXPECT_EQ(d.measureVariables()[1].def.quantity, MeasureQuantity::Distance);
    // Saved again: the same text.
    auto text2 = d.toJson();
    ASSERT_TRUE(text2.ok());
    EXPECT_EQ(text2.value(), text.value());
}

TEST(Parametrics, SmallestVersionAndNewerFileRefused) {
    PartDocument plain = boxDocument();
    auto text = plain.toJson();
    ASSERT_TRUE(text.ok());
    EXPECT_LE(json::parse(text.value()).at("version").get<int>(), 3) << "no level 2 content: the old version";
    json j = json::parse(text.value());
    j["version"] = PartDocument::kFormatVersion + 1;
    auto future = PartDocument::fromJson(j.dump(), partRegistry());
    ASSERT_FALSE(future.ok());
    EXPECT_EQ(future.error().code, bendcore::kernel::ErrorCode::Unsupported);
    EXPECT_NE(future.error().message.find(std::to_string(PartDocument::kFormatVersion + 1)), std::string::npos);
    // A rule alone makes the file v12.
    ParameterRule r;
    r.id = "R";
    r.condition = "1";
    ASSERT_TRUE(plain.setRule(r).ok());
    EXPECT_EQ(json::parse(plain.toJson().value()).at("version").get<int>(), 12);
}

// A file written before level 2 (version 3, expressions with $names, sqrt, min, max) reads and
// evaluates as before.
TEST(Parametrics, OldFileWithExpressionsReads) {
    const std::string old = R"JSON({
 "format": "bendcore-part", "version": 3,
 "variables": [{"name": "a", "expression": "16"},
               {"name": "b", "expression": "sqrt($a) + max(2, 3) * 2"},
               {"name": "c", "expression": "-(a - 20) + 2^3"}],
 "rollback": null,
 "features": [{"id": "Box", "type": "Box", "label": "", "suppressed": false,
               "parameters": {"length": "b*5", "width": "a", "height": "min(a, 10) + floor(c / 5)"},
               "options": {}, "references": {}, "links": {}}]})JSON";
    RebuildReport report;
    auto doc = PartDocument::fromJson(old, partRegistry(), &report);
    ASSERT_TRUE(doc.ok()) << doc.error().message;
    EXPECT_TRUE(report.failed.empty());
    EXPECT_TRUE(report.rulesOk());
    EXPECT_NEAR(value(doc.value(), "b"), 10, 1e-12);   // 4 + 3 * 2
    EXPECT_NEAR(value(doc.value(), "c"), 12, 1e-12);   // 4 + 8
    EXPECT_NEAR(volume(doc.value().finalShape().shape()), 50 * 16 * (10 + 2), 1e-6);
}
