// Models of the engineering generators: parts, mates (residuals and degrees of freedom), dimensions
// of the geometry against formulas, rebuild on a parameter change, the file (format v25).

#include <bendcore/assembly_v2/generators.hpp>
#include <bendcore/modeling/part_document.hpp>
#include <bendcore/modeling/part_features.hpp>

#include "assembly_document_helpers.hpp"
#include "gltf_test_util.hpp"

#include <bendcore/kernel/mesh_formats.hpp>

#include <BRepAdaptor_Curve.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepAlgoAPI_Section.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <Geom_ConicalSurface.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRep_Tool.hxx>
#include <GeomAbs_SurfaceType.hxx>
#include <TopExp.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Quaternion.hxx>
#include <gp_Trsf.hxx>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <sstream>
#include <iostream>
#include <set>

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
    EXPECT_EQ(report.totalDof, 1);  // both pulleys turn on fixed supports, coupled by the belt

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
    EXPECT_EQ(static_cast<int>(m.subassembly().occurrences.size()), links + 4);  // two sprockets on supports
    // The joints (ends of every link) are shared by two links: the chain closes with pitch 12.7 exactly.
    std::vector<a::Vec3> joints;
    for (const a::Occurrence& o : m.subassembly().occurrences) {
        if (o.name.rfind("Звено", 0) != 0) continue;
        for (const double side : {-6.35, 6.35}) joints.push_back(o.placement.position + o.placement.rotation * a::Vec3(side, 0, 0));
    }
    ASSERT_EQ(static_cast<int>(joints.size()), 2 * links);
    for (const a::Vec3& j : joints) {
        int partners = 0;
        for (const a::Vec3& k : joints) partners += (j - k).norm() < 1e-6 ? 1 : 0;
        EXPECT_EQ(partners, 2) << j.transpose();
    }
    const auto report = m.solve();
    EXPECT_LT(report.residualNorm, 1e-7);
    EXPECT_EQ(report.totalDof, 1);
    auto st = g::updateGenerator(m.doc, m.id, json{{"z1", 17}, {"z2", 25}, {"centerDistance", 300}}.dump());
    ASSERT_TRUE(st.ok()) << st.error().message;
    const int longer = static_cast<int>(g::generatorReport(m.doc, m.id).value().value("links"));
    EXPECT_GT(longer, links);
    EXPECT_EQ(static_cast<int>(m.subassembly().occurrences.size()), longer + 4);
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

// Pinion and wheel with the shaft angle of 60 degrees: the wheel axis is turned by sigma, the mates hold, the teeth do not meet.
TEST(GeneratorsModels, BevelPairWithShaftAngle) {
    Made m = make(GeneratorKind::BevelGear, {{"z1", 18}, {"z2", 18}, {"shaftAngle", 60}});
    ASSERT_NE(m.id, 0u);
    const a::Vec3 axis = m.part("Колесо коническое")->placement.rotation * a::Vec3::UnitZ();
    EXPECT_NEAR(axis.x(), std::sin(kPi / 3), 1e-12);
    EXPECT_NEAR(axis.z(), std::cos(kPi / 3), 1e-12);
    const double delta = kPi / 6;  // both pitch cones
    EXPECT_NEAR(extent(m.box("Шестерня коническая"), 0), 72 + 8 * std::cos(delta), 1e-4);
    expectDrive(m, "Шестерня коническая", "Колесо коническое", 1, -1, 5.0);
}

namespace {

// Edges of the part cut by its pitch cone (apex in the origin, half angle delta): for each edge that runs along the cone
// (not a circle of one cone distance) the distance of the straight line through its ends in the developed cone from the
// apex and the sign of the azimuth growth with the cone distance.
struct ToothLine {
    double distance;  // of the developed line from the apex
    double growth;    // d(azimuth) / d(cone distance)
    double sag;       // largest distance of a middle point from the chord, mm
    double span;      // cone distance covered
};

std::vector<ToothLine> toothLines(const TopoDS_Shape& part, double delta) {
    const occ::handle<Geom_ConicalSurface> cone = new Geom_ConicalSurface(gp_Ax3(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)), delta, 0.0);
    const TopoDS_Face face = BRepBuilderAPI_MakeFace(cone, 0, 2 * kPi, 20, 120, 1e-9).Face();
    const TopoDS_Shape section = BRepAlgoAPI_Section(part, face).Shape();
    std::vector<ToothLine> lines;
    for (TopExp_Explorer ex(section, TopAbs_EDGE); ex.More(); ex.Next()) {
        const BRepAdaptor_Curve curve(TopoDS::Edge(ex.Current()));
        const double t0 = curve.FirstParameter(), t1 = curve.LastParameter();
        std::vector<std::array<double, 2>> developed;  // (R, psi) with psi the developed angle
        double previous = 0, unwrapped = 0;
        for (int i = 0; i <= 8; ++i) {
            const gp_Pnt p = curve.Value(t0 + (t1 - t0) * i / 8);
            const double azimuth = std::atan2(p.Y(), p.X());
            if (i == 0) unwrapped = azimuth;
            else unwrapped += std::remainder(azimuth - previous, 2 * kPi);
            previous = azimuth;
            developed.push_back({std::sqrt(p.X() * p.X() + p.Y() * p.Y() + p.Z() * p.Z()), unwrapped * std::sin(delta)});
        }
        const auto first = developed.front(), last = developed.back();
        if (std::abs(last[0] - first[0]) < 1.0) continue;  // a circle of the cone
        auto xy = [](const std::array<double, 2>& q) { return std::array<double, 2>{q[0] * std::cos(q[1]), q[0] * std::sin(q[1])}; };
        const auto a = xy(first), b = xy(last);
        const double length = std::hypot(b[0] - a[0], b[1] - a[1]);
        ToothLine line;
        line.distance = std::abs(a[0] * b[1] - a[1] * b[0]) / length;
        line.growth = (last[1] - first[1]) / (last[0] - first[0]);
        line.span = std::abs(last[0] - first[0]);
        line.sag = 0;
        for (const auto& q : developed) {
            const auto c = xy(q);
            line.sag = std::max(line.sag, std::abs((b[0] - a[0]) * (a[1] - c[1]) - (a[0] - c[0]) * (b[1] - a[1])) / length);
        }
        lines.push_back(line);
    }
    return lines;
}

}  // namespace

