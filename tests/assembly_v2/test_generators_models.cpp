// Models of the engineering generators: parts, mates (residuals and degrees of freedom), dimensions
// of the geometry against formulas, rebuild on a parameter change, the file (format v25).

#include <bendcore/assembly_v2/generators.hpp>

#include "assembly_document_helpers.hpp"

#include <BRepAlgoAPI_Common.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <gp_Quaternion.hxx>
#include <gp_Trsf.hxx>
#include <nlohmann/json.hpp>

#include <chrono>
#include <iostream>

namespace g = bendcore::assembly_v2::generators;
namespace a = bendcore::assembly_v2;
using g::GeneratorKind;
using nlohmann::json;
using bendcore::assembly_v2::testing::kPi;

namespace {

double volumeOf(const TopoDS_Shape& shape) {
    GProp_GProps props;
    BRepGProp::VolumeProperties(shape, props);
    return props.Mass();
}

struct Made {
    a::AssemblyDocument doc{"Test"};
    a::GeneratorId id = 0;
    a::DefinitionId sub = 0;

    const a::Definition& subassembly() const { return doc.definition(sub); }
    const a::Occurrence* part(const std::string& name) const {
        for (const a::Occurrence& o : subassembly().occurrences)
            if (o.name == name) return &o;
        return nullptr;
    }
    const a::Definition& definitionOf(const std::string& name) const { return doc.definition(part(name)->definition); }
    Bnd_Box box(const std::string& name) const {
        Bnd_Box b;
        BRepBndLib::AddOptimal(definitionOf(name).shape, b, false, false);
        return b;
    }
    // Solves the mates of the subassembly as they are; returns the report of its own document.
    a::DocumentSolveReport solve() const {
        auto s = doc.subassemblyDocument(sub);
        EXPECT_TRUE(s.ok()) << (s.ok() ? "" : s.error().message);
        a::AssemblyDocument d = std::move(s).value();
        std::vector<a::Transform> before;
        for (const a::Occurrence& o : d.definition(0).occurrences) before.push_back(o.placement);
        auto r = d.solve();
        EXPECT_TRUE(r.ok()) << (r.ok() ? "" : r.error().message);
        std::size_t i = 0;
        for (const a::Occurrence& o : d.definition(0).occurrences) {
            const a::Transform& was = before[i++];
            EXPECT_LT((o.placement.position - was.position).norm(), 1e-6) << o.name << " moved by the mates";
        }
        return r.ok() ? r.value() : a::DocumentSolveReport{};
    }
};

Made make(GeneratorKind kind, const json& params = json::object()) {
    Made m;
    const auto t0 = std::chrono::steady_clock::now();
    auto r = g::createGenerator(m.doc, kind, params.dump());
    std::cout << g::toString(kind) << ": "
              << std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() << " s\n";
    EXPECT_TRUE(r.ok()) << (r.ok() ? "" : r.error().message);
    if (!r.ok()) return m;
    m.id = r.value();
    const a::OccurrenceId occ = m.doc.generators().front().occurrence;
    m.sub = m.doc.findOccurrence(occ)->definition;
    return m;
}

// Library parts (fasteners, keys) carry no part document.
bool isFastener(const std::string& role) { return role == "Гайка" || role == "Болт" || role.rfind("Шайба под", 0) == 0 || role == "Пружина"; }

void expectValid(const Made& m) {
    for (const a::Occurrence& o : m.subassembly().occurrences) {
        const a::Definition& d = m.doc.definition(o.definition);
        EXPECT_GT(volumeOf(d.shape), 0.0) << o.name;
        EXPECT_TRUE(d.partDocument != nullptr || d.name.find("ГОСТ") != std::string::npos || d.name.find("ISO") != std::string::npos || o.name.rfind("Шпонка", 0) == 0 || isFastener(o.name))
            << o.name << " has no part document";
    }
}

}  // namespace