// Tangential teeth: the tooth line is a straight line of the developed pitch cone tangent to the circle rho = Rm sin(beta_m),
// the hands of the pinion and the wheel are opposite, and the pair turns without the teeth running into each other.
TEST(GeneratorsModels, SpiralBevelPair) {
    Made m = make(GeneratorKind::BevelGear, {{"helix", 35}});
    ASSERT_NE(m.id, 0u);
    const auto report = g::generatorReport(m.doc, m.id).value();
    const double rho = report.value("rho"), re = report.value("re");
    EXPECT_NEAR(rho, (re - 12) * std::sin(35 * kPi / 180), 1e-9);
    double growth[2] = {0, 0};
    int k = 0;
    for (const char* role : {"Шестерня коническая", "Колесо коническое"}) {
        const double delta = report.value(k == 0 ? "delta1" : "delta2") * kPi / 180;
        const auto lines = toothLines(m.definitionOf(role).shape, delta);
        // The edges between two sections (slices) lie exactly on the tooth line; edges clipped by the end cones only near it.
        double longest = 0;
        for (const ToothLine& line : lines) longest = std::max(longest, line.span);
        int full = 0;
        for (const ToothLine& line : lines) {
            if (line.span < 0.98 * longest) continue;
            ++full;
            EXPECT_NEAR(line.distance, rho, 1e-3 * rho) << role;  // the tooth line touches the circle rho = Rm sin(beta_m)
            EXPECT_LT(line.sag, 7e-3 * rho) << role;                // and is straight in the developed cone (chords of the slices)
            if (growth[k] == 0) growth[k] = line.growth;
            EXPECT_GT(line.growth * growth[k], 0) << "one hand along the whole gear";
        }
        EXPECT_GT(full, 20) << role;
        ++k;
    }
    EXPECT_LT(growth[0] * growth[1], 0) << "the wheel has the opposite hand";
    EXPECT_GT(growth[0], 0) << "a right-hand pinion: the azimuth grows going away from the apex";
    // The tooth surfaces are the chords of the tooth line: a second-order mismatch of a few mm3 of 65000 remains.
    expectDrive(m, "Шестерня коническая", "Колесо коническое", 2, -1, 20.0);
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

// ---- manual edits survive a rebuild (format v35)

namespace {

namespace mm = bendcore::modeling;

// A blind hole of radius r and the given depth in the end face z = 0 of a generator part, added to
// its part document the way a user edits the part.
void drillAxialHole(Made& m, const std::string& role, double r, double depth) {
    const a::DefinitionId def = m.part(role)->definition;
    auto document = mm::PartDocument::fromJson(*m.doc.definition(def).partDocument, mm::partRegistry());
    ASSERT_TRUE(document.ok()) << document.error().message;
    mm::SketchBuilder builder;
    builder.circle(builder.point("0", "0", true), std::to_string(r));
    mm::FeatureSpec sketch;
    sketch.type = "Sketch";
    sketch.options = {{"plane", "XY"}};
    sketch.sketch = builder.build();
    auto sketchId = document.value().addFeature(std::move(sketch));
    ASSERT_TRUE(sketchId.ok()) << sketchId.error().message;
    mm::FeatureSpec hole;
    hole.type = "Extrude";
    hole.options = {{"mode", "cut"}, {"extent", "blind"}};
    hole.parameters = {{"distance", std::to_string(depth)}};
    hole.links = {{"sketch", sketchId.value()}};
    ASSERT_TRUE(document.value().addFeature(std::move(hole)).ok());
    ASSERT_TRUE(document.value().rebuild().failed.empty());
    auto data = a::partDataFromDocument(static_cast<const mm::PartDocument&>(document.value()));
    ASSERT_TRUE(data.ok()) << data.error().message;
    data.value().document = std::make_shared<const std::string>(document.value().toJson().value());
    ASSERT_TRUE(m.doc.replacePartGeometry(def, std::move(data).value()).ok());
}

const a::DocumentMate* mateById(const Made& m, a::MateId id) {
    for (const a::DocumentMate& mate : m.subassembly().mates)
        if (mate.id == id) return &mate;
    return nullptr;
}

double shaftVolume(double d1, double d2) {
    // Steps d1x40, d2x100, d1x40 with 1 mm chamfers at the ends (Pappus) and the keyway of d2.
    const double cylinders = kPi / 4 * (d1 * d1 * 80 + d2 * d2 * 100);
    const double chamfers = 2 * 2 * kPi * (d1 / 2 - 1.0 / 3) * 0.5;
    return cylinders - chamfers;
}

// Volume of the keyway of length 40 in a shaft of diameter d (width b, depth t1): the segment of the
// circle above the floor, stadium ends.
double keywayVolume(double d, double b, double t1) {
    const double R = d / 2, floor = R - t1;
    double sum = 0;
    const int n = 4000;
    for (int i = 0; i < n; ++i) {
        const double y = -b / 2 + b * (i + 0.5) / n;
        const double depth = std::sqrt(R * R - y * y) - floor;
        const double length = 40 - b + 2 * std::sqrt(b * b / 4 - y * y);
        sum += depth * length * b / n;
    }
    return sum;
}

void checkManualEdits(bool oldRecord) {
    Made m = make(GeneratorKind::Shaft, {{"steps", "30x40;40x100;30x40"}, {"keyways", "70,40"}, {"chamfer", 1}});
    ASSERT_NE(m.id, 0u);
    // A component of the user, mated to the end face of the shaft, a colour, a suppressed generator mate.
    auto sub = m.doc.subassemblyDocument(m.sub);
    ASSERT_TRUE(sub.ok()) << sub.error().message;
    a::AssemblyDocument d = std::move(sub).value();
    a::PartData cap;
    cap.shape = bendcore::assembly_v2::testing::box(-10, -10, -5, 20, 20, 5);
    a::PartProperties capProperties;
    capProperties.name = "Cap";
    auto capDef = d.addPart("Cap", std::move(cap), capProperties);
    ASSERT_TRUE(capDef.ok()) << capDef.error().message;
    const auto capOcc = d.addOccurrence(capDef.value(), a::Transform::fromTranslation(a::Vec3(0, 0, 0)), "Cap");
    ASSERT_TRUE(capOcc.ok());
    const a::OccurrenceId shaftId = m.part("Вал")->id, keyId = m.part("Шпонка 1")->id;
    const a::Occurrence* shaft = d.findOccurrence(shaftId);
    a::MateSpec spec;
    spec.type = a::MateType::Coincident;
    spec.name = "Cap on the shaft";
    const auto endFace = bendcore::assembly_v2::testing::findFace(
        d.definition(shaft->definition).shape, [](const BRepAdaptor_Surface& s, const TopoDS_Face&) {
            return s.GetType() == GeomAbs_Plane && std::abs(s.Plane().Location().Z()) < 1e-6 &&
                   std::abs(std::abs(s.Plane().Axis().Direction().Z()) - 1) < 1e-9;
        });
    const auto capFace = bendcore::assembly_v2::testing::findFace(
        d.definition(capDef.value()).shape, [](const BRepAdaptor_Surface& s, const TopoDS_Face& f) {
            Bnd_Box b;
            BRepBndLib::Add(f, b);
            double x0, y0, z0, x1, y1, z1;
            b.Get(x0, y0, z0, x1, y1, z1);
            return s.GetType() == GeomAbs_Plane && std::abs(z0) < 1e-3 && std::abs(z1) < 1e-3;
        });
    ASSERT_TRUE(endFace && capFace);
    spec.a.path = {shaftId};
    spec.a.element = a::ElementRef::face(*endFace);
    spec.b.path = {capOcc.value()};
    spec.b.element = a::ElementRef::face(*capFace);
    const auto userMate = d.addMate(spec);
    ASSERT_TRUE(userMate.ok()) << userMate.error().message;
    a::MateId generatorMate = 0;
    for (const a::DocumentMate& mate : d.mates())
        if (mate.id != userMate.value() && mate.spec.type == a::MateType::Coincident) generatorMate = mate.id;
    ASSERT_NE(generatorMate, 0u);
    ASSERT_TRUE(d.setMateSuppressed(generatorMate, true).ok());
    ASSERT_TRUE(d.setOccurrenceColor(keyId, bendcore::kernel::AssemblyColor{1.0, 0.0, 0.0}).ok());
    ASSERT_TRUE(m.doc.commitSubassembly(m.sub, d).ok());

    drillAxialHole(m, "Вал", 3.0, 15.0);
    a::PartProperties changed = m.definitionOf("Вал").properties;
    changed.material = "Сталь 40Х";
    changed.density = 7820;
    ASSERT_TRUE(m.doc.setProperties(m.part("Вал")->definition, changed).ok());

    if (oldRecord) {
        json j = json::parse(m.doc.toJson().value());
        j.at("generators").at(0).erase("owned");
        auto loaded = a::AssemblyDocument::fromJson(j.dump(), {});
        ASSERT_TRUE(loaded.ok()) << loaded.error().message;
        m.doc = std::move(loaded.value().document);
        ASSERT_TRUE(m.doc.generators().front().owned.empty());
    }

    const auto st = g::updateGenerator(m.doc, m.id, json{{"steps", "35x40;45x100;35x40"}, {"keyways", "70,40"}, {"chamfer", 1}}.dump());
    ASSERT_TRUE(st.ok()) << st.error().message;

    ASSERT_NE(m.part("Cap"), nullptr);
    EXPECT_EQ(m.part("Cap")->id, capOcc.value());
    EXPECT_EQ(m.part("Вал")->id, shaftId);
    const a::DocumentMate* kept = mateById(m, userMate.value());
    ASSERT_NE(kept, nullptr);
    EXPECT_FALSE(kept->broken()) << kept->brokenReason;
    ASSERT_NE(mateById(m, generatorMate), nullptr) << "generator mates keep their ids";
    EXPECT_TRUE(mateById(m, generatorMate)->suppressed);
    ASSERT_TRUE(m.part("Шпонка 1")->color.has_value());
    EXPECT_EQ(m.definitionOf("Вал").properties.material, "Сталь 40Х");
    EXPECT_EQ(m.definitionOf("Вал").properties.density, 7820);
    // New shaft (keyway of d = 45: b = 14, t1 = 5.5, GOST 23360) less the hole of the user.
    EXPECT_NEAR(volumeOf(m.definitionOf("Вал").shape), shaftVolume(35, 45) - keywayVolume(45, 14, 5.5) - kPi * 9 * 15, 1.0);

    // A second rebuild keeps the hole as well, and the generator may still be rebuilt back.
    ASSERT_TRUE(g::updateGenerator(m.doc, m.id, json{{"steps", "30x40;40x100;30x40"}, {"keyways", "70,40"}, {"chamfer", 1}}.dump()).ok());
    EXPECT_NEAR(volumeOf(m.definitionOf("Вал").shape), shaftVolume(30, 40) - keywayVolume(40, 12, 5.0) - kPi * 9 * 15, 1.0);
}

}  // namespace

TEST(GeneratorsModels, ManualEditsSurviveARebuild) { checkManualEdits(false); }

TEST(GeneratorsModels, ManualEditsOfARecordOfAnOlderVersionSurvive) { checkManualEdits(true); }

TEST(GeneratorsModels, OwnedSetIsStoredAndDeletedMatesStayDeleted) {
    Made m = make(GeneratorKind::VBelt);
    ASSERT_NE(m.id, 0u);
    const json j = json::parse(m.doc.toJson().value());
    EXPECT_GE(j.at("version").get<int>(), 35);
    const json& owned = j.at("generators").at(0).at("owned");
    EXPECT_EQ(owned.at("parts").at("Шкив 1").at("occurrence").get<a::OccurrenceId>(), m.part("Шкив 1")->id);
    EXPECT_FALSE(owned.at("mates").empty());
    auto sub = m.doc.subassemblyDocument(m.sub);
    ASSERT_TRUE(sub.ok());
    a::AssemblyDocument d = std::move(sub).value();
    const std::size_t mates = d.mates().size();
    ASSERT_GT(mates, 0u);
    ASSERT_TRUE(d.removeMate(d.mates().front().id).ok());
    ASSERT_TRUE(m.doc.commitSubassembly(m.sub, d).ok());
    ASSERT_TRUE(g::updateGenerator(m.doc, m.id, json{{"d2", 280}}.dump()).ok());
    EXPECT_EQ(m.subassembly().mates.size(), mates - 1);
    // An older file cannot carry the field.
    json bad = json::parse(m.doc.toJson().value());
    bad["version"] = 34;
    EXPECT_FALSE(a::AssemblyDocument::fromJson(bad.dump(), {}).ok());
}

// ---- hubs, keyways, the transmission between the wheels and the sprocket tooth (F6a)

namespace {

// Sets the wheel `first` turned by `angle` about its axis, held, and returns how far `second` turned.
double transmitted(const Made& m, const std::string& first, const std::string& second, double angle) {
    auto s = m.doc.subassemblyDocument(m.sub);
    EXPECT_TRUE(s.ok());
    a::AssemblyDocument d = std::move(s).value();
    const a::Occurrence one = *m.part(first), two = *m.part(second);
    a::Transform turned = one.placement;
    turned.rotation = a::Quat(Eigen::AngleAxisd(angle, a::Vec3::UnitZ())) * one.placement.rotation;
    EXPECT_TRUE(d.setPlacement(one.id, turned).ok());
    EXPECT_TRUE(d.setFixed(one.id, true).ok());
    const auto solved = d.solve();
    EXPECT_TRUE(solved.ok() && solved.value().residualNorm < 1e-6);
    const a::Quat now = d.findOccurrence(two.id)->placement.rotation * two.placement.rotation.conjugate();
    return std::remainder(2 * std::atan2(now.z(), now.w()), 2 * kPi);
}

double volumeByRole(const json& params, GeneratorKind kind, const std::string& role) {
    Made m = make(kind, params);
    return m.id ? volumeOf(m.definitionOf(role).shape) : 0.0;
}

}  // namespace

TEST(GeneratorsModels, PulleyHubKeywayAndTransmission) {
    const json plain = {{"d1", 125}, {"d2", 250}};
    json hubbed = plain;
    hubbed["hubDiameter1"] = 60;
    hubbed["hubLength1"] = 30;
    json keyed = hubbed;
    keyed["keyway1"] = "key";
    Made m = make(GeneratorKind::VBelt, keyed);
    ASSERT_NE(m.id, 0u);
    const auto rep = g::generatorReport(m.doc, m.id).value();
    const double width = rep.value("width");
    const double v0 = volumeByRole(plain, GeneratorKind::VBelt, "Шкив 1");
    const double v1 = volumeByRole(hubbed, GeneratorKind::VBelt, "Шкив 1");
    const double v2 = volumeOf(m.definitionOf("Шкив 1").shape);
    EXPECT_NEAR(v1 - v0, kPi / 4 * (60.0 * 60 - 28.0 * 28) * 30, 1e-6 * v0);
    // d = 28: b = 8, t2 = 3.3, r = 14.
    const double area = 8 * (14 + 3.3) - (4 * std::sqrt(14.0 * 14 - 16) + 14.0 * 14 * std::asin(8.0 / 28));
    EXPECT_NEAR(v1 - v2, area * (width + 30), 1e-6 * v0);
    const auto report = m.solve();
    EXPECT_LT(report.residualNorm, 1e-7);
    EXPECT_EQ(report.totalDof, 1);
    for (const double angle : {0.4, 1.3}) EXPECT_NEAR(transmitted(m, "Шкив 1", "Шкив 2", angle), angle * 125.0 / 250, 1e-6);
}

TEST(GeneratorsModels, SprocketToothAndTransmission) {
    Made m = make(GeneratorKind::Chain, {{"z1", 19}, {"z2", 38}, {"centerDistance", 250}, {"bore1", 28}, {"keyway1", "key"},
                                         {"hubDiameter1", 45}, {"hubLength1", 20}});
    ASSERT_NE(m.id, 0u);
    const double t = 12.7, d1 = 8.51, r = 0.5025 * d1 + 0.05, pitch = t / std::sin(kPi / 19);
    // Cylindrical faces of the tooth spaces: radius r, axes on the pitch circle, one pitch apart.
    std::vector<a::Vec3> seats;
    for (TopExp_Explorer ex(m.definitionOf("Звёздочка 1").shape, TopAbs_FACE); ex.More(); ex.Next()) {
        const BRepAdaptor_Surface surface(TopoDS::Face(ex.Current()));
        if (surface.GetType() != GeomAbs_Cylinder || std::abs(surface.Cylinder().Radius() - r) > 1e-9) continue;
        const gp_Pnt p = surface.Cylinder().Location();
        seats.emplace_back(p.X(), p.Y(), 0.0);
    }
    ASSERT_EQ(seats.size(), 19u);
    for (const a::Vec3& c : seats) {
        EXPECT_NEAR(c.norm(), pitch / 2, 1e-9);  // root diameter d_d - 2r
        double nearest = 1e9;
        for (const a::Vec3& d : seats)
            if ((c - d).norm() > 1e-6) nearest = std::min(nearest, (c - d).norm());
        EXPECT_NEAR(nearest, t, 1e-9);
    }
    // The rollers sit in the spaces and the links do not run into the teeth, on both sprockets.
    int touching = 0;
    double worst = 0;
    for (const char* wheel : {"Звёздочка 1", "Звёздочка 2"}) {
        const a::Vec3 centre = m.part(wheel)->placement.position;
        const double radius = t / std::sin(kPi / (wheel == std::string("Звёздочка 1") ? 19 : 38)) / 2;
        for (const a::Occurrence& o : m.subassembly().occurrences) {
            if (o.name.rfind("Звено", 0) != 0 || (o.placement.position - centre).norm() > radius + t) continue;
            ++touching;
            const a::Quat q = o.placement.rotation;
            gp_Trsf at;
            at.SetRotation(gp_Quaternion(q.x(), q.y(), q.z(), q.w()));
            at.SetTranslationPart(gp_Vec(o.placement.position.x(), o.placement.position.y(), o.placement.position.z()));
            const TopoDS_Shape link = BRepBuilderAPI_Transform(m.doc.definition(o.definition).shape, at, true).Shape();
            const TopoDS_Shape common = BRepAlgoAPI_Common(placed(m, wheel), link).Shape();
            worst = std::max(worst, common.IsNull() ? 0.0 : volumeOf(common));
        }
    }
    EXPECT_GT(touching, 20);
    EXPECT_LT(worst, 1e-3);
    const auto report = m.solve();
    EXPECT_LT(report.residualNorm, 1e-7);
    EXPECT_EQ(report.totalDof, 1);
    EXPECT_NEAR(transmitted(m, "Звёздочка 1", "Звёздочка 2", 0.7), 0.35, 1e-6);
}

// A file of an older version (no "owned", the drive held by a distance mate) rebuilds into the new plan.
TEST(GeneratorsModels, OldBeltRecordRebuildsIntoTheTransmission) {
    Made m = make(GeneratorKind::VBelt);
    ASSERT_NE(m.id, 0u);
    auto sub = m.doc.subassemblyDocument(m.sub);
    ASSERT_TRUE(sub.ok());
    a::AssemblyDocument d = std::move(sub).value();
    // Recreate the layout of format v34: no supports and no gear mate, pulley 1 fixed, two mates between the pulleys.
    for (const char* support : {"Опора 1", "Опора 2"}) ASSERT_TRUE(d.removeOccurrence(m.part(support)->id).ok());
    std::vector<a::MateId> gear;
    for (const a::DocumentMate& mate : d.mates())
        if (mate.spec.type == a::MateType::Gear) gear.push_back(mate.id);
    for (const a::MateId id : gear) ASSERT_TRUE(d.removeMate(id).ok());
    const a::OccurrenceId p1 = m.part("Шкив 1")->id, p2 = m.part("Шкив 2")->id;
    ASSERT_TRUE(d.setFixed(p1, true).ok());
    auto frontFace = [&](a::OccurrenceId id) {
        return bendcore::assembly_v2::testing::findFace(
            d.definition(d.findOccurrence(id)->definition).shape, [](const BRepAdaptor_Surface& s, const TopoDS_Face& f) {
                Bnd_Box b;
                BRepBndLib::Add(f, b);
                double x0, y0, z0, x1, y1, z1;
                b.Get(x0, y0, z0, x1, y1, z1);
                return s.GetType() == GeomAbs_Plane && std::abs(z0) < 1e-3 && std::abs(z1) < 1e-3;
            });
    };
    a::MateSpec flush;
    flush.type = a::MateType::Coincident;
    flush.a.path = {p1};
    flush.a.element = a::ElementRef::face(*frontFace(p1));
    flush.b.path = {p2};
    flush.b.element = a::ElementRef::face(*frontFace(p2));
    flush.alignment = a::Alignment::Aligned;
    ASSERT_TRUE(d.addMate(flush).ok());
    ASSERT_TRUE(m.doc.commitSubassembly(m.sub, d).ok());
    json j = json::parse(m.doc.toJson().value());
    j.at("generators").at(0).erase("owned");
    j["version"] = 34;
    auto loaded = a::AssemblyDocument::fromJson(j.dump(), {});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    m.doc = std::move(loaded.value().document);
    const auto st = g::updateGenerator(m.doc, m.id, json{{"d2", 280}}.dump());
    ASSERT_TRUE(st.ok()) << st.error().message;
    const auto report = m.solve();
    EXPECT_LT(report.residualNorm, 1e-7);
    EXPECT_EQ(report.totalDof, 1);
    EXPECT_EQ(m.part("Шкив 1")->id, p1);
    EXPECT_FALSE(m.part("Шкив 1")->fixed);
}

// ---- the worm as operations of the tree (format v36 and older wrote one imported body)

namespace {

// The worm drive record of tests/assembly_v2/golden/worm_v34.json: written by format v34 (module 2, z2 = 30,
// everything else by default), no "owned", the worm part is one ImportBody.
Made loadOldWorm() {
    std::ifstream in(std::string(BENDCORE_GENERATORS_GOLDEN) + "/worm_v34.json");
    std::stringstream text;
    text << in.rdbuf();
    Made m;
    auto loaded = a::AssemblyDocument::fromJson(text.str(), {});
    EXPECT_TRUE(loaded.ok()) << (loaded.ok() ? "" : loaded.error().message);
    if (!loaded.ok()) return m;
    m.doc = std::move(loaded.value().document);
    EXPECT_EQ(m.doc.generators().size(), 1u);
    EXPECT_TRUE(m.doc.generators().front().owned.empty());
    m.id = m.doc.generators().front().id;
    m.sub = m.doc.findOccurrence(m.doc.generators().front().occurrence)->definition;
    return m;
}

std::vector<std::string> featureTypes(const Made& m, const std::string& role) {
    auto document = mm::PartDocument::fromJson(*m.definitionOf(role).partDocument, mm::partRegistry());
    EXPECT_TRUE(document.ok());
    std::vector<std::string> types;
    for (const std::string& id : document.value().featureIds()) types.push_back(document.value().feature(id).value().type);
    return types;
}

int solidCount(const TopoDS_Shape& shape) {
    int n = 0;
    for (TopExp_Explorer ex(shape, TopAbs_SOLID); ex.More(); ex.Next()) ++n;
    return n;
}

const json kOldWormParams = {{"module", 2}, {"z2", 30}};

}  // namespace

// A file of format v34 has no "owned": the generator part is one ImportBody. A rebuild must replace it by the
// tree, not keep it next to the tree as an operation of the user (that would double the body).
TEST(GeneratorsModels, OldWormRecordRebuildsIntoOneBody) {
    Made m = loadOldWorm();
    ASSERT_NE(m.id, 0u);
    ASSERT_EQ(featureTypes(m, "Червяк"), std::vector<std::string>{"ImportBody"});
    const double was = volumeOf(m.definitionOf("Червяк").shape);
    EXPECT_GT(was, 1000.0);
    const auto st = g::updateGenerator(m.doc, m.id, kOldWormParams.dump());
    ASSERT_TRUE(st.ok()) << st.error().message;
    const auto types = featureTypes(m, "Червяк");
    EXPECT_EQ(std::count(types.begin(), types.end(), "ImportBody"), 0);
    EXPECT_GE(std::count(types.begin(), types.end(), "Sweep"), 1);
    const TopoDS_Shape& shape = m.definitionOf("Червяк").shape;
    EXPECT_EQ(solidCount(shape), 1);
    // The same worm as the old B-rep one.
    EXPECT_NEAR(volumeOf(shape), was, 1e-3 * was);
    // A parameter change rebuilds the tree: the module changes the volume by the cube.
    const auto bigger = g::updateGenerator(m.doc, m.id, json{{"module", 2.5}, {"z2", 30}}.dump());
    ASSERT_TRUE(bigger.ok()) << bigger.error().message;
    EXPECT_EQ(solidCount(m.definitionOf("Червяк").shape), 1);
    EXPECT_NEAR(volumeOf(m.definitionOf("Червяк").shape) / was, std::pow(2.5 / 2.0, 3), 0.06);
}

// An operation of the user in the worm of an old record stays after the rebuild and still cuts the worm.
TEST(GeneratorsModels, UserHoleInAnOldWormSurvivesTheRebuild) {
    Made m = loadOldWorm();
    ASSERT_NE(m.id, 0u);
    const std::string role = "Червяк";
    // The record has no "owned": the update recognises the old ImportBody as generated, the hole as the user's.
    drillAxialHole(m, role, 3.0, 10.0);
    ASSERT_EQ(featureTypes(m, role).size(), 3u);
    const auto st = g::updateGenerator(m.doc, m.id, kOldWormParams.dump());
    ASSERT_TRUE(st.ok()) << st.error().message;
    const auto types = featureTypes(m, role);
    EXPECT_EQ(std::count(types.begin(), types.end(), "ImportBody"), 0);
    EXPECT_EQ(types[types.size() - 2], "Sketch");
    EXPECT_EQ(types.back(), "Extrude");
    const TopoDS_Shape& shape = m.definitionOf(role).shape;
    EXPECT_EQ(solidCount(shape), 1);
    auto plain = loadOldWorm();
    ASSERT_TRUE(g::updateGenerator(plain.doc, plain.id, kOldWormParams.dump()).ok());
    EXPECT_NEAR(volumeOf(plain.definitionOf(role).shape) - volumeOf(shape), kPi * 9 * 10, 0.5);
}

// Volume of the worm from the profile alone: the core cylinder of the root diameter plus the thread above it. A thread
// of the axial trapezoid (20 deg flanks) swept by a screw motion adds 2 pi / p * Integral(w(r) r dr) per unit length,
// whatever the number of starts, when the length is a whole number of leads.
double wormVolume(double m, double q, int z1, double length, double bore) {
    const double pitch = kPi * m, d1 = q * m, root = d1 / 2 - 1.2 * m, tip = d1 / 2 + m, R0 = d1 / 2, t = std::tan(20 * kPi / 180);
    // Integral of (p/2 - 2 t (r - R0)) r dr from root to tip.
    const double a = pitch / 2 + 2 * t * R0, b = 2 * t;
    const double integral = a * (tip * tip - root * root) / 2 - b * (tip * tip * tip - root * root * root) / 3;
    return kPi * (root * root - bore * bore / 4) * length + 2 * kPi / pitch * integral * length;
}

TEST(GeneratorsModels, WormTreeStartsHandsAndBore) {
    struct Case { int z1; const char* hand; double bore; };
    for (const Case c : {Case{1, "left", 8.0}, Case{4, "right", 0.0}}) {
        SCOPED_TRACE(std::string(c.hand) + " z1=" + std::to_string(c.z1));
        const double m = 2, lead = kPi * m * c.z1, length = std::ceil(7 * m * 3 / lead) * lead;
        Made made = make(GeneratorKind::WormGear, {{"module", m}, {"z1", std::to_string(c.z1)}, {"hand", c.hand}, {"length", length},
                                                  {"bore1", c.bore}, {"z2", 30}});
        ASSERT_NE(made.id, 0u);
        const auto types = featureTypes(made, "Червяк");
        EXPECT_EQ(std::count(types.begin(), types.end(), "ImportBody"), 0);
        EXPECT_EQ(std::count(types.begin(), types.end(), "Helix"), 1);
        EXPECT_EQ(std::count(types.begin(), types.end(), "Sweep"), 1);
        EXPECT_EQ(solidCount(made.definitionOf("Червяк").shape), 1);
        const double v = volumeOf(made.definitionOf("Червяк").shape);
        EXPECT_NEAR(v, wormVolume(m, 10, c.z1, length, c.bore), 1.5e-3 * v);
        EXPECT_NEAR(extent(made.box("Червяк"), 2), length, 1e-6);
        EXPECT_NEAR(extent(made.box("Червяк"), 0), 2 * (10 * m / 2 + m), 1e-3);
    }
}

// A feature of the user that loses what it refers to in a rebuild stays in the tree and is reported in the notes.
TEST(GeneratorsModels, UserFeatureThatLosesItsSketchStaysWithANote) {
    Made m = make(GeneratorKind::WormGear, {{"module", 2}, {"z2", 30}, {"bore1", 10}});
    ASSERT_NE(m.id, 0u);
    const std::string role = "Червяк";
    const a::DefinitionId def = m.part(role)->definition;
    auto document = mm::PartDocument::fromJson(*m.doc.definition(def).partDocument, mm::partRegistry());
    ASSERT_TRUE(document.ok()) << document.error().message;
    const std::vector<std::string> ids = document.value().featureIds();
    ASSERT_GE(ids.size(), 2u);
    // The user plugs the bore with the sketch of the bore (the last generated sketch).
    mm::FeatureSpec cut;
    cut.type = "Extrude";
    cut.options = {{"mode", "boss"}, {"extent", "blind"}};
    cut.parameters = {{"distance", "3"}};
    cut.links = {{"sketch", ids[ids.size() - 2]}};
    auto added = document.value().addFeature(std::move(cut));
    ASSERT_TRUE(added.ok()) << added.error().message;
    ASSERT_TRUE(document.value().rebuild().failed.empty());
    auto data = a::partDataFromDocument(static_cast<const mm::PartDocument&>(document.value()));
    ASSERT_TRUE(data.ok());
    data.value().document = std::make_shared<const std::string>(document.value().toJson().value());
    ASSERT_TRUE(m.doc.replacePartGeometry(def, std::move(data).value()).ok());
    // The solid worm has no bore sketch: the plug of the user loses its sketch.
    std::vector<std::string> notes;
    const auto st = g::updateGenerator(m.doc, m.id, json{{"module", 2}, {"z2", 30}, {"bore1", 0}}.dump(), &notes);
    ASSERT_TRUE(st.ok()) << st.error().message;
    ASSERT_EQ(notes.size(), 1u);
    EXPECT_NE(notes[0].find("keeps the feature '" + added.value() + "'"), std::string::npos) << notes[0];
    const auto types = featureTypes(m, role);
    EXPECT_EQ(types.back(), "Extrude");
    EXPECT_EQ(solidCount(m.definitionOf(role).shape), 1);
}

// ------------------------------------------------- the wheel of a spur pair after STEP and in glTF

namespace {

double involute(double a) { return std::tan(a) - a; }

// Area of the section of a straight-toothed gear without a bore, x = 0 (docs/assembly/GENERATORS.md):
// the root circle plus the teeth. The thickness of one tooth at radius r is
// s(r) = r (s_p / r_p + 2 (inv a_p - inv a_r)), a_r = acos(r_b / r), integrated by Simpson's rule from
// the root to the tip circle; the rack profile is the standard one (alpha = 20 degrees, ha* = 1, c* = 0.25).
double gearSectionArea(double m, int z) {
    const double alpha = 20.0 * kPi / 180.0;
    const double rp = m * z / 2, rb = rp * std::cos(alpha);
    const double rf = m * (z - 2.5) / 2, ra = m * (z + 2) / 2;
    const double sp = kPi * m / 2;
    const auto thickness = [&](double r) { return r * (sp / rp + 2 * (involute(alpha) - involute(std::acos(rb / r)))); };
    const int n = 4000;  // even
    const double lo = std::max(rf, rb), h = (ra - lo) / n;
    double sum = thickness(lo) + thickness(ra);
    for (int i = 1; i < n; ++i) sum += thickness(lo + i * h) * (i % 2 ? 4 : 2);
    // Below the base circle the flank is not an involute: the radial part is the tooth thickness at rb.
    const double radial = lo > rf ? thickness(lo) * (lo - rf) : 0.0;
    return kPi * rf * rf + z * (sum * h / 3 + radial);
}

struct WheelFacts {
    double radius = 0.0;  // largest distance of a vertex from the axis
    double zLo = 1e300, zHi = -1e300;
    int tipFaces = 0;     // cylindrical faces of the tip radius: one tip land per tooth
};

WheelFacts wheelFacts(const TopoDS_Shape& shape, double tipRadius) {
    WheelFacts f;
    TopTools_IndexedMapOfShape vertices, faces;
    TopExp::MapShapes(shape, TopAbs_VERTEX, vertices);
    TopExp::MapShapes(shape, TopAbs_FACE, faces);
    for (int i = 1; i <= vertices.Extent(); ++i) {
        const gp_Pnt p = BRep_Tool::Pnt(TopoDS::Vertex(vertices(i)));
        f.radius = std::max(f.radius, std::hypot(p.X(), p.Y()));
        f.zLo = std::min(f.zLo, p.Z());
        f.zHi = std::max(f.zHi, p.Z());
    }
    for (int i = 1; i <= faces.Extent(); ++i) {
        const BRepAdaptor_Surface s(TopoDS::Face(faces(i)), false);
        if (s.GetType() == GeomAbs_Cylinder && std::abs(s.Cylinder().Radius() - tipRadius) < 1e-6) ++f.tipFaces;
    }
    return f;
}

}  // namespace

TEST(GeneratorsModels, WheelKeepsModuleTeethAndWidthThroughStepAndGltf) {
    namespace t = bendcore::assembly_v2::testing;
    const double module = 3, width = 30, bore2 = 40;
    const int z2 = 60;
    Made m = make(GeneratorKind::SpurGear, {{"module", module}, {"z1", 20}, {"z2", z2}, {"width", width}, {"bore1", 20}, {"bore2", bore2}});
    ASSERT_NE(m.id, 0u);

    const auto step = m.doc.exportStep({bendcore::kernel::StepSchema::AP242});
    ASSERT_TRUE(step.ok()) << step.error().message;
    auto back = a::AssemblyDocument::importStep(step.value());
    ASSERT_TRUE(back.ok()) << back.error().message;
    const a::Definition* wheel = nullptr;
    const std::string wheelName = m.definitionOf("Колесо").name;
    for (const a::Definition& d : back.value().definitions())
        if (d.kind == a::DefinitionKind::Part && d.name == wheelName) wheel = &d;
    ASSERT_NE(wheel, nullptr);

    // Module and teeth: the tip circle of the vertices is m (z + 2) in diameter, one tip land per tooth.
    const double da = module * (z2 + 2);
    const WheelFacts facts = wheelFacts(wheel->shape, da / 2);
    EXPECT_NEAR(2 * facts.radius, da, 1e-6);
    EXPECT_EQ(facts.tipFaces, z2);
    // Width.
    EXPECT_NEAR(facts.zHi - facts.zLo, width, 1e-6);
    // Volume against the integral of the involute tooth thickness (1 % for the root fillets and the
    // tip chamfers), not against the model before the export.
    const double expected = width * (gearSectionArea(module, z2) - kPi * bore2 * bore2 / 4);
    std::cout << "wheel volume " << volumeOf(wheel->shape) << " mm3, integral " << expected << " mm3\n";
    EXPECT_NEAR(volumeOf(wheel->shape), expected, 0.01 * expected);
    // The exchange keeps the model's own volume.
    EXPECT_NEAR(volumeOf(wheel->shape), volumeOf(m.definitionOf("Колесо").shape), 1e-6 * expected);

    // glTF of the generated assembly and of the one read back: a node per occurrence, a mesh per part
    // definition, the declared bounds in metres.
    for (const a::AssemblyDocument* doc : {&m.doc, &back.value()}) {
        const auto placed = doc->placedParts();
        ASSERT_TRUE(placed.ok()) << placed.error().message;
        const auto x = doc->toXcaf();
        ASSERT_TRUE(x.ok()) << x.error().message;
        bendcore::kernel::GltfExportOptions options;
        options.binary = false;
        options.hierarchy = true;
        const auto text = bendcore::kernel::exportGltf(x.value(), options);
        ASSERT_TRUE(text.ok()) << text.error().message;
        const json g = json::parse(text.value());
        const auto nodes = t::gltfMeshNodes(g);
        EXPECT_EQ(nodes.size(), placed.value().size());
        std::set<a::DefinitionId> definitions;
        for (const a::PlacedOccurrence& p : placed.value()) definitions.insert(p.definition);
        EXPECT_EQ(g["meshes"].size(), definitions.size());
        // The wheel is the node whose mesh is across about da: its axis (Z of the model) is the Y of the file.
        int found = 0;
        for (const t::GltfMeshNode& n : nodes) {
            const t::GltfBounds b = t::gltfMeshBounds(g, n.mesh);
            if (std::max(b.extent(0), b.extent(2)) < 0.5 * da / 1000) continue;
            ++found;
            EXPECT_NEAR(b.extent(1), width / 1000, 1e-6);
            for (const int axis : {0, 2}) {
                EXPECT_LE(b.extent(axis), da / 1000 + 1e-6);
                EXPECT_GE(b.extent(axis), da * std::cos(kPi / z2) / 1000 - 1e-6);
            }
        }
        EXPECT_EQ(found, 1);
    }
}