TEST(GeneratorsModels, ShaftWithKey) {
    Made m = make(GeneratorKind::Shaft, {{"steps", "30x40;40x100;30x40"}, {"grooves", "30,2,1.5"}, {"keyways", "70,40"}, {"chamfer", 1}});
    ASSERT_NE(m.id, 0u);
    expectValid(m);
    // Volume: cylinders minus the groove, the two chamfers and the keyway (b=12, t1=5 at d=40).
    const double cylinders = kPi / 4 * (30.0 * 30 * 40 + 40.0 * 40 * 100 + 30.0 * 30 * 40);
    const double groove = kPi * (15.0 * 15 - 13.5 * 13.5) * 2;
    const double chamfers = 2 * 2 * kPi * (15 - 1.0 / 3) * 0.5;  // Pappus: triangle 1x1
    // Keyway: segment of the circle above the floor x = 15, integrated over the width, stadium ends
    // computed numerically.
    double keyway = 0;
    const int n = 800;
    for (int i = 0; i < n; ++i) {
        const double y = -6 + 12.0 * (i + 0.5) / n;
        const double depth = std::sqrt(400 - y * y) - 15;
        const double length = 40 - 12 + 2 * std::sqrt(36 - y * y);
        keyway += depth * length * 12.0 / n;
    }
    EXPECT_NEAR(volumeOf(m.definitionOf("Вал").shape), cylinders - groove - chamfers - keyway, 1.0);
    const Bnd_Box b = m.box("Вал");
    double x0, y0, z0, x1, y1, z1;
    b.Get(x0, y0, z0, x1, y1, z1);
    EXPECT_NEAR(z1 - z0, 180, 1e-5);
    EXPECT_NEAR(x1 - x0, 40, 1e-5);
    ASSERT_NE(m.part("Шпонка 1"), nullptr);
    const auto report = m.solve();
    EXPECT_LT(report.residualNorm, 1e-8);
    EXPECT_EQ(report.totalDof, 0);
}

TEST(GeneratorsModels, VBeltDriveAndRebuild) {
    Made m = make(GeneratorKind::VBelt, {{"power", 4}});
    ASSERT_NE(m.id, 0u);
    expectValid(m);
    auto rep = g::generatorReport(m.doc, m.id);
    ASSERT_TRUE(rep.ok());
    const int belts = static_cast<int>(rep.value().value("belts"));
    ASSERT_GE(belts, 1);
    const double am = rep.value().value("centerDistance");
    ASSERT_NE(m.part("Шкив 2"), nullptr);
    EXPECT_NEAR(m.part("Шкив 2")->placement.position.x(), am, 1e-9);
    // Belt volume against Pappus: section area times the path of its centroid.
    const double gamma = std::asin(62.5 / am);
    const double pitchLength = 2 * am * std::cos(gamma) + kPi * 187.5 + 2 * gamma * 62.5;
    const double t = std::tan(18 * kPi / 180), up = 2.8, down = 5.2;
    const double top = 11 + 2 * up * t, bottom = 11 - 2 * down * t;
    const double area = (top + bottom) / 2 * 8;
    const double centroid = up - 8 * (top + 2 * bottom) / (3 * (top + bottom));  // outward from the pitch line
    EXPECT_NEAR(volumeOf(m.definitionOf("Ремень 1").shape), area * (pitchLength + 2 * kPi * centroid), 1e-2 * area);
    auto report = m.solve();
    EXPECT_LT(report.residualNorm, 1e-7);
    EXPECT_EQ(report.totalDof, 2);  // the second pulley: spin and orbit

    const a::OccurrenceId pulley = m.part("Шкив 2")->id;
    const std::size_t components = m.subassembly().occurrences.size();
    auto st = g::updateGenerator(m.doc, m.id, json{{"power", 9}, {"d2", 280}}.dump());
    ASSERT_TRUE(st.ok()) << st.error().message;
    rep = g::generatorReport(m.doc, m.id);
    const int more = static_cast<int>(rep.value().value("belts"));
    EXPECT_GT(more, belts);
    EXPECT_EQ(m.subassembly().occurrences.size(), components + static_cast<std::size_t>(more - belts));
    EXPECT_EQ(m.part("Шкив 2")->id, pulley) << "components keep their ids";
    double x0, y0, z0, x1, y1, z1;
    m.box("Шкив 2").Get(x0, y0, z0, x1, y1, z1);
    EXPECT_NEAR(x1 - x0, 280 + 2 * 3.3, 1e-5);
    EXPECT_LT(m.solve().residualNorm, 1e-7);
    // A refused change leaves the document as it was.
    const std::string before = m.doc.toJson().value();
    EXPECT_FALSE(g::updateGenerator(m.doc, m.id, json{{"d1", 20}}.dump()).ok());
    EXPECT_EQ(m.doc.toJson().value(), before);
}

TEST(GeneratorsModels, ChainDriveWithChainPattern) {
    Made m = make(GeneratorKind::Chain, {{"z1", 17}, {"z2", 25}, {"centerDistance", 250}});
    ASSERT_NE(m.id, 0u);
    expectValid(m);
    auto rep = g::generatorReport(m.doc, m.id);
    ASSERT_TRUE(rep.ok());
    const int links = static_cast<int>(rep.value().value("links"));
    auto sub = m.doc.subassemblyDocument(m.sub);
    ASSERT_TRUE(sub.ok());
    EXPECT_EQ(sub.value().patterns().size(), 2u);
    EXPECT_EQ(static_cast<int>(m.subassembly().occurrences.size()), links + 2);
    // Consecutive link centres are one pitch apart (chord against arc).
    std::vector<a::Vec3> centres;
    for (const a::Occurrence& o : m.subassembly().occurrences)
        if (o.name.rfind("Звёздочка", 0) != 0) centres.push_back(o.placement.position);
    ASSERT_EQ(static_cast<int>(centres.size()), links);
    for (const a::Vec3& c : centres) {
        double nearest = 1e9;
        for (const a::Vec3& d : centres)
            if ((c - d).norm() > 1e-6) nearest = std::min(nearest, (c - d).norm());
        EXPECT_NEAR(nearest, 12.7, 0.15);
    }
    const auto report = m.solve();
    EXPECT_LT(report.residualNorm, 1e-7);
    EXPECT_EQ(report.totalDof, 2);
    auto st = g::updateGenerator(m.doc, m.id, json{{"z1", 17}, {"z2", 25}, {"centerDistance", 300}}.dump());
    ASSERT_TRUE(st.ok()) << st.error().message;
    const int longer = static_cast<int>(g::generatorReport(m.doc, m.id).value().value("links"));
    EXPECT_GT(longer, links);
    EXPECT_EQ(static_cast<int>(m.subassembly().occurrences.size()), longer + 2);
}

TEST(GeneratorsModels, Spring) {
    Made m = make(GeneratorKind::Spring, {{"state", "working"}});
    ASSERT_NE(m.id, 0u);
    expectValid(m);
    // Library spring with closed ground ends, 8 working and 2 end coils, length H2 = 60: it spans 0..60
    // exactly, and its volume lies between the wire over 8 and over 10 turns of the mean circle.
    double x0, y0, z0, x1, y1, z1;
    m.box("Пружина").Get(x0, y0, z0, x1, y1, z1);
    EXPECT_NEAR(z0, 0.0, 1e-5);
    EXPECT_NEAR(z1, 60.0, 1e-5);
    const double turn = kPi * 4 * kPi * 32;  // wire area x mean circumference
    EXPECT_GT(volumeOf(m.definitionOf("Пружина").shape), 8 * turn);
    EXPECT_LT(volumeOf(m.definitionOf("Пружина").shape), 10 * turn);
    EXPECT_NEAR(m.part("Шайба верхняя")->placement.position.z(), 60, 1e-9);
    auto report = m.solve();
    EXPECT_LT(report.residualNorm, 1e-8);
    EXPECT_EQ(report.totalDof, 0);
    ASSERT_TRUE(g::updateGenerator(m.doc, m.id, json{{"state", "free"}}.dump()).ok());
    EXPECT_NEAR(m.part("Шайба верхняя")->placement.position.z(), 90, 1e-9);
    EXPECT_LT(m.solve().residualNorm, 1e-8);
}

TEST(GeneratorsModels, BoltedJoint) {
    for (const char* standard : {"iso", "gost"}) {
        Made m = make(GeneratorKind::BoltedJoint, {{"standard", standard}});
        ASSERT_NE(m.id, 0u);
        expectValid(m);
        EXPECT_EQ(m.subassembly().occurrences.size(), 6u);
        const double plate = 50.0 * 50 * 12 - kPi / 4 * 13.5 * 13.5 * 12;
        EXPECT_NEAR(volumeOf(m.definitionOf("Деталь 1").shape), plate, 1e-6);
        const auto report = m.solve();
        EXPECT_LT(report.residualNorm, 1e-8);
        EXPECT_EQ(report.totalDof, 0);
        auto st = g::updateGenerator(m.doc, m.id, json{{"standard", standard}, {"size", "16"}, {"t1", 20}}.dump());
        ASSERT_TRUE(st.ok()) << st.error().message;
        EXPECT_NEAR(m.part("Деталь 2")->placement.position.z(), 20, 1e-9);
        EXPECT_LT(m.solve().residualNorm, 1e-8);
    }
}

TEST(GeneratorsModels, ParametersAreStoredInTheFile) {
    Made m = make(GeneratorKind::Spring, {{"wire", 5}});
    ASSERT_NE(m.id, 0u);
    const std::string text = m.doc.toJson().value();
    const json j = json::parse(text);
    EXPECT_GE(j.at("version").get<int>(), 25);
    EXPECT_EQ(j.at("generators").at(0).at("params").at("wire").get<double>(), 5.0);
    auto loaded = a::AssemblyDocument::fromJson(text, {});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    a::AssemblyDocument doc = std::move(loaded.value().document);
    ASSERT_EQ(doc.generators().size(), 1u);
    // The B-rep text of the library spring is not byte-stable across a load, everything else is.
    auto withoutGeometry = [](json v) {
        for (json& d : v.at("definitions")) d.erase("brep");
        return v;
    };
    EXPECT_EQ(withoutGeometry(json::parse(doc.toJson().value())), withoutGeometry(j));
    ASSERT_TRUE(g::updateGenerator(doc, doc.generators()[0].id, json{{"wire", 4}}.dump()).ok());
    EXPECT_EQ(g::generatorReport(doc, doc.generators()[0].id).value().value("outerDiameter"), 36);
    // Removing the component removes the record.
    ASSERT_TRUE(doc.removeOccurrence(doc.generators()[0].occurrence).ok());
    EXPECT_TRUE(doc.generators().empty());
    EXPECT_FALSE(json::parse(doc.toJson().value()).contains("generators"));
}

namespace {

// Shape of a part placed in the subassembly, with an extra turn of `angle` about its own Z axis.
TopoDS_Shape placed(const Made& m, const std::string& role, double angle = 0.0) {
    const a::Occurrence* o = m.part(role);
    const a::Quat q = o->placement.rotation * a::Quat(Eigen::AngleAxisd(angle, a::Vec3::UnitZ()));
    gp_Trsf t;
    t.SetRotation(gp_Quaternion(q.x(), q.y(), q.z(), q.w()));
    t.SetTranslationPart(gp_Vec(o->placement.position.x(), o->placement.position.y(), o->placement.position.z()));
    return BRepBuilderAPI_Transform(m.definitionOf(role).shape, t, true).Shape();
}

double overlap(const Made& m, const std::string& first, double angle1, const std::string& second, double angle2) {
    const TopoDS_Shape common = BRepAlgoAPI_Common(placed(m, first, angle1), placed(m, second, angle2)).Shape();
    return common.IsNull() ? 0.0 : volumeOf(common);
}

double extent(const Bnd_Box& b, int axis) {
    double lo[3], hi[3];
    b.Get(lo[0], lo[1], lo[2], hi[0], hi[1], hi[2]);
    return hi[axis] - lo[axis];
}

// The mates hold as built, one rotation is left, and the drive turns without the teeth running into each other.
void expectDrive(const Made& m, const std::string& first, const std::string& second, double ratio, double sense, double limit, int samples = 4) {
    const auto report = m.solve();
    EXPECT_LT(report.residualNorm, 1e-6);
    EXPECT_EQ(report.totalDof, 1);
    for (int i = 0; i < samples; ++i) {
        const double turn = 0.1 * i;
        const double v = overlap(m, first, turn, second, sense * turn / ratio);
        std::cout << "overlap at " << turn << ": " << v << " mm3\n";
        EXPECT_LT(v, limit) << "turn " << turn;
    }
    EXPECT_GT(overlap(m, first, 0.2, second, -sense * 0.2 / ratio), 10 * limit) << "the wrong sense must collide";
}

// Width of a gear across two opposite teeth: the part turned so that the tooth at `phase` lies on +X.
double tipWidth(const Made& m, const std::string& role, double phase) {
    gp_Trsf t;
    t.SetRotation(gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)), -phase);
    Bnd_Box b;
    BRepBndLib::AddOptimal(BRepBuilderAPI_Transform(m.definitionOf(role).shape, t, true).Shape(), b, false, false);
    return extent(b, 0);
}

}  // namespace

TEST(GeneratorsModels, SpurPair) {
    Made m = make(GeneratorKind::SpurGear);
    ASSERT_NE(m.id, 0u);
    EXPECT_NEAR(extent(m.box("Шестерня"), 0), 66, 1e-4);
    EXPECT_NEAR(tipWidth(m, "Колесо", kPi + kPi / 60), 186, 1e-4);
    EXPECT_NEAR(extent(m.box("Шестерня"), 2), 30, 1e-6);
    EXPECT_NEAR(m.part("Колесо")->placement.position.x(), 120, 1e-9);
    expectDrive(m, "Шестерня", "Колесо", 3, -1, 2.0);
}

TEST(GeneratorsModels, HelicalPairWithShiftAndRebuild) {
    Made m = make(GeneratorKind::SpurGear, {{"helix", 15}, {"z2", 33}, {"x1", 0.3}, {"x2", 0.2}, {"width", 12}});
    ASSERT_NE(m.id, 0u);
    auto rep = g::generatorReport(m.doc, m.id);
    ASSERT_TRUE(rep.ok());
    EXPECT_NEAR(extent(m.box("Шестерня"), 0), rep.value().value("da1"), 1e-3);
    expectDrive(m, "Шестерня", "Колесо", 33.0 / 20, -1, 3.0, 2);
    const a::OccurrenceId pinion = m.part("Шестерня")->id;
    const auto updated = g::updateGenerator(m.doc, m.id, json{{"module", 2}, {"bore1", 12}, {"bore2", 20}}.dump());
    ASSERT_TRUE(updated.ok()) << (updated.ok() ? "" : updated.error().message);
    EXPECT_EQ(m.part("Шестерня")->id, pinion);
    EXPECT_NEAR(extent(m.box("Шестерня"), 0), 44, 1e-4);
    EXPECT_EQ(m.solve().totalDof, 1);
}

TEST(GeneratorsModels, BevelPair) {
    Made m = make(GeneratorKind::BevelGear);
    ASSERT_NE(m.id, 0u);
    const double delta = std::atan(0.5);
    EXPECT_NEAR(extent(m.box("Шестерня коническая"), 0), 72 + 8 * std::cos(delta), 1e-4);
    EXPECT_NEAR(tipWidth(m, "Колесо коническое", kPi + kPi / 36), 144 + 8 * std::sin(delta), 1e-4);
    expectDrive(m, "Шестерня коническая", "Колесо коническое", 2, -1, 5.0);
}

TEST(GeneratorsModels, WormDrive) {
    for (const char* hand : {"right", "left"}) {
        SCOPED_TRACE(hand);
        Made m = make(GeneratorKind::WormGear, {{"hand", hand}});
        ASSERT_NE(m.id, 0u);
        EXPECT_NEAR(extent(m.box("Червяк"), 0), 48, 1e-2);
        EXPECT_NEAR(extent(m.box("Червяк"), 2), 4 * std::ceil(11 + 0.06 * 30), 1e-4);
        EXPECT_NEAR(extent(m.box("Колесо червячное"), 0), 128, 1e-3);
        expectDrive(m, "Червяк", "Колесо червячное", 15, std::string(hand) == "right" ? 1 : -1, 25.0);
    }
}
